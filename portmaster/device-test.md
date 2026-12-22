# PortMaster版 実機確認の手順（GKD 350H Ultra・v37）

対象のZIP: `portmaster/dist/mx5kmusic.zip`
SHA-256: `68098e01a1ba74c9783c9ac2182b202a5ebb87a26fc14b7a6c36d3f01f38635f`

所要時間の目安は30〜40分。最初はアプリのフォルダに置いた数曲だけを使い、最後に本来の音楽フォルダへ切り替える。

## このテストで変わるもの

- 追加されるのは `roms/ports` の `MX5K Music Player.sh` と `mx5kmusic` フォルダの2つ。試験曲、設定、記録もこのフォルダに入る。
- ゲームUIが、一覧にこのアプリの項目を追加することがある。
- システム領域、起動設定、音楽ファイル、内蔵ストレージは変更しない。イメージの書き込みや初期化の操作は、この手順にはない。

Phase 4D-Zのデータカード（ラベル `Recovery`）とUSB DACは接続しない。

## すぐに中止する条件

次のどれかが起きたら、SELECT + STARTで終了し、「5. 記録を回収する」へ進む。

- 予期しない大きな音、異音、音量ボタンが効かない
- 本体の異常な発熱、勝手な再起動、カードのエラー表示
- 終了してもゲームUIに戻らない。L、START、SELECTの順に押したままにして10秒待つ。それでも戻らなければ通常の電源操作で止め、何をしたかを記録する

## 1. 準備

1. 大事なセーブデータなど、失って困るものがカードにあれば先にバックアップする。
2. 本体を充電し、v37のSDで起動する。
3. ゲームUIの「Ports」に PortMaster があることを確認し、**一度起動して終了する**。初回はここで必要なファイルが展開される。更新を勧められても、このテストでは更新しない。
4. 本体の音量を最小近くまで下げる。ヘッドホンは外しておく。
5. 本体のネットワーク設定でWi-FiとSSHを有効にし、IPアドレスを控える。

以下のコマンドはPCのPowerShellで実行する。最初の行のIPアドレスを書き換える。パスワードを聞かれたら自分で入力する。同じウィンドウを最後まで使う。

```powershell
$gkd = "root@192.168.0.0"
```

```powershell
ssh $gkd 'ls -l /storage/roms/ports/PortMaster/control.txt; ls -d /storage/roms/ports/mx5kmusic; df -h /storage/roms'
```

期待する結果:

- `control.txt` が表示される。出なければ手順3をやり直す。
- `mx5kmusic` は「No such file」になる。**すでに存在する場合は上書きせず、ここで止める。**
- 空きが100MB以上ある。

## 2. 入れる

```powershell
scp "\\wsl.localhost\Ubuntu\home\orcinus\GKD-Music-Player\portmaster\dist\mx5kmusic.zip" "${gkd}:/tmp/"
```

```powershell
ssh $gkd 'sha256sum /tmp/mx5kmusic.zip'
```

この値が冒頭のSHA-256と同じことを確認してから展開する。`-n` を付けているので、既存のファイルは上書きしない。

```powershell
ssh $gkd 'cd /storage/roms/ports && unzip -n /tmp/mx5kmusic.zip && chmod +x mx5kmusic/bin/* && mkdir -p mx5kmusic/conf mx5kmusic/test-music && echo MUSIC_DIR=/storage/roms/ports/mx5kmusic/test-music > mx5kmusic/conf/config.ini && rm /tmp/mx5kmusic.zip && sync'
```

起動する前に、v37の部品で動かせるかを調べる。音は出ず、画面も変わらない。

```powershell
ssh $gkd 'cd /storage/roms/ports/mx5kmusic/bin && /lib/ld-linux-aarch64.so.1 --list ./gkd-dap-ui; /lib/ld-linux-aarch64.so.1 --list ./mpd; ./mpd --version | head -n 1'
```

期待する結果: `not found` が1つもなく、最後に `Music Player Daemon 0.24.13` と出る。違う場合は起動せず、出力を記録して止める。

試験曲は、普段聴いている曲の**コピー**を3〜5曲選ぶ。FLACとMP3を含め、1曲は日本語の曲名、1曲はジャケット画像付きにする。コマンドの曲のパスを書き換え、曲ごとに繰り返す。

```powershell
scp "C:\Music\sample.flac" "${gkd}:/storage/roms/ports/mx5kmusic/test-music/"
```

最後に本体を再起動する（またはゲームUIの設定からゲームリストを更新する）。「Ports」に MX5K Music Player が出れば準備完了。

> SSHを使わない場合は、ZIPをPCで展開し、中の2項目を普段ゲームを入れている場所の `roms/ports` にコピーする。`mx5kmusic` の中に `test-music` と `conf` を作り、`conf/config.ini` に上と同じ `MUSIC_DIR=` の1行を書く。この方法では起動前の確認を省くことになる。

## 3. 確認する

上から順に行う。ボタン名は本体の刻印。結果欄に「○」「×」と気付いたことを書く。

### 起動と表示

| # | 操作 | 期待する結果 | 結果 |
|---|---|---|---|
| 1 | Portsから起動する | 画面全体に表示され、**音は出ない** | |
| 2 | 画面を見る | 文字や端が欠けない。下に「MPD 接続済み」と出る | |
| 3 | 上部の情報を見る | 音量と電池残量が本体の状態と合う | |
| 4 | L / R を押す | Now Playing、Library、Queue、Settingsが切り替わる | |
| 5 | 下の操作案内を見る | 「B 決定」と出て、実際にBで決定、Aで戻る | |

### 再生

| # | 操作 | 期待する結果 | 結果 |
|---|---|---|---|
| 6 | Library →「全曲」を開く | 入れた曲がすべて並び、日本語が正しく読める | |
| 7 | 音量を最小近くにしたまま、Bで1曲再生する | スピーカーから小さく音が出る | |
| 8 | 本体の音量ボタンを少しずつ押す | 音量がなめらかに変わる | |
| 9 | 各形式の曲を再生する | どの曲も途切れず、雑音もない | |
| 10 | START を2回押す | 一時停止し、続きから再開する | |
| 11 | Now Playingで前曲・次曲・シークを試す。L2・R2も1回ずつ押す | 操作どおりに動き、ジャケットも表示される。R2は次の曲に変わる。L2は、曲の開始から3秒以内なら前の曲、それ以降は同じ曲の頭に戻る | |

### ヘッドホン

| # | 操作 | 期待する結果 | 結果 |
|---|---|---|---|
| 12 | 一時停止し、**耳に着けずに**有線ヘッドホンを挿して再開する | ヘッドホン側から音が出る。音量を確かめてから着ける | |
| 13 | 一時停止してから抜く | 大きな音やノイズが出ない | |

### 画面の消灯とスリープ

画面が消えたまま戻らなくなったら、電源ボタンを短く1回押し、数秒待ってもう1回押す。本体のスリープと復帰の処理が画面を点け直す。それでも戻らなければ、SELECTを押しながらSTARTで終了する。

| # | 操作 | 期待する結果 | 結果 |
|---|---|---|---|
| 14 | 再生中にSELECTを約1秒押し続け、離す | 画面だけが消え、離しても消えたまま。音は途切れない | |
| 15 | 消灯したまま音量ボタンを押す | 音量が変わる。**画面が点いたかどうかも書く** | |
| 16 | 消灯したまま5分待つ | 音が続く | |
| 17 | 十字キーの下を1回押す | 画面が元の明るさで戻り、選択は動かない。もう1回押すと動く | |
| 18 | 再生中に電源ボタンを短く1回押し、10秒後にもう1回押す | スリープして音が止まり、復帰後に画面と操作が戻る | |
| 19 | もう一度SELECT長押しで消灯し、離さずにSTARTを押す | 画面が点き、音が止まってゲームUIに戻る。確認後、アプリを起動し直す | |

> **18の注:** v37の初期設定では、スリープから約15分で電源が切れることがある。長く放置しない。
>
> **自動消灯について:** v37の自動消灯はゲームUI側の機能なので、Portsから起動した場合は、放置しても消灯しない可能性が高い。放置で消えた場合は、かかった時間と、ボタンで戻ったかどうかを記録する。

### 終了と再起動

| # | 操作 | 期待する結果 | 結果 |
|---|---|---|---|
| 20 | 再生中に、SELECTを押しながらSTART | 音が止まり、ゲームUIに戻る | |
| 21 | ゲームUIで十字キーと決定を試す | 普段どおり動く | |
| 22 | もう一度起動する | 音は出ず、前回の曲が一時停止で残っている | |
| 23 | Settings →「アプリを終了」 | ゲームUIに戻る | |
| 24 | もう一度起動して再生し、L、START、SELECTの順に押して保持 | 本体の終了機能でゲームUIに戻り、音も止まる | |

24が終わったら、残っているものがないかを調べる。

```powershell
ssh $gkd 'ps w | grep mx5kmusic | grep -v grep; ls -d /tmp/mx5kmusic*'
```

期待する結果: プロセスは1つも出ず、`/tmp/mx5kmusic*` は「No such file」になる。

## 4. 本来の音楽フォルダで試す

1〜13と20〜24に問題がないときだけ進む。アプリは音楽フォルダを読み取るだけで、書き込まない（「Wi-Fiで曲を転送」で曲を送ったときと、Xの長押しでファイルを削除したときを除く。この手順ではどちらも使わない）。

1. 設定を外して、既定の `roms/music` に切り替える。別の場所を使っている場合は、`mv` の代わりに `conf/config.ini` の `MUSIC_DIR=` をその絶対パスに書き換える。

   ```powershell
   ssh $gkd 'cd /storage/roms/ports/mx5kmusic/conf && mv config.ini config.ini.test'
   ```

2. 起動し、Libraryの「データベース更新中」が消えるまで待つ。かかった時間と曲数を記録する。
3. 同じ名前のアルバムが、フォルダごとに分かれて並ぶことを確認する。
4. 30分ほど続けて再生し、音切れ、発熱、電池の減り方を記録する。
5. SELECT + STARTで終了する。

## 5. 記録を回収する

`log.txt` は起動するたびに上書きされる。問題が起きたら、**次に起動する前に**回収する。

```powershell
scp "${gkd}:/storage/roms/ports/mx5kmusic/log.txt" "$env:USERPROFILE\Desktop\mx5kmusic-log.txt"
```

ログには曲のファイル名が含まれる。公開の場に貼る前に確認する。

`log.txt` がない、または起動してすぐゲームUIに戻る場合は、次の結果も残す。

```powershell
ssh $gkd 'ls -la /storage/roms/ports/mx5kmusic /storage/roms/ports/PortMaster/control.txt; mount | grep roms'
```

## 6. 元に戻す

アプリを終了してから削除する。`mx5kmusic` の中の試験曲、プレイリスト、お気に入りも消え、元に戻せない。本来の音楽フォルダには影響しない。

```powershell
ssh $gkd 'ls -d /storage/roms/ports/mx5kmusic /storage/roms/ports/MX5K\ Music\ Player.sh'
```

表示された2つだけを消すことを確認してから実行する。

```powershell
ssh $gkd 'rm -r /storage/roms/ports/mx5kmusic && rm /storage/roms/ports/MX5K\ Music\ Player.sh && sync'
```

本体を再起動し、Portsから項目が消えたことを確認する。SSHを普段使わないなら無効に戻す。

## 合否の判断

- **合格:** 1〜24がすべて○で、「4.」でも音切れがない。
- **保留:** ×が14〜17または19だけ。再生には使えるが、消灯機能の修正が必要。
- **不合格:** 中止条件に当たった、音が出ない、終了後に音やプロセスが残る、ゲームUIを操作できない、終了後も画面が暗い。
