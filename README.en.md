# Pico12_UAC1_USB_Audio_DDC

A USB DAC firmware for Pico Audio Pack. It receives PCM audio from a host using TinyUSB's USB Audio Class 1.0 (UAC1) support and outputs I²S through PIO and DMA. Playback diagnostics are available over a USB CDC serial port.

[日本語版](readme.md)

## Supported hardware and audio formats

- Raspberry Pi Pico (RP2040) and Pico 2 (RP2350)
- USB Audio Class 1.0 (UAC1) with a USB CDC diagnostic port
- Stereo PCM: 16-bit and packed 24-bit
- Sample rates: 44.1, 48, 88.2, and 96 kHz
- I²S output: 32-bit slots per channel
- Pico Audio Pack pin assignment: DATA/GP9, BCLK/GP10, LRCLK/GP11
- LUFA is not used; USB device support is implemented with TinyUSB

## System clock profiles

The system clock is selected by sample-rate family.

| Board | 44.1/88.2 kHz family | 48/96 kHz family | Core voltage setting |
| --- | ---: | ---: | --- |
| Pico (RP2040) | 176 MHz | 192 MHz | 1.15 V |
| Pico 2 (RP2350) | 330 MHz | 360 MHz | 1.25 V |

The I²S PIO divider is updated when the sample rate changes. The Pico 2 build sets the flash SPI clock divider to 3 to match the existing hardware configuration.

## Audio path and buffer control

- PCM data is received from the TinyUSB OUT FIFO, converted to samples for 32-bit I²S slots, and queued in DMA buffers.
- The ring uses sixteen 256-frame DMA buffers, for a total capacity of 4096 frames.
- Playback starts at 40% fill (about 1638 frames). The PI controller targets 50% fill (2048 frames).
- Buffer level is regulated by a proportional-integral (PI) controller. USB feedback compensates for the clock difference between the host and device.
- Core 0 handles USB, PCM conversion, buffer-level control, and feedback. Core 1 handles I²S and DMA.
- During a sample-rate change, the old playback queue drains before the I²S clock changes. Incoming PCM at the new rate is held in a 4,096-stereo-frame ring while it waits for the clock change.
- When switching between 16-bit and 24-bit PCM, complete frames in the old USB format are recovered before the USB FIFO is cleared. A separate 6,984-stereo-frame ring can hold a full FIFO of 16-bit PCM when the ring is empty. Buffered PCM enters the playback queue ahead of later arrivals. If repeated switches fill this ring, some old-format frames still in the FIFO may be discarded.
- PCM fade-in is applied at stream start/resume and during rate changes. On a DMA underrun, the last PCM value is briefly faded to digital silence.

## Build with PowerShell

This project uses Pico SDK 2.3.1, CMake, and Ninja. Open PowerShell, change to the project root directory, and use a separate build directory for each board.

```powershell
# Change to the project directory (adjust this path if needed)
Set-Location "C:\Users\toshi\pico2-usb-audio-playground_VerFinal"

# Verify that CMake and Ninja are available
cmake --version
ninja --version

# Configure and build Pico (RP2040)
cmake -S . -B build-pico1 -G Ninja -DPICO_BOARD=pico
cmake --build build-pico1 --target Pico1

# Configure and build Pico 2 (RP2350)
cmake -S . -B build-pico2 -G Ninja -DPICO_BOARD=pico2
cmake --build build-pico2 --target Pico2
```

The UF2 files are `build-pico1\Pico12_UAC1_USB_Audio_DDC_Pico1.uf2` and `build-pico2\Pico12_UAC1_USB_Audio_DDC_Pico2.uf2`. Connect the target board in BOOTSEL mode and copy the matching UF2 file to it. If PowerShell cannot find `ninja`, add the folder containing `ninja.exe` to PATH and reopen PowerShell.

### Build RAM-execution versions

Use separate build directories and set `PICO_COPY_TO_RAM=ON`. The UF2 still boots from flash, then copies the program into SRAM at startup for execution.

```powershell
cmake -S . -B build-pico1-ram -G Ninja -DPICO_BOARD=pico -DPICO_COPY_TO_RAM=ON
cmake --build build-pico1-ram --target Pico1

cmake -S . -B build-pico2-ram -G Ninja -DPICO_BOARD=pico2 -DPICO_COPY_TO_RAM=ON
cmake --build build-pico2-ram --target Pico2
```

The RAM-execution UF2 files are `build-pico1-ram\Pico12_UAC1_USB_Audio_DDC_Pico1.uf2` and `build-pico2-ram\Pico12_UAC1_USB_Audio_DDC_Pico2.uf2`.

## CDC diagnostic log

Open the USB CDC serial port with a terminal such as Tera Term to see periodic `AUDIO` rows and stream-state events.

- `rate` / `bits`: active sample rate and bit depth
- `host`: measured PCM frame rate received from the host
- `rxp`: USB audio packets received per second
- `fb` / `tx`: current feedback rate and feedback transfers per second
- `clk`: actual system clock in kHz
- `ring`: ring-buffer level in frames
- `pct`: ring level as a percentage of the 2048-frame target; 100% is the target
- `under`: cumulative DMA underruns. It can increase after playback stops, so check whether it keeps increasing during steady playback
- `i2srate`, `dmaon`, `dmaoff`, `outstart`, `outstop`: counters for I²S rate application and output state

## Validation status

The firmware has been verified on physical Pico (RP2040) and Pico 2 (RP2350) boards with Windows 11. In addition to the standard XIP build, the `PICO_COPY_TO_RAM=ON` RAM-execution build has been started and verified on both boards. Supported format and sample-rate changes, extended playback, and pop-free playback during the extended test have been confirmed. Logs from the 176/192 MHz clock-switch profile show the expected clock for each sample-rate family. Behavior can vary by host and playback application, so validate on the intended setup.

The hardware results above predate the addition of the old-format ring. With the ring enabled, RAM-execution builds succeeded for both boards, and their ELF files place `main` in SRAM. The old-format ring uses about 54.6 KiB of static RAM. Hardware startup, extended playback, and frame loss during switches remain unverified for these builds.

## License and modifications

This project is distributed under the BSD 3-Clause License. 

BSD 3-Clause License

Original work:
Copyright (c) 2026, BesucherPrime

Modifications:
Copyright (c) 2026, Toshimiyu

Major changes include the migration from LUFA to TinyUSB, UAC1 support, Pico/Pico 2 support, 16/24-bit audio up to 96 kHz, PI buffer-level control, USB feedback control, PCM fades during rate changes, and I²S stream-state recovery.
