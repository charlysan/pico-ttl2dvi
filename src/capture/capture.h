#ifndef TTL2DVI_CAPTURE_H
#define TTL2DVI_CAPTURE_H

#include <stdbool.h>
#include <stdint.h>
#include "pico/types.h"     // uint

#define CAPTURE_MAX_WIDTH   864                         // pixels
#define CAPTURE_MAX_SAMPLES (CAPTURE_MAX_WIDTH * 2)     // at 2x oversampling

// Claim the sampler SM + DMA on pio0 and configure it for the active source.
// Call once, after sync_init()
void capture_init(void);
// Re-apply the active source (pins, bit count, sample period, bp/phase
// defaults) without claiming anything again. For a live source change.
void capture_reconfigure(void);

// Dot clock in use; 0 restores the source's. Live, keeps bp. False if the
// sample loop can't run the resulting period (the old one stays).
bool capture_set_dot_hz(uint dot_hz);
uint capture_dot_hz(void);
uint capture_oversample(void);                   // samples per pixel: 1 or 2, chosen from the ratio

uint capture_px_cyc(void);                       // sysclk per pixel, rounded
uint capture_sample_cyc(void);                   // sysclk per sample
uint32_t capture_spp(void);                      // samples per pixel, 16.16
uint32_t capture_line_cycles(void);              // last measured line, sysclk
uint32_t capture_pulse(void);                    // HSYNC pulse the window is placed with, sysclk
// Lock each line on the HSYNC pulse end (falling edge) instead of its start.
// CARD follows each family's lock_end; START/END force one edge on
// every family until reboot. Live, not saved.
typedef enum { CAPTURE_LOCK_CARD, CAPTURE_LOCK_START, CAPTURE_LOCK_END } capture_lock_t;
void capture_set_lock(capture_lock_t set);
capture_lock_t capture_get_lock_set(void);
bool capture_get_lock(void);                     // the edge in use: true = end
uint32_t capture_frames(void);                   // frames grabbed since boot
void capture_lines_range(uint *lo, uint *hi);    // frame heights since the last call
bool capture_grab(void); // true = got a frame, false = no sync
void capture_set_bp(int bp);
int  capture_get_bp(void);
void capture_set_phase(int phase);
int  capture_get_phase(void);
uint capture_width(void);                        // pixels
uint capture_samples(void);                      // samples per line
uint capture_height(void);
void capture_get_line(uint line, uint8_t *dst);  // unpack one line, one sample per byte
const uint8_t *capture_raw_line(uint line);      // packed samples, LSB first
void capture_hold(void);                         // stop the sampler; next grab re-syncs
void capture_dump_frame(void);
void capture_dump_fast(uint skip);               // for tools/autotune.py

// Dot clock measured from pixel edges in a fast capture (see autotune), on data
// pins base..base+bits-1, searched between lo_hz and hi_hz. Needs content with
// vertical edges; false = no signal or too few edges.
typedef struct {
    uint  lines, edges;
    float period;       // sysclk per pixel
    uint  dot_hz;
    float align;        // 0..1: how tightly the edges line up at that period
    float h_total;      // line period / pixel period, in pixels
    float edge_at;      // where edges sit within a pixel, sysclk after HSYNC, mod period
    uint32_t pulse;     // the HSYNC pulse it was measured with
} capture_measure_t;
bool capture_measure_dot(uint skip, uint base, uint bits,
                         uint lo_hz, uint hi_hz, capture_measure_t *m);

// The phase that keeps every pixel's sample furthest from the measured edges,
// if the dot clock were dot_hz (at the current bp), as tools/autotune.py
// computes it. margin: that worst distance, sysclk; spread: the edges' own
// width, from the alignment. False if the sampler can't run at dot_hz.
typedef struct {
    uint  phase, os, px_cyc;
    float margin, spread;
} capture_phase_t;
bool capture_best_phase(const capture_measure_t *m, uint dot_hz, capture_phase_t *out);
#endif
