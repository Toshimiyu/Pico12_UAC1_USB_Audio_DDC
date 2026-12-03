# Pico12_UAC1_USB_Audio_DDC

Pico（RP2040）/ Pico 2（RP2350）向けUSB→I²S DDC。TinyUSB UAC1（16/24bit・44.1〜96kHz）、Pico Audio Pack、PIO+DMA、PI水位制御、USB Feedback制御、CDC診断ログ対応。

Pico Audio Pack向けのUSB Audio Class 1.0 DAC/DDCファームウェアです。TinyUSBのUAC1でPCからPCM音声を受信し、PIOとDMAを使ってI²Sへ出力します。USB CDCシリアルポートから再生状態を診断できます。

オリジナル実装をベースに、TinyUSBへの移行、Pico 2対応、USBフィードバックとPI水位制御、サンプルレート切替などを実装しています。

[English version](README.en.md)

## 用途

- Pico Audio PackなどのI²S DACを接続したUSB DAC
- Pico／Pico 2を使ったUSBからI²Sへの音声出力
- Pico Audio Pack向けUSBオーディオの改造・開発ベース

## 主な特徴

- TinyUSBベースのUSB Audio Class 1.0、Pico／Pico 2対応
- 16bit／packed 24bitステレオPCM、最大96kHz対応
- USBフィードバックとPI制御によるバッファー水位制御
- サンプルレート・ビット深度の切替に対応
- ストリーム開始・再開・レート切替時のフェードインと、DMAアンダーラン時のフェードアウト
- USB CDC診断ログ
- Pico Display Pack 2.0に左右11バンドのスペクトラムと独立ピークメーターを表示

## 対応ハードウェアと形式

- Raspberry Pi Pico（RP2040）およびPico 2（RP2350）
- USB Audio Class 1.0（UAC1）、USB CDC診断ポート
- ステレオPCM：16bitおよびpacked 24bit
- サンプルレート：44.1、48、88.2、96kHz
- I²S出力：左右各32bitスロット
- Pico Audio Packのピン配置：DATA/GP9、BCLK/GP10、LRCLK/GP11
- LUFAは使用せず、USBデバイス機能はTinyUSBで実装

## スペクトラムとピークメーター

Pico Display Pack 2.0（320×240、ST7789）をSPI0に接続します。TFTの信号はDC/GP16、CS/GP17、SCK/GP18、MOSI/GP19、BL/GP20です。PackのRGB LED用GP6〜8は消灯します。

再生ゲインと遷移フェードを適用した後のPCMを左右各1,024サンプル取り込み、固定小数点Goertzelで約45 Hz〜22 kHzを11バンドに分けて表示します。広いバンドでは同じ取り込み窓を短い区間に分け、各バンドで最大の区間パワーを使います。取り込みは毎秒約25回で、90 Hz前後の低域は特に88.2／96 kHz入力で隣のバンドと重なります。横型メーターは取り込み間隔中のPCMピークも拾い、白いピークマーカーを約300 ms保持します。

Goertzelの解析中心には、ISO 266の公称周波数から選んだ63、125、250、500 Hz、1、2、4、8、12.5、16、20 kHzを使います。画面では12.5 kHzを「12k」と略記します。Goertzelの帯域幅は隣接する中心周波数の幾何平均を目安に決めています。

スペクトラムの各バンドでは、最大区間パワーをHann窓の等価雑音帯域幅（1.5 × サンプルレート ÷ 区間長）で割り、中心周波数でのA特性を掛けます。各解析フレームのパワー密度を10 Hz幅相当のパワーに換算し、フルスケール正弦波のパワーを基準に−100〜0 dBFSで表示します。起動時に全対応サンプルレートのGoertzel係数、帯域幅とA特性を合わせた表示係数、対数目盛りのしきい値を計算します。左右のピークメーターはPCMピークから約−60〜0 dBFSの範囲で表示します。

スペクトラムのバーと白いピーク線は、同じ最大区間パワーを参照します。ピーク線は検出時刻から約300 ms保持した後、バーの高さまで徐々に下げます。

## 対応OSとテスト環境

- Windows 11：26H2で動作確認済み。Foobar2000のWASAPIモードでは、音源とWindowsのサンプルレートを合わせてから再生してください。確認したASIO4ALL 2.22では、サンプルレートが異なっていても再生できました。
- Android：UAC1に対応。Onkyo HF Playerで、Android標準ドライバー経由とHF Player USBドライバーの両方を実機確認済みです。

テスト環境：

| 項目 | 環境 |
| --- | --- |
| ハードウェア | Raspberry Pi Pico 2（RP2350）、Pico Audio Pack（PCM5100A）、Sony XQ-ES44 |
| Windows | Windows 11 26H2、Foobar2000 v2.26.1（x64）、ASIO4ALL 2.22 |
| Android | Android 16、Onkyo HF Player v2.15.2 |

推奨ビルド環境はPico SDK v2.3.1、Toolchain 15_2_Rel1です。

## クロック設定

サンプルレート系統ごとにクロックを設定します。

| ボード | 44.1／88.2kHz系 | 48／96kHz系 | コア電圧設定 |
| --- | ---: | ---: | --- |
| Pico（RP2040） | 176MHz | 192MHz | 1.15V |
| Pico 2（RP2350） | 330MHz | 360MHz | 1.25V |

レート切替時はI²S PIOの分周比も更新します。Pico 2のビルドでは既存ハードウェア設定に合わせ、フラッシュのSPIクロック分周比を3にしています。

## 音声処理と水位制御

- ファームウェア起動から7秒間はI²Sに無音PCMを送ります。その間もUSB受信とフィードバック制御は動作します。起動時ミュート終了後、再生バッファーが開始水位に達して出力が始まる際にフェードインします。
- USB OUTのPCMをTinyUSBのFIFOから受け取り、32bit I²Sスロット用サンプルに変換してDMAバッファーへ渡します。
- 256フレームのDMAバッファーを16個使い、リング容量は4096フレームです。
- 再生開始水位はリング容量の40%（約1638フレーム）、PI制御の目標水位は50%（2048フレーム）です。
- 水位制御はPI（比例・積分）制御です。フィードバックでホストとデバイスのクロック差を補正します。
- Core 0がUSB、PCM変換、バッファー水位とフィードバックを処理し、Core 1がI²SとDMAを処理します。
- サンプルレート切替では、旧レートの再生キューを送り終えてからI²Sクロックを変更します。切替待ちの新レートPCMは、4,096ステレオフレームのリングに退避します。
- 16／24 bitの切替では、USB FIFOをクリアする前に、旧形式の完全なフレームを別のリングに回収します。このリングは6,984ステレオフレーム分あり、空の状態なら16 bit PCMで満杯のUSB FIFOを収容できます。退避したPCMは、後から届いたPCMより先に再生キューへ移します。連続切替などで退避領域が埋まると、FIFOに残った旧形式のフレームが破棄される場合があります。
- ストリーム開始・再開・レート切替時はPCMにフェードインを適用します。DMAアンダーラン時は直前のPCM値から短くフェードアウトして無音へ移ります。

信号経路の概要：

```text
USBホスト
   ↓
TinyUSB UAC1
   ↓
USB FIFO / PCM変換
   ↓
DMAリングバッファー ──(水位)──→ PI制御 ──(USBフィードバック)──→ USBホスト
   ↓
PIO I²S
   ↓
I²S DAC
```

## ビルド（PowerShell）

現在のVS Codeの `build` 設定では、ビルドするとPico 2の通常版（XIP）が生成されます。`build` フォルダーはVS Codeからのビルド用で、以下のPowerShell手順では使用・削除しません。ボードやRAM実行の設定はCMakeのビルドディレクトリごとに保持されます。

Pico SDK 2.3.1、Toolchain 15_2_Rel1、CMake、Ninjaを使用します。以下はPico VS Code拡張機能が管理するCMake 3.31.5とNinja 1.13.2を使う例です。異なるバージョンを使用する場合は、スクリプト内のパスを調整してください。PowerShellでプロジェクトのルートフォルダーへ移動してから実行します。

この手順は、ビルドのたびに対象のビルドフォルダー（`build-pico1`、`build-pico2`、`build-pico1-ram`、または`build-pico2-ram`）を削除してから再作成するクリーンビルドです。フォルダー内のファイルはすべて削除されるため、必要な生成物は事前に別の場所へ保存してください。他のビルドフォルダーは削除しません。

```powershell
# プロジェクトのルートフォルダーへ移動（実際の保存先に合わせてください）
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
            throw "必要なファイルが見つかりません。 $requiredFile"
        }
    }

    $root = (Resolve-Path -LiteralPath $projectRoot -ErrorAction Stop).ProviderPath
    $buildDir = Join-Path $root $buildName
    if (Test-Path -LiteralPath $buildDir) {
        $existing = Get-Item -LiteralPath $buildDir -Force -ErrorAction Stop
        if ($existing.FullName -ne $buildDir -or -not $existing.PSIsContainer -or
            ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "ビルドフォルダーを安全に削除できません。 $buildDir"
        }
        Remove-Item -LiteralPath $buildDir -Recurse -Force -ErrorAction Stop
    }

    & $cmake -S $root -B $buildDir -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" "-DPICO_BOARD=$Board" "-DPICO_COPY_TO_RAM=$ramOption"
    if ($LASTEXITCODE -ne 0) {
        throw "CMakeの構成に失敗しました。 $buildName"
    }

    & $cmake --build $buildDir --target $target
    if ($LASTEXITCODE -ne 0) {
        throw "ビルドに失敗しました。 $buildName"
    }

    $uf2 = Join-Path $buildDir "Pico12_UAC1_USB_Audio_DDC_FFT_${target}_$variant.uf2"
    Get-Item -LiteralPath $uf2 -ErrorAction Stop | Select-Object FullName, Length
}

# 必要なビルドだけ実行
Build-PicoFirmware -Board pico
Build-PicoFirmware -Board pico2
Build-PicoFirmware -Board pico -CopyToRam
Build-PicoFirmware -Board pico2 -CopyToRam
```

### 生成されるUF2ファイル

以下は上記のビルド手順で生成されるUF2ファイルです。対象ボードをBOOTSELモードで接続し、対応するファイルをコピーしてください。

| UF2ファイル | ボード | ビルド形式 |
| --- | --- | --- |
| `build-pico1\Pico12_UAC1_USB_Audio_DDC_FFT_Pico1_N.uf2` | Raspberry Pi Pico（RP2040） | 通常版（XIP） |
| `build-pico2\Pico12_UAC1_USB_Audio_DDC_FFT_Pico2_N.uf2` | Raspberry Pi Pico 2（RP2350） | 通常版（XIP） |
| `build-pico1-ram\Pico12_UAC1_USB_Audio_DDC_FFT_Pico1_R.uf2` | Raspberry Pi Pico（RP2040） | RAM実行版 |
| `build-pico2-ram\Pico12_UAC1_USB_Audio_DDC_FFT_Pico2_R.uf2` | Raspberry Pi Pico 2（RP2350） | RAM実行版 |

RAM実行版UF2はフラッシュから起動し、起動時にプログラムをSRAMへコピーして実行します。

## CDC診断ログ

Tera TermなどでUSB CDCポートを開くと、`AUDIO`行と状態遷移イベントが出力されます。

- `rate` / `bits`：現在のサンプルレートとビット深度
- `host`：ホストから受信したPCMフレームの実測レート
- `rxp`：USB音声パケット受信数/秒
- `fb` / `tx`：現在のフィードバックレートと送信数/秒
- `clk`：実際のシステムクロック（kHz）
- `ring`：リングバッファーの水位（フレーム）
- `pct`：目標水位2048フレームに対する割合。100%が目標水位です
- `under`：DMAアンダーラン累積数。再生停止後は増える場合があるため、再生中に増え続けるかを確認してください
- `i2srate`、`dmaon`、`dmaoff`、`outstart`、`outstop`：I²Sレート適用および出力状態のカウンター

## 既知の問題

- 音切れの原因は特定できておらず、解消したことも確認できていません。
- 旧形式用リング追加後の切替時に欠落したフレーム数は未確認です。診断ログだけでは、音切れやポップノイズが聴感上発生したかは判定できません。

## 動作確認状況

実験環境での動作確認ではポップノイズは検出されていません。通常版の96kHz／24bit再生試験でもポップ音は確認されませんでした。

以下の実機結果は、すべて**旧形式用リングの追加前**にWindows 11で確認したものです。

| 項目 | 状態 |
| --- | --- |
| Pico（RP2040）／Pico 2（RP2350） | 両ボードで確認済み |
| 通常のXIP版／RAM実行版 | 両ボードで起動・動作確認済み |
| 44.1／48／88.2／96kHz、16bit／24bit | 対応レート・ビット深度の切替を確認済み |
| 長時間再生 | 確認済み。再生中にポップノイズは検出されず |
| 176／192MHzのクロック切替 | 各レート系統に対応する値をログで確認済み |

旧形式用リング追加後のRAM実行版について、両ボードの実機ログを確認しています。

| 項目 | 状態 |
| --- | --- |
| RAM実行版のビルド | 両ボードで成功。ELFで `main` のSRAM配置を確認済み |
| Pico（RP2040） | 44.1／48／88.2／96kHz、16bit／24bitの切替を記録 |
| Pico 2（RP2350） | 96kHz／24bitで約4分49秒の連続区間を記録 |
| 切替時の欠落フレーム数 | 未確認 |

ログでは切替前後や受信停止時にアンダーラン数の増加が見られます。ログだけでは音切れやポップノイズの有無は判定できません。旧形式用リングは約54.6 KiBの静的RAMを使います。ホストや再生ソフトによる動作差は、環境ごとに確認してください。

## ライセンスと改修履歴

本プロジェクトはBSD 3-Clause Licenseに基づきます。

BSD 3-Clause License

Original work:
Copyright (c) 2026, BesucherPrime

Modifications:
Copyright (c) 2026, Toshimiyu

主な改修：LUFAからTinyUSBへの移行、UAC1化、Pico/Pico 2対応、16/24bitと最大96kHz対応、PI水位制御、フィードバック制御、レート切替時のPCMフェードおよびI²S状態回復。

## USB VID / PID

USB識別子は VID: `0x2E8A` / PID: `0xFEDD` です。本プロジェクト向けの正式なPID割り当て（登録）は確認されておらず、暫定的に使用しています。配布前に[Raspberry PiのPID割り当て](https://github.com/raspberrypi/usb-pid)を確認し、必要な割り当てを取得してください。
