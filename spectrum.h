/*
 * Copyright (c) 2026 Toshimiyu
 * Released under the MIT license
 */
#ifndef PICO12_SPECTRUM_H
#define PICO12_SPECTRUM_H

#include <stdbool.h>
#include <stdint.h>

#define SPECTRUM_BAND_COUNT 11u
#define SPECTRUM_WINDOW_LEN 1024u
#define SPECTRUM_FULL_SCALE 100u

typedef struct {
    uint8_t bands[2][SPECTRUM_BAND_COUNT];
    uint8_t peaks[2];
    uint8_t bits;
    uint32_t rate;
    uint32_t captured_us;
} spectrum_frame_t;

// Call once at display startup, before PCM capture or Core 1 analysis starts.
void spectrum_init(void);
const char *spectrum_band_label(unsigned band);
void spectrum_reset_capture(void);
// Core 0 only. Samples are signed PCM aligned to the top of the 32-bit slot.
void spectrum_feed(int32_t left, int32_t right, uint32_t rate, uint8_t bits);
// Core 1 only. Returns true when one band was processed. Writes result on the final step.
bool spectrum_service(spectrum_frame_t *result);

#endif
