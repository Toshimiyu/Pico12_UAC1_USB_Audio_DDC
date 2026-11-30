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

static volatile bool audio_core1_ready;

static void audio_core1_init(void) {
    static audio_format_t format = {.format = AUDIO_BUFFER_FORMAT_PCM_S32, .sample_freq = 48000u, .channel_count = 2};
    audio_i2s_config_t config = {.data_pin = 9, .clock_pin_base = 10, .dma_channel = 0, .pio_sm = 0};
    if (!audio_i2s_setup(&format, &config)) panic("I2S init failed");
    gpio_set_drive_strength(9, GPIO_DRIVE_STRENGTH_2MA);
    gpio_set_drive_strength(10, GPIO_DRIVE_STRENGTH_2MA);
    gpio_set_drive_strength(11, GPIO_DRIVE_STRENGTH_2MA);
    if (!audio_i2s_connect_extra(producer_pool, false, 0, 0, NULL)) panic("I2S connect failed");
    audio_i2s_set_muted(true);
    audio_i2s_set_enabled(true);
}

static void audio_core1_entry(void) {
    audio_core1_init();
    __mem_fence_release();
    audio_core1_ready = true;
    __sev();
    while (true) {
        audio_i2s_core1_task();
        __wfe();
    }
}

int main(void) {
    stdio_init_all();
    puts("Pico12_UAC1_USB_Audio_DDC (TinyUSB)");
    // USB/audio buffers and the initial board-spec system clock are prepared
    // on Core0 before Core1 claims the I2S PIO and DMA resources.
    audio_i2s_set_initial_sys_clock(48000u);
    usb_audio_init();
    multicore_launch_core1(audio_core1_entry);
    while (!audio_core1_ready) tight_loop_contents();
    while (true) {
        usb_audio_task();
        // TinyUSB manual-feedback mode disables SOF interrupts. If the host
        // pauses isochronous traffic during a format switch, no USB transfer
        // IRQ may arrive to wake Core0. Keep the feedback/state machine alive
        // at 1 kHz while still waking immediately for USB events.
        best_effort_wfe_or_timeout(make_timeout_time_us(1000u));
    }
}
