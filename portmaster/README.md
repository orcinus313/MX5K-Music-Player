# PortMaster版

`apps/gkd-dap-ui` を、v37などのROCKNIX系OSからPortMasterのアプリとして起動するための一式。独立Buildrootのビルドやイメージとは無関係に作れる。元のUIソースは変更せず、ビルド時のコピーに `patches/` を当てる。

| パス | 内容 |
|---|---|
| `port/` | 配布物の原本。起動スクリプト、`port.json`、利用者向けREADME |
| `patches/0001-…` | SELECT+STARTとSettingsからの終了、Settingsと起動時のライブラリ更新 |
| `patches/0002-…` | SELECT長押しの画面消灯。バックライトの `bl_power` だけを切り替え、v37のスリープと同じ値（4と0）を使う |
| `patches/0003-…` | 小さい画面用の配置。1600×1440の表示が6割未満に縮む画面で使う。それ以上の画面の表示は変えない |
| `patches/0004-…` | アルバム内で選んだ曲から最後までの連続再生。キューをアルバム全曲に入れ替える |
| `patches/0005-…` | R2で次の曲。L2は開始から3秒以内なら前の曲、それ以降は曲の頭から。SDLの軸の動きをボタン操作に変換する |
| `sources.tsv` | 使うソースの版、URL、SHA-256 |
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
- MPDはコーデックとC++ランタイムを静的リンクする。SDL2、SDL2_image、SDL2_ttf、libpulseは本体のものを使う。
- 音はPulse互換ソケットから既定の出力先へ送る。アプリは本体音量を変更しない。
- 音楽フォルダは読み取るだけ。ReplayGainはタグ済みの値を再生時に適用する。解析とタグ保存はこの版に含めない。
- 描画はv37で動作を確認済みのソフトウェアレンダラーを使う。
- `get_controls` は呼ばない。v37で確認したSDLのボタン配置と、画面に出すボタン名を一致させるため。

## 検証の範囲

実機での確認は [device-test.md](device-test.md) に従う。`tests/` はQEMUのユーザーモード、仮想画面、仮想の音声出力で動く。実機の表示、物理ボタン、音、消灯、スリープ、終了ホットキーの証拠にはならない。

実機での確認結果（利用者の報告）:

| 機種・OS | 報告日 | 確認できたこと | 報告がないもの |
|---|---|---|---|
| GKD PIXEL 2（640×480）・iUX ROCKNIX | 2026-12-17 | 小さい画面用の配置の読みやすさ、ボタン配置（本体のほかのUIとそろっている）、SELECT長押しの消灯、消灯中の再生、ボタンでの復帰 | 終了操作、ヘッドホン、スリープ、長時間再生 |
| GKD 350H Ultra・v37 | — | — | すべて |

## 公開前に決めること

- UI（`apps/gkd-dap-ui`）の正式なライセンス。決まるまでZIPを公開しない。候補はMIT。
- GPL・LGPLの対応ソースの置き場所。`sources.tsv` の各アーカイブ、`patches/`、このディレクトリのビルド手順が対象。
- PortMaster公式へ申請する場合は、640×480の実機確認、実機の画面写真、各OSでの試験記録、AI利用の申告が別に必要。
