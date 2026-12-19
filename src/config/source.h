#ifndef TTL2DVI_SOURCE_H
#define TTL2DVI_SOURCE_H

#include <stdbool.h>
#include <stdint.h>
#include "pico/types.h"   // uint

#define SRC_ID_MDA16   2     // stable: stored across reboots
#define SRC_ID_CGA     3
#define SRC_ID_C128    4
#define SRC_ID_EGA     5

typedef struct {
    uint8_t     id;          // the card's, from data/cards.ini; stored across reboots
    uint8_t     type;        // SRC_ID_* of the source it is a card of
    const char *name;
    uint        sysclk_khz;
    uint        active_w;    // visible pixels per line
    uint        data_base;   // first data GPIO
    uint        data_bits;   // data lines sampled: 2, 4 or 6
    uint        dot_hz;      // pixel clock
    int         def_bp;
    int         def_phase;
    bool        lock_end;    // sampler locks the HSYNC pulse end, not its start
    uint        def_vscale;  // display lines per source line
    uint        hsync_hz;    // expected line rate: detection, and frames at
                             // another rate aren't rendered
} source_mode_t;

// Call first in main(), before the overclock. The sources are the cards in
// cards (data/cards.ini as text), then sd_cards over them (the SD card's
// ttl2dvi/cards.ini, or NULL); a bad section is skipped. The card and auto
// flag come from watchdog scratch (set before a warm reboot); after a power
// cycle, when scratch is empty, from stored_id / stored_auto (the settings flash).
void source_init(const char *cards, const char *sd_cards, uint8_t stored_id, bool stored_auto);
uint source_skipped(void);          // built-in cards.ini sections that didn't load

typedef struct {
    bool read;                      // a file was found
    uint changed, added, skipped;   // its sections
} source_sd_t;
const source_sd_t *source_sd(void);

// The active card's name, with the family for EGA ("EGA 350").
const char *source_label(void);
const char *source_card_name(uint8_t id);   // "?" if no card has it

uint source_count(void);
const source_mode_t *source_get(uint i);
const source_mode_t *source_active(void);
uint source_active_index(void);

// Switching reboots; the choice survives in watchdog scratch[5].
void source_select(uint i);
void source_store(uint i);          // as source_select, without the reboot

// Card i, family fam, without a reboot: only when it is the same source at the
// same sysclk as the running card (then nothing DVI-side changes). False
// otherwise, and nothing changes. The caller reconfigures capture and view.
bool source_switch_live(uint i, uint fam);

// Settings groups (src/settings): each source, with EGA's two families
// separate, since they need different tuning: 0 MDA16, 1 CGA, 2 C128,
// 3 EGA 350, 4 EGA 200. Cards of the same source share them.
#define SOURCE_GROUPS 5
uint source_group(void);
uint source_card_groups(uint *out);     // the active card's groups (out[2]), returns how many
const char *source_group_name(uint g);

// Auto detection (apps/ttl2dvi/detect.c) on/off, in scratch[6]. It survives
// warm reboots, including the ones auto detection makes; after a power cycle
// it comes from the settings flash (see source_init).
bool source_auto(void);
void source_set_auto(bool on);

// An EGA card runs one of two variants (350-line / 200-line families) and
// follows the card live, without a reboot. Call source_ega_check() after every grab with
// the measured line period: it returns the variant to switch to, or -1.
// source_ega_select() then updates source_active() in place; the caller must
// reconfigure capture and view around it.
int  source_ega_check(uint32_t line_cycles);
void source_ega_select(uint variant);

// False when the measured line rate isn't within 5% of the running source's
// hsync_hz: the frame is from another source or EGA family.
bool source_line_ok(uint32_t line_cycles);

// Cards whose line rate is within 3% of hsync_hz; EGA's two families are
// listed separately (same index, different mode). Returns how many.
typedef struct {
    uint                 index;     // for source_get() / source_select()
    uint                 fam;       // the variant, for EGA
    const source_mode_t *mode;
} source_cand_t;
uint source_candidates(uint32_t hsync_hz, source_cand_t *out, uint max);

#endif
