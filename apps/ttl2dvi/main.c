#include <stdio.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "hardware/vreg.h"
#include "hardware/clocks.h"
#include "capture.h"
#include "sync.h"
#include "version.h"
#include "console.h"
#include "commands.h"
#include "video.h"
#include "view.h"
#include "source.h"
#include "sigcheck.h"
#include "detect.h"
#include "settings.h"
#include "osd.h"
#include "buttons.h"
#include "menu.h"
#include "remote.h"
#include "learn.h"
#include "tune.h"
#include "report.h"
#include "sd.h"
#include "ff.h"

#define SD_CARDS_MAX 8192u      // bytes; a longer file is ignored

#define BLANK_US 1000000u   // no signal this long: clear the last frame

extern const char data_cards_ini[];     // data/cards.ini, embedded at build time

// The SD card's ttl2dvi/cards.ini as text (malloc'd), or NULL. Read before
// the overclock: with no card in, the mount fails within a millisecond.
static char *sd_cards(void)
{
    char *text = NULL;
    FIL f;
    if (sd_mount() && f_open(&f, REPORT_CARDS_PATH, FA_READ) == FR_OK) {
        const FSIZE_t n = f_size(&f);
        UINT got = 0;
        if (n <= SD_CARDS_MAX && (text = malloc((size_t)n + 1u))) {
            if (f_read(&f, text, (UINT)n, &got) != FR_OK || got != n) { free(text); text = NULL; }
            else text[n] = '\0';
        }
        f_close(&f);
    }
    sd_unmount();
    return text;
}

// ENTER + PREV / NEXT held: a countdown over whatever the OSD shows, then a
// reset / BOOTSEL. Letting go of either cancels it.
static void combos(uint ev)
{
    static uint shown;              // seconds left on screen, 0 = none
    if (ev & EV_RESET)   { osd_override("Rebooting...");            app_reboot(); }
    if (ev & EV_BOOTSEL) { osd_override("Rebooting to BOOTSEL..."); app_bootsel(); }

    uint left_ms = 0;
    const uint c = buttons_combo(&left_ms);
    uint s = c ? (left_ms + 999u) / 1000u : 0u;         // 2, then 1
    if (c && !s) s = 1;
    if (s == shown) return;
    shown = s;
    if (!s) { osd_override_end(); return; }
    char text[48];
    snprintf(text, sizeof text, "%s in %u...  release to cancel",
             c == BUTTONS_COMBO_RESET ? "Reset" : "BOOTSEL", s);
    osd_override(text);
}

int main(void) {
    settings_init();
    char *sd = sd_cards();
    source_init(data_cards_ini, sd, settings_source_id(), settings_auto());
    free(sd);

    // Overclock; 1.25 V above 256 MHz (CGA 258, EGA 266.4) for margin.
    const uint khz = source_active()->sysclk_khz;
    vreg_set_voltage(khz > 256000u ? VREG_VOLTAGE_1_25 : VREG_VOLTAGE_1_20);
    sleep_ms(10);
    set_sys_clock_khz(khz, true);

    // A saved slot may choose the output mode, which must be known before DVI
    // starts; its knobs can only be applied once everything is up.
    const int mode = settings_boot_mode();
    if (mode >= 0) video_preselect_mode((uint)mode);
    video_init();
    sync_init();
    capture_init();
    view_init();
    settings_apply_boot();
    buttons_init();
    remote_init();

    stdio_init_all();
    // Do NOT wait for USB

    // Register console commands
    console_init();
    console_register("version", cmd_version, "firmware version");
    console_register("status", cmd_status, "system status");
    console_register("state", cmd_state, "all state in one key=value line, for tools");
    console_register("slots", cmd_slots, "this source's saved settings");
    console_register("save", cmd_save, "save settings: save <slot> [name] (reboots)");
    console_register("load", cmd_load, "load settings: load <slot>");
    console_register("clear", cmd_clear, "clear a slot: clear <slot> (reboots)");
    console_register("default", cmd_default, "slot applied at boot: default <slot>|off (reboots)");
    console_register("source", cmd_source, "list / set video source (reboots), or source auto on|off");
    console_register("mode", cmd_mode, "list / set output mode (reboots)");
    console_register("mdalevels", cmd_mdalevels, "MDA grey levels: mdalevels [normal [bright]] (0..3)");
    console_register("vscale", cmd_vscale, "vertical scale 1..4");
    console_register("vpos", cmd_vpos, "vertical position, source lines (+ = down)");
    console_register("hpos", cmd_hpos, "horizontal position, source px (+ = right)");
    console_register("scanlines", cmd_scanlines, "scanlines on|off|switch (needs vscale >= 2)");
    console_register("osd", cmd_osd, "on-screen display: osd on|off|auto|hold|hide|status|live [off]; osd ? for details");
    console_register("osd_print", cmd_osd_print, "show text on screen for 5 s: osd_print <text>");
    console_register("ir", cmd_ir, "IR remote: ir on|off (print codes), ir map");
    console_register("capture", cmd_capture, "capture a frame");
    console_register("report", cmd_report, "everything a bug report needs: report [sd|shot] (to the SD card)");
    console_register("bp", cmd_bp, "back porch");
    console_register("dotclock", cmd_dotclock, "dot clock in MHz, or default");
    console_register("phase", cmd_phase, "sampling phase, sysclk steps within a pixel");
    console_register("lock", cmd_lock, "lock lines on the HSYNC pulse start or end: card|start|end");
    console_register("detect", cmd_detect, "which source auto detection would pick");
    console_register("measure", cmd_measure, "measure the dot clock from pixel edges: measure [skip lines]");
    console_register("tune", cmd_tune, "measure dot clock and pick phase: tune [apply]");
    console_register("reboot", cmd_reboot, "reboot");
    console_register("bootsel", cmd_bootsel, "reboot into USB BOOTSEL, for a UF2");
    console_register("fastcap", cmd_fastcap, "high-rate capture for tools/autotune.py: fastcap [skip lines]");
    console_register("dvi_test", cmd_test, "run dvi test pattern");

    uint64_t lost_us = 0;           // when grabs started failing
    bool blanked = false;
    while (true) {
        if (!capture_grab()) {
            signal_lost();
            osd_lost();
            const uint64_t now = time_us_64();
            if (!lost_us) lost_us = now;
            if (!blanked && now - lost_us >= BLANK_US) {
                video_clear();
                blanked = true;
            }
            auto_poll(0);
        } else {
            lost_us = 0;
            blanked = false;
            const uint32_t line = capture_line_cycles();
            signal_feed(line, capture_height());
            osd_frame(line, capture_height());

            // A frame from another source or EGA family is not rendered: the
            // last good frame stays on screen.
            if (source_line_ok(line)) {
                settings_timing_poll(line, capture_pulse());
                view_render();
            }

            // EGA follows the card between its two scan-rate families live:
            // same sysclk and raster, so only core0 changes.
            int v = source_ega_check(line);
            if (v >= 0) {
                settings_timing_leave();
                source_ega_select((uint)v);
                capture_reconfigure();
                view_init();
                settings_apply_default();
            }

            // Last: a detection overwrites rawbuf with its fast capture.
            auto_poll(line);
        }
        console_poll();

        const uint btn = buttons_poll();
        combos(btn);
        if (btn & EV_REPORT) report_sd();     // UP + DOWN
        const uint ev = (btn & EV_NAV) | remote_poll();
        if (learn_active())     learn_poll(ev);
        else if (tune_active()) tune_poll(ev);
        else                    menu_poll(ev);
    }

}
