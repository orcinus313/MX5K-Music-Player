# Phase 4C　AArch64音楽プレーヤー統合

## 構成

- Buildroot 2026.08.2、Linux 6.18.65、固定版Bootlin AArch64 musl 2025.08-1。既存Phase 3C-7 UIは読み取り専用のソース入力で、v37のSYSTEMや共有ライブラリを使わない。libmpdclient 2.26は既存の上流アーカイブをSHA-256確認して使用。
- SDL2のKMSDRM、Wayland、試験用dummyを構築する。KMSDRMはlibdrm・Mesa GBM/EGL/GLESを使用し、Mesaは初回のソフトウェア参照構成としてsoftpipeを採用。Waylandクライアントの代替を維持し、既存ROCKNIXのSwayやMaliバイナリには依存しない。コンポジター、Panfrostの実機統合、DSIパネルのモード・縦横回転は対象ハードウェアで未検証。UIの描画座標はSDLの1600×1440を維持し、物理パネルの向きはDRMまたはコンポジター側で扱う。
- Pulse互換出力を使うMPD 0.24.15とPipeWire 1.6.6。WirePlumber 0.5.14はPipeWireのセッション・配線を管理し、音声データはMPDからPipeWireを経て出力に向かう。ALSAライブラリは組み込む。今回の起動構成ではALSA物理デバイスの監視をオフにし、無音の仮想出力のみ。実機のPCM・アンプ・端子は操作しない。
- FLAC、WAV、MP3、Ogg Vorbisのデコーダーと、AAC/M4A向けFFmpeg 6.1.5を選択。MPDはTCP無効。既存UIのライブラリ・お気に入り・設定は専用の書き込み可能な状態領域を使い、MPDのキュー・プレイリスト・データベースと再生位置も同じデータ区画に保存する。再生位置を復元する場合は一時停止で始める。

[Buildroot defconfig](/home/orcinus/GKD-Music-Player/br2-external/configs/gkd350h_ultra_phase4c_defconfig) · [ビルド・監査コマンド](/home/orcinus/GKD-Music-Player/scripts/build-phase4c.sh) · [Buildroot公式マニュアル](https://buildroot.net/downloads/manual/manual.html) · [SDL2のバックエンド](https://wiki.libsdl.org/SDL2/FAQUsingSDL)

## 起動と安全性

電源・充電の独自制御は加えていない。Phase 4Aの既存U-Boot/SPL/TF-Aバイナリと基板用Linux DTSを使用し、両者の役割を変更しない。Phase 4C Linuxは仮想マシン試験のためUnixソケット・DRM virtio等を有効にする。GKDのRK806やDSIパネルを有効にするDT変更は含まない。

BusyBox init → roのSquashFSと起動条件確認 → 合致する専用データ区画のみmount → 非rootの専用ユーザーでD-Bus → PipeWire → WirePlumber／Pulse互換 → 専用null sinkの音量0%＋ミュートを読み戻す → MPD → UI。コンソールログでサービス起動の可否を記録し、サービス別ログは `/run/gkd/` のtmpfs。音量・出力操作は試験用仮想出力に限定。音源情報はMPD、出力レートは実際のPipeWireノードから読取り、仮想出力の値をハードウェア出力には転用しない。

SDの標準extlinux構成ではサービスを明示的に許可しない。ローカルの起動条件には対象ボード、ルート区画、専用データ区画の一致とDRMノードを要する。今回のKMSDRM候補のハードウェア起動は行わない。QEMUの明示的な仮想モードは実機と異なるモデル・デバイス・データUUIDを要求する。QEMUではdummy SDLと無音出力。ワーカーが異常終了した場合はサービス群を終了して最大3回まで起動を試みる。毎回ミュートと0%を確認してからMPD/UIへ進む。電源断・再起動・音量増加で回避しない。

[起動条件と区画の照合](/home/orcinus/GKD-Music-Player/br2-external/board/gkd350h-ultra-phase4c/overlay/usr/sbin/gkd-session) · [サービス構成](/home/orcinus/GKD-Music-Player/br2-external/board/gkd350h-ultra-phase4c/overlay/usr/sbin/gkd-services)

## ホスト検証・生成コマンド

- `scripts/build-phase4c.sh PHASE4C_WORK_AREA UI_SOURCE build-A`。別出力のbuild-Bも同じ構成とコンテナ内パスを使用する。既存のPhase 4A build-A2等には書き込まない。各出力の `legal-info`、`show-info` は `GKD_BUILD_TARGET` 環境変数で指定する。
- user-modeは `test-phase4c-usermode.py`。合成音源をPCMにデコードし、UI自己試験、Unixソケット、キュー、片方のフォルダのデータが他方と同名でもパスを保つこと、プレイリストと一時停止位置の復元、異常終了後の再接続を確認する。QEMUプロセスのRSSにはユーザーモード変換のオーバーヘッドが含まれる。
- system-modeは `test-phase4c-system.py`。通常はサービスが起動制限されたro rootfsへ直接ブート。仮想モードでは専用の仮想ext4を使う。どちらもGKD用U-BootやBootROM、実機DDR、DSI、電源を再現しない。
- 生成は新規の通常ファイルに限り `make-sd.py --profile 4c`、読戻しは `verify-image.py --profile 4c`。ブート領域、ローダーとFITの配置、Linux DTとU-Boot DTの区別、パーティション範囲、rootfs、ext4の整合性を確認する。保全した各イメージやSDへ直接書き込むコマンドは実行しない。

[QEMU user-mode試験](/home/orcinus/GKD-Music-Player/scripts/test-phase4c-usermode.py) · [QEMU system-mode試験](/home/orcinus/GKD-Music-Player/scripts/test-phase4c-system.py) · [Phase 4B安全性評価の更新](/home/orcinus/GKD-Music-Player/docs/phase4b-power-safety-update.md)

## ライセンスとPhase 4D

日本語フォントはNoto Sans CJK JP 2.004。SIL OFL 1.1と著作権表示を同梱する。UIの正式ライセンスは未決定。Buildrootのライセンス台帳は技術監査の入口とし、ローカルUIおよびlibmpdclientの入力、ツールチェーンと既存DDRバイナリを別途記録する。DDRバイナリの再配布条件の確認は継続。成果物は評価用で一般公開していない。

Phase 4Dでは、独立停止と診断が成立し、別承認後にPhase 4Aの最小イメージで初回起動を検証する。その後に基板DSP/DSI、DRM回転、キー、レギュレーターとALSA機器名、出力端子・物理ミュート・音量を段階的に評価する。Phase 4Cのホスト結果だけで長押し停止、電源断、サスペンド、音質、低消費電力の実機性能は判断しない。

[Noto CJKの配布元](https://github.com/notofonts/noto-cjk/releases/tag/Sans2.004) · [既存のブート構成・出典](/home/orcinus/GKD-Music-Player/docs/provenance.md)

## 検証結果

- Phase 4C最終版の候補SDイメージA/Bは 419,430,400 バイト（400 MiB）。独立出力ディレクトリのビルドを最終overlayで再生成し、Image、Linux DTB、SquashFS、SDイメージが一致。イメージ全範囲のA/B比較とパーティション・ブート部・rootfsの読戻し検証は合格。SquashFSは 34,107,392 バイト。SHA-256は下記台帳に記録した。
- ELF64 AArch64、muslローダー、BuildrootのSDL2・libmpdclient・libpulseへの動的依存を確認。KMSDRM・Wayland・dummyはコンパイル済み。実GPU・実パネル・物理キーは未検証。
- QEMU user-modeで日本語文字入力・描画、JPEG/PNG、破損画像、アルバム識別・履歴、音量と出力の区別、復帰キー処理を確認。起動時停止、キュー2曲、プレイリスト「夜の試験」、一時停止位置1.000秒の復元、MPD異常終了後のUI再接続を確認。MPDの起動前スレッド検査には試験専用の仮想proc statusを使用し、実行ファイル・候補rootfsは変更していない。
- WAV・FLAC・MP3・Ogg Vorbis・M4A・ADTS AACをMPDのFIFO経由でPCMへ出力し、別にFFmpegからWAV PCMへデコードした。ADTS AACにビットレートからの再生時間推定警告あり。実音の音質評価やM4Aの過去警告全般の解消は未検証。
- QEMU system-modeでは、通常起動時のハードウェア起動制限とro rootfs、仮想モードでのMPD→PipeWireの無音出力、WirePlumberの動作、0%・ミュート、PipeWire異常終了後の再起動とミュート復元が合格。再起動前のゲストRSS例はUI約20,304 kB、MPD約9,476 kB、PipeWire約4,260 kB、WirePlumber約8,824 kB。RTKitなし。実機値ではない。
- Buildrootのlegal-infoを生成。UIの正式ライセンス、Bootlinツールチェーンの不足しているライセンス資料、DDRバイナリの再配布条件は公開前の確認項目。既存Phase 4AイメージとDAP側のステージ済み42ファイルは保全し、試験SDを変更していない。
- 11月28日に照合済みのホスト鍵でv37へSSH接続できた。SD ID・カーネル7.2.11・/flashの読み取り専用状態だけを確認。実機の起動や停止は行っていない。

[最終イメージとSHA-256](/home/orcinus/GKD-Music-Player-build/phase4c/output/final/SHA256SUMS) · [ELF検査](/home/orcinus/GKD-Music-Player-build/phase4c/phase4c-elf.log) · [user-mode統合ログ](/home/orcinus/GKD-Music-Player-build/phase4c/user-test-03.log) · [system-modeログ](/home/orcinus/GKD-Music-Player-build/phase4c/system-guest-06.log) · [パッケージ一覧](/home/orcinus/GKD-Music-Player-build/phase4c/output/packages.tsv) · [ライセンス台帳](/home/orcinus/GKD-Music-Player-build/phase4c/build-A/legal-info/manifest.csv)
