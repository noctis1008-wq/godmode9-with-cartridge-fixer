# 引き継ぎメモ — GodMode9 RefFix + Advanced save recovery(godmode9-with-cartridge-fixer)

> **最新**: asr7(ブランチ `reference-fix`、2026-12-16)+ UniStore を最新版の取得に変更(2026-12-16)— 最後の記録 2026-12-16(記録したら、この行も書き直す)

## ⚠️ ルール(運営者の他のリポジトリと共通。人間も AI も)

1. **記録は絶対。** 作業が終わったら、コミット・公開の前に「作業ログ」のいちばん上に記録を足し、「最新」の行と「現在の状態」「やり残し」を書き直す。
2. **読み返すのは、運営者に指示されたときと、版が上がっているのに気づいたときだけ。** 作業の始めは `git pull` のあと `head -n 4 HANDOFF.md` で「最新」の行だけ見る。
3. 作業ブランチは `reference-fix`(`master-new` は元の Cartridge Fixer)。
4. 利用者のセーブ・`-priv.bin`・ROM・`main` はリポジトリに入れない・ここにも書かない(`tests/asr/.gitignore` が `*.sav`/`*.bin` を止める)。

## 現在の状態

- RefFix(参照イメージでの修復)と ASR(セーブデータ高度復旧)は、どちらも**実機で最後まで確かめた例がまだない**。
- ASR の版は `ci.yml` の VERSION(`build<N>-asr7-<commit>`)と `asrecovery.c` の `ASR_BUILD_TAG` にある。上げるときは両方と README をそろえる。
- テスト: `cd tests/asr && make check`(汎用 788・グルー 147・asr6 サルベージ 43・asr7 単体 39・save_ctr 40。save_ctr のテストは `libssl-dev` が要る)。CI が firm を作って Releases に出す(CI はテストを走らせない)。
- asr6: ポケモンの `main` を復元できなかったとき、(1) 暗号化されたままの `C:/<名前>.sav` を 2KiB ごとに調べ(`asr_raw_survey`)、暗号文でない割合を画面とレポートに出す、(2) 読める部分から `main` のコピーをブロック表で探して 1 つに組み立て(`asr_salvage`)、`0:/gm9/out/ASR_<tid>_<時刻> for NER/main` に書く(Checkpoint には書かない)。NER Pokémon Recovery でそのまま読める(PC 上で確認済み)。

- asr7: (1) カートで `C:/<名前>.dec.sav` が無い(GM9 がセーブの鍵を作れない)とき、`.sav` を選ぶと生データを 2 回読んで比べ、2KiB ごとの分類・データのある 128KB 領域・`.txt`・NCSD のセーブ暗号フラグをレポート `0:/gm9/out/ASR_<tid>_<時刻>_noDec.txt` に書く。送付用フォルダ `ASR_<tid>_<時刻> raw bundle/` は既定「いいえ」。カートと Checkpoint には書かない。(2) SD 上のコピー: `<TID>_v<NN>.dec.sav` はそのまま通常の処理へ。暗号化された `<TID>_v<NN>.sav` は、同じ名前の `-priv.bin`(同じカート。固有 ID が鍵 Y の材料)と `.3ds`/`.trim.3ds`(同じ版なら別カートでも可)があれば、`save_ctr.c` の鍵作成(`SetupCtrSaveKey` に分けた。カートの経路は同じコード)で鍵を作り、本体で復号し、DISA を確かめて隣に `.dec.sav` を書いてから通常の処理へ。終わったら `RefreshVCartSaveCrypto()` で挿してあるカートの鍵を戻す。CARD2 のみ(SPI の暗号化コピーは未対応)。
- ARM9 コード領域: asr7 で .text 519,300 B、残り約 4.8KB(`__text_e` 0x0807ECF4、上限 0x08080000)。DATAMEM の残りは約 20KB。
- 遠隔導入用 UniStore: `unistore/GodMode9_RefFix.unistore`(revision 2)。Universal-Updater で QR から追加し、「GodMode9 RefFix (最新版)」を選ぶと、`downloadRelease`(repo `noctis1008-wq/godmode9-with-cartridge-fixer`、asset 名 `^GodMode9_RefFix\.firm$`、`includePrereleases` false = GitHub の `/releases/latest`)で最新リリースの `GodMode9_RefFix.firm` を `sdmc:/luma/payloads/GodMode9_RefFix.firm` に保存する(通常の `GodMode9.firm` は上書きしない)。CI(`ci.yml` の最後の手順)がリリースを出したあと、`unistore/update_unistore.py` で項目の version(`build<N>`)と last_updated を書き換え、revision を 1 増やして、そのファイルだけを `[skip ci]` 付きでコミットする(Universal-Updater の「更新あり」の印のため)。この push は GITHUB_TOKEN なので CI を再び起動しない。実機では未確認。

## やり残し

- 実機での確認(とくに asr6/asr7 の画面の文字数が下画面に収まるか)。
- **asr7 の最重要の実機確認**: 正常なカートで、`C:/<名前>.dec.sav` と、SD にコピーした `.sav` + `.3ds`(または `.trim.3ds`)+ `-priv.bin` から ASR が作った `.dec.sav` が 1 バイトも違わないこと(PC では本物の `save_ctr.c` を合成鍵で動かして一致を確認済み。実機の AES・`DecryptNcch` は未確認)。そのあと、挿してあるカートの `C:/…dec.sav` が引き続き正しく読めること(鍵の戻し)。
- asr7 の生データ診断(2 回読み)を、`.dec.sav` が出ないカートで実機確認。
- 2026-12-15 に受け取ったアルファサファイアのカード: 生データの 62% が固定パターン(`00 11 00 11…`、128KB 単位)。同じ結果が何度読んでも出るか、運営者の確認待ち。
- 汎用モードの失敗時にも生データの確認を出すか(いまはポケモンのみ)。
- UniStore での遠隔導入を実機(Universal-Updater)で確かめる。
- CI が UniStore を書き換えて push できるか(権限・ブランチ保護)を、次の CI の結果で確かめる。

---

## 作業ログ(新しいものが上)

### 2026-12-16 — Grok Bot(UniStore を最新版の取得に変更)
- やったこと: 運営者の指示「ストアファイルも自動で更新」により、`unistore/GodMode9_RefFix.unistore` を reffix-31 固定から最新リリースの取得に変更。`downloadFile` → `downloadRelease`(asset 名は `^GodMode9_RefFix\.firm$` で完全一致、`includePrereleases` false)。項目名を「GodMode9 RefFix (build 31)」から「GodMode9 RefFix (最新版)」へ、version を `latest` に、説明文からも build 31 を外し、revision を 2 に。CI の最後に、リリース後に UniStore の version と last_updated を書き換えて、そのファイルだけをコミットする手順を追加(`unistore/update_unistore.py`)。コードと版(asr7)は変えていない。
- 確かめたこと: JSON として正しい。Universal-Updater のソース(`download.cpp` の `downloadFromRelease`、`script.cpp`)で、`includePrereleases` が false なら `/releases/latest` を読み、asset 名を `std::regex_match` で照合することを確認。「更新あり」の印は、前回ダウンロードしたときの項目の last_updated より、ストアの last_updated が文字列として大きいときに出る(`meta.cpp`)。GitHub API で、リリースはすべて prerelease ではなく、latest は reffix-33 で asset は `GodMode9_RefFix.firm` だけ。スクリプトは手元で動作確認。実機では未確認。
- 次の人へ: この変更の push で CI が新しいリリースを出す。知人には常に最新の、実機で確かめていないかもしれないビルドが入る。

### 2026-12-16 — Grok Bot(asr7)
- やったこと: (1) `.dec.sav` が無いカートの生データ診断(`AsrNoDec`: 2 回読み比べ、分類、128KB 領域、`.txt`、NCSD フラグ、`_noDec.txt` レポート、任意の raw bundle)。(2) SD 上のコピーからの復元: `.dec.sav`(段階 1)と、`.sav` + `.3ds`/`.trim.3ds` + `-priv.bin` の本体内復号(段階 2、CARD2 のみ)。`save_ctr.c` の鍵作成を `SetupCtrSaveKey`(ヘッダー・固有 ID・カート ID・ROM 読み出し関数を受け取る)に分け、カートは `CartRomRead` 経由で同じ処理。新規 `SetupCtrCard2SaveKeyFromDump` / `DecryptCtrCard2SaveBuffer`(`save_ctr.h`)、`RefreshVCartSaveCrypto`(`vcart.c/h`)。`asrcore` に `asr_dump_name` / `asr_raw_compare` / `asr_nodec_text`。`AsrIsCandidate` はカート以外のドライブでは `<16桁hex>_v<数字>.dec.sav` / `.sav` だけ。版を asr7 に(`ci.yml`・`ASR_BUILD_TAG`・README 英日)。
- 確かめたこと: `make check` 全部通過(汎用 788・グルー 147・サルベージ 43・asr7 39・save_ctr 40)。save_ctr のテストは本物の `save_ctr.c` を `tests/asr/ctrstub/` と OpenSSL の合成鍵モデルで動かし、カート経路と SD 経路で鍵 Y・復号結果が一致(keysel 1/2/追加 keysel/`.trim.3ds`/11/未知/非 CARD2/別カートの priv/別の版)。ローカルで `make release` が通る(firm 909,824 B)。実機では未確認。
- 決めたこと: 段階 3(タイトルごとの鍵 Y の表)は作らない(運営者の承認なし。そもそも CARD2 の鍵 Y はカート固有 ID を含むので、表では作れない)。暗号化コピーの復号結果は `.dec.sav` として `.sav` の隣に書く(確認の画面で場所を出す)。
- 次の人へ: ARM9 コード領域の残りは約 4.8KB。


### 2026-12-16 — Grok Bot
- やったこと: 遠くの知人の CFW 3DS に PC なしで RefFix の firm を入れてもらうため、Universal-Updater 用の UniStore `unistore/GodMode9_RefFix.unistore` を追加(版 3、項目は「GodMode9 RefFix (build 31)」1 つ、`downloadFile` で reffix-31 の `GodMode9_RefFix.firm` を `sdmc:/luma/payloads/GodMode9_RefFix.firm` へ)。コードと版(asr6)は変えていない。
- 確かめたこと: JSON として正しい。形式は Universal-Updater の wiki とソース(storeInfo の version は 3 か 4、`file` に `/` を含めない、スプライトシートは任意)に合わせた。reffix-31 の firm の URL は 200、893,952 B、sha256 はリリースの digest と一致。実機では未確認。
- 次の人へ: このブランチに push すると CI が新しいリリース(reffix-<実行番号>)を出し、`latest` がそちらになる。UniStore は reffix-31 に固定しているので影響しないが、配布するビルドを変えるときは UniStore の URL と表示名も直すこと。

### 2026-12-15 — Claude(https://claude.ai/code/session_01JUok9xt7wAbcW7ReTZmiLq)
- やったこと: asr6。復元に失敗したときの生データ確認(`asr_raw_survey`)と、NER Pokémon Recovery 用の不完全な `main` の組み立て(`asr_salvage`。CRC16 が合うブロックはそのコピーから、他のコピーは自分のブロック表で確かめ、そのときは組み立てた表の CRC16 も書き換える)。`asrecovery.c` の失敗時の流れに組み込み。テスト `tests/asr/salvage_host.c`・`test_salvage.py`・`test_salvage_lib.py`、グルーテスト 2 件。README(英・日)、CI の版を asr6 に。この HANDOFF.md を新しく作った。
- 確かめたこと: `make check` 全部通過(788 / 97 / 43)。ポケモンの判定は NER Pokémon Recovery の走査と同じ 47 匹・同じ位置(公開の試験セーブ 3 つ)。運営者のカードと同じ壊れ方を公開の試験 `main` にかけて組み立てると、NER Pokémon Recovery がボックスの位置・道具・トレーナーごと読めた(実際の DPFS のコピーの位置は未確認なので、実カードでの数は違うはず)。
- 次の人へ: ARM9 のコード領域(512KB)に余裕が少ない。CI のビルドが通るか確認すること。
