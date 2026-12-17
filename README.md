# GKD Music Player — Phase 4A

GKD 350H Ultra用の独立したmicroSD起動試験候補。Phase 4Aの確認範囲はホスト上のビルド、イメージ検証とエミュレーション。GKD実機の起動、パネル、充電、USB、音声は未検証。

- Buildroot 2026.08.2と独自のbr2-external。
- Linux 6.18.65 LTS、AArch64のBuildroot GCC 14.4.0とmusl、静的BusyBox、読み取り専用SquashFS。
- U-Boot 2026.04のRock 4D用設定を基にSD専用に変更。TF-A 2.14.0のRK3576 BL31、Rockchip rkbin DDR v1.13。OP-TEEは試験構成に含めていない。実機での必要性は未判定。
- UART0を1,500,000 baudで設定。音楽サービス、ネットワーク、ログイン、内蔵ストレージ用DTノード、独自の充電・電源断処理は起動経路に含めていない。
- Linuxはデータ領域を自動マウントしない。sysfs、procとtmpfsのみを初期化し、コンソールに診断結果を出す。

## ビルド

入力は [URL一覧](docs/input-sources.tsv) と [SHA-256台帳](docs/inputs.SHA256SUMS) を使用し、展開前に照合する。LinuxのSHA-256はkernel.orgの公開チェックサムとも照合した。他のアーカイブは記録した版のHTTPS取得とSHA-256固定。配布署名の認証とは区別する。

WSLの作業領域は `/home/orcinus/GKD-Music-Player-build`。ルートに `downloads/`、展開済み `src/`、Buildroot用 `dl/`、ホスト環境の `locks/` がある。Linuxのアーカイブは `dl/linux/linux-6.18.65.tar.xz` にも置く。ホストは Ubuntu 22.04 のローカルDockerベースを持ち、追加のホストパッケージの正確な採用版を `locks/host-packages.tsv`、実行イメージIDを `locks/container.id` に記録する。CMake 4.3.2は記録済みのwheelを展開して `cmake/data` を読み取り専用で使う。音楽プレーヤーのrootfsに、このホストコンテナの内容はコピーされない。

1. ソース、CMake、リポジトリをそれぞれ読み取り専用で `/buildroot`、`/cmake`、`/project` にマウント。専用の空の出力先を `/build`、共有のダウンロード保管先を `/dl` に割り当て、非rootで `/project/scripts/build-rootfs.sh` を実行する。同じコンテナ内パスで出力先を変えてもう1回実行する。
2. 別の空の出力先を `/bootbuild` に割り当て、入力アーカイブと展開ソースを持つディレクトリを `/sources` として読み取り専用で渡す。ネットワークを無効にして `/project/scripts/build-boot.sh /project /sources /bootbuild` を非rootで実行する。U-BootとTF-Aはホスト環境に固定したAArch64 GCCを用いる。Buildrootが独立して構築するツールチェーンはLinuxとrootfsに用いる。
3. `make-sd.py --kernel-dir <Buildrootのimages> --bootloader <boot出力のimages/u-boot-rockchip.bin> --extlinux <board/boot/extlinux.conf> --output <新規のimgファイル>` で組み立てる。通常ファイルを排他的に作成し、デバイスを指定する用途は持たない。
4. `verify-image.py --image <img> --linux <Buildrootのimages> --boot <boot出力のimages> --extlinux <board/boot/extlinux.conf>` でパーティション範囲、DTB、bootloader、rootfsとブートファイルの読戻しを確認する。rootfsとブート成果物のハッシュはクリーンビルド2組で比較する。

## イメージ配置

| 領域 | 開始LBA（512 B） | 容量 |
|---|---:|---:|
| MBR | 0 | 512 B |
| Rockchip起動領域 | 64 | 第1パーティションより前 |
| FIT | 16,384 | 起動領域内 |
| ext2ブート | 32,768 | 64 MiB |
| SquashFS rootfs | 163,840 | 32 MiB |
| ext4データ | 229,376 | 64 MiB |

U-Boot用DTBはSPLとブート用の設定を含む。Linux用DTBは別ファイルで、上流RK3576 DTSIとボード固有の最小差分を使用する。

[出典・ライセンス](docs/provenance.md) · [Phase 4B試験・復旧計画](docs/phase4b.md)
