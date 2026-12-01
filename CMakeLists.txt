#
# BSD 3-Clause License
#
# Original work:
# Copyright (c) 2026, BesucherPrime
#
# Modifications:
# Copyright (c) 2026, Toshimiyu
#

# == DO NOT EDIT THE FOLLOWING LINES for the Raspberry Pi Pico VS Code Extension to work ==
if(WIN32)
    set(USERHOME $ENV{USERPROFILE})
else()
    set(USERHOME $ENV{HOME})
endif()
set(sdkVersion 2.3.1)
set(toolchainVersion 15_2_Rel1)
set(picotoolVersion 2.3.1)
set(picoVscode ${USERHOME}/.pico-sdk/cmake/pico-vscode.cmake)
if (EXISTS ${picoVscode})
    include(${picoVscode})
endif()
# ====================================================================================

cmake_minimum_required(VERSION 3.13)
# Keep the declaration in the format recognized by the Raspberry Pi Pico VS Code extension.
set(PICO_BOARD pico2 CACHE STRING "Board type")
include(pico_sdk_import.cmake)

project(Pico12_UAC1_USB_Audio_DDC C CXX ASM)
pico_sdk_init()

if(PICO_BOARD STREQUAL "pico2" AND TARGET bs2_default)
    # Match the Pico 2 QMI flash timing used by the existing hardware setup.
    target_compile_definitions(bs2_default PRIVATE PICO_FLASH_SPI_CLKDIV=3)
endif()

if(PICO_BOARD STREQUAL "pico")
    set(FIRMWARE_NAME Pico1)
elseif(PICO_BOARD STREQUAL "pico2")
    set(FIRMWARE_NAME Pico2)
else()
    message(FATAL_ERROR "Supported boards are pico and pico2 (selected: ${PICO_BOARD})")
endif()

add_subdirectory(lib/pico_util_buffer)
add_subdirectory(lib/pico_audio)
add_subdirectory(lib/pico_audio_i2s)

add_executable(${FIRMWARE_NAME}
    usb_sound_card.c
    usb_audio.c
    usb_descriptors.c
    tinyusb/src/tusb.c
    tinyusb/src/common/tusb_fifo.c
    tinyusb/src/device/usbd.c
    tinyusb/src/class/cdc/cdc_device.c
    tinyusb/src/class/audio/audio_device.c
    tinyusb/src/portable/raspberrypi/rp2040/dcd_rp2040.c
    tinyusb/src/portable/raspberrypi/rp2040/rp2040_usb.c
)

target_include_directories(${FIRMWARE_NAME} PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}
    ${CMAKE_CURRENT_LIST_DIR}/tinyusb/src
)

target_compile_definitions(${FIRMWARE_NAME} PRIVATE
    CFG_TUSB_MCU=OPT_MCU_RP2040
    CFG_TUSB_OS=OPT_OS_PICO
    CFG_TUSB_DEBUG=0
    CFG_TUD_ENABLED=1
    CFG_TUD_MAX_SPEED=OPT_MODE_FULL_SPEED
    PICO_AUDIO_I2S_MONO_OUTPUT=0
    PICO_AUDIO_I2S_MONO_INPUT=0
)

target_link_libraries(${FIRMWARE_NAME} PRIVATE
    pico_stdlib
    pico_unique_id
    pico_multicore
    pico_audio_i2s
    hardware_dma
    hardware_pio
    hardware_irq
    hardware_vreg
)

pico_enable_stdio_uart(${FIRMWARE_NAME} 1)
pico_enable_stdio_usb(${FIRMWARE_NAME} 0)
set_target_properties(${FIRMWARE_NAME} PROPERTIES
    OUTPUT_NAME "Pico12_UAC1_USB_Audio_DDC_${FIRMWARE_NAME}"
)
pico_add_extra_outputs(${FIRMWARE_NAME})
