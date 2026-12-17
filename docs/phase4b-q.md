# Phase 4B-Q　既存v37の電源管理状態の非破壊確認

**判定　独立Buildrootの初回通電は保留。** 保存済みSYSTEM・DTB・モジュール・実機ログを調査した。現在の本体IPとED25519ホスト鍵指紋はユーザーの提示情報で照合した。接続先の鍵を一時ファイルに固定するとSSH認証まで進んだが、WindowsとWSLの既存の非対話認証ではログインできなかった。known_hostsの恒久変更や自動SSH経由での遠隔コマンドは実施していない。その後、ユーザーが既存の認証済み端末でSD識別ガード付きの読み取り専用照会を実施し、logind実効値、充電状態、RK806起動ログの出力を共有した。識別子・boot ID・mem_sleepの出力行は共有範囲外。

[SSH照合結果](/home/orcinus/GKD-Music-Player-build/phase4b-q/ssh-identity.log) · [保存SYSTEMの設定とユニット](/home/orcinus/GKD-Music-Player-build/phase4b-q/saved-system-policy.log) · [ユーザー端末で取得した実機出力](/home/orcinus/GKD-Music-Player-build/phase4b-q/user-v37-readonly-output.log)

## 1. 設定と実効状態

| 項目 | 保存イメージ・過去実機の証拠 | 現在の判定 |
|---|---|---|
| logindの短押し | 保存SYSTEMは `HandlePowerKey=suspend`、`HandleLidSwitch=suspend` | D-Busの `HandlePowerKey=suspend` を確認。蓋設定の実効値と物理キーの動作は未検証 |
| logindの長押し | 保存設定は `#HandlePowerKeyLongPress=ignore` のコメント。照合したsystemd 261.2ソースの既定は `ignore` | D-Busの `HandlePowerKeyLongPress=ignore` を確認。PMICが処理する物理長押しとは別の設定 |
| サスペンド | v37のSD初期化フックはカードの種別とIDを確認し、`/run/systemd/sleep.conf.d/99-gkd-sleep.conf` と `/sys/power/mem_sleep` にs2idleを設定。11月22日の過去ログは `[s2idle] deep`、消灯試験の前後でサスペンド回数は0 | 現在の選択と可否は未確認。過去の消灯試験はサスペンド成功の証拠に含めない |
| 抑止 | 過去のSDL/Wayland画面抑止はlogind inhibitorと別の層 | 採取時はNetworkManagerの `sleep / delay` 1件。`handle-power-key` と `shutdown` は一覧に存在しなかった。時点で変わり得る |
| 電源・充電サービス | `systemd-logind.service`、`powerstate.service`、`led-poweroff.service` に保存SYSTEM内のmulti-userリンクあり。 `batteryledstatus.service` は収録済みで実行ファイルの存在条件付き。 `powerstate` はbattery statusから性能方針、機種依存のLED・通知を処理。BQ25892とSH366103の電源情報は `gkd_power` ドライバー | 採取時にlogind、powerstate、led-poweroffはactive。batteryledstatusはinactive。led-poweroffはRemainAfterExit付きのoneshotで、そのactive状態は停止が実行中であることを示さない |
| 通常停止・再起動 | 保存SYSTEMの `poweroff.target` は `systemd-poweroff.service` を要求。後者は `shutdown.target`、`umount.target`、`final.target` の後に `SuccessAction=poweroff-force`。11月23日の承認済み再起動とboot IDの変更、ゲーム画面復帰は過去実機で確認 | 通常poweroffの完了とレール遮断を示す過去記録は確認できなかった |

[SD初期化フック](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/flash/GKDOS.SH:4) · [過去の消灯・サスペンド状態](/home/orcinus/GKD-DAP-build/phase3b-preflight/audio-backlight-trial-20261122-072025.log:6) · [過去の再起動実績](/home/orcinus/GKD-DAP-build/phase3c-6/results.md:11) · [systemd-logindのD-Bus仕様](https://www.freedesktop.org/software/systemd/man/latest/org.freedesktop.login1.html)

## 2. RK806、電源キー、DEV_OFF

v37はSD初期化フックから `GKDPMIC.KO` を読み込む。Linux DTBはI²C1内の `1-0023`、`gamekiddy,rk806-power`、GPIO0_PA6の低レベルIRQを指定する。専用ドライバーはプローブでID・版を読み、RK806 IDと一致した場合に初期化を進める。11月22日の過去実機ログに `GKD RK806 power key`、`gkd-rk806/input0`、`1-0023` 配下、`EV_KEY / KEY_POWER (116)` のデバイス能力がある。11月23日の過去ログにも同名デバイスの列挙がある。今回の共有出力でも `1-0023` が `gkd-pmic` にバインドされ、入力が `input1` に登録された。カーネルはプローブ成功時に識別値 `806a` を記録した。これはドライバーの通常ログから得た値で、今回の照会はPMICレジスターに直接アクセスしていない。ICの物理型番やOTP設定と、個々のキー押下・解放は未検証。

ソースでは、押下・解放IRQ → `KEY_POWER` 1/0 → evdev → udevの `power-switch` タグを介したlogind等の入力経路。logindが実際に受けるかはudevの実タグ、セッション、低レベルの `handle-power-key` inhibitorで確認する。11月22日の `event1` は当時の割り当てであり、固定しない。

通常の電源断は、Linuxの `device_shutdown()` でBQ25892側の監視停止・登録済みOTGブースト解除に進み、v37 RK806の `SYS_OFF_MODE_POWER_OFF_PREPARE` ハンドラーで `SYS_CFG3 0x72 bit 0` のDEV_OFFを要求する。この登録はプローブ終盤にある。入力登録はそれより前のため、入力デバイスの列挙だけでハンドラーの登録成功を判定できない。今回の既存カーネルログには `power key/power-off ready` があり、対応ソースでは停止ハンドラーの登録が成功した直後に出る。したがって今回の起動での登録成功を確認できた。DEV_OFFの実行・受理・遮断は未検証。

v37はBUCK1/3/5のCPU big、CPU little、GPU用レギュレーターをDT制約に従って登録する。上流6.18.65は `SYS_CFG3` の再起動関連設定、`SYS_OPTION` の入力設定、指定時のリセットモードおよびMFD子デバイスの初期化が追加される。IRQ極性、同じマスク・ACKレジスターと使う順序、停止要求を実行する段階にも差がある。実レールの電圧、IRQマスクの現在値、PMIC内部レジスターの現在値は採取していない。

[v37入力デバイスの実機ログ](/home/orcinus/GKD-DAP-build/phase3b-preflight/phase3c-device-readonly-20261122.log:94) · [v37 PMICのプローブと停止ハンドラー](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/modules/gkd-pmic/gkd-pmic.c:108) · [上流との差分表](/home/orcinus/GKD-Music-Player/docs/phase4b-p.md)

## 3. バッテリーと外部給電

11月22日の既存実機ログでは、BQ25892とType-Cのonline値は両方0、電池は `Discharging`。サンプル全体は4.246–4.261 V、放電電流は約−683～−476 mA。これは内蔵音声を再生しながらの測定。今回の出力はbattery status `Charging`、capacity `100`、BQ25892のonline `1`。外部入力を充電ICが認識した時点の表示で、充電電流の実測や外部給電中の停止は未検証。

v37のモニターは約2秒周期で採取し、`get_property` は保存サンプルまたはエラーを返す。将来の読み取りでは、バインド済みのドライバーを確認してから `battery` のstatus・capacity・voltage_now・current_nowと `bq25890-charger` のonline・statusを採る。BQ25892はこの名称で公開される。電池statusは取得できた充電ICの判定を優先するため、statusだけで電流方向やUSBの給電源を決めない。

[過去の電池測定](/home/orcinus/GKD-DAP-build/phase3b-preflight/backlight-playback-verification.md:10) · [電源情報のキャッシュ実装](/home/orcinus/GKD-DAP/gkd-dap/reference/v37/modules/gkd-usb-power/gkd-power.c:88)

## 4. 物理遮断の観測方法

| 観測 | 何を確認できるか | 何が残るか |
|---|---|---|
| 既存の画面・LED・SSH・OSログ | 表示・通信の停止、ソフトウェアが到達した段階、新boot IDによる再始動 | バックライト消灯、サスペンド、ネットワーク断、ハング、物理遮断を単独では区別できない。v37は停止処理中にもLEDを消せる |
| 外部給電の入力電流 | VBUSで消費している電流の変化、反復する立ち上がりの兆候 | BQ25892の充電・待機電流とOSの負荷が混ざる。バッテリー給電、SoCレール、停止保持は単独で判定できない。USB接続自体が条件を変える |
| バッテリー単独の非侵襲観測 | 消灯前のログ・バッテリー状態と、外側からの表示・音・温度変化を突き合わせられる | sysfsはOS停止後に読めず、受動的な温度や音ではレールの遮断を立証できない。今回、外部からバッテリー電流を直接得られる既存経路は確認できなかった |
| 既知の電源レールの計測 | 別承認で機種固有の測定点が判明すれば、対象SoCレールの電圧低下、停止保持、再起動時の立ち上がりを比較できる | 常時給電レールや充電継続は別。観測したレールだけで全基板の無給電やDEV_OFF起因を断定できない。GND、測定点、しきい値と観測時間の基板根拠が必要 |
| 電源キー長押し | 配線・設定を確認した後の独立した介入候補。検証済みの電源観測と組み合わせ、動作継続・停止保持・再起動を分ける | 長押し自体は計測ではなく、LEDや画面だけでは結果を識別できない。通常動作中のLinux停止だけではLinux非依存性を示せない |

[TI BQ25892の電源経路](https://www.ti.com/lit/ds/symlink/bq25892.pdf) · [保存SYSTEMのLED停止ユニット](/home/orcinus/GKD-Music-Player-build/phase4b-q/saved-system-policy.log)

## 5. Linux非依存の停止候補

RK806/RK806SのPWRON長押しは基板側の第一候補。データシートでは `0x76` bit 6が0ならoff、1ならoff後に再起動。bits 5:4は遮断を開始するまでの押下時間の設定（6/8/10/12秒）で、短い長押しIRQの設定は別フィールド。実装上は本体ボタンがPMICのPWRONピンへ接続されていること、実機の長押しモードと保持時間、早期ファームウェアが設定を変えないか、主要レールが実際に落ちるかが未確認。外部給電時はoff設定でも有効なUSB入力で再起動し得る。バッテリー単独の実機で遮断を維持することも未実証。本体で試す保持時間は提示しない。

PWRCTRLでの独立操作も基板固有の配線・モード・操作方法が見つかれば候補。今回その証拠はない。Phase 4AのTF-A 2.14.0がPSCIでGPIO0_A3をHighにする経路は、Linuxからの要求と未確認の基板配線に依存する。USB抜去はバッテリー給電を遮断できず、リセット／ウォッチドッグは安定した電源断を保証しない。分解・バッテリー取外し・未知の端子操作は計画に含めない。

[Rockchip RK3576設計マニュアルの参照設計](https://www.manualslib.com/manual/4658853/Rockchip-Rk3576.html?page=76) · [RK806Sデータシート Rev.1.5](https://rockchip.fr/RK806S%20datasheet%20V1.5.pdf) · [TF-AのRK3576電源断処理](/home/orcinus/GKD-Music-Player-build/src/arm-trusted-firmware-2.14.0/plat/rockchip/rk3576/drivers/pmu/pmu.c:991)

## 6. 最小設計と次の実機検証

- **現行イメージを維持する。** 最小設計は、識別と読み取り、IRQとキー通知、レールの保護、停止準備のDEV_OFF、TF-Aへの移行を段階化する。初回の読み取り設計にIRQ／regulator登録やRMWを含めない。上流MFDの一括有効化は採用しない。停止診断では要求、I²C完了、PSCI到達、物理遮断を独立に記録する。
- **停止試験前に確認する状態。** 停止の別承認を検討する時点で改めて対象SD・boot ID・現在の給電状態・logindのinhibitorを読み直す。今回の端末出力でlogindの実効値とListInhibitors、サービスのActiveState、PMICのバインドとプローブ成功は確認済み。現在のmem_sleep選択、boot ID、udevの実際のタグは共有出力に含まれず未確認。
- **別承認で停止試験を検討する。** 実レールと独立停止の判定根拠、失敗時の中止・復旧方法が揃った段階で、既知のv37のバッテリー単独条件で通常poweroffを1回観測する。遮断、再起動、継続、判定不能を区別する。物理長押しの確認と外部給電の確認はそれぞれ別段階とし、意図的なOSハングは試験条件にしない。
- **初回通電は保留。** Linux非依存の停止実証、主要レールの判定手段、安全なバッテリー条件、UARTまたは代替診断、停止後のv37への復帰条件が未成立。

今回変更したのはこの設計記録と独立ビルド領域の監査ログ。試験SD・v37・復旧イメージ・内蔵ストレージへの書き込み、PMICアクセス、通電・再起動・サスペンド・停止要求、UART接続は行っていない。Phase 4Aイメージ2件とGKD-DAPのステージ済み42ファイルは作業後に照合した。

