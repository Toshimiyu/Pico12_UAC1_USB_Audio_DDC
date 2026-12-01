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

// Descriptor lengths and sample-rate bytes are derived from the shared settings.
#define STR_AUDIO_PLAYBACK_FEATURE 5u
#define STR_CONTACT 6u
#define AUDIO_FEATURE_LEN (7u + 1u + AUDIO_PLAYBACK_CHANNELS)
#define AUDIO_CONTROL_TOTAL_LEN (30u + AUDIO_FEATURE_LEN)
#define AUDIO_RATE_ENTRY(rate) + 1u
#define AUDIO_RATE_COUNT (0u AUDIO_SAMPLE_RATES(AUDIO_RATE_ENTRY))
#define AUDIO_RATE_BYTES(rate) U24_TO_U8S_LE(rate),
#define AUDIO_FORMAT_DESC_LEN (8u + 3u * AUDIO_RATE_COUNT)
#define CONFIG_TOTAL_LEN (213u + 2u * AUDIO_FORMAT_DESC_LEN + AUDIO_FEATURE_LEN)

static tusb_desc_device_t const device_descriptor = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = USB_VENDOR_ID, .idProduct = USB_PRODUCT_ID,
    .bcdDevice = USB_DEVICE_VERSION, .iManufacturer = 1, .iProduct = 2, .iSerialNumber = 3,
    .bNumConfigurations = 1,
};

// TinyUSB calls these callbacks when the host requests USB descriptors.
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
    9, 0x24, 0x01, 0x00, 0x01, AUDIO_CONTROL_TOTAL_LEN, 0, 1, ITF_AUDIO_STREAMING,
    12, 0x24, 0x02, 1, 0x01, 0x01, 0, AUDIO_PLAYBACK_CHANNELS, 3, 0, 0, 0,
    // ALSA uses iFeature as the mixer name prefix. Android's USB HAL
    // accepts "PCM Playback Volume" and supplies one value per channel.
    AUDIO_FEATURE_LEN, 0x24, AUDIO10_CS_AC_INTERFACE_FEATURE_UNIT,
        AUDIO_PLAYBACK_FEATURE_UNIT, 1, 1, 0,
        AUDIO10_FU_CONTROL_BM_VOLUME, AUDIO10_FU_CONTROL_BM_VOLUME, STR_AUDIO_PLAYBACK_FEATURE,
    9, 0x24, 0x03, 2, 0x01, 0x03, 0, AUDIO_PLAYBACK_FEATURE_UNIT, 0,
    // Alternate setting 0 stops playback; settings 1 and 2 select PCM formats.
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_STREAMING, 0, 0, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_STREAMING, 0, 0,
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_STREAMING, 1, 2, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_STREAMING, 0, 0,
    7, 0x24, 0x01, 1, 1, 1, 0,
    AUDIO_FORMAT_DESC_LEN, 0x24, 0x02, 1, AUDIO_PLAYBACK_CHANNELS, 2, 16, AUDIO_RATE_COUNT,
    AUDIO_SAMPLE_RATES(AUDIO_RATE_BYTES)
    9, TUSB_DESC_ENDPOINT, AUDIO_OUT_EP, 0x05, U16_TO_U8S_LE(AUDIO_MAX_PACKET_BYTES), 1, 0, AUDIO_FB_EP,
    7, 0x25, 0x01, 0x01, 0, 0, 0,
    9, TUSB_DESC_ENDPOINT, AUDIO_FB_EP, 0x11, 3, 0, 1, AUDIO_FB_REFRESH_EXP, 0,
    9, TUSB_DESC_INTERFACE, ITF_AUDIO_STREAMING, 2, 2, TUSB_CLASS_AUDIO, AUDIO_SUBCLASS_STREAMING, 0, 0,
    7, 0x24, 0x01, 1, 1, 1, 0,
    AUDIO_FORMAT_DESC_LEN, 0x24, 0x02, 1, AUDIO_PLAYBACK_CHANNELS, 3, 24, AUDIO_RATE_COUNT,
    AUDIO_SAMPLE_RATES(AUDIO_RATE_BYTES)
    9, TUSB_DESC_ENDPOINT, AUDIO_OUT_EP, 0x05, U16_TO_U8S_LE(AUDIO_MAX_PACKET_BYTES), 1, 0, AUDIO_FB_EP,
    7, 0x25, 0x01, 0x01, 0, 0, 0,
    9, TUSB_DESC_ENDPOINT, AUDIO_FB_EP, 0x11, 3, 0, 1, AUDIO_FB_REFRESH_EXP, 0,
    // The CDC interface exposes diagnostic messages as a serial port.
    TUD_CDC_DESCRIPTOR(ITF_CDC_CONTROL, 4, CDC_NOTIFY_EP, CDC_NOTIFY_PACKET_BYTES,
                       CDC_OUT_EP, CDC_IN_EP, CDC_DATA_PACKET_BYTES),
};

TU_VERIFY_STATIC(sizeof(configuration_descriptor) == CONFIG_TOTAL_LEN, "UAC1 configuration length mismatch");
TU_VERIFY_STATIC(AUDIO_FB_REFRESH_EXP >= 1u && AUDIO_FB_REFRESH_EXP <= 9u, "UAC1 bRefresh out of range");
uint8_t const *tud_descriptor_configuration_cb(uint8_t index) { (void)index; return configuration_descriptor; }

uint16_t const *tud_descriptor_string_cb(uint8_t index, uint16_t langid) {
    (void)langid;
    static uint16_t string[32];
    static const char *const strings[] = {"", MFG_NAME, DEVICE_NAME, USB_SERIAL_NUMBER, USB_CDC_NAME,
                                          [STR_AUDIO_PLAYBACK_FEATURE] = "PCM",
                                          [STR_CONTACT] = WEBSITE_ADDR};
    // Index 0 lists supported language IDs; other indexes return UTF-16 strings.
    if (index == 0) { string[0] = (TUSB_DESC_STRING << 8) | 4; string[1] = 0x0409; return string; }
    if (index >= sizeof(strings) / sizeof(strings[0])) return NULL;
    const char *text = strings[index];
    uint8_t n = (uint8_t)strlen(text);
    if (n > 31) n = 31;
    string[0] = (TUSB_DESC_STRING << 8) | (2u * n + 2u);
    for (uint8_t i = 0; i < n; ++i) string[i + 1] = (uint8_t)text[i];
    return string;
}
