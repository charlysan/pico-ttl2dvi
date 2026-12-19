#ifndef TTL2DVI_REPORT_H
#define TTL2DVI_REPORT_H

#include <stdbool.h>

// `report`: version, source, mode, state, status, slots, detect, measure and
// tune, as the console prints them. `report sd`: the same as a folder on the
// SD card, ttl2dvi/reports/<card>-NNN/, with report.txt, shot.bmp (what the
// screen shows) and raw.txt (the `capture` dump, for tools/grab.py).
// Capture stops for a few seconds; the OSD says when it's done.
// `report shot`: only the screenshot, ttl2dvi/shots/<card>-NNNN.bmp.
// A report folder also gets a copy of REPORT_CARDS_PATH when the card has one.
#define REPORT_CARDS_PATH "ttl2dvi/cards.ini"   // read at boot, over the built-in cards
void cmd_report(int argc, char **argv);
bool report_sd(void);
bool report_shot(void);

#endif
