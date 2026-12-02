/*
 * BSD 3-Clause License
 *
 * Original work:
 * Copyright (c) 2026, BesucherPrime
 *
 * Modifications:
 * Copyright (c) 2026, Toshimiyu
 */

#include "tusb.h"
#include "tusb_config.h"
#include "usb_audio.h"
#include "Common.h"
#include "spectrum.h"
#include "pico/audio_i2s.h"
#include "pico/stdlib.h"
#include "hardware/clocks.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

// Q30 stores a fractional gain as an integer: 1.0 is represented by 1 << 30.
#define AUDIO_GAIN_UNITY (1u << 30)
#define AUDIO_DEFAULT_GAIN_Q30 ((uint32_t)(DEFAULT_GAIN_RATIO * AUDIO_GAIN_UNITY))

audio_buffer_pool_t *producer_pool;
static audio_format_t stream_format = {.format = AUDIO_BUFFER_FORMAT_PCM_S32, .sample_freq = AUDIO_DEFAULT_RATE, .channel_count = AUDIO_PLAYBACK_CHANNELS};

#define AUDIO_RATE_HZ(rate) rate,
static const uint32_t supported_rates[] = {AUDIO_SAMPLE_RATES(AUDIO_RATE_HZ)};
#undef AUDIO_RATE_HZ
static uint32_t active_rate = AUDIO_DEFAULT_RATE;
static uint32_t pending_rate;
static uint8_t active_resolution = 16u;
// USB alternate setting 0 is stopped, 1 is 16-bit, and 2 is 24-bit.
static uint8_t active_alt;
static bool streaming;
static bool startup_mute_active = true;
static uint64_t startup_mute_until_us;
static int16_t playback_volume[AUDIO_PLAYBACK_CHANNELS];
static uint32_t playback_gain[AUDIO_PLAYBACK_CHANNELS] = {AUDIO_DEFAULT_GAIN_Q30, AUDIO_DEFAULT_GAIN_Q30};
static volatile bool i2s_output_started;
static volatile bool feedback_initialized;
static volatile uint32_t feedback_applied_q16;
static volatile uint32_t feedback_set_success_count;
static volatile uint32_t feedback_set_failures;
static volatile uint32_t feedback_tx_success_count;
static volatile uint32_t feedback_tx_error_count;
static volatile uint32_t feedback_rearm_fail_count;
static volatile uint32_t host_rx_frames_count;
static volatile uint32_t host_rx_packet_count;
static volatile uint32_t host_requested_rate;
static volatile uint32_t host_rate_set_count;
static volatile uint32_t host_alt_set_count;
static volatile uint32_t host_alt_close_count;
static volatile uint32_t i2s_rate_apply_count;
static volatile uint32_t audio_output_start_count;
static volatile uint32_t audio_output_stop_count;
// Queue small events first; format and send them later through USB CDC.
typedef struct {
    uint32_t t_ms;
    uint32_t type;
    uint32_t value;
    uint32_t aux;
} audio_diag_event_t;
enum {
    AUDIO_DIAG_SET_CUR = 1,
    AUDIO_DIAG_ALT_CLOSE,
    AUDIO_DIAG_ALT_SET,
    AUDIO_DIAG_I2S_RATE_BEGIN,
    AUDIO_DIAG_I2S_RATE_END,
    AUDIO_DIAG_OUTPUT_START,
    AUDIO_DIAG_OUTPUT_STOP,
    AUDIO_DIAG_RX_RESUME,
    AUDIO_DIAG_CDC_DTR
};
static audio_diag_event_t audio_diag_events[AUDIO_DIAG_EVENT_CAPACITY];
static volatile uint32_t audio_diag_event_write;
static volatile uint32_t audio_diag_event_read;
static volatile uint32_t audio_diag_event_drops;
static uint32_t last_rx_packet_us;
// The controller uses Q16 fixed point (16 fractional bits) to avoid floats.
static int64_t feedback_level_q16;
static int64_t feedback_integral_hz_q16;
static uint32_t feedback_last_update_us;
static uint32_t feedback_next_publish_us;
static bool feedback_published;
static uint32_t feedback_transient_remaining_us;
static bool rate_change_request_pending;
static bool rate_change_pending;
static bool rate_change_clock_applied;
static uint32_t rate_change_settle_deadline_us;
static bool tail_fade_pending;
static bool output_stop_pending;
static uint64_t output_stop_deadline_us;
static uint32_t rate_change_old_bytes_remaining;
static audio_buffer_t *staging_buffer;
static volatile uint32_t staging_frames;
// A circular queue of decoded stereo frames, stored as signed 32-bit samples.
typedef struct {
    int32_t (*samples)[2];
    uint32_t capacity;
    uint32_t read_frame;
    uint32_t queued_frames;
} pcm_ring_t;

// Keep new-rate frames separate from old-format frames collected on close.
static int32_t transition_samples[AUDIO_TRANSITION_BUFFER_FRAMES][2];
static int32_t format_tail_samples[AUDIO_FORMAT_TAIL_BUFFER_FRAMES][2];
static pcm_ring_t transition_pcm = {transition_samples, AUDIO_TRANSITION_BUFFER_FRAMES, 0, 0};
static pcm_ring_t format_tail_pcm = {format_tail_samples, AUDIO_FORMAT_TAIL_BUFFER_FRAMES, 0, 0};
// Q16 parts per million estimate of the long-term host/device clock offset.
// It is intentionally retained across stream stops and sample-rate changes.
static int64_t estimated_clock_error_ppm_q16;
static uint32_t fade_frames;
static int32_t last_left;
static int32_t last_right;
static uint64_t last_audio_packet_us;
static bool no_signal_cleanup_pending;
static bool no_signal_cleanup_done;
static uint32_t last_underrun_report_us;
static uint32_t last_host_rx_frames_count;
static uint32_t last_host_rx_packet_count;
static uint32_t last_feedback_set_count;
static uint32_t last_feedback_tx_count;
static bool cdc_was_connected;

static void service_tail_fade(void);
static void consume_audio_packet(bool closing_format);

static void record_audio_diag_event(uint32_t type, uint32_t value, uint32_t aux) {
    uint32_t write = __atomic_load_n(&audio_diag_event_write, __ATOMIC_RELAXED);
    uint32_t read = __atomic_load_n(&audio_diag_event_read, __ATOMIC_ACQUIRE);
    if (write - read >= AUDIO_DIAG_EVENT_CAPACITY) {
        __atomic_fetch_add(&audio_diag_event_drops, 1u, __ATOMIC_RELAXED);
        return;
    }
    // Publish the event only after all of its fields have been written.
    audio_diag_event_t *event = &audio_diag_events[write % AUDIO_DIAG_EVENT_CAPACITY];
    event->t_ms = time_us_32() / 1000u;
    event->type = type;
    event->value = value;
    event->aux = aux;
    __atomic_store_n(&audio_diag_event_write, write + 1u, __ATOMIC_RELEASE);
}

static void flush_audio_diag_events(void) {
    if (!tud_cdc_ready()) return;
    for (;;) {
        uint32_t read = __atomic_load_n(&audio_diag_event_read, __ATOMIC_RELAXED);
        uint32_t write = __atomic_load_n(&audio_diag_event_write, __ATOMIC_ACQUIRE);
        if (read == write) return;

        audio_diag_event_t event = audio_diag_events[read % AUDIO_DIAG_EVENT_CAPACITY];
        char line[80];
        int length;
        switch (event.type) {
            case AUDIO_DIAG_SET_CUR:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu SET_CUR rate=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_ALT_CLOSE:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu ALT_CLOSE target=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_ALT_SET:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu ALT_SET alt=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_I2S_RATE_BEGIN:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu I2S_RATE_BEGIN rate=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_I2S_RATE_END:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu I2S_RATE_END rate=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_OUTPUT_START:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu MUTE_RELEASE rate=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_OUTPUT_STOP:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu MUTE_ON rate=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value);
                break;
            case AUDIO_DIAG_RX_RESUME:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu RX_RESUME gap_ms=%lu bytes=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value,
                                  (unsigned long)event.aux);
                break;
            case AUDIO_DIAG_CDC_DTR:
                length = snprintf(line, sizeof(line), "EV t_ms=%lu CDC_DTR dtr=%lu rts=%lu\r\n",
                                  (unsigned long)event.t_ms, (unsigned long)event.value,
                                  (unsigned long)event.aux);
                break;
            default:
                length = 0;
                break;
        }
        if (length <= 0 || (size_t)length >= sizeof(line) ||
            tud_cdc_write_available() < (uint32_t)length) return;

        tud_cdc_write(line, (uint32_t)length);
        tud_cdc_write_flush();
        __atomic_store_n(&audio_diag_event_read, read + 1u, __ATOMIC_RELEASE);
    }
}

static void reset_rate_diagnostics_window(void) {
    last_underrun_report_us = time_us_32();
    last_host_rx_frames_count = __atomic_load_n(&host_rx_frames_count, __ATOMIC_RELAXED);
    last_host_rx_packet_count = __atomic_load_n(&host_rx_packet_count, __ATOMIC_RELAXED);
    last_feedback_set_count = __atomic_load_n(&feedback_set_success_count, __ATOMIC_RELAXED);
    last_feedback_tx_count = __atomic_load_n(&feedback_tx_success_count, __ATOMIC_RELAXED);
}

static void publish_feedback_value(void) {
    // TinyUSB can answer every 1 ms poll with the most recently published value.
    uint32_t now_us = time_us_32();
    if (feedback_published && (int32_t)(now_us - feedback_next_publish_us) < 0) return;
    if (tud_audio_fb_set(feedback_applied_q16)) {
        // Preserve cadence through small task delays. After a missed period,
        // restart from now so the next update does not try to catch up.
        bool on_schedule = feedback_published &&
            now_us - feedback_next_publish_us < AUDIO_FB_REFRESH_US;
        feedback_next_publish_us = (on_schedule ? feedback_next_publish_us : now_us) + AUDIO_FB_REFRESH_US;
        feedback_published = true;
        __atomic_fetch_add(&feedback_set_success_count, 1u, __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&feedback_set_failures, 1u, __ATOMIC_RELAXED);
    }
}

static bool buffer_available_with_reserve(void) {
    // Leave one free buffer available for the fade-out at a stream boundary.
    uint32_t save = spin_lock_blocking(producer_pool->free_list_spin_lock);
    audio_buffer_t *buffer = producer_pool->free_list;
    bool available = buffer && buffer->next;
    spin_unlock(producer_pool->free_list_spin_lock, save);
    return available;
}

static bool supported_rate(uint32_t rate) {
    for (uint i = 0; i < TU_ARRAY_SIZE(supported_rates); ++i) if (supported_rates[i] == rate) return true;
    return false;
}

static int32_t read_s24_le(const uint8_t *p) {
    // Combine three little-endian bytes and extend the sign to 32 bits.
    int32_t v = (int32_t)((uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16));
    return (v & 0x00800000) ? (v | (int32_t)0xff000000) : v;
}

static void request_transition(void) {
    // Short linear ramp avoids a discontinuity when a stream starts or changes format.
    fade_frames = AUDIO_TRANSITION_RAMP_FRAMES;
}

static void flush_staging_buffer(void) {
    // Hand a filled or partially filled buffer to the I2S consumer.
    if (!staging_buffer || !staging_frames) return;
    audio_buffer_t *buffer = staging_buffer;
    uint32_t frames = staging_frames;
    staging_buffer = NULL;
    staging_frames = 0;
    buffer->sample_count = frames;
    give_audio_buffer(producer_pool, buffer);
}

static int32_t apply_playback_gain(int32_t sample, uint32_t gain) {
    if (gain == AUDIO_GAIN_UNITY) return sample;
    return (int32_t)(((int64_t)sample * gain) / AUDIO_GAIN_UNITY);
}

static bool queue_i2s_frame(int32_t left, int32_t right) {
    if (!staging_buffer) {
        if (!buffer_available_with_reserve()) return false;
        staging_buffer = take_audio_buffer(producer_pool, false);
        if (!staging_buffer) return false;
        staging_frames = 0;
    }

    // Queue silence so DMA and feedback keep running during the startup mute.
    if (startup_mute_active) {
        left = right = 0;
    } else {
        left = apply_playback_gain(left, playback_gain[0]);
        right = apply_playback_gain(right, playback_gain[1]);

        if (fade_frames) {
            uint32_t gain = AUDIO_TRANSITION_RAMP_FRAMES - fade_frames + 1u;
            left = (int32_t)(((int64_t)left * gain) / AUDIO_TRANSITION_RAMP_FRAMES);
            right = (int32_t)(((int64_t)right * gain) / AUDIO_TRANSITION_RAMP_FRAMES);
            --fade_frames;
        }
    }

    int32_t *out = (int32_t *)staging_buffer->buffer->bytes;
    uint32_t write_frame = staging_frames;
    // The PIO emits the right slot first; keep USB L/R assignment explicit.
    out[2u * write_frame] = right;
    out[2u * write_frame + 1u] = left;
    spectrum_feed(left, right, stream_format.sample_freq, active_resolution);
    ++staging_frames;
    last_left = left;
    last_right = right;
    if (staging_frames == AUDIO_BUFFER_FRAMES) flush_staging_buffer();
    return true;
}

static void transfer_pcm_ring(pcm_ring_t *ring) {
    while (ring->queued_frames) {
        int32_t left = ring->samples[ring->read_frame][0];
        int32_t right = ring->samples[ring->read_frame][1];
        if (!queue_i2s_frame(left, right)) break;
        if (++ring->read_frame == ring->capacity) ring->read_frame = 0;
        --ring->queued_frames;
    }
}

static void transfer_transition_frames(void) {
    // Earlier transition data must be queued before the old-format tail.
    transfer_pcm_ring(&transition_pcm);
    if (!transition_pcm.queued_frames) transfer_pcm_ring(&format_tail_pcm);
}

static bool transition_frames_pending(void) {
    return transition_pcm.queued_frames || format_tail_pcm.queued_frames;
}

static void start_audio_output(void) {
    __atomic_fetch_add(&audio_output_start_count, 1u, __ATOMIC_RELAXED);
    record_audio_diag_event(AUDIO_DIAG_OUTPUT_START, active_rate, 0u);
    feedback_initialized = false;
    feedback_last_update_us = time_us_32();
    feedback_transient_remaining_us = AUDIO_FB_TRANSIENT_DURATION_US;
    uint32_t nominal = (uint32_t)(((uint64_t)active_rate << 16u) / 1000u);
    feedback_applied_q16 = nominal + (((uint32_t)AUDIO_FB_MAX_CORRECTION_HZ << 16u) / 1000u);
    i2s_output_started = true;
    // Unmute only after the 40% prefill threshold has been reached and the
    // queued PCM already contains its fade-in. Do not let RX resume bypass it.
    audio_i2s_set_muted(false);
}

static void stop_audio_output(void) {
    __atomic_fetch_add(&audio_output_stop_count, 1u, __ATOMIC_RELAXED);
    record_audio_diag_event(AUDIO_DIAG_OUTPUT_STOP, active_rate, 0u);
    i2s_output_started = false;
    feedback_initialized = false;
    audio_i2s_set_muted(true);
}

static void append_fade_out(void) {
    audio_buffer_t *buffer = take_audio_buffer(producer_pool, false);
    if (!buffer) return;
    int32_t *out = (int32_t *)buffer->buffer->bytes;
    for (uint32_t i = 0; i < AUDIO_BUFFER_FRAMES; ++i) {
        uint32_t gain = AUDIO_BUFFER_FRAMES - 1u - i;
        // The PIO program emits the first DMA word while LRCLK is high (right channel).
        out[2u * i] = (int32_t)(((int64_t)last_right * gain) / (AUDIO_BUFFER_FRAMES - 1u));
        out[2u * i + 1u] = (int32_t)(((int64_t)last_left * gain) / (AUDIO_BUFFER_FRAMES - 1u));
    }
    buffer->sample_count = AUDIO_BUFFER_FRAMES;
    give_audio_buffer(producer_pool, buffer);
    last_left = 0;
    last_right = 0;
}

static void set_rate(uint32_t rate) {
    if (!supported_rate(rate) ||
        ((rate_change_request_pending || rate_change_pending) && pending_rate == rate) ||
        (!rate_change_request_pending && !rate_change_pending && active_rate == rate)) return;
    pending_rate = rate;
    rate_change_request_pending = true;
    // Bytes already in the USB FIFO belong to the old sample rate.
    rate_change_old_bytes_remaining = tud_audio_available();
    reset_rate_diagnostics_window();
    // Already decoded transition frames belong to active_rate. Drain them
    // before starting a second clock change.
}

static void begin_rate_transition(void) {
    // Wait for old-rate FIFO and transition data before changing the clock.
    if (!rate_change_request_pending || rate_change_old_bytes_remaining ||
        rate_change_pending || transition_frames_pending()) return;
    rate_change_request_pending = false;
    rate_change_pending = true;
    rate_change_clock_applied = false;
    active_rate = pending_rate;
    fade_frames = 0;
    if (streaming) tail_fade_pending = true;
}

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *request) {
    (void)rhport;
    if ((uint8_t)request->wIndex == ITF_AUDIO_STREAMING) {
        __atomic_fetch_add(&host_alt_set_count, 1u, __ATOMIC_RELAXED);
        uint8_t alt = (uint8_t)request->wValue;
        record_audio_diag_event(AUDIO_DIAG_ALT_SET, alt, 0u);
        uint8_t previous_alt = active_alt;
        if (previous_alt != alt) spectrum_reset_capture();
        if (previous_alt != alt && previous_alt != 0) tail_fade_pending = true;
        streaming = (alt != 0);
        active_alt = alt;
        feedback_published = false;
        if (streaming) {
            // A quick ALT 0 during a format change is canceled when the new
            // alternate setting opens. If playback remains stopped, retire
            // the old I2S queue after the tail has had time to drain.
            output_stop_pending = false;
        } else if (previous_alt != 0) {
            output_stop_pending = true;
            output_stop_deadline_us = time_us_64() + AUDIO_OUTPUT_STOP_DELAY_US;
        }
        // The alternate setting determines how many bytes make up each sample.
        active_resolution = (alt == 2u) ? 24u : 16u;
        reset_rate_diagnostics_window();
        if (streaming) {
            last_audio_packet_us = time_us_64();
            no_signal_cleanup_pending = false;
            no_signal_cleanup_done = false;
        }
        tud_audio_clear_ep_out_ff();
        if (rate_change_request_pending) rate_change_old_bytes_remaining = 0;
        if (streaming) request_transition();
    }
    return true;
}

bool tud_audio_set_itf_close_ep_cb(uint8_t rhport, tusb_control_request_t const *request) {
    (void)rhport;
    if ((uint8_t)request->wIndex == ITF_AUDIO_STREAMING) {
        __atomic_fetch_add(&host_alt_close_count, 1u, __ATOMIC_RELAXED);
        record_audio_diag_event(AUDIO_DIAG_ALT_CLOSE, (uint8_t)request->wValue, 0u);
        // Decode the old alternate setting's complete frames before TinyUSB
        // clears the FIFO. Stop if there is no room or the rate boundary is reached.
        while (streaming) {
            uint16_t pending = tud_audio_available();
            if (!pending) break;
            consume_audio_packet(true);
            if (tud_audio_available() >= pending) break;
        }
    }
    return true;
}

static bool is_playback_volume_request(tusb_control_request_t const *request) {
    // Volume is exposed separately for the left and right playback channels.
    uint8_t channel = (uint8_t)request->wValue;
    return request->wIndex == ((AUDIO_PLAYBACK_FEATURE_UNIT << 8) | ITF_AUDIO_CONTROL)
        && (request->wValue >> 8) == AUDIO10_FU_CTRL_VOLUME
        && channel >= 1u && channel <= AUDIO_PLAYBACK_CHANNELS && request->wLength == 2u;
}

bool tud_audio_set_req_entity_cb(uint8_t rhport, tusb_control_request_t const *request, uint8_t *buffer) {
    (void)rhport;
    if (!is_playback_volume_request(request) || request->bRequest != AUDIO10_CS_REQ_SET_CUR) return false;

    uint8_t channel_index = (uint8_t)request->wValue - 1u;
    int16_t volume = (int16_t)((uint16_t)buffer[0] | ((uint16_t)buffer[1] << 8));
    if (volume != INT16_MIN && (volume < AUDIO_VOLUME_MIN || volume > AUDIO_VOLUME_MAX)) return false;

    // Convert UAC1's 1/256 dB units to a linear Q30 multiplier.
    playback_volume[channel_index] = volume;
    playback_gain[channel_index] = volume == INT16_MIN ? 0u
        : (uint32_t)(powf(10.0f, (float)volume / (20.0f * 256.0f)) * AUDIO_DEFAULT_GAIN_Q30);
    return true;
}

bool tud_audio_get_req_entity_cb(uint8_t rhport, tusb_control_request_t const *request) {
    if (!is_playback_volume_request(request)) return false;

    uint16_t value;
    switch (request->bRequest) {
        case AUDIO10_CS_REQ_GET_CUR: value = (uint16_t)playback_volume[(uint8_t)request->wValue - 1u]; break;
        case AUDIO10_CS_REQ_GET_MIN: value = (uint16_t)AUDIO_VOLUME_MIN; break;
        case AUDIO10_CS_REQ_GET_MAX: value = AUDIO_VOLUME_MAX; break;
        case AUDIO10_CS_REQ_GET_RES: value = AUDIO_VOLUME_RES; break;
        default: return false;
    }
    uint8_t response[] = {(uint8_t)value, (uint8_t)(value >> 8)};
    return tud_audio_buffer_and_schedule_control_xfer(rhport, request, response, sizeof(response));
}

bool tud_audio_set_req_ep_cb(uint8_t rhport, tusb_control_request_t const *request, uint8_t *buffer) {
    (void)rhport;
    if (((uint8_t)request->wIndex & 0x0fu) != AUDIO_OUT_EP || (uint8_t)(request->wValue >> 8) != 1u || request->wLength != 3u) return false;
    if (request->bRequest != 0x01u) return false; // SET_CUR
    uint32_t rate = (uint32_t)buffer[0] | ((uint32_t)buffer[1] << 8) | ((uint32_t)buffer[2] << 16);
    if (!supported_rate(rate)) return false;
    __atomic_store_n(&host_requested_rate, rate, __ATOMIC_RELAXED);
    __atomic_fetch_add(&host_rate_set_count, 1u, __ATOMIC_RELAXED);
    record_audio_diag_event(AUDIO_DIAG_SET_CUR, rate, 0u);
    set_rate(rate);
    return true;
}

bool tud_audio_get_req_ep_cb(uint8_t rhport, tusb_control_request_t const *request) {
    if (((uint8_t)request->wIndex & 0x0fu) != AUDIO_OUT_EP || (uint8_t)(request->wValue >> 8) != 1u) return false;
    if (request->bRequest != 0x81u) return false; // GET_CUR
    uint32_t reported_rate = (rate_change_request_pending || rate_change_pending) ? pending_rate : active_rate;
    uint8_t rate[3] = {(uint8_t)reported_rate, (uint8_t)(reported_rate >> 8), (uint8_t)(reported_rate >> 16)};
    return tud_audio_buffer_and_schedule_control_xfer(rhport, request, rate, sizeof(rate));
}

void tud_umount_cb(void) {
    // USB disconnect invalidates the old stream and any buffered transitions.
    audio_i2s_set_muted(true);
    audio_i2s_discard_queued();
    if (staging_buffer) {
        give_audio_buffer(producer_pool, staging_buffer);
        staging_buffer = NULL;
        staging_frames = 0;
    }
    transition_pcm.queued_frames = 0;
    format_tail_pcm.queued_frames = 0;
    fade_frames = 0;
    tail_fade_pending = false;
    output_stop_pending = false;
    i2s_output_started = false;
    feedback_initialized = false;
    rate_change_request_pending = false;
    rate_change_pending = false;
    rate_change_clock_applied = false;
    rate_change_old_bytes_remaining = 0;
    pending_rate = active_rate;
    no_signal_cleanup_pending = false;
    no_signal_cleanup_done = false;
    last_left = 0;
    last_right = 0;
    active_alt = 0;
    streaming = false;
    tud_audio_clear_ep_out_ff();
}

void tud_cdc_line_state_cb(uint8_t itf, bool dtr, bool rts) {
    if (itf != 0u) return;
    record_audio_diag_event(AUDIO_DIAG_CDC_DTR, dtr ? 1u : 0u, rts ? 1u : 0u);
}

void tud_audio_feedback_params_cb(uint8_t func_id, uint8_t alt, audio_feedback_params_t *param) {
    (void)func_id;
    (void)alt;
    // The application publishes feedback itself instead of using TinyUSB's controller.
    param->method = AUDIO_FEEDBACK_METHOD_DISABLED;
    param->sample_freq = active_rate;
}

static uint32_t audio_ring_frames(void) {
    return audio_i2s_get_queued_frames() + staging_frames;
}

void tud_audio_feedback_tx_complete_cb(uint8_t func_id, bool success, bool rearmed) {
    if (func_id != 0u) return;
    volatile uint32_t *counter = success ? &feedback_tx_success_count : &feedback_tx_error_count;
    __atomic_fetch_add(counter, 1u, __ATOMIC_RELAXED);
    if (!rearmed) __atomic_fetch_add(&feedback_rearm_fail_count, 1u, __ATOMIC_RELAXED);
}

void tud_audio_rx_packet_cb(uint8_t func_id, uint8_t alt, uint16_t bytes) {
    if (func_id != 0u) return;
    uint32_t now_us = time_us_32();
    if (last_rx_packet_us && (uint32_t)(now_us - last_rx_packet_us) >= 100000u) {
        record_audio_diag_event(AUDIO_DIAG_RX_RESUME,
                                (uint32_t)(now_us - last_rx_packet_us) / 1000u, bytes);
    }
    last_rx_packet_us = now_us;
    __atomic_fetch_add(&host_rx_packet_count, 1u, __ATOMIC_RELAXED);
    uint8_t bytes_per_frame = (alt == 2u) ? 6u : 4u;
    if (bytes % bytes_per_frame != 0u) return;
    __atomic_fetch_add(&host_rx_frames_count, (uint32_t)(bytes / bytes_per_frame), __ATOMIC_RELAXED);
}

static void update_feedback_controller(void) {
    // USB full-speed feedback is expressed here as Q16 samples per 1 ms frame.
    uint32_t nominal = (uint32_t)(((uint64_t)active_rate << 16u) / 1000u);
    if (!streaming || rate_change_pending) {
        feedback_applied_q16 = nominal;
        feedback_last_update_us = time_us_32();
        if (streaming) publish_feedback_value();
        return;
    }

    if (!i2s_output_started) {
        uint32_t ring_frames = audio_ring_frames();
        // During muted prebuffering, temporarily request up to +1000 Hz so
        // 40% ring fill is reached promptly. From that point onward, cap the
        // initial trim at +500 Hz before the waterline controller takes over.
        uint32_t boost_hz = ring_frames < AUDIO_RING_START_FRAMES ? 1000u : AUDIO_FB_MAX_CORRECTION_HZ;
        uint32_t prefill_feedback = nominal + ((boost_hz << 16u) / 1000u);
        feedback_applied_q16 = prefill_feedback;
        feedback_last_update_us = time_us_32();
        publish_feedback_value();
        return;
    }

    uint32_t now_us = time_us_32();
    uint32_t dt_us = now_us - feedback_last_update_us;
    feedback_last_update_us = now_us;
    if (dt_us > 20000u) dt_us = 20000u;

    uint32_t ring_frames = audio_ring_frames();
    int64_t level_now_q16 = (int64_t)ring_frames << 16u;

    // Match the reference controller's 64 ms low-pass, initializing from the
    // actual fill level so a rate switch does not inject a false level error.
    if (!feedback_initialized) {
        feedback_level_q16 = level_now_q16;
        feedback_integral_hz_q16 =
            (estimated_clock_error_ppm_q16 * (int64_t)active_rate) / 1000000LL;
        feedback_initialized = true;
    }

    int64_t alpha_q16 = ((int64_t)dt_us << 16u) / (AUDIO_FB_LEVEL_TAU_US + dt_us);
    feedback_level_q16 += ((level_now_q16 - feedback_level_q16) * alpha_q16) >> 16u;
    // A positive error means the ring is below its target and needs more data.
    int64_t error_q16 = ((int64_t)AUDIO_RING_TARGET_FRAMES << 16u) - feedback_level_q16;

    // The source PI gains are Kp=0.50 Hz/frame and Ki=0.0625 Hz/(frame*s).
    // Apply its 0.25->1.0 gain ramp over one second after each output start.
    uint32_t transient_scale_q16 = 65536u;
    if (feedback_transient_remaining_us) {
        if (feedback_transient_remaining_us > dt_us)
            feedback_transient_remaining_us -= dt_us;
        else
            feedback_transient_remaining_us = 0;
        uint32_t progress_q16 = (uint32_t)(((uint64_t)(AUDIO_FB_TRANSIENT_DURATION_US - feedback_transient_remaining_us) << 16u) /
                                           AUDIO_FB_TRANSIENT_DURATION_US);
        transient_scale_q16 = 16384u + (uint32_t)(((uint64_t)49152u * progress_q16) >> 16u);
    }

    int64_t p_hz_q16 = (error_q16 * AUDIO_FB_PI_KP_Q16) >> 16u;
    p_hz_q16 = (p_hz_q16 * transient_scale_q16) >> 16u;

    int64_t integral_increment_q16 = (error_q16 * (int64_t)dt_us) / AUDIO_FB_PI_KI_DENOMINATOR;
    integral_increment_q16 = (integral_increment_q16 * transient_scale_q16) >> 16u;

    // Increase the output limit from 100 ppm toward 12000 ppm as the ring gets
    // increasingly underfilled, then apply the project's absolute 500 Hz cap.
    int64_t limit_ppm_q16 = (int64_t)AUDIO_FB_BASE_LIMIT_PPM << 16u;
    const int64_t boost_start_q16 = (int64_t)AUDIO_FB_BOOST_START_FRAMES << 16u;
    const int64_t boost_span_q16 = (int64_t)(AUDIO_FB_BOOST_FULL_FRAMES - AUDIO_FB_BOOST_START_FRAMES) << 16u;
    if (error_q16 > boost_start_q16) {
        int64_t ratio_q16 = ((error_q16 - boost_start_q16) << 16u) / boost_span_q16;
        if (ratio_q16 > 65536) ratio_q16 = 65536;
        limit_ppm_q16 += (int64_t)(AUDIO_FB_BOOST_MAX_PPM - AUDIO_FB_BASE_LIMIT_PPM) * ratio_q16;
    }
    int64_t limit_hz_q16 = ((int64_t)active_rate * limit_ppm_q16) / 1000000LL;
    const int64_t absolute_limit_hz_q16 = (int64_t)AUDIO_FB_MAX_CORRECTION_HZ << 16u;
    if (limit_hz_q16 > absolute_limit_hz_q16) limit_hz_q16 = absolute_limit_hz_q16;

    int64_t integral_limit_q16 = ((int64_t)active_rate * AUDIO_FB_BASE_LIMIT_PPM * 65536LL) / 1000000LL;
    if (integral_limit_q16 > absolute_limit_hz_q16) integral_limit_q16 = absolute_limit_hz_q16;
    int64_t integral_candidate_q16 = feedback_integral_hz_q16 + integral_increment_q16;
    if (integral_candidate_q16 > integral_limit_q16) integral_candidate_q16 = integral_limit_q16;
    if (integral_candidate_q16 < -integral_limit_q16) integral_candidate_q16 = -integral_limit_q16;

    // Conditional integration: do not wind farther into output saturation.
    int64_t candidate_output_q16 = p_hz_q16 + integral_candidate_q16;
    bool drives_out_of_saturation =
        (candidate_output_q16 >= limit_hz_q16 && integral_increment_q16 > 0) ||
        (candidate_output_q16 <= -limit_hz_q16 && integral_increment_q16 < 0);
    if (!drives_out_of_saturation) {
        feedback_integral_hz_q16 = integral_candidate_q16;
        estimated_clock_error_ppm_q16 =
            (feedback_integral_hz_q16 * 1000000LL) / (int64_t)active_rate;
    }

    int64_t desired_hz_q16 = p_hz_q16 + feedback_integral_hz_q16;
    if (desired_hz_q16 > limit_hz_q16) desired_hz_q16 = limit_hz_q16;
    if (desired_hz_q16 < -limit_hz_q16) desired_hz_q16 = -limit_hz_q16;
    // Use the symmetric dynamic limit for the final feedback clamp.
    int64_t minimum = (int64_t)nominal - (limit_hz_q16 / 1000LL);
    int64_t maximum = (int64_t)nominal + (limit_hz_q16 / 1000LL);
    int64_t desired = (int64_t)nominal + (desired_hz_q16 / 1000LL);
    if (desired < minimum) desired = minimum;
    if (desired > maximum) desired = maximum;

    // Scale the Hz/ms limit by elapsed time and convert to Q16 samples/frame.
    const int64_t slew_limit_q16 =
        ((int64_t)AUDIO_FB_SLEW_HZ_PER_MS * dt_us << 16u) / 1000000u;
    int64_t applied = feedback_applied_q16 ? feedback_applied_q16 : nominal;
    if (desired > applied + slew_limit_q16) desired = applied + slew_limit_q16;
    if (desired < applied - slew_limit_q16) desired = applied - slew_limit_q16;
    if (desired < minimum) desired = minimum;
    if (desired > maximum) desired = maximum;

    feedback_applied_q16 = (uint32_t)desired;
    publish_feedback_value();
}

static void consume_audio_packet(bool closing_format) {
    uint16_t available = tud_audio_available();
    if (!available) return;
    if (rate_change_request_pending) {
        if (!rate_change_old_bytes_remaining) return;
        if (available > rate_change_old_bytes_remaining) available = (uint16_t)rate_change_old_bytes_remaining;
    }

    if (!closing_format && (format_tail_pcm.queued_frames ||
        (!rate_change_pending && transition_pcm.queued_frames))) return;

    // During a switch, save decoded frames until the output can accept them.
    pcm_ring_t *destination = NULL;
    if (closing_format) destination = &format_tail_pcm;
    else if (streaming && rate_change_pending) destination = &transition_pcm;
    uint8_t bytes_per_sample = active_resolution == 24u ? 3u : 2u;
    uint8_t frame_bytes = (uint8_t)(bytes_per_sample * 2u);
    uint16_t chunk_limit = (uint16_t)(AUDIO_BUFFER_FRAMES * frame_bytes);
    if (chunk_limit > AUDIO_MAX_PACKET_BYTES) chunk_limit = AUDIO_MAX_PACKET_BYTES;
    uint16_t chunk = available > chunk_limit ? chunk_limit : available;
    chunk = (uint16_t)(chunk - (chunk % frame_bytes));

    if (destination) {
        uint32_t free_frames = destination->capacity - destination->queued_frames;
        if (chunk / frame_bytes > free_frames) {
            chunk = (uint16_t)(free_frames * frame_bytes);
        }
    }
    if (!chunk) return;

    // Keep the packet in TinyUSB's FIFO until the application has a buffer.
    // Reading first and checking the pool afterward silently discarded audio
    // whenever the I2S queue briefly consumed all but the reserved buffer.
    if (streaming && !destination && !buffer_available_with_reserve()) return;

    uint8_t packet[AUDIO_MAX_PACKET_BYTES];
    uint16_t bytes = tud_audio_read(packet, chunk);
    if (bytes && streaming) {
        uint64_t now = time_us_64();
        if (now - last_audio_packet_us >= 120000u) spectrum_reset_capture();
        last_audio_packet_us = now;
        if (no_signal_cleanup_pending || no_signal_cleanup_done) {
            // If the host resumes before cleanup completes, let the existing
            // queued tail finish and ramp the first new samples back in.
            no_signal_cleanup_pending = false;
            no_signal_cleanup_done = false;
            if (tail_fade_pending) service_tail_fade();
            request_transition();
            // If output is already running, reopen it after the PCM ramp has
            // been requested. While prebuffering, stay muted; start_audio_output()
            // will unmute only after the ring reaches its start watermark.
            if (i2s_output_started) audio_i2s_set_muted(false);
        }
    }
    if (rate_change_request_pending) {
        rate_change_old_bytes_remaining = bytes >= rate_change_old_bytes_remaining
            ? 0u : rate_change_old_bytes_remaining - bytes;
    }
    if (!streaming || bytes % frame_bytes) return;

    uint32_t frames = bytes / frame_bytes;
    if (!frames || frames > AUDIO_BUFFER_FRAMES) return;
    const uint8_t *src = packet;
    for (uint32_t i = 0; i < frames; ++i) {
        int32_t left, right;
        // Align 16-bit or packed 24-bit PCM to the top of each 32-bit I2S slot.
        if (active_resolution == 24u) {
            left = read_s24_le(src) * 256;
            right = read_s24_le(src + 3) * 256;
            src += 6;
        } else {
            int16_t l = (int16_t)((uint16_t)src[0] | ((uint16_t)src[1] << 8));
            int16_t r = (int16_t)((uint16_t)src[2] | ((uint16_t)src[3] << 8));
            left = (int32_t)l * 65536;
            right = (int32_t)r * 65536;
            src += 4;
        }
        if (destination) {
            uint32_t write_frame = destination->read_frame + destination->queued_frames;
            if (write_frame >= destination->capacity) write_frame -= destination->capacity;
            destination->samples[write_frame][0] = startup_mute_active ? 0 : left;
            destination->samples[write_frame][1] = startup_mute_active ? 0 : right;
            ++destination->queued_frames;
        } else if (!queue_i2s_frame(left, right)) {
            return; // The reserve check above keeps this path from consuming an unqueueable packet.
        }
    }
}

static void service_tail_fade(void) {
    if (!tail_fade_pending) return;
    flush_staging_buffer();
    append_fade_out();
    tail_fade_pending = false;
}

void usb_audio_init(uint64_t boot_time_us) {
    startup_mute_until_us = boot_time_us + AUDIO_STARTUP_MUTE_US;
    // One stereo frame contains two 32-bit samples, or eight bytes.
    static audio_buffer_format_t buffer_format = {.format = &stream_format, .sample_stride = 8};
    producer_pool = audio_new_producer_pool(&buffer_format, AUDIO_POOL_BUFFERS, AUDIO_BUFFER_FRAMES);
    if (!producer_pool) panic("audio buffer allocation failed");
    last_audio_packet_us = time_us_64();
    reset_rate_diagnostics_window();
    tusb_rhport_init_t init = {.role = TUSB_ROLE_DEVICE, .speed = TUSB_SPEED_AUTO};
    tusb_init(0, &init);
}

void usb_audio_task(void) {
    if (startup_mute_active && time_us_64() >= startup_mute_until_us) {
        startup_mute_active = false;
        request_transition();
    }
    tud_task();

    // Treat both opening/closing COM3 and USB unmount/remount as a CDC
    // reconnect. Discard unsent stale diagnostics on disconnect and emit a
    // short marker as soon as a terminal opens, then resume periodic logs.
    bool cdc_connected = tud_mounted() && tud_cdc_ready();
    if (cdc_connected != cdc_was_connected) {
        cdc_was_connected = cdc_connected;
        if (cdc_connected) {
            static const char connected_line[] = "CDC READY\r\n";
            if (tud_cdc_write_available() >= sizeof(connected_line) - 1u) {
                tud_cdc_write(connected_line, sizeof(connected_line) - 1u);
                tud_cdc_write_flush();
            }
            // Make the first audio diagnostic appear promptly after opening
            // the port instead of waiting for the next full reporting period.
            last_underrun_report_us = time_us_32() - 1000000u;
        } else {
            tud_cdc_write_clear();
        }
    }

    begin_rate_transition();

    // Preserve the old stream's fade before queuing samples from a restarted
    // or newly selected stream. This is audio-path work, so it stays ahead of
    // the receive queue.
    if (tail_fade_pending) service_tail_fade();
    if (!streaming || rate_change_pending) {
        flush_staging_buffer();
    }

    // Deliver already-staged transition samples before accepting later USB
    // packets, so rate-switch ordering remains intact.
    if (!rate_change_pending) transfer_transition_frames();

    // Audio receive and conversion have priority over maintenance and CDC
    // reporting. Keep consuming while the FIFO makes forward progress.
    for (;;) {
        if (rate_change_request_pending && !rate_change_old_bytes_remaining) {
            begin_rate_transition();
            if (tail_fade_pending) service_tail_fade();
        }
        uint16_t pending = tud_audio_available();
        if (!pending) break;
        consume_audio_packet(false);
        if (tud_audio_available() >= pending) break;
    }

    uint16_t audio_fifo_pending = tud_audio_available();

    // The old queue cannot reach the normal start watermark after the rate
    // boundary. Play the frames it already holds before changing the clock.
    if (rate_change_pending && !rate_change_clock_applied &&
        !i2s_output_started && audio_i2s_get_queued_frames()) {
        start_audio_output();
    }
    if (rate_change_pending && !rate_change_clock_applied && audio_i2s_is_idle()) {
        if (i2s_output_started) {
            stop_audio_output();
        }
        stream_format.sample_freq = active_rate;
        __atomic_fetch_add(&i2s_rate_apply_count, 1u, __ATOMIC_RELAXED);
        record_audio_diag_event(AUDIO_DIAG_I2S_RATE_BEGIN, active_rate, 0u);
        audio_i2s_set_sample_rate(active_rate);
        record_audio_diag_event(AUDIO_DIAG_I2S_RATE_END, active_rate, 0u);
        rate_change_clock_applied = true;
        rate_change_settle_deadline_us = time_us_32() + AUDIO_RATE_SETTLE_DELAY_US;
    }
    // Keep servicing USB and buffering new-rate samples while the clock and
    // I2S divider settle; do not block Core0 with sleep_ms().
    if (rate_change_pending && rate_change_clock_applied &&
        (int32_t)(time_us_32() - rate_change_settle_deadline_us) >= 0) {
        rate_change_clock_applied = false;
        rate_change_pending = false;
        if (streaming) request_transition();
    }

    if (!rate_change_pending) transfer_transition_frames();

    audio_fifo_pending = tud_audio_available();
    bool audio_work_pending = audio_fifo_pending != 0u || transition_frames_pending();

    if (output_stop_pending && !streaming && !transition_frames_pending() && !staging_frames &&
        (audio_i2s_is_idle() || time_us_64() >= output_stop_deadline_us)) {
        // On timeout, drop any stale prepared PCM so a later stream begins
        // from fresh host data and the normal 40% prefill threshold.
        if (!audio_i2s_is_idle()) audio_i2s_discard_queued();
        stop_audio_output();
        output_stop_pending = false;
    }

    if (!i2s_output_started && !rate_change_pending) {
        uint32_t ring_frames = audio_ring_frames();
        // Start at 40% of the I2S ring (about 1638 of 4096 frames), then regulate
        // playback around the 50% ring target (2048 frames).
        if ((streaming && ring_frames >= AUDIO_RING_START_FRAMES) ||
            (!streaming && ring_frames > 0u)) {
            start_audio_output();
        }
    }

    // Treat a 500 ms gap in USB audio packets as an inactive signal. Fade the
    // tail and wait for I2S to drain before resetting the staging state.
    audio_work_pending = tud_audio_available() != 0u || transition_frames_pending();
    if (!audio_work_pending && streaming && !no_signal_cleanup_pending && !no_signal_cleanup_done &&
        time_us_64() - last_audio_packet_us >= AUDIO_NO_SIGNAL_TIMEOUT_US) {
        no_signal_cleanup_pending = true;
        tail_fade_pending = true;
    }
    // Finish cleanup only after all received audio has been handled.
    audio_work_pending = tud_audio_available() != 0u || transition_frames_pending();
    if (!audio_work_pending && no_signal_cleanup_pending && audio_i2s_is_idle()) {
        audio_i2s_set_muted(true);
        if (staging_buffer) {
            memset(staging_buffer->buffer->bytes, 0, AUDIO_BUFFER_FRAMES * 8u);
            give_audio_buffer(producer_pool, staging_buffer);
            staging_buffer = NULL;
            staging_frames = 0;
        }
        fade_frames = 0;
        last_left = 0;
        last_right = 0;
        no_signal_cleanup_pending = false;
        no_signal_cleanup_done = true;
    }

    // Run the waterline PI controller in the Core0 task context. TinyUSB is in
    // manual-feedback mode, so publish the resulting value from this task.
    update_feedback_controller();

    // Sparse event records preserve the exact transition order/timestamps;
    // flush them after the audio path has had priority in this task iteration.
    flush_audio_diag_events();

    uint32_t now_us = time_us_32();
    // Audio processing above always has priority. Once per second, emit a
    // single non-blocking diagnostics line even during continuous playback;
    // otherwise a continuously non-empty USB FIFO can suppress CDC logs forever.
    if (streaming &&
        (uint32_t)(now_us - last_underrun_report_us) >= 1000000u) {
        uint32_t elapsed_us = (uint32_t)(now_us - last_underrun_report_us);
        last_underrun_report_us = now_us;
        uint32_t host_frames_now = __atomic_load_n(&host_rx_frames_count, __ATOMIC_RELAXED);
        uint32_t host_frames_delta = host_frames_now - last_host_rx_frames_count;
        last_host_rx_frames_count = host_frames_now;
        uint32_t host_packets_now = __atomic_load_n(&host_rx_packet_count, __ATOMIC_RELAXED);
        uint32_t host_packets_delta = host_packets_now - last_host_rx_packet_count;
        last_host_rx_packet_count = host_packets_now;
        uint32_t feedback_set_now = __atomic_load_n(&feedback_set_success_count, __ATOMIC_RELAXED);
        uint32_t feedback_set_delta = feedback_set_now - last_feedback_set_count;
        last_feedback_set_count = feedback_set_now;
        uint32_t feedback_tx_now = __atomic_load_n(&feedback_tx_success_count, __ATOMIC_RELAXED);
        uint32_t feedback_tx_delta = feedback_tx_now - last_feedback_tx_count;
        last_feedback_tx_count = feedback_tx_now;
        uint32_t host_rate_hz = elapsed_us
            ? (uint32_t)(((uint64_t)host_frames_delta * 1000000u + elapsed_us / 2u) / elapsed_us)
            : 0u;
        uint32_t host_packets_hz = elapsed_us
            ? (uint32_t)(((uint64_t)host_packets_delta * 1000000u + elapsed_us / 2u) / elapsed_us)
            : 0u;
        uint32_t feedback_tx_hz = elapsed_us
            ? (uint32_t)(((uint64_t)feedback_tx_delta * 1000000u + elapsed_us / 2u) / elapsed_us)
            : 0u;
        uint32_t feedback_set_hz = elapsed_us
            ? (uint32_t)(((uint64_t)feedback_set_delta * 1000000u + elapsed_us / 2u) / elapsed_us)
            : 0u;
        if (tud_cdc_ready()) {
            char line[384];
            uint32_t ring_frames = audio_ring_frames();
            uint32_t target_percent =
                (ring_frames * 100u + AUDIO_RING_TARGET_FRAMES / 2u) / AUDIO_RING_TARGET_FRAMES;
            uint32_t feedback_rate_hz =
                (uint32_t)(((uint64_t)feedback_applied_q16 * 1000u + 32768u) / 65536u);
            uint32_t feedback_errors =
                __atomic_load_n(&feedback_set_failures, __ATOMIC_RELAXED) +
                __atomic_load_n(&feedback_tx_error_count, __ATOMIC_RELAXED) +
                __atomic_load_n(&feedback_rearm_fail_count, __ATOMIC_RELAXED);
            uint32_t system_clock_khz = clock_get_hz(clk_sys) / 1000u;
            int length = snprintf(line, sizeof(line),
                                  "AUDIO t_ms=%lu rate=%lu req=%lu setcur=%lu alt=%u altset=%lu altclose=%lu i2srate=%lu dmaon=%lu dmaoff=%lu outstart=%lu outstop=%lu bits=%u host=%lu rxp=%lu fb=%lu tx=%lu set=%lu clk=%lu ring=%lu pct=%lu%% err=%lu under=%lu\r\n",
                                  (unsigned long)(time_us_64() / 1000u),
                                  (unsigned long)active_rate,
                                  (unsigned long)__atomic_load_n(&host_requested_rate, __ATOMIC_RELAXED),
                                  (unsigned long)__atomic_load_n(&host_rate_set_count, __ATOMIC_RELAXED),
                                  (unsigned)active_alt,
                                  (unsigned long)__atomic_load_n(&host_alt_set_count, __ATOMIC_RELAXED),
                                  (unsigned long)__atomic_load_n(&host_alt_close_count, __ATOMIC_RELAXED),
                                  (unsigned long)__atomic_load_n(&i2s_rate_apply_count, __ATOMIC_RELAXED),
                                  (unsigned long)audio_i2s_get_dma_enable_count(),
                                  (unsigned long)audio_i2s_get_dma_disable_count(),
                                  (unsigned long)__atomic_load_n(&audio_output_start_count, __ATOMIC_RELAXED),
                                  (unsigned long)__atomic_load_n(&audio_output_stop_count, __ATOMIC_RELAXED),
                                  (unsigned)active_resolution,
                                  (unsigned long)host_rate_hz,
                                  (unsigned long)host_packets_hz,
                                  (unsigned long)feedback_rate_hz,
                                  (unsigned long)feedback_tx_hz,
                                  (unsigned long)feedback_set_hz,
                                  (unsigned long)system_clock_khz,
                                  (unsigned long)ring_frames,
                                  (unsigned long)target_percent,
                                  (unsigned long)feedback_errors,
                                  (unsigned long)audio_i2s_get_underrun_blocks());
            if (length > 0 && (size_t)length < sizeof(line) &&
                tud_cdc_write_available() >= (uint32_t)length) {
                tud_cdc_write(line, (uint32_t)length);
                tud_cdc_write_flush();
            }
        }
    }
}
