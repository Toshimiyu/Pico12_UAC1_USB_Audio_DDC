/*
 * BSD 3-Clause License
 *
 * Original work:
 * Copyright (c) 2026, BesucherPrime
 *
 * Modifications:
 * Copyright (c) 2026, Toshimiyu
 */

#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/time.h"
#include "pico/audio_i2s.h"
#include "pico/audio.h"
#include "pico/multicore.h"
#include "hardware/gpio.h"
#include "usb_audio.h"
#include "Common.h"
#include "display_rta.h"

static volatile bool audio_core1_ready;

// Core 1 owns the PIO state machine and DMA channels used for I2S output.
static void audio_core1_init(void) {
    static audio_format_t format = {.format = AUDIO_BUFFER_FORMAT_PCM_S32, .sample_freq = AUDIO_DEFAULT_RATE, .channel_count = AUDIO_PLAYBACK_CHANNELS};
    audio_i2s_config_t config = {.data_pin = AUDIO_I2S_DATA_PIN, .clock_pin_base = AUDIO_I2S_CLOCK_PIN_BASE,
                                 .dma_channel = AUDIO_I2S_DMA_CHANNEL, .pio_sm = AUDIO_I2S_PIO_SM};
    if (!audio_i2s_setup(&format, &config)) panic("I2S init failed");
    gpio_set_drive_strength(AUDIO_I2S_DATA_PIN, AUDIO_I2S_DRIVE_STRENGTH);
    gpio_set_drive_strength(AUDIO_I2S_CLOCK_PIN_BASE, AUDIO_I2S_DRIVE_STRENGTH);
    gpio_set_drive_strength(AUDIO_I2S_CLOCK_PIN_BASE + 1u, AUDIO_I2S_DRIVE_STRENGTH);
    if (!audio_i2s_connect_extra(producer_pool, false, 0, 0, NULL)) panic("I2S connect failed");
    audio_i2s_set_muted(true);
    audio_i2s_set_enabled(true);
}

static void audio_core1_entry(void) {
    audio_core1_init();
    // Publish initialization before Core 0 starts using the I2S driver.
    __mem_fence_release();
    audio_core1_ready = true;
    __sev();
    while (true) {
        audio_i2s_core1_task();
        if (display_rta_service()) continue;
        // Sleep until an event, such as a rate-change request, wakes this core.
        __wfe();
    }
}

int main(void) {
    uint64_t boot_time_us = time_us_64();
    stdio_init_all();
    puts("Pico12_UAC1_USB_Audio_DDC (TinyUSB)");
    // USB/audio buffers and the initial board-spec system clock are prepared
    // on Core0 before Core1 claims the I2S PIO and DMA resources.
    audio_i2s_set_initial_sys_clock(AUDIO_DEFAULT_RATE);
    display_rta_init();
    usb_audio_init(boot_time_us);
    multicore_launch_core1(audio_core1_entry);
    while (!audio_core1_ready) tight_loop_contents();
    uint32_t display_wake_us = time_us_32();
    while (true) {
        usb_audio_task();
        // Wake the display for peak release even when there is no USB PCM.
        uint32_t now = time_us_32();
        if (now - display_wake_us >= 10000u) {
            display_wake_us = now;
            __sev();
        }
        // TinyUSB manual-feedback mode disables SOF interrupts. If the host
        // pauses isochronous traffic during a format switch, no USB transfer
        // IRQ may arrive to wake Core0. Keep the feedback/state machine alive
        // at 1 kHz while still waking immediately for USB events.
        best_effort_wfe_or_timeout(make_timeout_time_us(AUDIO_TASK_INTERVAL_US));
    }
}
