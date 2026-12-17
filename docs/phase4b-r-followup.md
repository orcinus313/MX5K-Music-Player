# Phase 4B-R 補足　強制停止の証拠とホスト統合

## v37の電源断試験は承認保留

ユーザーはPhase 4B-Rの計画要約に基づいて、実機試験を承認しなかった。停止失敗時にも安全に電源を切れる手段を、通常停止試験を始める前の条件に追加する。観測終了はその条件を満たさない。既存v37と独立Buildrootの電源断・再起動、長押し、UART接続、PMIC操作、試験microSDへの操作は行わない。

## GKD 350H Ultra固有の確認結果

| 情報源 | 確認した範囲 | 強制電源断の判定 |
|---|---|---|
| Game Kiddyの機種別操作説明 | 公開資料を本機の製品名、RK3576S、英語・中国語のフリーズ／強制停止語で探した。350H Ultraを明記して完全フリーズ時のハードウェア遮断を案内するメーカー資料を確認できなかった | 未確認。旧GKD350HやGKD Plus Classicの操作案内は機種が異なる |
| v37の実績 | 既存の非破壊照会でlogind短押しはsuspend、長押しはignore。通常の再起動の実績とRK806の停止ハンドラー登録はある | フリーズ時の操作、物理的な電源断、電源断後の停止保持の実績は見つからなかった |
| plorpOSのGKD向け説明 | POWER長押しでゲーム状態を保存してから電源を切る操作が記載されている | UIが動いている状況の機能。Linux停止中のPMICの挙動はこの説明から判定できない |
| GammaOS NanoのGKD向けリリース | POWER長押しにゲーム中のオーバーレイを割り当てている | ソフトウェア入力の例。長押しによる独立遮断の実機記録は確認できなかった |
| RockchipのRK806S資料 | PWRON入力の長押しには電源断と電源断後の再起動モードがあり、外部入力が有効だと停止モードでも再起動し得る | チップの能力は確認できる。GKD基板への配線、採用した設定、フリーズ時の停止保持は公開資料から確定できない |

[ユーザー端末のv37出力](/home/orcinus/GKD-Music-Player-build/phase4b-q/user-v37-readonly-output.log) · [plorpOSの操作説明](https://github.com/thwonp/plorpOS#controls) · [GammaOS NanoのGKD向けリリース](https://github.com/TheGammaSqueeze/GammaOSNext/releases/tag/v1.4.1-GKD350HULTRA) · [RK806Sデータシート](https://rockchip.fr/RK806S%20datasheet%20V1.5.pdf)

現時点で独立停止を認定できない。次に有用な証拠は、350H Ultraの対象基板リビジョンを指定したメーカー回答・同梱説明書、または同機種でOS無応答から停止保持までを観測した既存記録。メーカーには、OSが完全に応答しないときに使える操作があるか、バッテリー単独時とUSB給電時の挙動、再起動と電源断の区別、基板リビジョン差を確認する。今回は連絡も実機操作も行っていない。

## 並行開発　Buildrootホスト用UI・MPD・PipeWire

Buildroot 2026.08.2上に、既存ボードの設定とは別の `gkd_dap_host_defconfig` を用意。最初の統合先はWSL上でネイティブに動かせるx86_64/musl。BootlinツールチェーンはBuildroot標準のハッシュ固定レシピを使用。既存Phase 3C-7のソースは読み取り専用で渡し、libmpdclient 2.26は保存アーカイブのSHA-256照合後に使用する。既存のAArch64ビルドやPhase 4Aイメージを統合結果の証拠に流用しない。

- GKD-DAP UIをBuildrootの外部CMakeパッケージとして登録。SDLはソフトウェア描画用dummy backendをホスト用設定でのみ有効化する。入力・Mali・パネル用の動作確認はこのホスト試験に含めない。
- MPDはUnixソケットのみ。Buildroot標準のMPD 0.24.15のレシピを採用。FLAC、MP3、WAV、Ogg Vorbis、FAAD2を選択。FAAD2の選択だけで既存AAC/ADTSやM4Aの課題が解消したとは判断しない。
- PipeWire 1.6.6/WirePlumber 0.5.14とPulse互換ソケットを利用。テストは専用のnull sink、合成WAV、既存のNoto Sans CJK JP試験用フォントを使用し、ネットワークなし・音声デバイスの受け渡しなし・起動設定追加なしの隔離コンテナで実行する。
- ホスト試験の判定条件は、UIのSDL描画自己試験、起動直後のMPD停止状態、MPD音楽DB登録、実UIからのMPD接続、合成WAV再生時のPipeWire Pulseストリームが専用null sinkに接続、停止状態への復帰。成果物はホスト用rootfsアーカイブ。SD用イメージ生成工程は呼ばない。

[ホスト用defconfig](/home/orcinus/GKD-Music-Player/br2-external/configs/gkd_dap_host_defconfig) · [Buildrootビルド手順](/home/orcinus/GKD-Music-Player/scripts/build-dap-host.sh) · [ホスト統合試験](/home/orcinus/GKD-Music-Player/scripts/test-dap-host.py)

### ホスト試験結果

Buildroot 2026.08.2のホスト用profileのビルドと、最終版の隔離スモークテストが合格（DAP_HOST_SMOKE_PASS）。生成したrootfs.tarはx86_64/muslの内部テスト用アーカイブで、SHA-256は `7c43b6cf0312967d2f520ad7827d26d3e6193e771166482f4e011038fd887e9c`。UIはlibmpdclient、SDL2、SDL2_image、SDL2_ttf、libpulseと動的リンクし、RPATH/RUNPATHなし。

- SDL dummy上で日本語描画の自己試験とLibrary・Queue・Settingsへの画面遷移を実行。UIが専用MPDに接続し、合成WAVを検出して私有の追加履歴を保存した。
- MPD起動時の停止、合成WAVの再生、再生後の停止をUnixソケットで確認。MPD 0.24.15はmpg123、mad、Vorbis、FLAC、FAAD、libsndfileのデコーダーとPulse出力を列挙した。実際に再生した形式はWAV。
- MPDのPulseストリームがPipeWireの `gkd_test_null` に接続したことを `pactl` で確認。UIも同じ出力先と48 kHzを取得した。コンテナはネットワーク、物理音声デバイス、RTKitを使用していない。実機、AArch64の新構成、物理出力、リアルタイム性能は未検証。
- 初回試験では、コンテナの非root UIDがrootfsのpasswdに載っていないためD-Busが起動しなかった。試験用ユーザー情報とmachine-idを隔離コンテナにのみ読み取り専用で渡すよう修正後、再試験に合格した。Buildrootの既存実機イメージを変更する修正は加えていない。

[最終スモーク結果](/home/orcinus/GKD-Music-Player-build/dap-host-integration/smoke-03-result.log) · [UIと出力状態のログ](/home/orcinus/GKD-Music-Player-build/dap-host-integration/smoke-03/ui.log) · [Pulseストリームの宛先](/home/orcinus/GKD-Music-Player-build/dap-host-integration/smoke-03/sink-inputs.log) · [ホスト専用rootfs](/home/orcinus/GKD-Music-Player-build/dap-host-integration/build/images/rootfs.tar)

Phase 4AのA/BイメージのSHA-256およびGKD-DAP側のステージ済み42件を照合し、一致を確認。実機、既存v37、対象microSDにはアクセスしていない。
