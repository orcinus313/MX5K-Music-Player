# PortMaster版

`apps/gkd-dap-ui` を、v37などのROCKNIX系OSやplumOS（GKD Pixel2）からPortMasterのアプリとして起動するための一式。独立Buildrootのビルドやイメージとは無関係に作れる。元のUIソースは変更せず、ビルド時のコピーに `patches/` を当てる。

| パス | 内容 |
|---|---|
| `port/` | 配布物の原本。起動スクリプト、`port.json`、利用者向けREADME |
| `patches/0001-…` | SELECT+STARTとSettingsからの終了、Settingsと起動時のライブラリ更新 |
| `patches/0002-…` | SELECT長押しの画面消灯。バックライトの `bl_power` だけを切り替え、v37のスリープと同じ値（4と0）を使う |
| `patches/0003-…` | 小さい画面用の配置。1600×1440の表示が6割未満に縮む画面で使う。それ以上の画面の表示は変えない |
| `patches/0004-…` | アルバム内で選んだ曲から最後までの連続再生。キューをアルバム全曲に入れ替える |
| `patches/0005-…` | R2で次の曲。L2は開始から3秒以内なら前の曲、それ以降は曲の頭から。SDLの軸の動きをボタン操作に変換する |
| `patches/0006-…` | 音声サーバーのないOSでの出力先・出力レート・音量の表示、ヘッドホンやUSB DACが外れたときの一時停止、SettingsからのUSB DACの検索、マウスカーソルの非表示 |
| `patches/0007-…` | B長押し（1秒）で再生画面へ移動、一覧の上下移動のキーリピート、サムネールの保存と先読み、画像の一括取得、ミュート中だけのミュート表示 |
| `patches/mpd/` | MPD本体への変更。曲の切り替え直後に音声デバイスを準備し直す。これがないと、plumOSの音声ルーターが切断と誤認し、曲送りのたびに一時停止する |
| `sources.tsv` | 使うソースの版、URL、SHA-256 |
| `optional-lib.sh` | libpulseとlibasoundを、あれば使う形でリンクするための部品を作る。なくても起動できる |
| `Dockerfile`、`build.sh`、`container-build.sh` | Ubuntu 22.04でのarm64クロスビルド |
| `package.py` | 配布ZIPの組み立て |
| `tests/` | 配布ZIPをそのまま使うホスト検証。`screens.py <幅>x<高さ>` は、同じコンテナで各画面を撮影する（合否は目視） |

## 手順

`<...>` の出力先には、まだ存在しないディレクトリを指定する。

~~~sh
portmaster/build.sh /home/orcinus/GKD-DAP-build/sources <build>
python3 portmaster/package.py --stage <build>/stage \
    --assets /home/orcinus/GKD-DAP-build/phase3c-2/assets --output <package>
portmaster/tests/run.sh <package>/gkdmusic.zip <test>
~~~

コンテナ作成時だけネットワークを使い、Ubuntuのパッケージを取得する。採用した版は `<build>/host-packages.tsv` に残る。コンパイルと検証はネットワークなしで動く。

## 構成

- `GKD Music Player.sh` が専用のMPDを起動し、UIの終了時に止める。ソケットと設定は `/tmp/gkdmusic.*`、索引・キュー・プレイリストは `gkdmusic/conf/` に置く。
- MPDはコーデックとC++ランタイムを静的リンクする。SDL2、SDL2_image、SDL2_ttfは本体のものを使う。libpulseとlibasoundは起動時に読み込み、なくても起動は止まらない。
- 音はPulse互換ソケットから既定の出力先へ送る。ソケットのないOS（ROCKNIXを除く）では、ALSAの `AUDIODEV`（なければ `default`）へ送る。
- plumOSでは `LD_LIBRARY_PATH` を残す（SDL2がそこにしかない）。`/$directory` には `ports` しかないので、音楽フォルダはカード直下の `Music` とする。アプリが本体音量を変えるのは、plumOSでスピーカーとヘッドホンが切り替わったときだけ。
- plumOSの音量は `/run/plumos/volume/current`（0〜20）から読む。出力レートは `/proc/asound` の値で、再生中だけ表示する。
- ヘッドホンの抜き差しは、入力デバイスの `SW_HEADPHONE_INSERT`、ALSAの `Head… Jack`、`/sys/class/extcon` の `HEADPHONE` のうち、あるものを読んで判断する。入力デバイスとALSAのどちらにもないplumOSのRK3326機では、端子の信号線（`gpio2` の22番。ROCKNIXのPixel2用デバイスツリーによる）が空いていれば入力として読む。GKD Pixel2では本体のドライバー（`avrman-hp-det`）が使っていて、extconは変化しないため、`/dev/mem` からレベルのレジスタ（`0xff260050`）を読み取り専用で参照する。見つかったものと状態の変化は、`log.txt` の `Headphone socket:` の行に出る。監視は専用のスレッドが5ミリ秒間隔で行い、抜けたら画面の処理を待たずにMPDへ一時停止を送る（スピーカーから漏れる時間を短くするため）。どれもない機種では一時停止できず、出力先は「内蔵出力（端子不明）」になる。
- plumOSでは、出力先ごとの音量を `conf/volumes`（スピーカー、ヘッドホン、最後の出力先）に記憶し、切り替わったときに `/run/plumos/volume/current` へ書く。下がる場合は、バッファに残った音を捨てるため、再生を一瞬止めてから続ける。前回と同じ出力先で起動したときは、本体の今の音量を優先する。
- アルバムのサムネールは `conf/thumbnails/` に保存する。曲か、同じフォルダの画像の更新日時かサイズが変わると作り直す。消しても作り直される。
- plumOSのGKD Pixel2は、USB端子をふだん充電待ちにしていて、DACに給電しない。`usb-dac.sh` は本体付属の `15-usb-host-reenumerate` を呼んで端子を切り替える。利用者がSettingsで決定を押したときだけ動き、DACを外したときとアプリの終了時に元へ戻す。Wi-Fiアダプターがすでに使っている場合は戻さない。
- 音楽フォルダは読み取るだけ。ReplayGainはタグ済みの値を再生時に適用する。解析とタグ保存はこの版に含めない。
- 描画はv37で動作を確認済みのソフトウェアレンダラーを使う。
- `get_controls` は呼ばない。v37で確認したSDLのボタン配置と、画面に出すボタン名を一致させるため。

## 検証の範囲

実機での確認は [device-test.md](device-test.md) に従う。`tests/` はQEMUのユーザーモード、仮想画面、仮想の音声出力で動く。実機の表示、物理ボタン、音、消灯、スリープ、終了ホットキーの証拠にはならない。

実機での確認結果（利用者の報告）:

| 機種・OS | 報告日 | 確認できたこと | 報告がないもの |
|---|---|---|---|
| GKD PIXEL 2（640×480）・iUX ROCKNIX | 2026-12-17 | 小さい画面用の配置の読みやすさ、ボタン配置（本体のほかのUIとそろっている）、SELECT長押しの消灯、消灯中の再生、ボタンでの復帰 | 終了操作、ヘッドホン、スリープ、長時間再生 |
| GKD PIXEL 2・plumOS | 2026-12-17 | ZIP `c8d58c47…` で起動、画面の向きと色、音、音量ボタン、A/B、SELECT長押しの消灯、SELECT+STARTの終了。不具合6件の報告あり（USB DACから鳴らない、ヘッドホンを抜いても止まらない、曲送りで一時停止、音量・出力レートと音声出力が「-」、カーソルが消えない）。ZIP `4ca3c6c1…` で、曲送り、音量・出力レートの表示、カーソルの非表示を確認。ヘッドホンの検出は不可。ZIP `90ace4f6…` で、サムネールの速さとB長押しを確認（長さは3秒から1秒へ変更の要望）。ヘッドホンの検出は引き続き不可。ZIP `952e3445…` で、ヘッドホンの抜き差しの表示と一時停止、B長押し1秒、キーリピート、サムネールを確認。抜いた直後に一瞬スピーカーから鳴る。ZIP `d8af9e02…` で、抜いてもスピーカーから鳴らないこと、挿しても止まらないことを確認。ZIP `c6f319ed…` で、起動時の再生ボタンの選択、出力先ごとの音量の記憶、挿したときの音の切れ方を確認 | スリープ、長時間再生 |
| 同上・USB DAC | 2026-12-17 | plumOS 0.1.5では、`SNOWSKY Melody` はUSB機器として見えるが、音声デバイスにならない（`snd-usb-audio` を読み込めない）。plumOS内蔵のプレイヤーでも使えず、利用者の判断で対応終了 | — |
| GKD 350H Ultra・v37 | — | — | すべて |

## 公開前に決めること

- UI（`apps/gkd-dap-ui`）の正式なライセンス。決まるまでZIPを公開しない。候補はMIT。
- GPL・LGPLの対応ソースの置き場所。`sources.tsv` の各アーカイブ、`patches/`、このディレクトリのビルド手順が対象。
- PortMaster公式へ申請する場合は、640×480の実機確認、実機の画面写真、各OSでの試験記録、AI利用の申告が別に必要。
