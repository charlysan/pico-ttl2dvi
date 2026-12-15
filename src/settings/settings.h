#ifndef TTL2DVI_SETTINGS_H
#define TTL2DVI_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>
#include "pico/types.h"     // uint

// Saved knob values, 8 slots per settings group (see source_group()), in the
// last flash sector. A group's default slot is applied whenever the group
// becomes active: at boot and on an EGA family switch.

#define SETTINGS_SLOTS 8
#define SETTINGS_NAME  8

typedef struct {
    uint8_t  used;
    uint8_t  mode;
    uint8_t  vscale;
    uint8_t  scanlines;
    uint8_t  lvl_normal, lvl_bright;
    uint8_t  phase;
    uint8_t  card;          // id of the card it was saved on; 0 = before 0.3.0
    int16_t  bp, vpos, hpos;
    int16_t  reserved2;
    uint32_t dot_hz;
    char     name[SETTINGS_NAME];   // not NUL-terminated when full
} settings_slot_t;

// Position per timing: the line period and HSYNC pulse a mode produces, and
// the bp/phase/hpos/vpos it wants. Modes with the same timing share an entry.
// line 0 = empty.
#define SETTINGS_TIMINGS 6

typedef struct {
    uint16_t line, pulse;   // sysclk
    int16_t  bp, hpos, vpos;
    uint8_t  phase, pad;
} settings_timing_t;

// The card a slot was saved on. A default slot applies only on that card:
// slots are shared by the cards of a source, their values aren't.
uint8_t settings_slot_card(const settings_slot_t *t);

// Boot order: settings_init() first (it only reads flash), then source_init()
// with settings_source_id() / settings_auto(); settings_boot_mode() before
// video_init(); settings_apply_boot() after view_init().
void settings_init(void);
uint8_t settings_source_id(void);       // 0 = none stored
bool    settings_auto(void);
int  settings_boot_mode(void);          // mode for video_preselect_mode(), or -1
void settings_apply_boot(void);
void settings_apply_default(void);      // after an EGA family or live card switch

// Every grabbed frame of the active source. A new timing, steady for a few
// frames, gets its stored position, or the slot's own values if it has none.
// Knobs changed while a timing is live are remembered for it (RAM; save keeps
// them). settings_timing_leave() records the live one: call it before an EGA
// family or card switch.
void settings_timing_poll(uint32_t line, uint32_t pulse);
void settings_timing_leave(void);
const settings_timing_t *settings_live_timings(int *cur);  // current group, cur = live entry or -1
bool settings_timing_now(uint32_t *line, uint32_t *pulse); // false until one is established
const settings_timing_t *settings_slot_timings(uint n);    // saved with slot n

const settings_slot_t *settings_slot(uint n);   // current group; NULL if empty
int  settings_default(void);                    // current group's, -1 if none

// These write flash, which stops DVI: they reboot and don't return. save,
// clear and default cover all of the card's groups: both EGA families share
// slot n (the other family as it was last left this session).
void settings_save(uint n, const char *name);
void settings_clear(uint n);
void settings_set_default(int n);               // -1 = none
void settings_save_source(uint8_t id, bool auto_on);   // applies after power cycles

// Erases the sector at flash offset ofs, writes len bytes (a multiple of
// FLASH_PAGE_SIZE) and reboots. Shared with the IR key map, which has its own
// sector. Doesn't return.
void settings_flash_write(uint32_t ofs, const void *data, uint len);

// Applies slot n now. If its output mode differs, switches mode (reboots) and
// applies it after the reboot. False if the slot is empty.
bool settings_load(uint n);

#endif
