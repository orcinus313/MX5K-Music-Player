# Phase 4B-P　v37を基準とした電源管理の実証準備

**判定　独立Buildrootイメージの初回通電は保留。** 保存済みv37から通常の電源断要求を追跡できた。停止失敗時にも使える基板固有の手段と、物理的な遮断を判定する方法は未確定。今回の調査は保存資料とホストに限定した。

## 1. v37の電源キーと電源断シーケンス

| 段階 | 確認した経路 | 実機での確認範囲 |
|---|---|---|
| 電源キー | v37のLinux DTBは I²C1 `0x2ac40000` の `0x23` に `gamekiddy,rk806-power` を指定。IRQは GPIO0_PA6 の低レベル。GKDPMICの押下／解放ハンドラーが `EV_KEY/KEY_POWER` の1／0を通知し、押下で `pm_wakeup_event()` も呼ぶ | 過去のv37ログで入力デバイスの列挙を確認。物理ボタンとPMIC PWRON端子の配線、起動時の長押し設定は未確認 |
| ユーザー空間 | 保存SYSTEMのlogindは `HandlePowerKey=suspend`。長押し行はコメントで、照合したsystemd 261.2ソースの既定はignore。出荷イメージの保存領域にlogindの該当上書きディレクトリは見つからなかった。稼働中の任意の上書きやinhibitorには依存する | 出荷時の短押しの割り当てはサスペンド。実機の有効値・短押しの実動作は今回未確認 |
| 明示的なOS電源断 | 通常のpoweroff要求でsystemdがサービス・ファイルシステムを停止し、Linuxの `kernel_power_off()` へ進む。Linuxの停止順序は停止通知、`device_shutdown()`、`POWER_OFF_PREPARE`、syscore停止、最終電源断 | 過去のboot ID変化は承認済み再起動の証拠。通常poweroffからレール遮断までを追った記録は確認できなかった |
| BQ25892 | DTBのI²C2 `0x2ac50000`、`0x6b`。`device_shutdown()` のドライバーコールバックで監視を止め、OTGが登録済みなら `0x03` bit 5を解除。USBへのブースト給電停止の処理で、充電電圧・充電電流・BATFET保持の変更はこのコールバックにない | バッテリー放電中のv37稼働は過去に確認。外部給電時の停止・給電継続・再起動は未測定 |
| RK806 | 高優先度 `SYS_OFF_MODE_POWER_OFF_PREPARE` で `SYS_CFG3.DEV_OFF` を要求。I²CとPMICが応答し、PMICが要求を受理し、基板の対象レールが停止する必要がある。ソースはI²C失敗を記録して処理を継続する | v37 FATの実モジュールとソースのシンボル・呼び出しを照合済み。書き込み成功や物理遮断の実機記録は未確認 |
| PSCI | DEV_OFF後もCPUが動作し最終ハンドラーへ到達すれば、arm64 LinuxのPSCI処理はファームウェアへ `SYSTEM_OFF` を要求する。RK806が先に遮断すれば到達しない。Linuxの `Power down` 行、SSH切断、`led-poweroff.service` が行うLED消灯ではレール遮断を判定できない | ベンダーBL31の具体的な遮断処理と、v37でどちらが最後に実行されたかは未確認 |

[v37のLinux DTB](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/device-tree/gkd350h-ultra-v37.decompiled.dts:6894) · [保存SYSTEMの設定とバイナリ調査](/home/orcinus/GKD-Music-Player-build/phase4b-p/v37-artifacts.log) · [停止関連ユニットと保存領域](/home/orcinus/GKD-Music-Player-build/phase4b-p/v37-policy.log) · [v37再起動ログ](/home/orcinus/GKD-DAP-build/phase3c-6/authorized-reboot-once.log) · [BQ25892の停止コールバック](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/modules/gkd-usb-power/gkd-power.c:267) · [Linux 6.18.65の停止処理](/home/orcinus/GKD-Music-Player-build/src/linux-6.18.65/kernel/reboot.c:715)

## 2. RK806レジスター差分

| レジスター・処理 | v37 GKD専用 | 上流Linux 6.18.65 |
|---|---|---|
| ID `0x5a/0x5b` | プローブ時に読み、RK806 ID不一致で停止 | I²CではDTマッチデータからvariantを選択。同じID照合は当該フロントエンドにない |
| IRQ極性 `0x7b bit 1` | 低アクティブを指定してからregmap-irqを登録 | 同じ低アクティブ値をpre-initで設定。regmap-irqの登録に続いてpre-initが実行される |
| マスク／ACK | 2バンク、stride 2。マスク `0x78/0x7a`、状態・ACK `0x77/0x79`。初期化時にマスクされている状態のACKを行い、電源キーのfall/rise IRQを要求 | 同じレジスター構成・初期ACK方針。`rk805-pwrkey` MFD子ドライバーがfall/riseを購読 |
| `SYS_CFG3 0x72 bit 1` | プローブでは変更しない | `SLAVE_RESTART_FUN_EN` をpre-initで設定 |
| `SYS_CFG3 0x72 bits 7:6` | プローブでは変更しない | `rockchip,reset-mode` 指定時にリセットモードを変更 |
| `SYS_OPTION 0x61 bit 1` | プローブでは変更しない | `SYS_ENB2_2M_EN` をpre-initで設定 |
| `SYS_CFG3 0x72 bit 0` | `DEV_OFF` は停止準備ハンドラーで要求 | `system-power-controller` 等がある場合、`SYS_OFF_MODE_POWER_OFF` で同ビットを要求。停止準備より後 |
| レギュレーター | BUCK1/3/5（CPU big / little / GPU）。v37 DTの範囲とalways-on制約で登録 | 全体のレギュレーター・pinctrl等をMFD子として公開。制約や子ドライバーにも書き込み経路がある |

両方の保存ソースでPWRON長押しモードを設定する部分はこのLinuxプローブに見つからなかった。実機の現在値をソースにある既定値から補完しない。マスクとACKの初期化は読み取り専用段階から分離する。`always-on`／`boot-on` は登録時の電圧や有効化に影響し得るため、診断構成では無条件で付けない。

[v37専用PMIC](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/modules/gkd-pmic/gkd-pmic.c:120) · [上流MFD](/home/orcinus/GKD-Music-Player-build/src/linux-6.18.65/drivers/mfd/rk8xx-core.c:155) · [上流I²Cフロントエンド](/home/orcinus/GKD-Music-Player-build/src/linux-6.18.65/drivers/mfd/rk8xx-i2c.c)

## 3. Linux・U-Boot・TF-Aの役割

v37 FITの外部データは512バイト境界から読み直し、FDTマジックを検証した。以前の4バイト境界による抽出結果を採用しない。FITの構成説明とDTBのmodelも別フィールド。FIT内の実U-Bootは2017.09、対になるDTBのmodelは `GameKiddy GKD ATOM UBOOT-1`。そのDTBには照合したRK806初期化ノードや長押し設定がなく、バイナリにRK806関連の文字列があっても、SPLを含めて起動時の実書き込みは未確認。BL31はバナー上 `v2.3-931-g4d7e811c6`、`fwver: v1.20`。同じバイナリに対応するソースを特定できていない。Linux DTBは別成果物。

Phase 4AのTF-A 2.14.0のRK3576実装は、PSCI SYSTEM_OFFを受けてGPIO0_A3を出力Highにし、バリア後にWFIで待つ。PMICへのI²C要求はこの関数にはない。このGPIOのGKD基板上の接続先、必要な極性、ピン多重設定、v37ベンダーBL31の同等動作は未確定。停止要求がTF-Aへ届く経路なので、Linuxが要求を出せない場合の独立手段には数えない。

[FIT再抽出とSHA-256](/home/orcinus/GKD-Music-Player-build/phase4b-p/fit-aligned-summary.txt) · [実U-Boot DTBの逆コンパイル](/home/orcinus/GKD-Music-Player-build/phase4b-p/fit-uboot-verified.dts) · [Linux PSCI](/home/orcinus/GKD-Music-Player-build/src/linux-6.18.65/drivers/firmware/psci/psci.c:332) · [TF-A 2.14.0](/home/orcinus/GKD-Music-Player-build/src/arm-trusted-firmware-2.14.0/plat/rockchip/rk3576/drivers/pmu/pmu.c:991)

## 4. Linuxに依存しない停止手段の候補

| 候補・成立条件 | バッテリー駆動 | 外部給電時 | 依存性・検証状況 |
|---|---|---|---|
| 物理ボタンがRK806 PWRONへつながり、`PWRON_KEY 0x76` bit 6がoff設定の場合のPMIC長押し | データシート上はPMICが電源断を実行可能。保持状態と実レールは計測が必要 | off設定でもUSB入力が有効なら再起動し得る。bit 6が再起動設定なら長押しで停止後に再起動 | 成立すればLinux非依存。配線、実レジスター値、遮断はいずれも未実証。bits 5:4の6/8/10/12秒はIC仕様で、本体の操作手順には採用しない |
| 基板に文書化されたPWRCTRL入力または物理切断機構がある場合 | 配線、極性、モード、切断対象レールの証拠が必要 | VBUSが残る条件も個別の検証が必要 | 独立して操作できる実装は未発見。未知の端子・GPIOは操作対象外 |
| 外部USB給電を外す | バッテリーがSYSを給電できる | VBUSを除いてもBATが給電可能 | 操作はLinux非依存。装置全体の停止は保証されない |
| RESETB／ウォッチドッグ、またはBQ25892 BATFET制御 | リセットは再起動し得る。BATFETは基板構成に依存 | SYSへのVBUS給電が残り得る | 維持された停止は未実証。BATFETのI²C変更や分解を伴う手段は採用対象外 |

RK806の `OFF_SOURCE 0x75` のbit 3（DEV_OFF）、bit 2（PWRON長押し）、bit 7（PWRCTRL）と、`RESTART_SOURCE 0x74` bit 3（PWRON長押しによる再起動）は将来の診断候補。次回起動までの保持条件、読み取り副作用、他ドライバーとの排他を先に確認する。原因レジスターは物理レールの観測と併用する。RockchipのRK3576設計マニュアルも参照設計のRK806S-5にDEV_OFFとPWRON長押しの経路を記載している。RK806Sの資料で0x76の動作も一致する。GKD基板に実装されたPMICの型番・OTP・配線はこの参照資料だけでは確定できない。Rockchip公開U-Bootの設定項目は早期ファームウェアが長押しモードを変更し得る根拠であり、v37の実設定値は未確認。

[Rockchip RK806 Rev.1.3 §4.1.3・PWRON_KEY・OFF_SOURCE](https://atta.szlcsc.com/upload/public/pdf/source/20240126/65179706C318B50B43978A8DF1ADA832.pdf) · [RK3576ハードウェア設計マニュアル p.57](https://www.manualslib.com/manual/4658853/Rockchip-Rk3576.html?page=76) · [Rockchip RK806S Rev.1.5 p.99](https://rockchip.fr/RK806S%20datasheet%20V1.5.pdf) · [Rockchip公開U-Boot rk8xxドライバー](https://github.com/rockchip-linux/u-boot/blob/next-dev/drivers/power/pmic/rk8xx.c) · [TI BQ25892](https://www.ti.com/lit/ds/symlink/bq25892.pdf)

## 5. UART

保存v37のU-Boot DTBとLinux DTBはUART0 `0x2ad40000` を選択し、Linuxは `1500000n8` を指定。SoCのUART0 M0はGPIO0_PD4がTX、GPIO0_PD5がRX。調査した公開資料と保存資料では対象基板リビジョンの端子位置、GND、論理電圧を確定できなかった。接続条件は基板の根拠と電圧に適合する1.5 Mbaud対応アダプター。最初の観測は確認済みの本体TXをアダプターRXへ接続する受信専用案とし、アダプター側TXと電源供給線は使わない。今回接続・分解は実施していない。

[v37 Linux stdout指定](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/device-tree/gkd350h-ultra-v37.decompiled.dts:7718) · [v37 U-Boot DTBのserial設定](/home/orcinus/GKD-Music-Player-build/phase4b-p/fit-uboot-verified.dts:15) · [代替SD到達マーカーの設計](/home/orcinus/GKD-Music-Player/docs/phase4b-s.md)

## 6. Buildroot最小移植案

1. 現行イメージはRK806無効のまま保全する。ボード固有のI²CとPMIC IDを確定したうえで、単一のregmap所有者による読み取り専用プローブを設計する。想定外ID、I²Cエラー、競合では停止。汎用バススキャン、デバッグ目的の書き込み、レギュレーターやIRQの登録を初回読取りに含めない。
2. 電源キーはfall/riseを対にして通知し、短押し後の動作はユーザー空間のポリシーへ分離する。IRQ極性・マスク・ACKの実行順を固定し、低電圧、温度、ウォッチドッグの割り込みを巻き込まないことを確認してから有効化する。
3. レール設定はファームウェアの値を保持する。各レールと消費側の対応を確認するまでDVFS・電圧変更・不用意なenable/disableを追加しない。上流MFDの一括有効化は採用しない。
4. 通常の電源断はLinuxでI/Oを終了し、v37で必要性を確認した供給側の後処理を経て、I²Cが利用できる停止準備段階でRK806へDEV_OFFを1回要求する構成を候補とする。現行TF-AのGPIO0_A3経路は基板との適合が確認されるまで成功経路として扱わない。PSCIを独立停止の代替にしない。
5. 停止要求、DEV_OFF実行結果、PSCI到達を個別に記録する。ファイルシステム終了後はUARTが確定した場合のみそこで観測し、SDへの後追い書き込みや自動再試行は禁止。UARTを使えない場合、別途承認済みの試験SDの専用区画だけにrootfsの読み取り専用マウント後の到達マーカーを置く。次回のラッチ値は保持が確認できた場合に採取する。ホストではID不一致、バス異常、IRQおよびレギュレーターへの意図しない書き込み、OTG終了とDEV_OFFの順序、PSCI到達記録をモックで検証する。今回、実装やビルドは行っていない。

## 7. 未解決の安全条件

- ボタンとPWRON・GPIO0_A3の基板配線、早期ファームウェアが保持・変更する設定、バッテリー単独／外部給電時の停止・再起動を確定する。
- Linuxが応答しない場合に認定できる停止手段と、物理電源断を判定する観測方法を準備する。消灯・LED・SSHだけでは不可。
- UARTの位置と電圧を確認するか、別途承認したSD診断手段を準備する。現行試験SDには追加書き込みを行っていない。
- 停止に必要な時間、異常時の中止条件、電源断確認後にv37へ戻す手順を確定する。独立Buildrootの初回通電は条件が揃うまで保留。

## 8. 次の実機検証案

別途承認後、既知のv37だけで有効なlogind設定と既存の入力経路を読み取り確認する。実電源を判定できる観測と停止失敗時の対応を事前に決めたうえで、バッテリー単独の通常poweroffを1回観測する案。診断上は「遮断・再起動・動作継続・判定不能」を区別する。意図的なOSハングは試験に入れない。長押しや外部給電中の検証は、配線と設定・復旧条件の確認後の別段階とする。

**保全**。カーネル・DTB・PMIC・実機・SD・復旧イメージへの変更なし。DAPの既存ブランチとステージ済み42ファイルの一致を確認。新規生成物は本設計書とホスト側の監査用抽出物・記録に限定した。

