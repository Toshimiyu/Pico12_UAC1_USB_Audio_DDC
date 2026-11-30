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

extern audio_buffer_pool_t *producer_pool;
void usb_audio_init(void);
void usb_audio_task(void);

#endif
