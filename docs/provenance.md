# ソースと配布条件

| 対象 | 採用版・出典と扱い |
|---|---|
| Buildroot | 上流2026.08.2。GPL-2.0系の上流COPYINGとビルド設定を保管。legal-infoの警告も確認 |
| Linux | 上流Linux 6.18.65。GPL-2.0-onlyを基本にファイルごとの例外を維持。カーネル設定とボードDTSも公開候補の対応ソースに含める |
| U-Boot | 上流2026.04、Rock 4DのdefconfigとRK3576共通DTSIを参照。GPL系とSDK各ファイルの条件、設定、ローカル差分、起動スクリプトを記録 |
| TF-A | 上流2.14.0、PLAT=rk3576でBL31を生成。BSD-3-Clauseを基本とし、同梱ファイルと通知を照合 |
| DDR | rkbin 3e288fe814e059dd06833495f845cab04ac20a5cの通常版v1.13をバイト変更せず保持。ベンダーのLICENSEには配布許諾と通知保持条件がある。バイナリに対応するソースとGKDのDRAM互換性は未確認。組み込んだ完成イメージの再配布監査は別途実施 |
| OP-TEE | v37のFITに存在。本候補では使用しない。GKD起動や電源管理への依存は実機未確認 |
| GKD用DTB | 上流のrk3576.dtsiを基点に、v37から確認したSDのバス・固定電圧・UARTとI²C1のRK806事実を別DTSへ記述。パネルの初期化テーブルは採用範囲外 |
| 外部ドライバー・ファームウェア | v37の外部モジュール、無線・GPUバイナリ、既存SYSTEMは混入していない |
| rootfs | BusyBox、muslの静的リンク、Buildroot skeleton。legal-infoのtarget/host manifest、ライセンス本文、Buildroot入力のハッシュを参照 |

## 保留したハードウェア

- DSI2/VOPとDSIパネル。v37の `rocknix,generic-dsi`、パネルの電源・リセット・初期化コマンド、レーンレート差分を追跡。generic-dsiソースにGPL表記はあるが、パネルデータの出典と条件は別途確認する。
- GPU。Panfrostと上流DTを候補とする。v37のMaliユーザー空間バイナリは採用対象外。実機描画と再配布条件は未確認。
- 内蔵音声。SAI、ES9018K2M、アンプ排他とASoC通知。外部ドライバーの対応ソースと再現性を確認してから移植する。
- USB-Cと充電。HUSB311、SH366103、BQ25892、USBのVBUS制御。初回起動でこれらの設定を強制しない。
- RK806は上流I²C MFDと電源キーのビルドを選択。上流RK806プローブはSYS_CFG3とSYS_OPTIONを更新するため、初回用DTではI²C1とPMICノードを無効にする。独自の電圧設定、充電処理、`system-power-controller`によるPMIC制御を有効にしない。正常なユーザー空間終了と物理電源断は別々の試験項目。PSCIのボード動作も未検証。

[U-BootのRockchip手順](https://docs.u-boot.org/en/v2026.04/board/rockchip/rockchip.html) · [TF-Aのライセンス](https://tf-a.docs.trustedfirmware.org/en/latest/license.html) · [rkbin固定版LICENSE](https://raw.githubusercontent.com/rockchip-linux/rkbin/3e288fe814e059dd06833495f845cab04ac20a5c/LICENSE) · [Linuxライセンス](https://www.kernel.org/doc/html/latest/process/license-rules.html)

## v37の保留資材に付いている表示

| 資材 | 参照ソースの表示・保留理由 |
|---|---|
| ES9018K2M、joypad、SH366103/BQ25892とUSB給電 | 参照C/ヘッダーのSPDXはGPL-2.0-or-later。v37バイナリの完全な対応ソースとビルド条件の再現は未確認 |
| RK806ボード用PMIC | 保存版にGPL-2.0-or-laterとGPL-2.0-onlyの差がある。移植前に著作権表示と派生元を照合 |
| HUSB311 | 移植版のSPDX表記は `GPL-2.0`、MODULE_LICENSEは `GPL v2`。ベンダー原本と移植差分を分離して対応版を照合 |
| generic-dsi | 保存したドライバーのSPDXは `GPL-2.0`。パネル初期化コマンド列と基板固有タイミングの出典は独立に確認 |
| Mali・Broadcom | v37のlibmali、libmali-hook、Broadcom Wi-Fiファームウェア、CLM、基板設定、BT HCDは採用していない。バイナリ・データごとの許諾は未確定 |

参照したv37ファイルのハッシュと出典は既存GKD-DAPの `gkd-dap/v37-inventory.json` に保存されている。Buildrootのlegal-infoは採用パッケージの監査資料。U-Boot、TF-A、DDRと独自のDTSを別途確認し、最終的な公開可否を判断する。
