# MX5K Music Player

日本語 | [English](README.en.md)

MX5K Music Player (FLAK ATTACK) は携帯ゲーム機で使う、ローカルの音楽プレーヤーです。PortMasterのアプリとして、ROCKNIX系のOSとplumOS、ZyperOS（GKD Pixel2）、KNULLIとMustardOS（TrimUI Brick）で動きます。Wi-Fiに接続できる機種では、PCやスマホのブラウザーから曲を転送することもできます。ネットワークを使うのは、その画面が表示されている間だけです。

**注意：ファイルにタグをしっかりと入力している人向けです。**

どの機種・OSでも同じように動くことを目指し、音はOS標準の出力（SDL2）だけを使います。PortMasterへの申請を準備しています。

iBasso DX150用の版は、別のリポジトリ [MX5K-DX150](https://github.com/orcinus313/MX5K-DX150) にあります。

## できること

- アルバム、アーティスト、ジャンル、フォルダ、全曲、お気に入りからの選曲
- ファイル、タグ、ReplayGainの値、アーティストのアルバム一覧を見られる「曲の情報」（X）と、曲のファイルの削除（X長押し）
- 画面キーボードでの検索と、プレイリスト
- FLAC、MP3、AAC/M4A、ALAC、Ogg Vorbis、Opus、WAV、AIFF、APEの再生
- タグのReplayGainによる音量の調整（曲のファイルには書き込みません）
- 音楽フォルダを、設定画面で本体のフォルダから選択
- 日本語と英語の画面表示、4種類の配色（標準、黒と赤、さくら、青）、A/BとX/Yボタンの入れ替え
- 640×480から1920×1080までの画面
- 画面だけの消灯（SELECT長押し）と、操作しないときの自動消灯
- ヘッドホンを抜いたときの一時停止（OSが抜き差しを伝える場合）。スピーカーとヘッドホンで別々の音量補正
- 画面の保存（SELECT + R1）

## 使い方

入れ方と操作は、利用者向けの説明書にまとめています。

- [Manual (English)](mx5kplayer/port/README.md)

## 動作確認

GKD Pixel2（plumOS、ZyperOS）、TrimUI Brick（MustardOS、KNULLI）、MANGMI AIR X（ROCKNIX）、Powkiddy X55（ROCKNIX）の実機で確認しています。記録は [mx5kplayer/device-test.md](mx5kplayer/device-test.md) にあります。

## ビルド

DockerとFFmpegのソースがあればビルドできます。手順は[説明書の「Compile」](mx5kplayer/port/README.md#compile)にあります。

## リポジトリの構成

| パス | 内容 |
|---|---|
| `mx5kplayer/` | MX5K Playerの一式。ソース（SDL2、C++17）、起動スクリプト、ビルド、試験、説明書 |
| `os/` | MX5K OS。GKD 350H Ultraを音楽プレーヤーにする、専用のシステム |
| `apps/`、`br2-external/`、`scripts/`、`docs/` | 以前に試していた、専用のmicroSD起動イメージ（Buildroot）とその画面。概要は [docs/buildroot-phase4a.md](docs/buildroot-phase4a.md) |

## AIの使用について

このアプリの開発にはAIアシスタント（Claude Codeなど）を使っています。プログラム、起動スクリプト、自動テスト、説明書は、作者の指示でAIが書いたものです。何を作るかの判断と実機での確認は、作者が行っています。動作を確認した機種は「動作確認」のとおりで、ほかの機種では確認していません。

## ライセンス

このリポジトリは [MITライセンス](LICENSE) です。ただし、ほかのソフトウェアへのパッチは、そのソフトウェアのライセンスに従います（`br2-external/package/gkd-rsgain/` のパッチはBSD-2-Clauseなど）。ファイルの先頭にライセンスを書いたものは、その記載に従います。

MX5K PlayerのZIPに含むソフトウェアは、FFmpeg（LGPL-2.1-or-later）とNoto Sans CJK JP（OFL-1.1）です。
