# Pico12_UAC1_USB_Audio_DDC

USB-to-I²S DDC for Pico (RP2040) and Pico 2 (RP2350). TinyUSB UAC1 (16/24-bit, 44.1–96kHz), Pico Audio Pack, PIO+DMA, PI buffer control, USB feedback, CDC diagnostics, and an 11-band spectrum display for Pico Display Pack 2.0.

USB Audio Class 1.0 DAC/DDC firmware for Pico Audio Pack. It receives PCM audio from a host using TinyUSB's USB Audio Class 1.0 (UAC1) support and outputs I²S through PIO and DMA. Playback diagnostics are available over a USB CDC serial port.

Based on the original implementation, this project adds a migration to TinyUSB, Pico 2 support, USB feedback and PI buffer-level control, sample-rate switching, and more.

[日本語版](readme.md)

## Use cases

- USB DAC with an I²S DAC such as the Pico Audio Pack
- USB-to-I²S audio output using a Pico or Pico 2
- A starting point for customizing or developing USB audio for the Pico Audio Pack

## Highlights

- TinyUSB-based USB Audio Class 1.0 for Pico and Pico 2
- 16-bit and packed 24-bit stereo PCM at up to 96 kHz
- Buffer-level control using USB feedback and a PI controller
- Sample-rate and bit-depth switching
- Fade-in at stream start, resume, and rate changes, and fade-out on DMA underrun
- USB CDC diagnostic log
- Left/right 11-band spectrum and independent peak meters on Pico Display Pack 2.0

## Supported hardware and audio formats

- Raspberry Pi Pico (RP2040) and Pico 2 (RP2350)
- USB Audio Class 1.0 (UAC1) with a USB CDC diagnostic port
- Stereo PCM: 16-bit and packed 24-bit
- Sample rates: 44.1, 48, 88.2, and 96 kHz
- I²S output: 32-bit slots per channel
- Pico Audio Pack pin assignment: DATA/GP9, BCLK/GP10, LRCLK/GP11
- LUFA is not used; USB device support is implemented with TinyUSB

## Spectrum and peak meters

Connect a Pico Display Pack 2.0 (320×240, ST7789) over SPI0. The TFT uses DC/GP16, CS/GP17, SCK/GP18, MOSI/GP19, and BL/GP20. GP6–GP8, used by the Pack's RGB LED, are turned off.

The display captures 1,024 samples per channel after playback gain and transition-ramp processing, then analyzes 11 bands from about 45 Hz to 22 kHz with fixed-point Goertzel filters. Wider bands divide the capture window into shorter segments and use the segment with the greatest power. Captures are taken about 25 times per second. The lowest bands around 90 Hz can overlap adjacent bands, especially at 88.2/96 kHz input. Horizontal peak meters track PCM peaks between captures and hold their white markers for about 300 ms.

The Goertzel centers are 63, 125, 250, 500 Hz, 1, 2, 4, 8, 12.5, 16, and 20 kHz, selected from ISO 266 preferred frequencies; 12.5 kHz is abbreviated as “12k” on screen. Bandwidth boundaries are based on the geometric means of adjacent center frequencies.

For each band, the greatest segment power is divided by the periodic Hann window's equivalent noise bandwidth (1.5 × sample rate ÷ segment length) and weighted by the A-weighting value at the center frequency. The resulting power density is converted to power in a 10 Hz reference bandwidth and displayed from −100 to 0 dBFS relative to a full-scale sine wave. Goertzel coefficients, display weights, and logarithmic thresholds for all supported sample rates are calculated at startup. The separate left/right peak meters display PCM peak level on an approximately −60 to 0 dBFS scale.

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

- For the first 7 seconds after boot, silence is sent to I²S while USB reception and feedback control continue. After the startup mute period, output starts with a fade-in once the playback buffer reaches its start threshold.
- PCM data is received from the TinyUSB OUT FIFO, converted to samples for 32-bit I²S slots, and queued in DMA buffers.
- The ring uses sixteen 256-frame DMA buffers, for a total capacity of 4096 frames.
- Playback starts at 40% fill (about 1638 frames). The PI controller targets 50% fill (2048 frames).
- Buffer level is regulated by a proportional-integral (PI) controller. USB feedback compensates for the clock difference between the host and device.
- Core 0 handles USB, PCM conversion, buffer-level control, and feedback. Core 1 handles I²S and DMA.
- During a sample-rate change, the old playback queue drains before the I²S clock changes. Incoming PCM at the new rate is held in a 4,096-stereo-frame ring while it waits for the clock change.
- When switching between 16-bit and 24-bit PCM, complete frames in the old USB format are recovered before the USB FIFO is cleared. A separate 6,984-stereo-frame ring can hold a full FIFO of 16-bit PCM when the ring is empty. Buffered PCM enters the playback queue ahead of later arrivals. If repeated switches fill this ring, some old-format frames still in the FIFO may be discarded.
- PCM fade-in is applied at stream start/resume and during rate changes. On a DMA underrun, the last PCM value is briefly faded to digital silence.

Signal path overview:

```text
USB host
   ↓
TinyUSB UAC1
   ↓
USB FIFO / PCM conversion
   ↓
DMA ring buffer ──(buffer level)──→ PI control ──(USB feedback)──→ USB host
   ↓
PIO I²S
   ↓
I²S DAC
```

## Build with PowerShell

The current VS Code `build` configuration produces the standard Pico 2 (XIP) build. The `build` folder is reserved for VS Code builds and is not used or deleted by the PowerShell procedure below. Board and RAM-execution settings are cached per CMake build directory.

This project uses Pico SDK 2.3.1, Toolchain 15_2_Rel1, CMake, and Ninja. The example below uses CMake 3.31.5 and Ninja 1.13.2 managed by the Pico VS Code extension. Adjust the paths in the script if your installed versions differ. Open PowerShell and change to the project root directory before running it.

Each build deletes and recreates only the selected build directory (`build-pico1`, `build-pico2`, `build-pico1-ram`, or `build-pico2-ram`) for a clean build. All files in that directory are deleted, so save any outputs you need elsewhere first. Other build directories are not removed.

```powershell
# Change to the project root directory (adjust this path if needed)
Set-Location -LiteralPath "C:\path\to\Pico12_UAC1_USB_Audio_DDC" -ErrorAction Stop

$projectRoot = (Get-Location).ProviderPath
$cmake = Join-Path $env:USERPROFILE '.pico-sdk\cmake\v3.31.5\bin\cmake.exe'
$ninja = Join-Path $env:USERPROFILE '.pico-sdk\ninja\v1.13.2\ninja.exe'

function Build-PicoFirmware {
    param(
        [Parameter(Mandatory)]
        [ValidateSet('pico', 'pico2')]
        [string]$Board,
        [switch]$CopyToRam
    )

    if ($Board -eq 'pico') {
        $target = 'Pico1'
        $buildName = 'build-pico1'
    } else {
        $target = 'Pico2'
        $buildName = 'build-pico2'
    }

    $ramOption = 'OFF'
    $variant = 'N'
    if ($CopyToRam) {
        $variant = 'R'
        $ramOption = 'ON'
        $buildName += '-ram'
    }

    foreach ($requiredFile in @($cmake, $ninja, (Join-Path $projectRoot 'CMakeLists.txt'))) {
        if (-not (Test-Path -LiteralPath $requiredFile -PathType Leaf)) {
            throw "Required file not found: $requiredFile"
        }
    }

    $root = (Resolve-Path -LiteralPath $projectRoot -ErrorAction Stop).ProviderPath
    $buildDir = Join-Path $root $buildName
    if (Test-Path -LiteralPath $buildDir) {
        $existing = Get-Item -LiteralPath $buildDir -Force -ErrorAction Stop
        if ($existing.FullName -ne $buildDir -or -not $existing.PSIsContainer -or
            ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Build directory cannot be safely removed: $buildDir"
        }
        Remove-Item -LiteralPath $buildDir -Recurse -Force -ErrorAction Stop
    }

    & $cmake -S $root -B $buildDir -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" "-DPICO_BOARD=$Board" "-DPICO_COPY_TO_RAM=$ramOption"
    if ($LASTEXITCODE -ne 0) {
        throw "CMake configuration failed: $buildName"
    }

    & $cmake --build $buildDir --target $target
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed: $buildName"
    }

    $uf2 = Join-Path $buildDir "Pico12_UAC1_USB_Audio_DDC_FFT_${target}_$variant.uf2"
    Get-Item -LiteralPath $uf2 -ErrorAction Stop | Select-Object FullName, Length
}

# Run only the builds you need
Build-PicoFirmware -Board pico
Build-PicoFirmware -Board pico2
Build-PicoFirmware -Board pico -CopyToRam
Build-PicoFirmware -Board pico2 -CopyToRam
```

### Generated UF2 files

The following UF2 files are generated by the build steps above. Connect the target board in BOOTSEL mode and copy the matching file to it.

| UF2 file | Board | Build type |
| --- | --- | --- |
| `build-pico1\Pico12_UAC1_USB_Audio_DDC_FFT_Pico1_N.uf2` | Raspberry Pi Pico (RP2040) | Standard (XIP) |
| `build-pico2\Pico12_UAC1_USB_Audio_DDC_FFT_Pico2_N.uf2` | Raspberry Pi Pico 2 (RP2350) | Standard (XIP) |
| `build-pico1-ram\Pico12_UAC1_USB_Audio_DDC_FFT_Pico1_R.uf2` | Raspberry Pi Pico (RP2040) | RAM execution |
| `build-pico2-ram\Pico12_UAC1_USB_Audio_DDC_FFT_Pico2_R.uf2` | Raspberry Pi Pico 2 (RP2350) | RAM execution |

RAM-execution UF2 files boot from flash, then copy the program into SRAM at startup for execution.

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

## Known issues

- The cause of audio dropouts has not been identified, and their resolution has not been confirmed.
- The number of frames lost during switches after adding the old-format ring has not been verified. Diagnostic logs alone cannot establish whether dropouts or pop noise were audible.

## Validation status

No pop noise was detected in the experimental setup or in the latest standard-build playback test at 96 kHz / 24-bit.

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

## USB VID / PID

The USB identifier is VID: `0x2E8A` / PID: `0xFEDD`. Formal PID allocation (registration) for this project has not been confirmed; these values are used provisionally. Before distribution, check [Raspberry Pi's PID allocation process](https://github.com/raspberrypi/usb-pid) and obtain the necessary allocation.
