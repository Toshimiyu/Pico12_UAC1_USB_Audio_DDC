# Pico12_UAC1_USB_Audio_DDC

USB-to-I²S DDC for Pico (RP2040) and Pico 2 (RP2350). TinyUSB UAC1 (16/24-bit, 44.1–96kHz), Pico Audio Pack, PIO+DMA, PI buffer control, USB feedback and CDC diagnostics.

USB Audio Class 1.0 DAC/DDC firmware for Pico Audio Pack. It receives PCM audio from a host using TinyUSB's USB Audio Class 1.0 (UAC1) support and outputs I²S through PIO and DMA. Playback diagnostics are available over a USB CDC serial port.

Based on the original implementation, this project adds a migration to TinyUSB, Pico 2 support, USB feedback and PI buffer-level control, sample-rate switching, and more.

[日本語版](readme.md)

## Highlights

- TinyUSB-based USB Audio Class 1.0 for Pico and Pico 2
- 16-bit and packed 24-bit stereo PCM at up to 96 kHz
- Buffer-level control using USB feedback and a PI controller
- Sample-rate and bit-depth switching
- Fade-in at stream start, resume, and rate changes, and fade-out on DMA underrun
- USB CDC diagnostic log

## Supported hardware and audio formats

- Raspberry Pi Pico (RP2040) and Pico 2 (RP2350)
- USB Audio Class 1.0 (UAC1) with a USB CDC diagnostic port
- Stereo PCM: 16-bit and packed 24-bit
- Sample rates: 44.1, 48, 88.2, and 96 kHz
- I²S output: 32-bit slots per channel
- Pico Audio Pack pin assignment: DATA/GP9, BCLK/GP10, LRCLK/GP11
- LUFA is not used; USB device support is implemented with TinyUSB

## Supported operating systems and test environment

- Windows 11: verified on 26H2. When using Foobar2000 in WASAPI mode, match the source sample rate to the Windows sample rate before playback. In the ASIO4ALL 2.22 test, playback also worked with different sample rates.
- Android: UAC1 support. Onkyo HF Player was verified on hardware using both the standard Android driver and the HF Player USB driver.

Test environment:

| Item | Environment |
| --- | --- |
| Hardware | Raspberry Pi Pico 2 (RP2350), Pico Audio Pack (PCM5100A), Sony XQ-ES44 |
| Windows | Windows 11 26H2, Foobar2000 v2.26.1 (x64), ASIO4ALL 2.22 |
| Android | Android 16, Onkyo HF Player v2.15.2 |

The recommended build environment is Pico SDK v2.3.1 with Toolchain 15_2_Rel1.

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

The current VS Code `build` configuration produces the standard Pico 2 (XIP) build. Board and RAM-execution settings are cached per CMake build directory, so check the output if you change the configuration.

This project uses Pico SDK 2.3.1, CMake, and Ninja. Open PowerShell, change to the project root directory, and use a separate build directory for each board.

```powershell
# Change to the project directory (adjust this path if needed)
Set-Location "C:\path\to\Pico12_UAC1_USB_Audio_DDC"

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

The UF2 files are `build-pico1\Pico12_UAC1_USB_Audio_DDC_Pico1_N.uf2` and `build-pico2\Pico12_UAC1_USB_Audio_DDC_Pico2_N.uf2`. Connect the target board in BOOTSEL mode and copy the matching UF2 file to it. If PowerShell cannot find `ninja`, add the folder containing `ninja.exe` to PATH and reopen PowerShell.

### Build RAM-execution versions

In PowerShell, change to the project root and build with `PICO_COPY_TO_RAM=ON`. Adjust the directory below to match your checkout. The build output goes into the directory specified by `-B`, separate from VS Code's `build` directory.

Pico (RP2040):

```powershell
Set-Location "C:\path\to\Pico12_UAC1_USB_Audio_DDC"
cmake -S . -B build-pico1-ram -G Ninja -DPICO_BOARD=pico -DPICO_COPY_TO_RAM=ON
cmake --build build-pico1-ram --target Pico1
```

Pico 2 (RP2350):

```powershell
Set-Location "C:\path\to\Pico12_UAC1_USB_Audio_DDC"
cmake -S . -B build-pico2-ram -G Ninja -DPICO_BOARD=pico2 -DPICO_COPY_TO_RAM=ON
cmake --build build-pico2-ram --target Pico2
```

| Board | RAM-execution UF2 within the project |
| --- | --- |
| Pico | `build-pico1-ram\Pico12_UAC1_USB_Audio_DDC_Pico1_R.uf2` |
| Pico 2 | `build-pico2-ram\Pico12_UAC1_USB_Audio_DDC_Pico2_R.uf2` |

Connect the target board in BOOTSEL mode and copy its RAM-execution UF2 file. The UF2 boots from flash, then copies the program into SRAM at startup for execution.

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

The cause of audio dropouts has not yet been identified. Potential causes in the code have been addressed, and no pop noise was detected during testing in the experimental setup. No pop noise was observed in the latest standard-build playback test at 96 kHz / 24-bit either, but this does not establish that the dropouts have been resolved.

The following hardware results were obtained with Windows 11 **before the old-format ring was added**.

| Item | Status |
| --- | --- |
| Pico (RP2040) / Pico 2 (RP2350) | Verified on both boards |
| Standard XIP / RAM-execution builds | Startup and operation verified on both boards |
| 44.1 / 48 / 88.2 / 96 kHz, 16-bit / 24-bit | Switching between supported rates and bit depths verified |
| Extended playback | Verified; no pop noise detected during playback |
| 176 / 192 MHz clock switching | Expected clock for each sample-rate family confirmed in logs |

Hardware logs were checked for RAM-execution builds on both boards after adding the old-format ring:

| Item | Status |
| --- | --- |
| RAM-execution builds | Succeeded for both boards; ELF files confirm `main` is in SRAM |
| Pico (RP2040) | Switches recorded for 44.1 / 48 / 88.2 / 96 kHz and 16-bit / 24-bit |
| Pico 2 (RP2350) | A continuous segment of about 4 minutes 49 seconds recorded at 96 kHz / 24-bit |
| Number of frames lost during switches | Not yet verified |

The logs show underrun counts increasing around switches and when reception stops. Logs alone cannot establish whether dropouts or pop noise were audible. The old-format ring uses about 54.6 KiB of static RAM. Behavior can vary by host and playback application, so validate on the intended setup.

## License and modifications

This project is distributed under the BSD 3-Clause License. 

BSD 3-Clause License

Original work:
Copyright (c) 2026, BesucherPrime

Modifications:
Copyright (c) 2026, Toshimiyu

Major changes include the migration from LUFA to TinyUSB, UAC1 support, Pico/Pico 2 support, 16/24-bit audio up to 96 kHz, PI buffer-level control, USB feedback control, PCM fades during rate changes, and I²S stream-state recovery.
