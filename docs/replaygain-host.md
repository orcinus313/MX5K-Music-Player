# ReplayGain　ホスト実装・検証

## 再生時

Phase 3C-7のUIソースから独立したアプリ作業領域を作成。設定の「再生設定」にoff、track、album、autoを追加した。UIはlibmpdclient経由でMPDに設定し、MPDから読んだ実効値を表示する。成功時だけ既存のUI設定に隣接する `.replaygain` ファイルを原子的に更新し、再接続時に復元する。外部クライアントの変更も実効表示へ反映する。AArch64のQEMUで既存コントローラーのボタン割り当てを模擬して、設定画面からalbumに切り替わることと、状態ファイルの保存を確認した。

MPDのsoftware ReplayGainは音声出力前のPCMに適用される。ミキサーやPipeWireの音量、ミュート、出力先を直接変更しない。合成FLACにTrack +20 dB・Peak 0.75、Album −9 dBを設定し、MPDの `replaygain_limit=yes` でFIFO PCMを比較。16-bitピークはoff 18,999、track 25,329、album 6,738。autoは制御・同期を確認し、シャッフルとの組み合わせによる聴感は未測定。Phase 4Cの仮想出力は0%・ミュートで、実機ごとの出力制限や音質は今回未検証。

[UIソース](/home/orcinus/GKD-Music-Player/apps/gkd-dap-ui/src/player.cpp) · [MPD制御・PCM・SDL入力ログ](/home/orcinus/GKD-Music-Player-build/replaygain/playback-verified.log) · [MPDプロトコル](https://www.musicpd.org/doc/protocol/) · [MPDユーザーマニュアル](https://mpd.readthedocs.io/en/latest/user.html)

## 解析と書き込み

Buildrootにrsgain 3.4とlibebur128 1.2.6を登録。別出力でAArch64 musl向けにクロスビルドし、QEMUで起動・解析・書き込みを確認。ホストCLIは曲、アルバム、選択フォルダを指定できる。フォルダ内では保存先ディレクトリでグループ化し、同じタグの2020側と2026側を混ぜない。2020側のAlbum Gainは−0.35 dB、2026側は−9.58 dB。Track/AlbumのGainとPeakをプレビューに記録する。CLIは作業グループの進捗、失敗理由、中断を表示する。MPDソケットを指定した場合は、対応する選択曲が再生中なら解析を保留する。再生と書き込みの競合は、書き込み先を未公開のコピーに限定して回避する。

プレビューのSHA-256を明示指定し、入力のSHA-256を再確認してから、新規領域内のコピーだけに書き込む。既存ReplayGain情報がある曲、読み取り専用ファイル、対象外の形式、リンクは保護する。書き込み後のGain・Peak値と、元の音声からデコードしたPCM、既存タグ、アートを確認してから、新しい出力フォルダを排他的に公開する。空き容量の事前確認とI/Oエラー時の中止を実装。検証済みファイルとディレクトリを同期し、最終名への変更は1回。電源が失われる試験は行っていない。強制中断時は隠しステージングディレクトリが残る可能性がある。元のライブラリや公開済みの出力を上書きしない設計。必要に応じ、公開後に認証済みのローカルMPDへ対象フォルダの更新を依頼する。更新失敗時は公開済みコピーとDB更新の失敗を区別して報告する。

| 形式 | 解析 | コピーへ書き込み |
|---|---|---|
| FLAC | Track・Albumを確認 | Gain/Peak、PCM、既存タグ、埋め込みアートを確認 |
| MP3 | 確認 | 同上。検証用ID3v2.4とAPICを使用 |
| Ogg Vorbis | 確認 | 同上。Vorbisコメントと埋め込み画像を使用 |
| AAC入りM4A | 確認 | 同上。MP4のアートとタグを使用 |
| WAV | 確認 | 禁止を確認 |
| ADTS AAC | rsgain 3.4で非対応 | 対象外。WAVとともに書き込み許可リストに含めない |

元の合成ライブラリのSHA-256一致を確認。日本語パスと長いファイル名、既存タグの保護、誤った確認値の拒否、Ctrl-C時のスキャン終了、MPDのDB更新、選択曲再生中の拒否を確認。PCM比較は今回の16-bit合成素材に合わせた。24/32-bitファイルの全精度検証は今後の項目。

[解析・書き込みCLI](/home/orcinus/GKD-Music-Player/scripts/gkd-replaygain.py) · [検証ログ](/home/orcinus/GKD-Music-Player-build/replaygain/copies-final.log) · [rsgain公式資料](https://github.com/complexlogic/rsgain)

## 採用版と参考性能

- rsgain 3.4はBSD-2-Clause、libebur128 1.2.6はMIT。公開タグからのアーカイブとライセンスファイルをBuildrootハッシュに固定した。fmt 12のヘッダー互換と、名前付きロケールのないmusl向けフォールバックをパッチで管理する。
- Buildrootの依存版はFFmpeg 6.1.5（LGPL-2.1+等、GPL/nonfreeは無効）、TagLib 2.3.1（LGPL-2.1またはMPL-1.1）、fmt 12.2.0（MIT with exception）、inih r62（BSD-3-Clause）。配布時は著作権表示・ライセンスを添え、FFmpeg/TagLib等に適用される条件とソース提供方法を別途確認する。本段階は非公開。
- ホスト検証CLIはMutagen 1.47.0（GPL-2.0-or-later）をメタデータ照合に使用。BuildrootのアプリやPhase 4Cイメージに組み込んでいない。PyPI wheel SHA-256 `edd96f50c5907a9539d8e5bba7245f62c9f520aef333d13392a79a4f70aca719`。
- 合成FLAC 2アルバム（計12秒）を解析したホストQEMU測定は約0.67秒、約18倍速。CPUは実行全体で約1論理コア相当、最大RSS 29,996 KiB。アルバムごとのスキャナー処理は約26～30倍速。実機の性能値ではない。

[Buildrootパッケージ](/home/orcinus/GKD-Music-Player/br2-external/package/gkd-rsgain/gkd-rsgain.mk) · [再ビルド手順](/home/orcinus/GKD-Music-Player/scripts/build-replaygain.sh) · [測定値](/home/orcinus/GKD-Music-Player-build/replaygain/smoke-01/analysis-combined-time.log) · [Mutagen配布情報](https://pypi.org/project/mutagen/1.47.0/)

## 残っている範囲

解析・プレビュー・コピーへの書き込みはホストCLIとして実装済み。DAP上の解析画面、曲・アルバムの入力選択、端末内の実ライブラリへのタグ反映は未実装。実ライブラリを対象とする場合は、表示した結果をユーザーが操作する画面、再生ワーカーとの排他、ファイルシステムごとの原子操作・復旧試験が必要。今回のテストは合成音源と専用ディレクトリだけで行い、ユーザーの実音源・v37試験microSD・Buildroot試験microSD・Phase 4A/4Cイメージを変更していない。既存GKD-DAPのステージ済み42件を照合した。

### ホストCLIの使い方

解析と書き込みは別コマンド。 `RSGAIN` と `FFMPEG` には、ホスト上の各実行ファイルまたはQEMU用の実行ラッパーを指定する。書き込み先の親は事前に作成し、出力ディレクトリ自身は新規とする。

```sh
python3 scripts/gkd-replaygain.py analyze --root "$TEST_LIBRARY" \
  --scope album --selection '2020/同名アルバム' \
  --scanner "$RSGAIN" --plan "$PREVIEW_JSON"

python3 scripts/gkd-replaygain.py write-copy --plan "$PREVIEW_JSON" \
  --confirm "$REVIEWED_PLAN_SHA256" --scanner "$RSGAIN" \
  --decoder "$FFMPEG" --output "$NEW_COPY_DIRECTORY"
```

MPDの状態を確認する場合、解析に `--mpd-socket` を指定する。そのMPDのmusic directoryは `--root` と一致させる。検証済みコピーをMPDの別の管理領域に公開する場合は、書き込みに `--mpd-socket` と `--mpd-root` を指定する。
