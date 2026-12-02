/*
 * BSD 3-Clause License
 *
 * Original work:
 * Copyright (c) 2026, BesucherPrime
 *
 * Modifications:
 * Copyright (c) 2026, Toshimiyu
 */

#ifndef PICO12_COMMON_H
#define PICO12_COMMON_H

// USB device identity and playback topology.
#define USB_VENDOR_ID 0x2e8a
#define USB_PRODUCT_ID 0xfedd
#define USB_DEVICE_VERSION 0x0204

// Text returned to the host in USB string descriptors.
#define MFG_NAME ("Toshimiyu")
#define DEVICE_NAME ("Pico2 UAC12 USB DDC")
#define WEBSITE_ADDR ("toshimi.yuze@gmail.com")
#define USB_SERIAL_NUMBER "PICOAUDIO0001"
#define USB_CDC_NAME "Audio Diagnostics CDC"

#define ITF_AUDIO_CONTROL 0u
#define ITF_AUDIO_STREAMING 1u
#define AUDIO_PLAYBACK_FEATURE_UNIT 3u
#define AUDIO_PLAYBACK_CHANNELS 2u
#define AUDIO_OUT_EP 0x01u
#define AUDIO_FB_EP 0x81u
// UAC1 bRefresh is log2 of the feedback update period in 1 ms USB frames.
#define AUDIO_FB_REFRESH_EXP 1u
#define AUDIO_FB_REFRESH_US (1000u << AUDIO_FB_REFRESH_EXP)
#define ITF_CDC_CONTROL 2u
#define CDC_NOTIFY_EP 0x84u
#define CDC_NOTIFY_PACKET_BYTES 8u
#define CDC_OUT_EP 0x02u
#define CDC_IN_EP 0x83u
#define CDC_DATA_PACKET_BYTES 64u

// Sample rates shared by the USB descriptors, playback validation and I2S.
#define AUDIO_RATE_44K1 44100u
#define AUDIO_RATE_48K 48000u
#define AUDIO_RATE_88K2 88200u
#define AUDIO_RATE_96K 96000u
#define AUDIO_DEFAULT_RATE AUDIO_RATE_48K
#define AUDIO_SAMPLE_RATES(entry) \
    entry(AUDIO_RATE_44K1) entry(AUDIO_RATE_48K) entry(AUDIO_RATE_88K2) entry(AUDIO_RATE_96K)

// I2S DATA uses one pin; the two clock pins start at CLOCK_PIN_BASE.
#define AUDIO_I2S_DATA_PIN 9u
#define AUDIO_I2S_CLOCK_PIN_BASE 10u
#define AUDIO_I2S_DMA_CHANNEL 0u
#define AUDIO_I2S_PIO_SM 0u
#define AUDIO_I2S_DRIVE_STRENGTH GPIO_DRIVE_STRENGTH_2MA
#define AUDIO_I2S_UNDERRUN_RAMP_FRAMES 64u
#define AUDIO_I2S_VREG_SETTLE_US 1000u
#define AUDIO_TASK_INTERVAL_US 1000u
#define AUDIO_STARTUP_MUTE_US 7000000u

#if defined(PICO_RP2350A) || defined(PICO_RP2350B)
#define SYS_CLOCK_KHZ_44K1_88K2 330000u
#define SYS_CLOCK_KHZ_48K 360000u
#define V_CORE_HI VREG_VOLTAGE_1_25
#else
#define SYS_CLOCK_KHZ_RP2040_44K1 176000u
#define SYS_CLOCK_KHZ_RP2040_48K 192000u
#define V_CORE_HI VREG_VOLTAGE_1_15
#endif

// Playback buffering, volume, feedback and timing.
// A frame contains one sample for each stereo channel.
// Output level scale retained from the previous PCM-to-DAC path.
#define DEFAULT_GAIN_RATIO (0.80f)

// UAC1 volume uses signed 1/256 dB units. 0x8000 represents silence.
#define AUDIO_VOLUME_MIN (-96 * 256)
#define AUDIO_VOLUME_MAX 0
#define AUDIO_VOLUME_RES 256
#define AUDIO_BUFFER_FRAMES 256u
#define AUDIO_POOL_BUFFERS 16u
#define AUDIO_RING_CAPACITY_FRAMES (AUDIO_BUFFER_FRAMES * AUDIO_POOL_BUFFERS)
#define AUDIO_RING_TARGET_FRAMES (AUDIO_RING_CAPACITY_FRAMES / 2u)
// Fill the ring before unmuting, leaving room for later USB packets.
#define AUDIO_RING_START_FRAMES ((AUDIO_RING_CAPACITY_FRAMES * 40u) / 100u)
#define AUDIO_TRANSITION_BUFFER_FRAMES AUDIO_RING_CAPACITY_FRAMES
#define AUDIO_FB_MAX_CORRECTION_HZ 500u
#define AUDIO_FB_PI_KP_Q16 32768LL // 0.50 Hz per frame, Q16
#define AUDIO_FB_PI_KI_DENOMINATOR 16000000LL // 0.0625 Hz/(frame*s), dt in us
#define AUDIO_FB_LEVEL_TAU_US 64000u
#define AUDIO_FB_BASE_LIMIT_PPM 100u
#define AUDIO_FB_BOOST_START_FRAMES 128u
#define AUDIO_FB_BOOST_FULL_FRAMES 512u
#define AUDIO_FB_BOOST_MAX_PPM 12000u
#define AUDIO_FB_TRANSIENT_DURATION_US 1000000u
// Use a 256-frame linear PCM ramp (about 2.7 ms at 96 kHz, 5.8 ms at 44.1 kHz)
// at stream edges. The ramp is applied before the PCM enters the I2S queue.
#define AUDIO_TRANSITION_RAMP_FRAMES AUDIO_BUFFER_FRAMES
#define AUDIO_MAX_PACKET_BYTES 582u
#define AUDIO_NO_SIGNAL_TIMEOUT_US 500000u
// Both boards update the system clock and I2S divider synchronously, so the
// audio task does not add a separate delay after the change.
#define AUDIO_RATE_SETTLE_DELAY_US 0u
#define AUDIO_USB_FIFO_PACKET_COUNT 48u
// Size the old-format ring for a full USB FIFO of stereo 16-bit frames.
#define AUDIO_FORMAT_TAIL_BUFFER_FRAMES \
    (AUDIO_USB_FIFO_PACKET_COUNT * AUDIO_MAX_PACKET_BYTES / (AUDIO_PLAYBACK_CHANNELS * 2u))
#define AUDIO_DIAG_EVENT_CAPACITY 32u
#define AUDIO_OUTPUT_STOP_DELAY_US 250000u
#define AUDIO_FB_SLEW_HZ_PER_MS 2u

// TinyUSB device configuration: one audio function and one CDC serial port.
// OPT_MCU_RP2040 selects TinyUSB's Raspberry Pi USB controller driver.
#define CFG_TUSB_MCU OPT_MCU_RP2040
#define CFG_TUSB_OS OPT_OS_PICO
#define CFG_TUSB_DEBUG 0
#define CFG_TUSB_RHPORT0_MODE (OPT_MODE_DEVICE | OPT_MODE_FULL_SPEED)
#define CFG_TUD_ENABLED 1
#define CFG_TUD_MAX_SPEED OPT_MODE_FULL_SPEED
#define CFG_TUD_ENDPOINT0_SIZE 64
#define CFG_TUD_AUDIO 1
#define CFG_TUD_CDC 1
#define CFG_TUD_CDC_NOTIFY 1
#define CFG_TUD_CDC_RX_BUFSIZE 64
#define CFG_TUD_CDC_TX_BUFSIZE 512
#define CFG_TUD_CDC_RX_EPSIZE CDC_DATA_PACKET_BYTES
#define CFG_TUD_CDC_TX_EPSIZE CDC_DATA_PACKET_BYTES
#define CFG_TUD_MSC 0
#define CFG_TUD_HID 0
#define CFG_TUD_MIDI 0
#define CFG_TUD_VENDOR 0

#define CFG_TUD_AUDIO_ENABLE_EP_OUT 1
#define CFG_TUD_AUDIO_ENABLE_EP_IN 0
#define CFG_TUD_AUDIO_ENABLE_FEEDBACK_EP 1
#define CFG_TUD_AUDIO_FUNC_1_N_CHANNELS_RX AUDIO_PLAYBACK_CHANNELS
// Allocate for the largest supported USB sample (packed 24-bit).
#define CFG_TUD_AUDIO_FUNC_1_N_BYTES_PER_SAMPLE_RX 3
#define CFG_TUD_AUDIO_FUNC_1_RESOLUTION_RX 24
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX AUDIO_MAX_PACKET_BYTES
#define CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ (AUDIO_USB_FIFO_PACKET_COUNT * CFG_TUD_AUDIO_FUNC_1_EP_OUT_SZ_MAX)
#define CFG_TUD_AUDIO_CTRL_BUF_SZ 64
#define CFG_TUD_AUDIO_FUNC_1_CTRL_BUF_SZ CFG_TUD_AUDIO_CTRL_BUF_SZ

#define CFG_TUSB_MEM_ALIGN __attribute__((aligned(4)))

#endif
