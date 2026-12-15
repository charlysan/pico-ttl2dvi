#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"
#include "hardware/clocks.h"
#include "source.h"
#include "capture.h"
#include "video.h"
#include "view.h"
#include "settings.h"

// Bump FORMAT_VER whenever the layout changes: a stored page with another
// version is ignored rather than misread.
#define MAGIC        0x53544c54u   // "TLTS"
#define FORMAT_VER   3u
#define FORMAT_V2    2u            // before timings: read, timings start empty
#define FLASH_OFS    (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)
#define NO_DEFAULT   0xffu

// A load that had to switch mode, carried across the reboot:
// (PEND_MAGIC << 8) | group << 4 | slot.
#define PEND_SCRATCH 2
#define PEND_MAGIC   0x5e7d00u

typedef struct {
    uint32_t        magic;
    uint16_t        ver;
    uint8_t         def[SOURCE_GROUPS];
    uint8_t         src_id;         // card chosen by hand or by auto detection (0 = none)
    uint8_t         auto_on;
    uint8_t         pad[3];
    settings_slot_t slot[SOURCE_GROUPS][SETTINGS_SLOTS];
    settings_timing_t tim[SOURCE_GROUPS][SETTINGS_SLOTS][SETTINGS_TIMINGS];
} store_t;

_Static_assert(sizeof(settings_slot_t) == 28, "slots are stored in flash as-is");
_Static_assert(sizeof(settings_timing_t) == 12, "timings are stored in flash as-is");
_Static_assert(sizeof(store_t) <= FLASH_SECTOR_SIZE, "one sector");

// Flash is programmed in whole 256-byte pages.
static union {
    store_t s;
    uint8_t raw[(sizeof(store_t) + FLASH_PAGE_SIZE - 1) / FLASH_PAGE_SIZE * FLASH_PAGE_SIZE];
} u;

void settings_init(void)
{
    memcpy(u.raw, (const void *)(XIP_BASE + FLASH_OFS), sizeof u.raw);
    if (u.s.magic == MAGIC && u.s.ver == FORMAT_V2) {
        memset(u.s.tim, 0, sizeof u.s.tim);
    } else if (u.s.magic != MAGIC || u.s.ver != FORMAT_VER) {
        memset(u.raw, 0, sizeof u.raw);
        memset(u.s.def, NO_DEFAULT, sizeof u.s.def);
    }
}

uint8_t settings_source_id(void) { return u.s.src_id; }
bool    settings_auto(void)      { return u.s.auto_on != 0; }

static settings_slot_t *slot_at(uint g, uint n)
{
    return g < SOURCE_GROUPS && n < SETTINGS_SLOTS && u.s.slot[g][n].used
         ? &u.s.slot[g][n] : NULL;
}

const settings_slot_t *settings_slot(uint n) { return slot_at(source_group(), n); }

// Slots from before cards (0.2.x) were saved on the source's first card,
// whose id is the source type's.
uint8_t settings_slot_card(const settings_slot_t *t)
{
    return t->card ? t->card : source_active()->type;
}

int settings_default(void)
{
    const uint8_t d = u.s.def[source_group()];
    const settings_slot_t *t = d < SETTINGS_SLOTS ? slot_at(source_group(), d) : NULL;
    return t && settings_slot_card(t) == source_active()->id ? d : -1;
}

static int pending_slot(void)
{
    const uint32_t p = watchdog_hw->scratch[PEND_SCRATCH];
    if ((p >> 8) != PEND_MAGIC || ((p >> 4) & 15u) != source_group()) return -1;
    return slot_at(source_group(), p & 15u) ? (int)(p & 15u) : -1;
}

static const settings_slot_t *pending(void)
{
    const int n = pending_slot();
    return n >= 0 ? slot_at(source_group(), (uint)n) : NULL;
}

int settings_boot_mode(void)
{
    const settings_slot_t *t = pending();
    if (!t && settings_default() >= 0) t = settings_slot((uint)settings_default());
    return t ? t->mode : -1;
}

// --- position per timing ---

typedef struct { int bp, phase, hpos, vpos; } knobs_t;

// Per settings group: the timings seen or loaded this session, and the values
// a timing without an entry gets (the applied slot's, or the defaults).
static struct {
    settings_timing_t tim[SETTINGS_TIMINGS];
    knobs_t base;
    int8_t  slot;           // applied slot, -1 = none
    uint8_t card;           // 0 = not set up this session
    bool    left;           // snap holds its values as the group was last left
    settings_slot_t snap;
} s_grp[SOURCE_GROUPS];

static void fill_slot(settings_slot_t *t)
{
    memset(t, 0, sizeof *t);
    t->used       = 1;
    t->card       = source_active()->id;
    t->mode       = (uint8_t)video_mode_current();
    t->bp         = (int16_t)capture_get_bp();
    t->phase      = (uint8_t)capture_get_phase();
    t->dot_hz     = capture_dot_hz();
    t->vscale     = (uint8_t)view_get_vscale();
    t->vpos       = (int16_t)view_get_vpos();
    t->hpos       = (int16_t)view_get_hpos();
    t->scanlines  = video_get_scanlines();
    t->lvl_normal = (uint8_t)view_get_mda_normal();
    t->lvl_bright = (uint8_t)view_get_mda_bright();
}

static bool     s_live;                 // a timing is established
static uint32_t s_line, s_pulse;
static knobs_t  s_entered;              // the knobs as that timing started

#define TIM_DEBOUNCE   8                // frames
#define TIM_LINE_PPT   3                // line period tolerance, per thousand
#define TIM_PULSE_PX   2                // pulse tolerance, pixels

static knobs_t knobs_live(void)
{
    return (knobs_t){ capture_get_bp(), capture_get_phase(), view_get_hpos(), view_get_vpos() };
}

static void knobs_set(const knobs_t *k)
{
    capture_set_bp(k->bp);
    capture_set_phase(k->phase);
    view_set_hpos(k->hpos);
    view_set_vpos(k->vpos);
}

static bool knobs_eq(const knobs_t *a, const knobs_t *b)
{
    return a->bp == b->bp && a->phase == b->phase && a->hpos == b->hpos && a->vpos == b->vpos;
}

static bool same_timing(uint32_t l1, uint32_t p1, uint32_t l2, uint32_t p2)
{
    const uint32_t dl = l1 > l2 ? l1 - l2 : l2 - l1;
    const uint32_t dp = p1 > p2 ? p1 - p2 : p2 - p1;
    return dl * 1000u <= l2 * TIM_LINE_PPT && dp <= TIM_PULSE_PX * capture_px_cyc();
}

static settings_timing_t *find(settings_timing_t *tab, uint32_t line, uint32_t pulse)
{
    for (uint i = 0; i < SETTINGS_TIMINGS; i++)
        if (tab[i].line && same_timing(line, pulse, tab[i].line, tab[i].pulse)) return &tab[i];
    return NULL;
}

static void group_setup(const knobs_t *base, const settings_timing_t *tim, int slot)
{
    const uint g = source_group();
    s_grp[g].base = *base;
    s_grp[g].slot = (int8_t)slot;
    if (tim) memcpy(s_grp[g].tim, tim, sizeof s_grp[g].tim);
    else     memset(s_grp[g].tim, 0, sizeof s_grp[g].tim);
    s_grp[g].card = source_active()->id;
    s_grp[g].left = false;
    s_live = false;
}

// The live timing's knobs into its entry, if they changed since it started
// or it already has one.
static void record(void)
{
    if (!s_live) return;
    settings_timing_t *tab = s_grp[source_group()].tim;
    const knobs_t k = knobs_live();
    settings_timing_t *e = find(tab, s_line, s_pulse);
    if (!e && knobs_eq(&k, &s_entered)) return;
    if (!e) for (uint i = 0; i < SETTINGS_TIMINGS && !e; i++) if (!tab[i].line) e = &tab[i];
    if (!e) { printf("timings: table full, %lu Hz not kept\n",
                     (unsigned long)(clock_get_hz(clk_sys) / s_line)); return; }
    e->line  = (uint16_t)(s_line > 0xffffu ? 0xffffu : s_line);
    e->pulse = (uint16_t)(s_pulse > 0xffffu ? 0xffffu : s_pulse);
    e->bp = (int16_t)k.bp; e->phase = (uint8_t)k.phase;
    e->hpos = (int16_t)k.hpos; e->vpos = (int16_t)k.vpos;
    s_entered = k;
}

// Also keeps the whole group as it is, so a save in the other EGA family
// stores this one too.
void settings_timing_leave(void)
{
    record();
    s_live = false;
    const uint g = source_group();
    if (s_grp[g].card == source_active()->id) {
        fill_slot(&s_grp[g].snap);
        s_grp[g].left = true;
    }
}

void settings_timing_poll(uint32_t line, uint32_t pulse)
{
    static uint32_t c_line, c_pulse;
    static uint run;
    if (!line) return;
    if (s_live && same_timing(line, pulse, s_line, s_pulse)) { run = 0; return; }
    if (!run || !same_timing(line, pulse, c_line, c_pulse)) { c_line = line; c_pulse = pulse; run = 0; }
    if (++run < TIM_DEBOUNCE) return;
    run = 0;

    record();
    const uint g = source_group();
    const settings_timing_t *e = find(s_grp[g].tim, c_line, c_pulse);
    if (e) {
        const knobs_t k = { e->bp, e->phase, e->hpos, e->vpos };
        knobs_set(&k);
    } else if (s_live) {
        knobs_set(&s_grp[g].base);
    }
    s_live = true; s_line = c_line; s_pulse = c_pulse;
    s_entered = knobs_live();
}

bool settings_timing_now(uint32_t *line, uint32_t *pulse)
{
    *line = s_line; *pulse = s_pulse;
    return s_live;
}

const settings_timing_t *settings_live_timings(int *cur)
{
    record();
    settings_timing_t *tab = s_grp[source_group()].tim;
    const settings_timing_t *e = s_live ? find(tab, s_line, s_pulse) : NULL;
    if (cur) *cur = e ? (int)(e - tab) : -1;
    return tab;
}

const settings_timing_t *settings_slot_timings(uint n)
{
    return slot_at(source_group(), n) ? u.s.tim[source_group()][n] : NULL;
}

// dotclock first: it re-derives the pixel period, which phase is clamped to.
static void apply_values(const settings_slot_t *t)
{
    capture_set_dot_hz(t->dot_hz);
    capture_set_bp(t->bp);
    capture_set_phase(t->phase);
    view_set_vscale(t->vscale);
    view_set_vpos(t->vpos);
    view_set_hpos(t->hpos);
    view_set_mda_levels(t->lvl_normal, t->lvl_bright);
    video_set_scanlines(t->scanlines);
}

static void apply_slot(uint g, uint n)
{
    const settings_slot_t *t = &u.s.slot[g][n];
    apply_values(t);
    group_setup(&(knobs_t){ t->bp, t->phase, t->hpos, t->vpos }, u.s.tim[g][n], (int)n);
}

// Back in a group seen this session (EGA family switch): its own values,
// with the timings tuned meanwhile. First time: the default slot, or
// whatever is live.
void settings_apply_default(void)
{
    const uint g = source_group();
    if (s_grp[g].card == source_active()->id) {
        if (s_grp[g].slot >= 0) apply_values(&u.s.slot[g][s_grp[g].slot]);
        knobs_set(&s_grp[g].base);
        s_live = false;
    } else if (settings_default() >= 0) {
        apply_slot(g, (uint)settings_default());
    } else {
        const knobs_t k = knobs_live();
        group_setup(&k, NULL, -1);
    }
}

void settings_apply_boot(void)
{
    const int n = pending_slot();
    watchdog_hw->scratch[PEND_SCRATCH] = 0;
    if (n >= 0) apply_slot(source_group(), (uint)n);
    else        settings_apply_default();
}

bool settings_load(uint n)
{
    const settings_slot_t *t = settings_slot(n);
    if (!t) return false;
    if (t->mode == video_mode_current()) { apply_slot(source_group(), n); return true; }

    watchdog_hw->scratch[PEND_SCRATCH] = (PEND_MAGIC << 8) | source_group() << 4 | n;
    printf("slot %u is for %s: switching mode (reboot)...\n", n, video_mode_name(t->mode));
    sleep_ms(50);
    video_set_mode(t->mode);
    return true;
}

// A flash write stops DVI for good (libdvi's DMA chain runs dry and nothing
// restarts it), so core1 is stopped first and the Pico reboots after.
void settings_flash_write(uint32_t ofs, const void *data, uint len)
{
    printf("writing flash (reboot)...\n");
    sleep_ms(50);

    multicore_reset_core1();
    const uint32_t ints = save_and_disable_interrupts();
    flash_range_erase(ofs, FLASH_SECTOR_SIZE);
    flash_range_program(ofs, data, len);
    restore_interrupts(ints);

    if (memcmp((const void *)(XIP_BASE + ofs), data, len))
        printf("flash verify FAILED\n");
    sleep_ms(50);
    watchdog_reboot(0, 0, 50);
    while (true) tight_loop_contents();
}

static void commit(void)
{
    u.s.magic = MAGIC;
    u.s.ver   = FORMAT_VER;
    settings_flash_write(FLASH_OFS, u.raw, sizeof u.raw);
}

// Slot n in every group of the card: the running one from the live knobs,
// another (EGA's other family) as it was last left this session. A group not
// visited keeps its slot n.
void settings_save(uint n, const char *name)
{
    if (n >= SETTINGS_SLOTS) return;
    record();
    uint gs[2];
    const uint ng = source_card_groups(gs);
    for (uint i = 0; i < ng; i++) {
        const uint g = gs[i];
        settings_slot_t *t = &u.s.slot[g][n];
        if (g == source_group())                                   fill_slot(t);
        else if (s_grp[g].left && s_grp[g].card == source_active()->id) *t = s_grp[g].snap;
        else continue;
        if (name) strncpy(t->name, name, SETTINGS_NAME);
        memcpy(u.s.tim[g][n], s_grp[g].tim, sizeof u.s.tim[g][n]);
        printf("saving slot %u of %s\n", n, source_group_name(g));
    }
    commit();
}

// clear and default also cover the card's groups (both EGA families).
void settings_clear(uint n)
{
    if (n >= SETTINGS_SLOTS) return;
    uint gs[2];
    const uint ng = source_card_groups(gs);
    for (uint i = 0; i < ng; i++) {
        memset(&u.s.slot[gs[i]][n], 0, sizeof(settings_slot_t));
        memset(u.s.tim[gs[i]][n], 0, sizeof u.s.tim[0][0]);
        if (u.s.def[gs[i]] == n) u.s.def[gs[i]] = NO_DEFAULT;
    }
    commit();
}

// A group whose slot n is empty or from another card keeps its default.
void settings_set_default(int n)
{
    uint gs[2];
    const uint ng = source_card_groups(gs);
    for (uint i = 0; i < ng; i++) {
        const settings_slot_t *t = n >= 0 ? slot_at(gs[i], (uint)n) : NULL;
        if (n < 0) u.s.def[gs[i]] = NO_DEFAULT;
        else if (t && settings_slot_card(t) == source_active()->id) u.s.def[gs[i]] = (uint8_t)n;
    }
    commit();
}

void settings_save_source(uint8_t id, bool auto_on)
{
    u.s.src_id  = id;
    u.s.auto_on = auto_on ? 1u : 0u;
    commit();
}
