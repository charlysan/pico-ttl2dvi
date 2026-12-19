#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "hardware/watchdog.h"
#include "hardware/clocks.h"
#include "source.h"

// Each source's defaults. A card in data/cards.ini starts from these and
// replaces the clock values (sysclk, hsync, dot, bp, phase) it gives.

// Hercules clone with a 16.000 MHz crystal: 256 MHz = 16 sysclk per pixel.
static const source_mode_t src_mda16 = {
    .id         = SRC_ID_MDA16,
    .type       = SRC_ID_MDA16,
    .name       = "MDA16",
    .sysclk_khz = 256000,
    .active_w   = 720,
    .data_base  = 20,        // VIDEO, INTENSITY
    .data_bits  = 2,
    .dot_hz     = 16000000,
    .def_bp     = 16,
    .def_phase  = 2,
    .def_vscale = 1,
    .hsync_hz   = 18155,
};

// CGA, 14.3226 MHz dot clock (measured): 258 MHz = 18.013 sysclk per pixel,
// close enough to 18 for one sample per pixel.
// 320-wide modes arrive sampled twice per pixel, so every mode is 640 wide.
static const source_mode_t src_cga = {
    .id         = SRC_ID_CGA,
    .type       = SRC_ID_CGA,
    .name       = "CGA",
    .sysclk_khz = 258000,
    .active_w   = 640,
    .data_base  = 21,        // I, R, G, B
    .data_bits  = 4,
    .dot_hz     = 14322600,
    .def_bp     = 120,
    .def_phase  = 2,
    .def_vscale = 2,
    .hsync_hz   = 15709,
};

// Commodore 128 80-column VDC: same RGBI lines and colours as CGA, own 16.000
// MHz crystal: 256 MHz = 16 sysclk per pixel.
static const source_mode_t src_c128 = {
    .id         = SRC_ID_C128,
    .type       = SRC_ID_C128,
    .name       = "C128",
    .sysclk_khz = 256000,
    .active_w   = 640,
    .data_base  = 21,        // I, R, G, B
    .data_bits  = 4,
    .dot_hz     = 16000000,
    .def_bp     = 180,
    .def_phase  = 10,
    .def_vscale = 2,
    .hsync_hz   = 15752,
};

// EGA, 350-line family (21.98 kHz): 640x350 graphics and 80x25 text. All six
// lines are driven. 17.750 MHz (35.500 crystal / 2): 266.4 MHz = 15.008 sysclk
// per pixel, so at one sample per pixel the first slip lands past pixel 640.
static const source_mode_t ega_v350 = {
    .id         = SRC_ID_EGA,
    .type       = SRC_ID_EGA,
    .name       = "EGA",
    .sysclk_khz = 266400,
    .active_w   = 640,
    .data_base  = 20,        // sB, sG, R, G, B, sR
    .data_bits  = 6,
    .dot_hz     = 17750000,
    .def_bp     = 53,
    .def_phase  = 6,
    .def_vscale = 1,
    .hsync_hz   = 21976,
};

// EGA, 200-line family (15.81 kHz): 320x200, 640x200 and the CGA modes. Only
// RGBI is driven: pin 6 is INTENSITY, as on CGA. 14.161 MHz (28.322 / 2):
// 266.4 MHz = 18.82 sysclk per pixel, too far from an integer for one sample
// per pixel, so capture samples it at 2x. Same sysclk and raster as the 350
// family, which is what lets the two switch live.
static const source_mode_t ega_v200 = {
    .id         = SRC_ID_EGA,
    .type       = SRC_ID_EGA,
    .name       = "EGA",
    .sysclk_khz = 266400,
    .active_w   = 640,
    .data_base  = 21,        // I, R, G, B
    .data_bits  = 4,
    .dot_hz     = 14160700,
    .def_bp     = 85,
    .def_phase  = 9,
    .def_vscale = 2,
    .hsync_hz   = 15809,
};

static const struct {
    const char          *key;       // `source =` in cards.ini
    uint                 nfam;
    const source_mode_t *fam[2];
    const char          *pre[2];    // key prefix per family
} kinds[] = {
    { "mda16", 1, { &src_mda16 },           { "" } },
    { "cga",   1, { &src_cga },             { "" } },
    { "c128",  1, { &src_c128 },            { "" } },
    { "ega",   2, { &ega_v350, &ega_v200 }, { "350.", "200." } },
};
#define KINDS (sizeof kinds / sizeof kinds[0])

#define CARD_MAX  16
#define NAME_MAX  16

typedef struct {
    uint          kind;
    uint          nfam;
    source_mode_t fam[2];
    char          name[NAME_MAX];
} card_t;

static card_t s_cards[CARD_MAX];
static uint   s_ncards, s_skipped;
static source_sd_t s_sd;

// The running card, as a copy of its running family.
static source_mode_t s_live;
static uint          s_fam;
static uint          g_active = 0;

// --- cards.ini ---

static const char *skip_space(const char *p) { while (*p == ' ' || *p == '\t') p++; return p; }

// The line at p as a NUL-terminated copy without comment and trailing space.
static const char *read_line(const char *p, char *buf, size_t size)
{
    size_t n = 0;
    p = skip_space(p);
    while (*p && *p != '\n') {
        if (*p == '#') { while (*p && *p != '\n') p++; break; }
        if (n + 1 < size) buf[n++] = *p;
        p++;
    }
    while (n && (buf[n - 1] == ' ' || buf[n - 1] == '\t' || buf[n - 1] == '\r')) n--;
    buf[n] = '\0';
    return *p ? p + 1 : p;
}

static bool to_uint(const char *v, uint *out)
{
    char *end;
    const unsigned long x = strtoul(v, &end, 10);
    if (end == v || *end) return false;
    *out = (uint)x;
    return true;
}

// One `key = value` of card c. False if the key or value is wrong.
static bool set_key(card_t *c, const char *k, const char *v)
{
    uint x;
    if (!strcmp(k, "source")) {
        for (uint i = 0; i < KINDS; i++) {
            if (strcmp(v, kinds[i].key)) continue;
            c->kind = i;
            c->nfam = kinds[i].nfam;
            for (uint f = 0; f < c->nfam; f++) c->fam[f] = *kinds[i].fam[f];
            return true;
        }
        return false;
    }
    if (!c->nfam) return false;                 // `source` comes first
    if (!strcmp(k, "name")) {
        snprintf(c->name, sizeof c->name, "%s", v);
        return true;
    }
    for (uint f = 0; f < c->nfam; f++) {
        const char *pre = kinds[c->kind].pre[f];
        const size_t n = strlen(pre);
        if (strncmp(k, pre, n) || strcmp(k + n, "lock")) continue;
        if      (!strcmp(v, "start")) c->fam[f].lock_end = false;
        else if (!strcmp(v, "end"))   c->fam[f].lock_end = true;
        else return false;
        return true;
    }
    if (!to_uint(v, &x)) return false;
    if (!strcmp(k, "id")) {
        if (!x || x > 255u) return false;
        for (uint f = 0; f < c->nfam; f++) c->fam[f].id = (uint8_t)x;
        return true;
    }
    if (!strcmp(k, "sysclk")) {
        for (uint f = 0; f < c->nfam; f++) c->fam[f].sysclk_khz = x;
        return true;
    }
    for (uint f = 0; f < c->nfam; f++) {
        const char *pre = kinds[c->kind].pre[f];
        const size_t n = strlen(pre);
        if (strncmp(k, pre, n)) continue;
        const char *f_key = k + n;
        source_mode_t *m = &c->fam[f];
        if      (!strcmp(f_key, "hsync")) m->hsync_hz  = x;
        else if (!strcmp(f_key, "dot"))   m->dot_hz    = x;
        else if (!strcmp(f_key, "bp"))    m->def_bp    = (int)x;
        else if (!strcmp(f_key, "phase")) m->def_phase = (int)x;
        else return false;
        return true;
    }
    return false;
}

static int find_card(uint id)
{
    for (uint i = 0; i < s_ncards; i++)
        if (s_cards[i].fam[0].id == id) return (int)i;
    return -1;
}

// A finished section: kept if it is complete and its sysclk is reachable.
// From the SD card (sd), one whose id is already a card's takes its place.
static void add_card(card_t *c, bool ok, bool sd, bool change)
{
    uint vco, pd1, pd2;
    ok = ok && c->nfam && check_sys_clock_khz(c->fam[0].sysclk_khz, &vco, &pd1, &pd2);
    const int at = ok ? find_card(c->fam[0].id) : -1;
    if (at >= 0 && !sd) ok = false;
    if (ok && at < 0 && s_ncards == CARD_MAX) ok = false;
    if (!ok) { if (sd) s_sd.skipped++; else s_skipped++; return; }
    if (!c->name[0]) snprintf(c->name, sizeof c->name, "%s", kinds[c->kind].fam[0]->name);
    card_t *d = &s_cards[at >= 0 ? (uint)at : s_ncards++];
    *d = *c;
    for (uint f = 0; f < d->nfam; f++) d->fam[f].name = d->name;
    if (sd) { if (at >= 0 || change) s_sd.changed++; else s_sd.added++; }
}

// sd: the SD card's file, over the built-in cards. A section that starts with
// `id =` changes that card, keeping what it doesn't name; one that starts
// with `source =` is a whole card, new or in place of the one with its id.
static void load_cards(const char *text, bool sd)
{
    char line[96];
    card_t c;
    bool open = false, ok = false, change = false;
    for (const char *p = text; p && *p; ) {
        p = read_line(p, line, sizeof line);
        if (!line[0]) continue;
        if (line[0] == '[') {
            if (open) add_card(&c, ok, sd, change);
            memset(&c, 0, sizeof c);
            open = ok = true;
            change = false;
            continue;
        }
        char *eq = strchr(line, '=');
        if (!open) continue;
        if (!eq) { ok = false; continue; }
        char *k = line, *v = (char *)skip_space(eq + 1);
        char *e = eq;
        while (e > k && (e[-1] == ' ' || e[-1] == '\t')) e--;
        *e = '\0';
        uint x;
        if (sd && !c.nfam && !strcmp(k, "id")) {
            const int at = to_uint(v, &x) ? find_card(x) : -1;
            if (at < 0) { ok = false; continue; }
            c = s_cards[at];
            change = true;
            continue;
        }
        if (change && !strcmp(k, "source")) {
            if (strcmp(v, kinds[c.kind].key)) ok = false;
            continue;
        }
        if (change && !strcmp(k, "id")) {
            if (!to_uint(v, &x) || x != c.fam[0].id) ok = false;
            continue;
        }
        if (!set_key(&c, k, v)) ok = false;
    }
    if (open) add_card(&c, ok, sd, change);
}

// No usable file: each source with its defaults.
static void load_defaults(void)
{
    if (!s_ncards)
        for (uint i = 0; i < KINDS; i++) {
            card_t *d = &s_cards[s_ncards++];
            memset(d, 0, sizeof *d);
            d->kind = i;
            d->nfam = kinds[i].nfam;
            for (uint f = 0; f < d->nfam; f++) d->fam[f] = *kinds[i].fam[f];
            snprintf(d->name, sizeof d->name, "%s", kinds[i].fam[0]->name);
            for (uint f = 0; f < d->nfam; f++) d->fam[f].name = d->name;
        }
}

static void use_card(uint i, uint fam)
{
    g_active = i;
    s_fam    = fam < s_cards[i].nfam ? fam : 0;
    s_live   = s_cards[i].fam[s_fam];
}

#define SRC_SCRATCH 5
#define SRC_MAGIC   0x5c7a01u

// Auto detection on/off, in scratch[6]. Off has its own value: 0 is what a
// power cycle leaves, which means "use the stored setting".
#define AUTO_SCRATCH 6
#define AUTO_ON      0xa0707a01u
#define AUTO_OFF     0xa0707a00u

void source_init(const char *cards, const char *sd_cards, uint8_t stored_id, bool stored_auto)
{
    load_cards(cards, false);
    if (sd_cards) {
        s_sd.read = true;
        load_cards(sd_cards, true);
    }
    load_defaults();

    uint32_t sel = watchdog_hw->scratch[SRC_SCRATCH];
    const uint8_t id = (sel >> 8) == SRC_MAGIC ? (uint8_t)(sel & 0xffu) : stored_id;
    uint act = 0;
    for (uint i = 0; i < s_ncards; i++)
        if (s_cards[i].fam[0].id == id) act = i;
    use_card(act, 0);

    const uint32_t a = watchdog_hw->scratch[AUTO_SCRATCH];
    if (a != AUTO_ON && a != AUTO_OFF) source_set_auto(stored_auto);
}

uint source_skipped(void)                 { return s_skipped; }
const source_sd_t *source_sd(void)        { return &s_sd; }
uint source_count(void)                   { return s_ncards; }
const source_mode_t *source_active(void)  { return &s_live; }
uint source_active_index(void)            { return g_active; }

const source_mode_t *source_get(uint i)
{
    return i == g_active ? &s_live : i < s_ncards ? &s_cards[i].fam[0] : NULL;
}

const char *source_label(void)
{
    static char text[NAME_MAX + 8];
    const card_t *c = &s_cards[g_active];
    if (c->nfam < 2) return c->name;
    snprintf(text, sizeof text, "%s %.3s", c->name, kinds[c->kind].pre[s_fam]);
    return text;
}

const char *source_card_name(uint8_t id)
{
    for (uint i = 0; i < s_ncards; i++)
        if (s_cards[i].fam[0].id == id) return s_cards[i].name;
    return "?";
}

bool source_auto(void) { return watchdog_hw->scratch[AUTO_SCRATCH] == AUTO_ON; }

void source_set_auto(bool on)
{
    watchdog_hw->scratch[AUTO_SCRATCH] = on ? AUTO_ON : AUTO_OFF;
}

void source_store(uint i)
{
    if (i >= s_ncards) return;
    watchdog_hw->scratch[SRC_SCRATCH] = (SRC_MAGIC << 8) | s_cards[i].fam[0].id;
}

void source_select(uint i)
{
    if (i >= s_ncards) return;
    source_store(i);
    watchdog_reboot(0, 0, 50);
    while (true) tight_loop_contents();
}

bool source_switch_live(uint i, uint fam)
{
    if (i >= s_ncards || fam >= s_cards[i].nfam) return false;
    const source_mode_t *m = &s_cards[i].fam[fam];
    if (m->type != s_live.type || m->sysclk_khz != s_live.sysclk_khz) return false;
    source_store(i);
    use_card(i, fam);
    return true;
}

// A mode change produces a few frames of nonsense, so a new rate must hold for
// EGA_DEBOUNCE grabs in a row. The families are 39% apart; +/-5% is plenty.
// A rate matching neither decides nothing.
#define EGA_DEBOUNCE 8

static bool rate_matches(uint32_t line_cycles, uint32_t want)
{
    if (!line_cycles) return false;
    const uint32_t hz = clock_get_hz(clk_sys) / line_cycles;
    return hz * 20 >= want * 19 && hz * 20 <= want * 21;
}

bool source_line_ok(uint32_t line_cycles)
{
    return !s_live.hsync_hz || rate_matches(line_cycles, s_live.hsync_hz);
}

int source_ega_check(uint32_t line_cycles)
{
    static int  cand = -1;
    static uint run;

    const card_t *c = &s_cards[g_active];
    if (c->nfam < 2 || !line_cycles) return -1;

    int match = -1;
    for (uint i = 0; i < c->nfam; i++)
        if (rate_matches(line_cycles, c->fam[i].hsync_hz)) match = (int)i;
    if (match < 0 || match == (int)s_fam) { run = 0; return -1; }

    if (match != cand) { cand = match; run = 0; }
    if (++run < EGA_DEBOUNCE) return -1;
    run = 0;
    return match;
}

void source_ega_select(uint variant)
{
    if (variant < s_cards[g_active].nfam) use_card(g_active, variant);
}

// Settings groups: one per source, EGA split by family (variant order: 350, 200).
uint source_group(void)
{
    switch (s_live.type) {
    case SRC_ID_MDA16: return 0;
    case SRC_ID_CGA:   return 1;
    case SRC_ID_C128:  return 2;
    default:           return 3 + s_fam;
    }
}

// The active card's groups, one per family: EGA's two, one for the rest.
uint source_card_groups(uint *out)
{
    if (s_live.type == SRC_ID_MDA16 || s_live.type == SRC_ID_CGA || s_live.type == SRC_ID_C128) {
        out[0] = source_group();
        return 1;
    }
    const uint n = s_cards[g_active].nfam;
    for (uint f = 0; f < n; f++) out[f] = 3 + f;
    return n;
}

const char *source_group_name(uint g)
{
    static const char *const names[SOURCE_GROUPS] = { "MDA16", "CGA", "C128", "EGA 350", "EGA 200" };
    return g < SOURCE_GROUPS ? names[g] : "?";
}

// Every card (each EGA variant separately) whose line rate is within 3%.
#define CAND_TOL_PCT 3u

uint source_candidates(uint32_t hsync_hz, source_cand_t *out, uint max)
{
    uint n = 0;
    for (uint i = 0; i < s_ncards; i++)
        for (uint v = 0; v < s_cards[i].nfam && n < max; v++) {
            const source_mode_t *m = &s_cards[i].fam[v];
            const uint32_t tol = m->hsync_hz * CAND_TOL_PCT / 100u;
            if (hsync_hz + tol >= m->hsync_hz && hsync_hz <= m->hsync_hz + tol)
                out[n++] = (source_cand_t){ i, v, m };
        }
    return n;
}
