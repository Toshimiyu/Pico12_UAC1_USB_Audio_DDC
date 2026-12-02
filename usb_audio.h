/*
 * BSD 3-Clause License
 *
 * Original work:
 * Copyright (c) 2026, BesucherPrime
 *
 * Modifications:
 * Copyright (c) 2026, Toshimiyu
 */

#ifndef USB_AUDIO_H
#define USB_AUDIO_H

#include <stdbool.h>
#include <stdint.h>
#include "pico/audio.h"

// Core 0 fills this pool; the Core 1 I2S driver consumes its audio buffers.
extern audio_buffer_pool_t *producer_pool;
// Create the pool and initialize the TinyUSB device before launching Core 1.
void usb_audio_init(uint64_t boot_time_us);
// Service USB, audio conversion, feedback, and diagnostics on Core 0.
void usb_audio_task(void);

#endif
