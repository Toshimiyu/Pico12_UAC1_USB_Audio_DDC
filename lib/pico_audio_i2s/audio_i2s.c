/*
 * Copyright (c) 2020 Raspberry Pi (Trading) Ltd.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

#include <stdio.h>

#include "pico/audio_i2s.h"
#include "audio_i2s.pio.h"
#include "hardware/pio.h"
#include "hardware/gpio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "pico/time.h"

#include "Common.h"

CU_REGISTER_DEBUG_PINS(audio_timing)

// ---- select at most one ---
//CU_SELECT_DEBUG_PINS(audio_timing)


#if PICO_AUDIO_I2S_MONO_OUTPUT
#define i2s_dma_configure_size DMA_SIZE_16
#else
#define i2s_dma_configure_size DMA_SIZE_32
#endif

#define audio_pio __CONCAT(pio, PICO_AUDIO_I2S_PIO)
#define GPIO_FUNC_PIOx __CONCAT(GPIO_FUNC_PIO, PICO_AUDIO_I2S_PIO)
#define DREQ_PIOx_TX0 __CONCAT(__CONCAT(DREQ_PIO, PICO_AUDIO_I2S_PIO), _TX0)

// Shared between the I2S owner core, DMA interrupt, and audio producer.
struct {
    audio_buffer_t *playing_buffer[2];
    uint32_t freq;
    volatile uint32_t queued_frames;
    uint8_t pio_sm;
    uint pio_entry;
    uint8_t dma_channel[2];
    volatile bool muted;
    volatile int32_t last_dma_word_0;
    volatile int32_t last_dma_word_1;
    volatile bool underrun_silence;
    uint8_t owner_core;
} shared_state = {.muted = true};
static volatile bool audio_enabled;
static volatile uint32_t queued_frames_lockfree;
static volatile uint32_t underrun_blocks;
static volatile uint32_t dma_enable_count;
static volatile uint32_t dma_disable_count;
static volatile uint32_t core1_command_seq;
static volatile uint32_t core1_command_ack;
static volatile uint32_t core1_command;
static volatile uint32_t core1_command_rate;
static bool core1_resume_after_rate;

enum { CORE1_CMD_NONE, CORE1_CMD_PAUSE, CORE1_CMD_RECONFIGURE };

audio_format_t pio_i2s_consumer_format;
audio_buffer_format_t pio_i2s_consumer_buffer_format = {
        .format = &pio_i2s_consumer_format,
};

static void __isr __time_critical_func(audio_i2s_dma_irq_handler)();

const audio_format_t *audio_i2s_setup(const audio_format_t *intended_audio_format,
                                               const audio_i2s_config_t *config) {
    uint func = GPIO_FUNC_PIOx;
    gpio_set_function(config->data_pin, func);
    gpio_set_function(config->clock_pin_base, func);
    gpio_set_function(config->clock_pin_base + 1, func);

#if PICO_PIO_USE_GPIO_BASE
    if(config->data_pin >= 32 || config->clock_pin_base + 1 >= 32) {
        assert(config->data_pin >= 16 && config->clock_pin_base >= 16);
        pio_set_gpio_base(audio_pio, 16);
    }
#endif
    uint8_t sm = shared_state.pio_sm = config->pio_sm;
    shared_state.owner_core = (uint8_t)get_core_num();
    pio_sm_claim(audio_pio, sm);


    const struct pio_program *program =
#if PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED
        &audio_i2s_swapped_program
#else
        &audio_i2s_program
#endif
        ;
    uint offset = pio_add_program(audio_pio, program);
#if PICO_AUDIO_I2S_CLOCK_PINS_SWAPPED
    shared_state.pio_entry = offset + audio_i2s_swapped_offset_entry_point;
#else
    shared_state.pio_entry = offset + audio_i2s_offset_entry_point;
#endif

    audio_i2s_program_init(audio_pio, sm, offset, config->data_pin, config->clock_pin_base);

    __mem_fence_release();
    uint8_t dma_a = config->dma_channel;
    dma_channel_claim(dma_a);
    uint dma_b = dma_claim_unused_channel(true);
    shared_state.dma_channel[0] = dma_a;
    shared_state.dma_channel[1] = (uint8_t)dma_b;

    // Chain two DMA channels so one can play while the other is reloaded.
    for (uint i = 0; i < 2; ++i) {
        uint channel = shared_state.dma_channel[i];
        dma_channel_config dma_config = dma_channel_get_default_config(channel);
        channel_config_set_dreq(&dma_config, DREQ_PIOx_TX0 + sm);
        channel_config_set_transfer_data_size(&dma_config, i2s_dma_configure_size);
        channel_config_set_chain_to(&dma_config, shared_state.dma_channel[1u - i]);
        dma_channel_configure(channel, &dma_config, &audio_pio->txf[sm], NULL, 0, false);
    }

    irq_add_shared_handler(DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ, audio_i2s_dma_irq_handler, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    dma_irqn_set_channel_enabled(PICO_AUDIO_I2S_DMA_IRQ, dma_a, true);
    dma_irqn_set_channel_enabled(PICO_AUDIO_I2S_DMA_IRQ, dma_b, true);
    irq_set_enabled(DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ, true);
    return intended_audio_format;
}

static audio_buffer_pool_t *audio_i2s_consumer;

static void queued_frames_add(int32_t delta) {
    // Track prepared and DMA-owned frames for the producer's feedback control.
    if (delta >= 0) __atomic_fetch_add(&queued_frames_lockfree, (uint32_t)delta, __ATOMIC_RELAXED);
    else __atomic_fetch_sub(&queued_frames_lockfree, (uint32_t)(-delta), __ATOMIC_RELAXED);
}

uint32_t audio_i2s_get_queued_frames(void) {
    return __atomic_load_n(&queued_frames_lockfree, __ATOMIC_RELAXED);
}

void audio_i2s_discard_queued(void) {
    if (!audio_i2s_consumer) return;
    audio_buffer_t *buffer;
    while ((buffer = take_audio_buffer(audio_i2s_consumer, false)) != NULL) {
        queued_frames_add(-(int32_t)buffer->sample_count);
        give_audio_buffer(audio_i2s_consumer, buffer);
    }
}

uint32_t audio_i2s_get_underrun_blocks(void) {
    return __atomic_load_n(&underrun_blocks, __ATOMIC_RELAXED);
}

uint32_t audio_i2s_get_dma_enable_count(void) {
    return __atomic_load_n(&dma_enable_count, __ATOMIC_RELAXED);
}

uint32_t audio_i2s_get_dma_disable_count(void) {
    return __atomic_load_n(&dma_disable_count, __ATOMIC_RELAXED);
}

// Pico uses separate system clock families for 44.1/88.2 kHz and 48/96 kHz.
// Pico2 keeps its board-specific clock families. The I2S PIO divider is
// updated for each sample rate.
static uint32_t select_i2s_sys_clock(uint32_t sample_freq) {
#if defined(PICO_RP2350A) || defined(PICO_RP2350B)
    uint32_t candidate_khz =
        (sample_freq == AUDIO_RATE_44K1 || sample_freq == AUDIO_RATE_88K2)
            ? SYS_CLOCK_KHZ_44K1_88K2
            : SYS_CLOCK_KHZ_48K;
#else
    uint32_t candidate_khz =
        (sample_freq == AUDIO_RATE_44K1 || sample_freq == AUDIO_RATE_88K2)
            ? SYS_CLOCK_KHZ_RP2040_44K1
            : SYS_CLOCK_KHZ_RP2040_48K;
#endif
    uint32_t best_khz = clock_get_hz(clk_sys) / 1000u;
    uint32_t fastest_low_error_khz = 0;
    uint32_t lowest_error_khz = best_khz;
    uint64_t best_error = UINT64_MAX;

    uint vco, post_div1, post_div2;
    if (!check_sys_clock_khz(candidate_khz, &vco, &post_div1, &post_div2)) return clock_get_hz(clk_sys);

    // The I2S PIO program runs 128 instructions per stereo frame. Its
    // divider is 16.8 fixed point; verify the selected profile is within 200 ppm.
    uint64_t denominator = (uint64_t)sample_freq * 128u;
    uint64_t divider_q8 = (((uint64_t)candidate_khz * 1000u * 256u) + denominator / 2u) / denominator;
    uint64_t generated = ((uint64_t)candidate_khz * 1000u * 256u) / divider_q8;
    uint64_t target = denominator;
    uint64_t error = generated > target ? generated - target : target - generated;
    error = error * 1000000u / target;
    if (error <= 200u) fastest_low_error_khz = candidate_khz;
    else {
        best_error = error;
        lowest_error_khz = candidate_khz;
    }

    if (fastest_low_error_khz) best_khz = fastest_low_error_khz;
    else if (best_error != UINT64_MAX) best_khz = lowest_error_khz;

    if (best_khz != clock_get_hz(clk_sys) / 1000u) {
        bool configured = set_sys_clock_khz(best_khz, false);
        if (!configured) return clock_get_hz(clk_sys);
    }
    return clock_get_hz(clk_sys);
}

void audio_i2s_set_initial_sys_clock(uint32_t sample_freq) {
    if (sample_freq == AUDIO_RATE_44K1 || sample_freq == AUDIO_RATE_48K || sample_freq == AUDIO_RATE_88K2 || sample_freq == AUDIO_RATE_96K) {
        // Program the board-specific voltage once before starting Core1.
        vreg_set_voltage(V_CORE_HI);
        sleep_us(AUDIO_I2S_VREG_SETTLE_US);
        select_i2s_sys_clock(sample_freq);
    }
}

static void update_pio_frequency(uint32_t sample_freq) {
    uint32_t system_clock_frequency = clock_get_hz(clk_sys);
    assert(system_clock_frequency < 0x40000000);
    // The PIO program now clocks 32-bit left and right slots (128 PIO cycles
    // per stereo frame), twice the width of the original 16-bit-slot program.
    // The divider is in 16.8 fixed point: eight bits represent the fraction.
    uint32_t divider = (uint32_t)(((uint64_t)system_clock_frequency * 2u + sample_freq / 2u) / sample_freq);
    assert(divider < 0x1000000);
    pio_sm_set_clkdiv_int_frac(audio_pio, shared_state.pio_sm, divider >> 8u, divider & 0xffu);
    shared_state.freq = sample_freq;
}

static void core1_send_command(uint32_t command, uint32_t sample_freq) {
    // Publish the request, wake Core 1, and wait until it acknowledges the work.
    uint32_t sequence = core1_command_seq + 1u;
    core1_command = command;
    core1_command_rate = sample_freq;
    __mem_fence_release();
    core1_command_seq = sequence;
    __sev();
    while (core1_command_ack != sequence) tight_loop_contents();
}

void audio_i2s_core1_task(void) {
    uint32_t sequence = core1_command_seq;
    if (sequence == core1_command_ack) return;
    __mem_fence_acquire();
    if (core1_command == CORE1_CMD_PAUSE) {
        core1_resume_after_rate = audio_enabled;
        if (audio_enabled) audio_i2s_set_enabled(false);
    } else if (core1_command == CORE1_CMD_RECONFIGURE) {
        // Restart the PIO at a known frame boundary after changing its divider.
        uint32_t sample_freq = core1_command_rate;
        update_pio_frequency(sample_freq);
        pio_sm_restart(audio_pio, shared_state.pio_sm);
        pio_sm_clear_fifos(audio_pio, shared_state.pio_sm);
        pio_sm_exec(audio_pio, shared_state.pio_sm, pio_encode_jmp(shared_state.pio_entry));
        if (core1_resume_after_rate) audio_i2s_set_enabled(true);
        core1_resume_after_rate = false;
    }
    __mem_fence_release();
    core1_command_ack = sequence;
    __sev();
}

void audio_i2s_set_sample_rate(uint32_t sample_freq) {
    if (sample_freq == AUDIO_RATE_44K1 || sample_freq == AUDIO_RATE_48K || sample_freq == AUDIO_RATE_88K2 || sample_freq == AUDIO_RATE_96K) {
        // Core0 owns clock changes; Core1 owns I2S, its PIO state machine and
        // DMA. Pause Core1 at its service loop before touching shared hardware.
        bool remote_owner = shared_state.owner_core != get_core_num();
        if (remote_owner) core1_send_command(CORE1_CMD_PAUSE, 0);
        else if (audio_enabled) audio_i2s_set_enabled(false);
        select_i2s_sys_clock(sample_freq);
        if (remote_owner) core1_send_command(CORE1_CMD_RECONFIGURE, sample_freq);
        else {
            update_pio_frequency(sample_freq);
            pio_sm_restart(audio_pio, shared_state.pio_sm);
            pio_sm_clear_fifos(audio_pio, shared_state.pio_sm);
            pio_sm_exec(audio_pio, shared_state.pio_sm, pio_encode_jmp(shared_state.pio_entry));
        }
    }
}

bool audio_i2s_is_idle(void) {
    if (!audio_i2s_consumer) return true;
    uint32_t lock_state = spin_lock_blocking(audio_i2s_consumer->prepared_list_spin_lock);
    bool queue_empty = audio_i2s_consumer->prepared_list == NULL;
    spin_unlock(audio_i2s_consumer->prepared_list_spin_lock, lock_state);
    return queue_empty && audio_i2s_get_queued_frames() == 0u;
}

static audio_buffer_t *wrap_consumer_take(audio_connection_t *connection, bool block) {
    // support dynamic frequency shifting
    if (connection->producer_pool->format->sample_freq != shared_state.freq) {
        update_pio_frequency(connection->producer_pool->format->sample_freq);
    }
#if PICO_AUDIO_I2S_MONO_INPUT
#if PICO_AUDIO_I2S_MONO_OUTPUT
    return mono_to_mono_consumer_take(connection, block);
#else
    return mono_to_stereo_consumer_take(connection, block);
#endif
#else
#if PICO_AUDIO_I2S_MONO_OUTPUT
    unsupported;
#else
    return stereo_to_stereo_consumer_take(connection, block);
#endif
#endif
}

static void wrap_producer_give(audio_connection_t *connection, audio_buffer_t *buffer) {
    // support dynamic frequency shifting
    if (connection->producer_pool->format->sample_freq != shared_state.freq) {
        update_pio_frequency(connection->producer_pool->format->sample_freq);
    }
#if PICO_AUDIO_I2S_MONO_INPUT
#if PICO_AUDIO_I2S_MONO_OUTPUT
    assert(false);
//    return mono_to_mono_producer_give(connection, block);
#else
    assert(false);
    //return mono_to_stereo_producer_give(connection, buffer);
#endif
#else
#if PICO_AUDIO_I2S_MONO_OUTPUT
    unsupported;
#else
    return stereo_to_stereo_producer_give(connection, buffer);
#endif
#endif
}

static struct buffer_copying_on_consumer_take_connection m2s_audio_i2s_ct_connection = {
        .core = {
                .consumer_pool_take = wrap_consumer_take,
                .consumer_pool_give = consumer_pool_give_buffer_default,
                .producer_pool_take = producer_pool_take_buffer_default,
                .producer_pool_give = producer_pool_give_buffer_default,
        }
};

static struct producer_pool_blocking_give_connection m2s_audio_i2s_pg_connection = {
        .core = {
                .consumer_pool_take = consumer_pool_take_buffer_default,
                .consumer_pool_give = consumer_pool_give_buffer_default,
                .producer_pool_take = producer_pool_take_buffer_default,
                .producer_pool_give = wrap_producer_give,
        }
};

static void pass_thru_producer_give(audio_connection_t *connection, audio_buffer_t *buffer) {
    if (connection->producer_pool->format->sample_freq != shared_state.freq) {
        update_pio_frequency(connection->producer_pool->format->sample_freq);
    }
    // Transfer the producer's buffer directly to the consumer without copying.
    queued_frames_add((int32_t)buffer->sample_count);
    queue_full_audio_buffer(connection->consumer_pool, buffer);
}

static void pass_thru_consumer_give(audio_connection_t *connection, audio_buffer_t *buffer) {
    queue_free_audio_buffer(connection->producer_pool, buffer);
}

static struct producer_pool_blocking_give_connection audio_i2s_pass_thru_connection = {
        .core = {
                .consumer_pool_take = consumer_pool_take_buffer_default,
                .consumer_pool_give = pass_thru_consumer_give,
                .producer_pool_take = producer_pool_take_buffer_default,
                .producer_pool_give = pass_thru_producer_give,
        }
};

bool audio_i2s_connect_thru(audio_buffer_pool_t *producer, audio_connection_t *connection) {
    return audio_i2s_connect_extra(producer, false, 2, 256, connection);
}

bool audio_i2s_connect(audio_buffer_pool_t *producer) {
    return audio_i2s_connect_thru(producer, NULL);
}

bool audio_i2s_connect_extra(audio_buffer_pool_t *producer, bool buffer_on_give, uint buffer_count,
                                 uint samples_per_buffer, audio_connection_t *connection) {
    printf("Connecting PIO I2S audio\n");

    // todo we need to pick a connection based on the frequency - e.g. 22050 can be more simply upsampled to 44100
    assert(producer->format->format == AUDIO_BUFFER_FORMAT_PCM_S32);
    pio_i2s_consumer_format.format = AUDIO_BUFFER_FORMAT_PCM_S32;
    // todo we could do mono
    // todo we can't match exact, so we should return what we can do
    pio_i2s_consumer_format.sample_freq = producer->format->sample_freq;
#if PICO_AUDIO_I2S_MONO_OUTPUT
    pio_i2s_consumer_format.channel_count = 1;
    pio_i2s_consumer_buffer_format.sample_stride = 2;
#else
    pio_i2s_consumer_format.channel_count = 2;
    pio_i2s_consumer_buffer_format.sample_stride = 8;
#endif

    audio_i2s_consumer = audio_new_consumer_pool(&pio_i2s_consumer_buffer_format, buffer_count, samples_per_buffer);

    select_i2s_sys_clock(producer->format->sample_freq);
    update_pio_frequency(producer->format->sample_freq);

    // todo cleanup threading
    __mem_fence_release();

    if (!connection) {
        if (producer->format->channel_count == 2) {
#if PICO_AUDIO_I2S_MONO_INPUT
            panic("need to merge channels down\n");
#else
#if PICO_AUDIO_I2S_MONO_OUTPUT
            panic("trying to play stereo thru mono not yet supported");
#else
            printf("Copying stereo to stereo at %d Hz\n", (int) producer->format->sample_freq);
#endif
#endif
        } else {
#if PICO_AUDIO_I2S_MONO_OUTPUT
            printf("Copying mono to mono at %d Hz\n", (int) producer->format->sample_freq);
#else
            printf("Converting mono to stereo at %d Hz\n", (int) producer->format->sample_freq);
#endif
        }
        if (!buffer_count)
            connection = &audio_i2s_pass_thru_connection.core;
        else
            connection = buffer_on_give ? &m2s_audio_i2s_pg_connection.core : &m2s_audio_i2s_ct_connection.core;
    }
    audio_complete_connection(connection, producer, audio_i2s_consumer);
    return true;
}

static struct buffer_copying_on_consumer_take_connection m2s_audio_i2s_connection_s8 = {
        .core = {
#if PICO_AUDIO_I2S_MONO_OUTPUT
                .consumer_pool_take = mono_s8_to_mono_consumer_take,
#else
                .consumer_pool_take = mono_s8_to_stereo_consumer_take,
#endif
                .consumer_pool_give = consumer_pool_give_buffer_default,
                .producer_pool_take = producer_pool_take_buffer_default,
                .producer_pool_give = producer_pool_give_buffer_default,
        }
};

bool audio_i2s_connect_s8(audio_buffer_pool_t *producer) {
    printf("Connecting PIO I2S audio (U8)\n");

    // todo we need to pick a connection based on the frequency - e.g. 22050 can be more simply upsampled to 44100
    assert(producer->format->format == AUDIO_BUFFER_FORMAT_PCM_S8);
    pio_i2s_consumer_format.format = AUDIO_BUFFER_FORMAT_PCM_S16;
    // todo we could do mono
    // todo we can't match exact, so we should return what we can do
    pio_i2s_consumer_format.sample_freq = producer->format->sample_freq;
#if PICO_AUDIO_I2S_MONO_OUTPUT
    pio_i2s_consumer_format.channel_count = 1;
    pio_i2s_consumer_buffer_format.sample_stride = 2;
#else
    pio_i2s_consumer_format.channel_count = 2;
    pio_i2s_consumer_buffer_format.sample_stride = 4;
#endif

    // we do this on take so should do it quickly...
    uint samples_per_buffer = 256;
    // todo with take we really only need 1 buffer
    audio_i2s_consumer = audio_new_consumer_pool(&pio_i2s_consumer_buffer_format, 2, samples_per_buffer);

    // todo we need a method to calculate this in clocks
    uint32_t system_clock_frequency = clock_get_hz(clk_sys);
//    uint32_t divider = system_clock_frequency * 256 / producer->format->sample_freq * 16 * 4;
    uint32_t divider = system_clock_frequency * 4 / producer->format->sample_freq; // avoid arithmetic overflow
    pio_sm_set_clkdiv_int_frac(audio_pio, shared_state.pio_sm, divider >> 8u, divider & 0xffu);

    // todo cleanup threading
    __mem_fence_release();

    audio_connection_t *connection;
    if (producer->format->channel_count == 2) {
#if PICO_AUDIO_I2S_MONO_OUTPUT
        panic("trying to play stereo thru mono not yet supported");
#endif
        // todo we should support pass thru option anyway
        printf("TODO... not completing stereo audio connection properly!\n");
        connection = &m2s_audio_i2s_connection_s8.core;
    } else {
#if PICO_AUDIO_I2S_MONO_OUTPUT
        printf("Copying mono to mono at %d Hz\n", (int) producer->format->sample_freq);
#else
        printf("Converting mono to stereo at %d Hz\n", (int) producer->format->sample_freq);
#endif
        connection = &m2s_audio_i2s_connection_s8.core;
    }
    audio_complete_connection(connection, producer, audio_i2s_consumer);
    return true;
}

static inline void audio_prepare_dma_transfer(uint index, bool trigger) {
    uint channel = shared_state.dma_channel[index];
    if (shared_state.muted) {
        // Keep the I2S clocks running by repeatedly sending a zero word.
        shared_state.playing_buffer[index] = NULL;
        shared_state.last_dma_word_0 = 0;
        shared_state.last_dma_word_1 = 0;
        shared_state.underrun_silence = true;
        static uint32_t zero;
        dma_channel_config c = dma_get_channel_config(channel);
        channel_config_set_read_increment(&c, false);
        dma_channel_set_config(channel, &c, false);
        dma_channel_configure(channel, &c, &audio_pio->txf[shared_state.pio_sm],
                              &zero, PICO_AUDIO_I2S_SILENCE_BUFFER_SAMPLE_LENGTH, trigger);
        return;
    }

    audio_buffer_t *ab = take_audio_buffer(audio_i2s_consumer, false);
    shared_state.playing_buffer[index] = ab;
    dma_channel_config c = dma_get_channel_config(channel);
    if (!ab) {
        // Avoid a full-scale-to-zero edge when the producer queue runs dry.
        __atomic_fetch_add(&underrun_blocks, 1u, __ATOMIC_RELAXED);
        static int32_t underrun_ramp[AUDIO_I2S_UNDERRUN_RAMP_FRAMES * 2u];
        if (!shared_state.underrun_silence) {
            for (uint i = 0; i < AUDIO_I2S_UNDERRUN_RAMP_FRAMES; ++i) {
                uint32_t gain = AUDIO_I2S_UNDERRUN_RAMP_FRAMES - 1u - i;
                underrun_ramp[2u * i] = (int32_t)(((int64_t)shared_state.last_dma_word_0 * gain) /
                                                   (AUDIO_I2S_UNDERRUN_RAMP_FRAMES - 1u));
                underrun_ramp[2u * i + 1u] = (int32_t)(((int64_t)shared_state.last_dma_word_1 * gain) /
                                                        (AUDIO_I2S_UNDERRUN_RAMP_FRAMES - 1u));
            }
            shared_state.last_dma_word_0 = 0;
            shared_state.last_dma_word_1 = 0;
            shared_state.underrun_silence = true;
            channel_config_set_read_increment(&c, true);
            dma_channel_set_config(channel, &c, false);
            dma_channel_configure(channel, &c, &audio_pio->txf[shared_state.pio_sm],
                                  underrun_ramp, AUDIO_I2S_UNDERRUN_RAMP_FRAMES * 2u, trigger);
            return;
        }
        // After the first ramp, continue sending silence until audio is ready.
        static uint32_t zero;
        channel_config_set_read_increment(&c, false);
        dma_channel_set_config(channel, &c, false);
        dma_channel_configure(channel, &c, &audio_pio->txf[shared_state.pio_sm],
                              &zero, PICO_AUDIO_I2S_SILENCE_BUFFER_SAMPLE_LENGTH, trigger);
        return;
    }
    assert(ab->sample_count);
    assert(ab->format->format->format == AUDIO_BUFFER_FORMAT_PCM_S32);
#if PICO_AUDIO_I2S_MONO_OUTPUT
    assert(ab->format->format->channel_count == 1);
    assert(ab->format->sample_stride == 2);
#else
    assert(ab->format->format->channel_count == 2);
    assert(ab->format->sample_stride == 8);
#endif
    shared_state.underrun_silence = false;
    channel_config_set_read_increment(&c, true);
    dma_channel_set_config(channel, &c, false);
    // A stereo frame is two 32-bit channel slots on I2S.
    dma_channel_configure(channel, &c, &audio_pio->txf[shared_state.pio_sm],
                          ab->buffer->bytes, ab->sample_count * 2u, trigger);
}

// Return the completed buffer and prepare the channel for its next turn.
void __isr __time_critical_func(audio_i2s_dma_irq_handler)() {
#if PICO_AUDIO_I2S_NOOP
    assert(false);
#else
    DEBUG_PINS_SET(audio_timing, 4);
    for (uint i = 0; i < 2; ++i) {
        uint channel = shared_state.dma_channel[i];
        if (dma_irqn_get_channel_status(PICO_AUDIO_I2S_DMA_IRQ, channel)) {
            dma_irqn_acknowledge_channel(PICO_AUDIO_I2S_DMA_IRQ, channel);
            if (shared_state.playing_buffer[i]) {
                uint32_t *words = (uint32_t *)shared_state.playing_buffer[i]->buffer->bytes;
                uint32_t final_word = shared_state.playing_buffer[i]->sample_count * 2u - 2u;
                shared_state.last_dma_word_0 = (int32_t)words[final_word];
                shared_state.last_dma_word_1 = (int32_t)words[final_word + 1u];
                queued_frames_add(-(int32_t)shared_state.playing_buffer[i]->sample_count);
                give_audio_buffer(audio_i2s_consumer, shared_state.playing_buffer[i]);
                shared_state.playing_buffer[i] = NULL;
            }
            // The other channel is already transmitting. Reload this channel
            // so the hardware chain can launch it at the next block boundary.
            audio_prepare_dma_transfer(i, false);
        }
    }
    DEBUG_PINS_CLR(audio_timing, 4);
#endif
}

void audio_i2s_set_enabled(bool enabled) {
    if (enabled != audio_enabled) {
        if (enabled) {
            __atomic_fetch_add(&dma_enable_count, 1u, __ATOMIC_RELAXED);
        } else {
            __atomic_fetch_add(&dma_disable_count, 1u, __ATOMIC_RELAXED);
        }
#ifndef NDEBUG
        if (enabled)
        {
            puts("Enabling PIO I2S audio\n");
            printf("(on core %d\n", get_core_num());
        }
#endif
        if (enabled) {
            irq_set_enabled(DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ, false);
            dma_channel_abort(shared_state.dma_channel[0]);
            dma_channel_abort(shared_state.dma_channel[1]);
            dma_irqn_acknowledge_channel(PICO_AUDIO_I2S_DMA_IRQ, shared_state.dma_channel[0]);
            dma_irqn_acknowledge_channel(PICO_AUDIO_I2S_DMA_IRQ, shared_state.dma_channel[1]);
            audio_prepare_dma_transfer(0, true);
            audio_prepare_dma_transfer(1, false);
            irq_set_enabled(DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ, true);
        } else {
            irq_set_enabled(DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ, false);
            dma_channel_abort(shared_state.dma_channel[0]);
            dma_channel_abort(shared_state.dma_channel[1]);
            dma_irqn_acknowledge_channel(PICO_AUDIO_I2S_DMA_IRQ, shared_state.dma_channel[0]);
            dma_irqn_acknowledge_channel(PICO_AUDIO_I2S_DMA_IRQ, shared_state.dma_channel[1]);
            for (uint i = 0; i < 2; ++i) {
                if (shared_state.playing_buffer[i]) {
                    queued_frames_add(-(int32_t)shared_state.playing_buffer[i]->sample_count);
                    give_audio_buffer(audio_i2s_consumer, shared_state.playing_buffer[i]);
                    shared_state.playing_buffer[i] = NULL;
                }
            }
            irq_set_enabled(DMA_IRQ_0 + PICO_AUDIO_I2S_DMA_IRQ, true);
        }

        pio_sm_set_enabled(audio_pio, shared_state.pio_sm, enabled);

        audio_enabled = enabled;
    }
}

void audio_i2s_set_muted(bool muted) {
    shared_state.muted = muted;
}
