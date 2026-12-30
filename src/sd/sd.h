#ifndef TTL2DVI_SD_H
#define TTL2DVI_SD_H

#include <stdbool.h>

// microSD on SPI1 (SD mode pins not used), FatFs (FAT and exFAT) on top.
bool sd_mount(void);        // mounts again each time (no card-detect pin)
void sd_unmount(void);

#endif
