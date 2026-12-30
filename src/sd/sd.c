#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "board.h"
#include "sd.h"
#include "ff.h"
#include "diskio.h"

#define SD_SPI spi1

static bool     s_init, s_hc;       // s_hc: block addressing (SDHC/SDXC)
static FATFS    s_fs;

static void cs(bool on) { gpio_put(PIN_SD_CS, !on); }

static uint8_t xfer(uint8_t b)
{
    uint8_t r;
    spi_write_read_blocking(SD_SPI, &b, &r, 1);
    return r;
}

static bool wait_ready(uint32_t ms)
{
    const absolute_time_t end = make_timeout_time_ms(ms);
    while (xfer(0xff) != 0xff)
        if (time_reached(end)) return false;
    return true;
}

static void deselect(void) { cs(false); xfer(0xff); }

static uint8_t cmd(uint8_t c, uint32_t arg)
{
    if (c & 0x80) {                         // ACMD: CMD55 first
        const uint8_t r = cmd(55, 0);
        if (r > 1) return r;
        c &= 0x7f;
    }
    deselect();
    cs(true);
    if (c != 0 && !wait_ready(500)) return 0xff;
    const uint8_t f[6] = { (uint8_t)(0x40 | c), (uint8_t)(arg >> 24), (uint8_t)(arg >> 16),
                           (uint8_t)(arg >> 8), (uint8_t)arg, c == 0 ? 0x95 : c == 8 ? 0x87 : 0x01 };
    spi_write_blocking(SD_SPI, f, 6);
    if (c == 12) xfer(0xff);
    uint8_t r;
    for (int n = 10; ((r = xfer(0xff)) & 0x80) && n; n--) ;
    return r;
}

static bool card_init(void)
{
    spi_init(SD_SPI, 400000);
    gpio_set_function(PIN_SD_SCK, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SD_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_SD_MISO, GPIO_FUNC_SPI);
    gpio_pull_up(PIN_SD_MISO);
    gpio_init(PIN_SD_CS);
    gpio_set_dir(PIN_SD_CS, GPIO_OUT);
    for (uint p = PIN_SD_D1; p <= PIN_SD_D2; p++) { gpio_init(p); gpio_pull_up(p); }
    cs(false);
    for (int i = 0; i < 10; i++) xfer(0xff);    // 80 clocks with CS high

    bool ok = false;
    if (cmd(0, 0) == 1) {
        const absolute_time_t end = make_timeout_time_ms(1000);
        if (cmd(8, 0x1aa) == 1) {               // SD v2
            uint8_t r7[4];
            for (int i = 0; i < 4; i++) r7[i] = xfer(0xff);
            if (r7[2] == 1 && r7[3] == 0xaa) {
                while (cmd(0x80 | 41, 1u << 30) && !time_reached(end)) ;
                if (!time_reached(end) && cmd(58, 0) == 0) {
                    uint8_t ocr[4];
                    for (int i = 0; i < 4; i++) ocr[i] = xfer(0xff);
                    s_hc = ocr[0] & 0x40;
                    ok = true;
                }
            }
        } else {                                // SD v1
            while (cmd(0x80 | 41, 0) && !time_reached(end)) ;
            ok = !time_reached(end) && cmd(16, 512) == 0;
            s_hc = false;
        }
    }
    deselect();
    if (ok) spi_set_baudrate(SD_SPI, 25000000);
    return ok;
}

static bool rx_block(uint8_t *buf, uint n)
{
    const absolute_time_t end = make_timeout_time_ms(200);
    uint8_t t;
    while ((t = xfer(0xff)) == 0xff)
        if (time_reached(end)) return false;
    if (t != 0xfe) return false;
    spi_read_blocking(SD_SPI, 0xff, buf, n);
    xfer(0xff); xfer(0xff);                     // CRC
    return true;
}

static bool tx_block(const uint8_t *buf, uint8_t token)
{
    if (!wait_ready(500)) return false;
    xfer(token);
    if (token == 0xfd) return true;             // stop multi-block
    spi_write_blocking(SD_SPI, buf, 512);
    xfer(0xff); xfer(0xff);
    return (xfer(0xff) & 0x1f) == 0x05;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv) return STA_NOINIT;
    s_init = card_init();
    return s_init ? 0 : STA_NOINIT;
}

DSTATUS disk_status(BYTE pdrv) { return pdrv || !s_init ? STA_NOINIT : 0; }

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv || !s_init) return RES_NOTRDY;
    if (!s_hc) sector *= 512;
    bool ok;
    if (count == 1) {
        ok = cmd(17, (uint32_t)sector) == 0 && rx_block(buff, 512);
    } else {
        ok = cmd(18, (uint32_t)sector) == 0;
        for (; ok && count; count--, buff += 512) ok = rx_block(buff, 512);
        cmd(12, 0);
    }
    deselect();
    return ok ? RES_OK : RES_ERROR;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv || !s_init) return RES_NOTRDY;
    if (!s_hc) sector *= 512;
    bool ok;
    if (count == 1) {
        ok = cmd(24, (uint32_t)sector) == 0 && tx_block(buff, 0xfe);
    } else {
        ok = cmd(25, (uint32_t)sector) == 0;
        for (; ok && count; count--, buff += 512) ok = tx_block(buff, 0xfc);
        if (!tx_block(NULL, 0xfd)) ok = false;
    }
    if (ok) ok = wait_ready(500);
    deselect();
    return ok ? RES_OK : RES_ERROR;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE c, void *buff)
{
    (void)buff;
    if (pdrv || !s_init) return RES_NOTRDY;
    if (c == CTRL_SYNC) { cs(true); const bool ok = wait_ready(500); deselect(); return ok ? RES_OK : RES_ERROR; }
    return RES_PARERR;
}

// No card-detect pin, and the card may have been swapped: each use mounts
// it again (card init and FAT read, tens of ms).
bool sd_mount(void)
{
    sd_unmount();
    return f_mount(&s_fs, "", 1) == FR_OK;
}

void sd_unmount(void)
{
    f_mount(NULL, "", 0);
    s_init = false;
}
