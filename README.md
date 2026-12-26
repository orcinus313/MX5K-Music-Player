# MX5K Music Player

日本語 | [English](README.en.md)

MX5K Music Player (FLAK ATTACK) は携帯ゲーム機で使う、ローカルの音楽プレーヤーです。PortMasterのアプリとして、ROCKNIX系のOSとplumOS、ZyperOS（GKD Pixel2）、KNULLIとMustardOS（TrimUI Brick）で動きます。Wi-Fiに接続できる機種では、PCやスマホのブラウザーから曲を転送することもできます。ネットワークを使うのは、その画面が表示されている間だけです。

**注意：ファイルにタグをしっかりと入力している人向けです。**

## 2つの版

| 版 | フォルダ | 内容 |
|---|---|---|
| MX5K Player | [`mx5kplayer/`](mx5kplayer) | どの機種・OSでも同じように動くことを目指して作り直した版。音はOS標準の出力（SDL2）だけを使います。PortMasterへの申請を準備しています |
| 全機能版 | [`portmaster/`](portmaster) | 曲ごとのサンプリングレートでの出力や、USB DACへの出力ができる版 |

MX5K Playerには、4種類の配色（標準、黒と赤、さくら、青）、APEの再生、画面の保存（SELECT + R1）があります。下の「できること」と「動作確認」の表は、全機能版のものです。

## できること

- アルバム、アーティスト、ジャンル、フォルダ、全曲、お気に入りからの選曲。アルバムやフォルダで選んだ曲からは、最後まで続けて再生します。
- ファイル、タグ、ReplayGainの値、アーティストのアルバム一覧を見られる「曲の情報」（X）と、曲のファイルの削除（X長押し）
- 画面キーボードでの検索（曲名、アーティスト、アルバム、フォルダ、ファイル名）
- FLAC、MP3、AAC/M4A、ALAC、Ogg Vorbis、Opus、WAV、AIFFの再生（再生エンジンはMusic Player Daemon）
- 音楽フォルダを、設定画面で本体のフォルダから選択
- 日本語と英語の画面表示。A/BとX/Yボタンの入れ替え
- 640×480などの小さい画面では、文字の大きい配置に自動で切り替え
- 画面だけの消灯（SELECT長押し）と、操作しないときの自動消灯
- ヘッドホンやUSB DACを抜いたときの一時停止。スピーカーとヘッドホンで別々の音量
- plumOSでは、1.8 dB刻み30段階のソフトボリュームと、本体のシステムボリュームを切り替え

## 使い方

入れ方と操作は、利用者向けの説明書にまとめています。

- MX5K Player: [Manual (English)](mx5kplayer/port/README.md)
- 全機能版: [説明書（日本語）](portmaster/port/README.md)、[Manual (English)](portmaster/port/README.en.md)

## 動作確認

MX5K Playerは、GKD Pixel2（plumOS、ZyperOS）、TrimUI Brick（MustardOS、KNULLI）、MANGMI AIR X（ROCKNIX）、Powkiddy X55（ROCKNIX）の実機で確認しています。記録は [mx5kplayer/device-test.md](mx5kplayer/device-test.md) にあります。

全機能版の状況は次のとおりです。

| 機種・OS | 状況 |
|---|---|
| GKD PIXEL 2（640×480）・plumOS 0.1.5 | 実機で確認済み（USB DACは、OSが対応していないため使えません） |
| GKD PIXEL 2・iUX ROCKNIX | 表示とボタン、画面の消灯を実機で確認 |
| GKD PIXEL 2・ZyperOS | 実機で再生、曲ごとのサンプリングレート、音量ボタン、ヘッドホンを抜いたときの一時停止、画面の消灯、終了を確認（再生画面の音量表示は「-」になります） |
| TrimUI Brick（1024×768）・KNULLI Scarab | 実機で再生、曲ごとのサンプリングレート、ボタン、消灯、スリープからの復帰、ヘッドホンを抜いたときの一時停止、終了を確認 |
| MANGMI AIR X・ROCKNIX | 実機で再生、ボタン、音量ボタン、16:9の画面、ヘッドホンを抜いたときの一時停止、消灯、終了を確認（出力はOSの制約で48 kHz固定） |
| Powkiddy X55・ROCKNIX | 実機で再生（1時間の連続再生を含む）、Wi-Fi転送、消灯（SELECTの長押しとタイマー）、スリープ、ヘッドホンの抜き差し、終了を確認 |
| TrimUI Brick・MustardOS | 実機で再生、音楽フォルダの切り替え、ボタン、ヘッドホンの抜き差しと、つないだままの起動、スリープからの復帰（自動ですぐ再開）、「曲の情報」、ファイルの削除を確認。消灯は使えない |
| GKD 350H Ultra | 実機では未確認 |

全機能版の詳しい記録は [portmaster/README.md](portmaster/README.md#検証の範囲) にあります。

## ビルド

MX5K Playerは、DockerとFFmpegのソースがあればビルドできます。手順は[説明書の「Compile」](mx5kplayer/port/README.md#compile)にあります。

全機能版の配布ZIPは、Docker上のUbuntu 22.04でarm64向けにクロスビルドして作ります。手順、パッチの一覧、試験の方法は [portmaster/README.md](portmaster/README.md) にあります。今の手順は、開発者の手元にあるソース一式とフォントの置き場所を前提にしています。

## リポジトリの構成

| パス | 内容 |
|---|---|
| `mx5kplayer/` | MX5K Playerの一式。ソース（SDL2、C++17）、起動スクリプト、ビルド、試験、説明書 |
| `apps/gkd-dap-ui` | 全機能版の画面（SDL2、C++17） |
| `portmaster/` | 全機能版の一式。起動スクリプト、パッチ、ビルド、試験、説明書 |
| `br2-external/`、`scripts/`、`docs/` | 以前に試していた、専用のmicroSD起動イメージ（Buildroot）。概要は [docs/buildroot-phase4a.md](docs/buildroot-phase4a.md) |

## AIの使用について

このアプリの開発にはAIアシスタント（Claude Codeなど）を使っています。プログラム、起動スクリプト、MPDへのパッチ、自動テスト、説明書は、作者の指示でAIが書いたものです。何を作るかの判断と実機での確認は、作者が行っています。動作を確認した機種は「動作確認」のとおりで、ほかの機種では確認していません。

## ライセンス

このリポジトリは [MITライセンス](LICENSE) です。ただし、ほかのソフトウェアへのパッチは、そのソフトウェアのライセンスに従います（`portmaster/patches/mpd/` はGPL-2.0-or-later、`br2-external/package/gkd-rsgain/` のパッチはBSD-2-Clause）。ファイルの先頭にライセンスを書いたものは、その記載に従います。

MX5K PlayerのZIPに含むソフトウェアは、FFmpeg（LGPL-2.1-or-later）とNoto Sans CJK JP（OFL-1.1）です。

全機能版のZIPに含むソフトウェアは、Music Player Daemon（GPL-2.0-or-later）、FFmpeg（LGPL-2.1-or-later）、FLAC、libogg、libvorbis、libmpdclient（BSD）、fmt（MIT）、Noto Sans CJK JP（OFL-1.1）です。使っている版とURLは [portmaster/sources.tsv](portmaster/sources.tsv) にあります。
