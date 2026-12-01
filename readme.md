# Pico12_UAC1_USB_Audio_DDC

Pico（RP2040）/ Pico 2（RP2350）向けUSB→I²S DDC。TinyUSB UAC1（16/24bit・44.1〜96kHz）、Pico Audio Pack、PIO+DMA、PI水位制御、USB Feedback制御、CDC診断ログ対応。

Pico Audio Pack向けのUSB Audio Class 1.0 DAC/DDCファームウェアです。TinyUSBのUAC1でPCからPCM音声を受信し、PIOとDMAを使ってI²Sへ出力します。USB CDCシリアルポートから再生状態を診断できます。

オリジナル実装をベースに、TinyUSBへの移行、Pico 2対応、USBフィードバックとPI水位制御、サンプルレート切替などを実装しています。

[English version](README.en.md)

## 主な特徴

- TinyUSBベースのUSB Audio Class 1.0、Pico／Pico 2対応
- 16bit／packed 24bitステレオPCM、最大96kHz対応
- USBフィードバックとPI制御によるバッファー水位制御
- サンプルレート・ビット深度の切替に対応
- ストリーム開始・再開・レート切替時のフェードインと、DMAアンダーラン時のフェードアウト
- USB CDC診断ログ

## 対応ハードウェアと形式

- Raspberry Pi Pico（RP2040）およびPico 2（RP2350）
- USB Audio Class 1.0（UAC1）、USB CDC診断ポート
- ステレオPCM：16bitおよびpacked 24bit
- サンプルレート：44.1、48、88.2、96kHz
- I²S出力：左右各32bitスロット
- Pico Audio Packのピン配置：DATA/GP9、BCLK/GP10、LRCLK/GP11
- LUFAは使用せず、USBデバイス機能はTinyUSBで実装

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

- USB OUTのPCMをTinyUSBのFIFOから受け取り、32bit I²Sスロット用サンプルに変換してDMAバッファーへ渡します。
- 256フレームのDMAバッファーを16個使い、リング容量は4096フレームです。
- 再生開始水位はリング容量の40%（約1638フレーム）、PI制御の目標水位は50%（2048フレーム）です。
- 水位制御はPI（比例・積分）制御です。フィードバックでホストとデバイスのクロック差を補正します。
- Core 0がUSB、PCM変換、バッファー水位とフィードバックを処理し、Core 1がI²SとDMAを処理します。
- サンプルレート切替では、旧レートの再生キューを送り終えてからI²Sクロックを変更します。切替待ちの新レートPCMは、4,096ステレオフレームのリングに退避します。
- 16／24 bitの切替では、USB FIFOをクリアする前に、旧形式の完全なフレームを別のリングに回収します。このリングは6,984ステレオフレーム分あり、空の状態なら16 bit PCMで満杯のUSB FIFOを収容できます。退避したPCMは、後から届いたPCMより先に再生キューへ移します。連続切替などで退避領域が埋まると、FIFOに残った旧形式のフレームが破棄される場合があります。
- ストリーム開始・再開・レート切替時はPCMにフェードインを適用します。DMAアンダーラン時は直前のPCM値から短くフェードアウトして無音へ移ります。

## ビルド（PowerShell）

現在のVS Codeの `build` 設定では、ビルドするとPico 2の通常版（XIP）が生成されます。ボードやRAM実行の設定はCMakeのビルドディレクトリごとに保持されるため、設定を変更した場合は生成物を確認してください。

Pico SDK 2.3.1、CMake、Ninjaを使用します。PowerShellを開き、プロジェクトのルートフォルダーへ移動してから実行してください。PicoとPico 2は別々のビルドディレクトリにします。

```powershell
# プロジェクトのフォルダーへ移動（実際の保存先に合わせてください）
Set-Location "C:\path\to\Pico12_UAC1_USB_Audio_DDC"

# CMakeとNinjaが認識されることを確認
cmake --version
ninja --version

# Pico（RP2040）を構成してビルド
cmake -S . -B build-pico1 -G Ninja -DPICO_BOARD=pico
cmake --build build-pico1 --target Pico1

# Pico 2（RP2350）を構成してビルド
cmake -S . -B build-pico2 -G Ninja -DPICO_BOARD=pico2
cmake --build build-pico2 --target Pico2
```

生成されるUF2は `build-pico1\Pico12_UAC1_USB_Audio_DDC_Pico1_N.uf2` と `build-pico2\Pico12_UAC1_USB_Audio_DDC_Pico2_N.uf2` です。対象ボードをBOOTSELモードで接続し、対応するUF2をコピーしてください。`ninja` が認識されない場合は、Ninjaの実行ファイルがあるフォルダーをPATHへ追加してからPowerShellを開き直してください。

### RAM実行版をビルドする場合

PowerShellでプロジェクトのルートフォルダーに移動し、`PICO_COPY_TO_RAM=ON`を指定してビルドします。以下の移動先は実際の保存先に合わせて変更してください。`-B`で指定したフォルダーにビルド結果が生成されるため、VS Codeの `build` フォルダーとは別になります。

Pico（RP2040）：

```powershell
Set-Location "C:\path\to\Pico12_UAC1_USB_Audio_DDC"
cmake -S . -B build-pico1-ram -G Ninja -DPICO_BOARD=pico -DPICO_COPY_TO_RAM=ON
cmake --build build-pico1-ram --target Pico1
```

Pico 2（RP2350）：

```powershell
Set-Location "C:\path\to\Pico12_UAC1_USB_Audio_DDC"
cmake -S . -B build-pico2-ram -G Ninja -DPICO_BOARD=pico2 -DPICO_COPY_TO_RAM=ON
cmake --build build-pico2-ram --target Pico2
```

| ボード | プロジェクト内のRAM実行版UF2 |
| --- | --- |
| Pico | `build-pico1-ram\Pico12_UAC1_USB_Audio_DDC_Pico1_R.uf2` |
| Pico 2 | `build-pico2-ram\Pico12_UAC1_USB_Audio_DDC_Pico2_R.uf2` |

対象ボードのRAM実行版UF2をBOOTSELモードでコピーしてください。UF2はフラッシュから起動し、起動時にプログラムをSRAMへコピーして実行します。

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

## 動作確認状況

音切れの原因は現時点では特定できていません。コード上で原因となり得る箇所には対策を実施し、実験環境での動作確認ではポップノイズは検出されていません。今回の通常版96kHz／24bit再生試験でもポップ音は確認されませんでしたが、音切れの解消を確認したものではありません。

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
