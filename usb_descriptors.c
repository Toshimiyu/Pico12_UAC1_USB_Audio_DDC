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
#include "usb_descriptors.h"

#define ITF_AUDIO_CONTROL 0u
#define ITF_AUDIO_STREAMING 1u
#define AUDIO_OUT_EP 0x01u
#define AUDIO_FB_EP 0x81u
#define CONFIG_TOTAL_LEN 253u

static tusb_desc_device_t const device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x2e8a, .idProduct = 0xfedd,
    .bcdDevice = 0x0204, .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

uint8_t const *tud_descriptor_device_cb(void) { return (uint8_t const *)&device_descriptor; }

// UAC1: alt 1 is stereo 16-bit PCM, alt 2 is stereo packed 24-bit PCM.
// Both expose 44.1/48/88.2/96 kHz. 32-bit I2S slots are produced internally.
uint8_t const configuration_descriptor[] = {
    9, TUSB_DESC_CONFIGURATION, (uint8_t)CONFIG_TOTAL_LEN, (uint8_t)(CONFIG_TOTAL_LEN >> 8), 4, 1, 0, 0x80, 50,
    // Windows stops using its legacy UAC1 interface-collection grouping when
    // any IAD is present, so explicitly group Audio Control + Audio Streaming.
    8, TUSB_DESC_INTERFACE_ASSOCIATION, ITF_AUDIO_CONTROL, 2,
       TUSB_CLASS_AUDIO, 0x00, 0x00, 0x00,
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_CONTROL, 0, 0, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_CONTROL, 0, 0,
    9, 0x24, 0x01, 0x00, 0x01, 30, 0, 1, ITF_AUDIO_STREAMING,
    12, 0x24, 0x02, 1, 0x01, 0x01, 0, 2, 3, 0, 0, 0,
    9, 0x24, 0x03, 2, 0x01, 0x03, 0, 1, 0,
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_STREAMING, 0, 0, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_STREAMING, 0, 0,
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_STREAMING, 1, 2, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_STREAMING, 0, 0,
    7, 0x24, 0x01, 1, 1, 1, 0,
    20, 0x24, 0x02, 1, 2, 2, 16, 4,
    0x44, 0xac, 0x00, 0x80, 0xbb, 0x00, 0x88, 0x58, 0x01, 0x00, 0x77, 0x01,
    9, TUSB_DESC_ENDPOINT, AUDIO_OUT_EP, 0x05, 0x46, 0x02, 1, 0, AUDIO_FB_EP,
    7, 0x25, 0x01, 0x01, 0, 0, 0,
    9, TUSB_DESC_ENDPOINT, AUDIO_FB_EP, 0x11, 3, 0, 1, 0, 0,
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_STREAMING, 2, 2, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_STREAMING, 0, 0,
    7, 0x24, 0x01, 1, 1, 1, 0,
    20, 0x24, 0x02, 1, 2, 3, 24, 4,
    0x44, 0xac, 0x00, 0x80, 0xbb, 0x00, 0x88, 0x58, 0x01, 0x00, 0x77, 0x01,
    9, TUSB_DESC_ENDPOINT, AUDIO_OUT_EP, 0x05, 0x46, 0x02, 1, 0, AUDIO_FB_EP,
    7, 0x25, 0x01, 0x01, 0, 0, 0,
    9, TUSB_DESC_ENDPOINT, AUDIO_FB_EP, 0x11, 3, 0, 1, 0, 0,
    TUD_CDC_DESCRIPTOR(2, 4, 0x84, 8, 0x02, 0x83, 64),
};

TU_VERIFY_STATIC(sizeof(configuration_descriptor) == CONFIG_TOTAL_LEN, "UAC1 configuration length mismatch");
uint8_t const *tud_descriptor_configuration_cb(uint8_t index) { (void)index; return configuration_descriptor; }

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    static uint16_t string[32];
    static const char *const strings[] = {"", "Raspberry Pi", "Pico Audio Pack UAC1+CDC", "PICOAUDIO0001", "Audio Diagnostics CDC"};
    if (index == 0) { string[0] = (TUSB_DESC_STRING << 8) | 4; string[1] = 0x0409; return string; }
    if (index >= sizeof(strings) / sizeof(strings[0])) return NULL;
    const char *text = strings[index];
    uint8_t n = (uint8_t)strlen(text);
    if (n > 31) n = 31;
    string[0] = (TUSB_DESC_STRING << 8) | (2u * n + 2u);
    for (uint8_t i = 0; i < n; ++i) string[i + 1] = (uint8_t)text[i];
    return string;
}
