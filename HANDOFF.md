# 引き継ぎメモ — GodMode9 RefFix + Advanced save recovery(godmode9-with-cartridge-fixer)

> **最新**: asr6(ブランチ `reference-fix`、2026-12-15)+ UniStore(2026-12-16)— 最後の記録 2026-12-16(記録したら、この行も書き直す)

## ⚠️ ルール(運営者の他のリポジトリと共通。人間も AI も)

1. **記録は絶対。** 作業が終わったら、コミット・公開の前に「作業ログ」のいちばん上に記録を足し、「最新」の行と「現在の状態」「やり残し」を書き直す。
2. **読み返すのは、運営者に指示されたときと、版が上がっているのに気づいたときだけ。** 作業の始めは `git pull` のあと `head -n 4 HANDOFF.md` で「最新」の行だけ見る。
3. 作業ブランチは `reference-fix`(`master-new` は元の Cartridge Fixer)。
4. 利用者のセーブ・`-priv.bin`・ROM・`main` はリポジトリに入れない・ここにも書かない(`tests/asr/.gitignore` が `*.sav`/`*.bin` を止める)。

## 現在の状態

- RefFix(参照イメージでの修復)と ASR(セーブデータ高度復旧)は、どちらも**実機で最後まで確かめた例がまだない**。
- ASR の版は `ci.yml` の VERSION(`build<N>-asr6-<commit>`)と `asrecovery.c` の `ASR_BUILD_TAG` にある。上げるときは両方と README をそろえる。
- テスト: `cd tests/asr && make check`(汎用 788・グルー 97・asr6 サルベージ 43)。CI が firm を作って Releases に出す。
- asr6: ポケモンの `main` を復元できなかったとき、(1) 暗号化されたままの `C:/<名前>.sav` を 2KiB ごとに調べ(`asr_raw_survey`)、暗号文でない割合を画面とレポートに出す、(2) 読める部分から `main` のコピーをブロック表で探して 1 つに組み立て(`asr_salvage`)、`0:/gm9/out/ASR_<tid>_<時刻> for NER/main` に書く(Checkpoint には書かない)。NER Pokémon Recovery でそのまま読める(PC 上で確認済み)。

- 遠隔導入用 UniStore: `unistore/GodMode9_RefFix.unistore`。Universal-Updater で QR から追加し、「GodMode9 RefFix (build 31)」を選ぶと、リリース reffix-31 の `GodMode9_RefFix.firm` を `sdmc:/luma/payloads/GodMode9_RefFix.firm` に保存する(通常の `GodMode9.firm` は上書きしない)。取得先は reffix-31 のタグ付き URL に固定(このブランチへの push ごとに CI が新しいリリースを出すため、`latest` は使わない)。実機では未確認。

## やり残し

- 実機での確認(とくに asr6 の画面の文字数が下画面に収まるか)。
- 2026-12-15 に受け取ったアルファサファイアのカード: 生データの 62% が固定パターン(`00 11 00 11…`、128KB 単位)。同じ結果が何度読んでも出るか、運営者の確認待ち。
- 汎用モードの失敗時にも生データの確認を出すか(いまはポケモンのみ)。
- UniStore での遠隔導入を実機(Universal-Updater)で確かめる。

---

## 作業ログ(新しいものが上)

### 2026-12-16 — Grok Bot
- やったこと: 遠くの知人の CFW 3DS に PC なしで RefFix の firm を入れてもらうため、Universal-Updater 用の UniStore `unistore/GodMode9_RefFix.unistore` を追加(版 3、項目は「GodMode9 RefFix (build 31)」1 つ、`downloadFile` で reffix-31 の `GodMode9_RefFix.firm` を `sdmc:/luma/payloads/GodMode9_RefFix.firm` へ)。コードと版(asr6)は変えていない。
- 確かめたこと: JSON として正しい。形式は Universal-Updater の wiki とソース(storeInfo の version は 3 か 4、`file` に `/` を含めない、スプライトシートは任意)に合わせた。reffix-31 の firm の URL は 200、893,952 B、sha256 はリリースの digest と一致。実機では未確認。
- 次の人へ: このブランチに push すると CI が新しいリリース(reffix-<実行番号>)を出し、`latest` がそちらになる。UniStore は reffix-31 に固定しているので影響しないが、配布するビルドを変えるときは UniStore の URL と表示名も直すこと。

### 2026-12-15 — Claude(https://claude.ai/code/session_01JUok9xt7wAbcW7ReTZmiLq)
- やったこと: asr6。復元に失敗したときの生データ確認(`asr_raw_survey`)と、NER Pokémon Recovery 用の不完全な `main` の組み立て(`asr_salvage`。CRC16 が合うブロックはそのコピーから、他のコピーは自分のブロック表で確かめ、そのときは組み立てた表の CRC16 も書き換える)。`asrecovery.c` の失敗時の流れに組み込み。テスト `tests/asr/salvage_host.c`・`test_salvage.py`・`test_salvage_lib.py`、グルーテスト 2 件。README(英・日)、CI の版を asr6 に。この HANDOFF.md を新しく作った。
- 確かめたこと: `make check` 全部通過(788 / 97 / 43)。ポケモンの判定は NER Pokémon Recovery の走査と同じ 47 匹・同じ位置(公開の試験セーブ 3 つ)。運営者のカードと同じ壊れ方を公開の試験 `main` にかけて組み立てると、NER Pokémon Recovery がボックスの位置・道具・トレーナーごと読めた(実際の DPFS のコピーの位置は未確認なので、実カードでの数は違うはず)。
- 次の人へ: ARM9 のコード領域(512KB)に余裕が少ない。CI のビルドが通るか確認すること。
