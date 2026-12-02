/*
 * Copyright (c) 2026 Toshimiyu
 * Released under the MIT license
 */
#include "spectrum.h"

#include <math.h>
#include <stdatomic.h>
#include "Common.h"
#include "hardware/sync.h"
#include "pico/stdlib.h"

#define CAPTURE_HZ 25u
#define Q30_SCALE 1073741824.0
#define FULL_POWER (UINT64_C(1) << 30)
#define PSD_WEIGHT_SHIFT 24u
#define PSD_DISPLAY_RANGE_DB 100.0
#define PSD_POWER_FRACTION_BITS 12u
#define PSD_FULL_POWER (FULL_POWER << PSD_POWER_FRACTION_BITS)
#define PSD_REFERENCE_BW_HZ 10.0

// ISO 266 preferred nominal centers selected for the 11-bar display.
static const struct {
    uint16_t hz;
    const char *label;
} band_centers[SPECTRUM_BAND_COUNT] = {
    {63, "63"}, {125, "125"}, {250, "250"}, {500, "500"},
    {1000, "1k"}, {2000, "2k"}, {4000, "4k"}, {8000, "8k"},
    {12500, "12k"}, {16000, "16k"}, {20000, "20k"}
};

const char *spectrum_band_label(unsigned band) {
    return band_centers[band].label;
}

#define RTA_RATE(hz) hz,
static const uint32_t rates[] = {AUDIO_SAMPLE_RATES(RTA_RATE)};
#undef RTA_RATE
#define RATE_COUNT (sizeof rates / sizeof rates[0])

typedef struct {
    int32_t cosine;
    int32_t sine;
    uint32_t psd_weight_q24;
    uint16_t length;
    uint16_t stride;
    uint8_t length_shift;
} goertzel_band_t;

static goertzel_band_t rate_bands[RATE_COUNT][SPECTRUM_BAND_COUNT];
static uint64_t psd_thresholds[SPECTRUM_FULL_SCALE + 1u];
static int16_t samples[2][SPECTRUM_WINDOW_LEN];
static uint16_t hann[SPECTRUM_WINDOW_LEN];
static atomic_bool ready;
static spectrum_frame_t captured;
static uint16_t position;
static uint16_t skip_remaining;
static uint32_t capture_rate;
static unsigned capture_rate_index = RATE_COUNT;
static unsigned captured_rate_index;
static uint8_t capture_bits;
static uint32_t peak[2];
static uint8_t analysis_step;

void spectrum_reset_capture(void) {
    position = 0;
    peak[0] = peak[1] = 0;
    skip_remaining = 0;
}

// Squared magnitude of the A-weighting curve, before normalization at 1 kHz.
static double a_power(double frequency) {
    double f2 = frequency * frequency;
    double low = f2 / (f2 + 20.598997 * 20.598997);
    double high = (12194.22 * 12194.22) / (f2 + 12194.22 * 12194.22);
    return low * low * high * high *
           (f2 / (f2 + 107.65265 * 107.65265)) *
           (f2 / (f2 + 737.86223 * 737.86223));
}

void spectrum_init(void) {
    // Mirror the periodic Hann once so analysis can index it directly.
    for (unsigned i = 1; i < SPECTRUM_WINDOW_LEN / 2; ++i) {
        double phase = 6.283185307179586 * i / SPECTRUM_WINDOW_LEN;
        hann[i] = hann[SPECTRUM_WINDOW_LEN - i] =
            (uint16_t)(16384.0 * (1.0 - cos(phase)) + 0.5);
    }
    hann[SPECTRUM_WINDOW_LEN / 2] = 32768u;

    // Convert evenly spaced dB levels to power thresholds once at startup.
    double step_ratio = pow(10.0, PSD_DISPLAY_RANGE_DB / (10.0 * SPECTRUM_FULL_SCALE));
    double threshold = (double)PSD_FULL_POWER;
    for (unsigned level = SPECTRUM_FULL_SCALE; level > 0; --level) {
        psd_thresholds[level] = (uint64_t)ceil(threshold);
        threshold /= step_ratio;
    }

    // Convert the measured density to power in the reference bandwidth.
    double weight_scale = (1u << PSD_WEIGHT_SHIFT) * PSD_REFERENCE_BW_HZ / a_power(1000.0);
    double lower_edge = 45.0;
    for (unsigned band = 0; band < SPECTRUM_BAND_COUNT; ++band) {
        double center = band_centers[band].hz;
        double upper_edge = band + 1u < SPECTRUM_BAND_COUNT
            ? sqrt(center * band_centers[band + 1u].hz) : 22000.0;
        unsigned bandwidth = (unsigned)(upper_edge - lower_edge + 0.5);
        lower_edge = upper_edge;
        double band_weight = a_power(center) * weight_scale;
        for (unsigned index = 0; index < RATE_COUNT; ++index) {
            uint32_t rate = rates[index];
            unsigned length = SPECTRUM_WINDOW_LEN;
            // Use shorter Hann segments for wider bands.
            while (length > 16u && length * bandwidth > rate * 3u / 2u) {
                length >>= 1;
            }
            double phase = 6.283185307179586 * center / rate;
            // Periodic Hann ENBW = 1.5 * sample rate / segment length.
            double enbw_hz = 1.5 * rate / length;
            rate_bands[index][band] = (goertzel_band_t){
                .cosine = (int32_t)round(Q30_SCALE * cos(phase)),
                .sine = (int32_t)round(Q30_SCALE * sin(phase)),
                .psd_weight_q24 = (uint32_t)(band_weight / enbw_hz + 0.5),
                .length = (uint16_t)length,
                .stride = (uint16_t)(SPECTRUM_WINDOW_LEN / length),
                .length_shift = (uint8_t)(31u - (unsigned)__builtin_clz(length))
            };
        }
    }
}

// Approximate -60 to 0 dBFS in 6 dB steps with interpolation in power.
static uint8_t power_level(uint64_t power) {
    if (power >= FULL_POWER) return SPECTRUM_FULL_SCALE;
    uint32_t value = (uint32_t)power;
    if (value <= (FULL_POWER >> 20)) return 0;
    unsigned step = (31u - (unsigned)__builtin_clz(value) - 10u) / 2u;
    unsigned shift = 10u + 2u * step;
    return (uint8_t)(10u * step + (((value - (1u << shift)) >> (shift - 5u)) * 10u) / 96u);
}

static uint8_t psd_level(uint64_t power) {
    unsigned low = 0;
    unsigned high = SPECTRUM_FULL_SCALE;
    while (low < high) {
        unsigned mid = (low + high + 1u) / 2u;
        if (power >= psd_thresholds[mid]) low = mid;
        else high = mid - 1u;
    }
    return (uint8_t)low;
}

void spectrum_feed(int32_t left, int32_t right, uint32_t rate, uint8_t bits) {
    int32_t l = left >> 16;
    int32_t r = right >> 16;
    uint32_t l_abs = l < 0 ? (uint32_t)-l : (uint32_t)l;
    uint32_t r_abs = r < 0 ? (uint32_t)-r : (uint32_t)r;
    if (capture_rate != rate || capture_bits != bits) {
        if (capture_rate != rate) {
            capture_rate = rate;
            capture_rate_index = 0;
            while (capture_rate_index < RATE_COUNT && rates[capture_rate_index] != rate) {
                ++capture_rate_index;
            }
        }
        capture_bits = bits;
        spectrum_reset_capture();
    }
    if (capture_rate_index == RATE_COUNT) return;
    if (l_abs > peak[0]) peak[0] = l_abs;
    if (r_abs > peak[1]) peak[1] = r_abs;

    if (skip_remaining) {
        --skip_remaining;
        return;
    }
    if (!position && atomic_load_explicit(&ready, memory_order_acquire)) return;
    samples[0][position] = (int16_t)l;
    samples[1][position] = (int16_t)r;
    if (++position != SPECTRUM_WINDOW_LEN) return;

    position = 0;
    skip_remaining = (uint16_t)(rate / CAPTURE_HZ - SPECTRUM_WINDOW_LEN);
    captured_rate_index = capture_rate_index;
    captured.rate = rate;
    captured.bits = bits;
    captured.captured_us = time_us_32();
    for (unsigned channel = 0; channel < 2; ++channel) {
        captured.peaks[channel] = power_level(peak[channel] * peak[channel]);
        peak[channel] = 0;
    }
    atomic_store_explicit(&ready, true, memory_order_release);
    __sev();
}

static uint8_t analyze_band(const int16_t *pcm, unsigned band) {
    const goertzel_band_t *params = &rate_bands[captured_rate_index][band];
    unsigned length = params->length;
    unsigned stride = params->stride;
    int32_t cosine = params->cosine;
    int32_t sine = params->sine;
    uint64_t peak_power = 0;
    for (unsigned start = 0; start < SPECTRUM_WINDOW_LEN; start += length) {
        int32_t previous = 0;
        int32_t older = 0;
        for (unsigned i = 0, index = 0; i < length; ++i, index += stride) {
            unsigned weight = hann[index];
            // Four bits of headroom keep the lowest-frequency resonator in int32_t.
            int32_t input = ((int32_t)pcm[start + i] * (int32_t)weight + (1 << 18)) >> 19;
            int32_t next = input + (int32_t)(((int64_t)cosine * previous + (1 << 28)) >> 29) - older;
            older = previous;
            previous = next;
        }
        int32_t real = previous - (int32_t)(((int64_t)cosine * older) >> 30);
        int32_t imag = (int32_t)(((int64_t)sine * older) >> 30);
        // Restore input scale and normalize for coherent Hann gain.
        real = (real * 64) >> params->length_shift;
        imag = (imag * 64) >> params->length_shift;
        uint64_t segment_power = (int64_t)real * real + (int64_t)imag * imag;
        if (segment_power > peak_power) peak_power = segment_power;
    }
    const unsigned shift = PSD_WEIGHT_SHIFT - PSD_POWER_FRACTION_BITS;
    return psd_level((peak_power * params->psd_weight_q24) >> shift);
}

bool spectrum_service(spectrum_frame_t *result) {
    if (!atomic_load_explicit(&ready, memory_order_acquire)) return false;
    unsigned channel = analysis_step / SPECTRUM_BAND_COUNT;
    unsigned band = analysis_step % SPECTRUM_BAND_COUNT;
    captured.bands[channel][band] = analyze_band(samples[channel], band);
    if (++analysis_step == 2u * SPECTRUM_BAND_COUNT) {
        *result = captured;
        analysis_step = 0;
        atomic_store_explicit(&ready, false, memory_order_release);
    }
    return true;
}
