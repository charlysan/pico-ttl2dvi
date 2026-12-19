#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "pico/stdio_usb.h"
#include "ff.h"
#include "sd.h"
#include "console.h"
#include "capture.h"
#include "source.h"
#include "video.h"
#include "osd.h"
#include "report.h"

#define DIR_NAME "ttl2dvi/reports"
#define SHOT_DIR "ttl2dvi/shots"

// What a report holds: the console commands' own output, so it reads the
// same as a pasted session. measure, tune and detect overwrite rawbuf.
static const char *const cmds[] = {
    "version", "source", "mode", "state", "status", "slots", "detect", "measure", "tune",
};

static void run_cmds(void)
{
    for (uint i = 0; i < count_of(cmds); i++) {
        printf("\n> %s\n", cmds[i]);
        console_exec(cmds[i]);
    }
}

void cmd_report(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "sd"))   { report_sd(); return; }
    if (argc >= 2 && !strcmp(argv[1], "shot")) { report_shot(); return; }
    run_cmds();
}

// --- to the SD card ---

// stdout into a file instead of USB while one is open.
static FIL     s_file;
static FRESULT s_err;

static void file_out(const char *buf, int len)
{
    UINT n;
    if (s_err) return;
    s_err = f_write(&s_file, buf, (UINT)len, &n);
    if (!s_err && n != (UINT)len) s_err = FR_DENIED;   // card full
}

static stdio_driver_t s_drv = { .out_chars = file_out };

static FRESULT to_file(const char *path, void (*fn)(void))
{
    s_err = f_open(&s_file, path, FA_WRITE | FA_CREATE_ALWAYS);
    if (s_err) return s_err;
    stdio_flush();
    stdio_set_driver_enabled(&stdio_usb, false);
    stdio_set_driver_enabled(&s_drv, true);
    fn();
    stdio_flush();
    stdio_set_driver_enabled(&s_drv, false);
    stdio_set_driver_enabled(&stdio_usb, true);
    const FRESULT c = f_close(&s_file);
    return s_err ? s_err : c;
}

static void put16(uint8_t *p, uint v)     { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xffffu); put16(p + 2, v >> 16); }

// 24-bit BMP of what the display shows, without the OSD: every display line
// through the vertical map, colours at full scale (the output's RGB222 is 75%).
static FRESULT write_bmp(const char *path)
{
    static uint8_t row[720 * 3];
    const uint w = video_fb_width(), h = video_lines(), bpp = video_fb_bpp();
    const uint32_t bytes = w * 3u * h;          // w is a multiple of 4: no row padding
    if (w * 3u > sizeof row) return FR_INVALID_PARAMETER;

    uint8_t hd[54] = { 'B', 'M' };
    put32(hd + 2, 54 + bytes);
    put32(hd + 10, 54);
    put32(hd + 14, 40);
    put32(hd + 18, w);
    put32(hd + 22, h);
    put16(hd + 26, 1);
    put16(hd + 28, 24);
    put32(hd + 34, bytes);

    static FIL f;                               // ~600 bytes: not on core0's 4 KB stack
    UINT n;
    FRESULT e = f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS);
    if (e) return e;
    e = f_write(&f, hd, sizeof hd, &n);
    for (uint y = h; !e && y--; ) {             // bottom-up
        const uint8_t *s = (const uint8_t *)video_display_row(y);
        for (uint x = 0; x < w; x++) {
            uint r, g, b;
            if (bpp == 8) {
                const uint v = s[x];
                r = (v >> 4 & 3u) * 85u; g = (v >> 2 & 3u) * 85u; b = (v & 3u) * 85u;
            } else {                            // 2bpp grey level, LSB = leftmost
                r = g = b = (s[x / 4u] >> (x % 4u * 2u) & 3u) * 85u;
            }
            row[3 * x] = (uint8_t)b; row[3 * x + 1] = (uint8_t)g; row[3 * x + 2] = (uint8_t)r;
        }
        e = f_write(&f, row, w * 3u, &n);
        if (!e && n != w * 3u) e = FR_DENIED;
    }
    const FRESULT c = f_close(&f);
    return e ? e : c;
}

// The highest <prefix>-N in dir, plus one.
static uint next_number(const char *dir, const char *prefix)
{
    DIR d;
    FILINFO fi;
    uint n = 0;
    const size_t k = strlen(prefix);
    if (f_opendir(&d, dir) != FR_OK) return 1;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if (strncmp(fi.fname, prefix, k) || fi.fname[k] != '-') continue;
        const uint v = (uint)strtoul(fi.fname + k + 1, NULL, 10);
        if (v > n) n = v;
    }
    f_closedir(&d);
    return n + 1;
}

static void say(const char *s)
{
    osd_message("%s", s);
    printf("%s\n", s);
}

// "IBM EGA 350" -> ibm-ega-350
static void card_prefix(char *out, size_t size)
{
    size_t k = 0;
    for (const char *p = source_label(); *p && k + 1 < size; p++)
        out[k++] = isalnum((unsigned char)*p) ? (char)tolower((unsigned char)*p) : '-';
    out[k] = '\0';
}

// src to dst on the card; a missing src is not an error.
static FRESULT copy_file(const char *src, const char *dst)
{
    static FIL in;                              // out: s_file, free here
    static uint8_t buf[512];
    FIL *const out = &s_file;
    FRESULT e = f_open(&in, src, FA_READ);
    if (e == FR_NO_FILE) return FR_OK;
    if (e) return e;
    e = f_open(out, dst, FA_WRITE | FA_CREATE_ALWAYS);
    if (e) { f_close(&in); return e; }
    for (UINT n = 0, w; !e; ) {
        e = f_read(&in, buf, sizeof buf, &n);
        if (e || !n) break;
        e = f_write(out, buf, n, &w);
        if (!e && w != n) e = FR_DENIED;
    }
    f_close(&in);
    const FRESULT c = f_close(out);
    return e ? e : c;
}

static void say_error(FRESULT e)
{
    char msg[32];
    snprintf(msg, sizeof msg, e == FR_DENIED ? "SD card full" : "SD error %d", e);
    say(msg);
}

bool report_shot(void)
{
    if (!sd_mount()) { sd_unmount(); say("No SD card"); return false; }
    char prefix[24], path[64], msg[80];
    card_prefix(prefix, sizeof prefix);
    f_mkdir("ttl2dvi");
    f_mkdir(SHOT_DIR);
    snprintf(path, sizeof path, SHOT_DIR "/%s-%04u.bmp", prefix, next_number(SHOT_DIR, prefix));
    const FRESULT e = write_bmp(path);
    sd_unmount();
    if (e) { say_error(e); return false; }
    snprintf(msg, sizeof msg, "Shot: %s", path + strlen("ttl2dvi/"));
    say(msg);
    return true;
}

bool report_sd(void)
{
    char msg[80];
    if (!sd_mount()) { sd_unmount(); say("No SD card"); return false; }

    char prefix[24];
    card_prefix(prefix, sizeof prefix);
    f_mkdir("ttl2dvi");
    f_mkdir(DIR_NAME);
    char dir[64], path[96];
    snprintf(dir, sizeof dir, DIR_NAME "/%s-%03u", prefix, next_number(DIR_NAME, prefix));
    FRESULT e = f_mkdir(dir);
    if (e) { sd_unmount(); say_error(e); return false; }
    osd_message("Writing report...");

    // The picture first: the raw frame grabs again, and the report's
    // measurements overwrite rawbuf.
    snprintf(path, sizeof path, "%s/shot.bmp", dir);
    e = write_bmp(path);
    if (!e) {
        snprintf(path, sizeof path, "%s/raw.txt", dir);
        e = to_file(path, capture_dump_frame);
    }
    if (!e) {
        snprintf(path, sizeof path, "%s/report.txt", dir);
        e = to_file(path, run_cmds);
    }
    if (!e) {
        snprintf(path, sizeof path, "%s/cards.ini", dir);
        e = copy_file(REPORT_CARDS_PATH, path);
    }
    sd_unmount();

    if (e) { say_error(e); return false; }
    snprintf(msg, sizeof msg, "Report: %s", dir + strlen("ttl2dvi/"));
    say(msg);
    return true;
}
