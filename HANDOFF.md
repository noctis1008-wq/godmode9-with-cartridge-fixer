# 引き継ぎメモ — GodMode9 RefFix + Advanced save recovery(godmode9-with-cartridge-fixer)

> **最新**: asr8 + 修正 2 件(ブランチ `reference-fix`。2026-12-19 に正常なアルファサファイアのカートで実機確認: カートの成功・結果画面 A での画像保存・SD コピーの復号の一致・鍵の戻し)— 最後の記録 2026-12-19(記録したら、この行も書き直す)

## ⚠️ ルール(運営者の他のリポジトリと共通。人間も AI も)

1. **記録は絶対。** 作業が終わったら、コミット・公開の前に「作業ログ」のいちばん上に記録を足し、「最新」の行と「現在の状態」「やり残し」を書き直す。
2. **読み返すのは、運営者に指示されたときと、版が上がっているのに気づいたときだけ。** 作業の始めは `git pull` のあと `head -n 4 HANDOFF.md` で「最新」の行だけ見る。
3. 作業ブランチは `reference-fix`(`master-new` は元の Cartridge Fixer)。
4. 利用者のセーブ・`-priv.bin`・ROM・`main` はリポジトリに入れない・ここにも書かない(`tests/asr/.gitignore` が `*.sav`/`*.bin` を止める)。

## 現在の状態

- RefFix(参照イメージでの修復)はまだ実機で最後まで確かめた例がない。ASR は 2026-12-19 に正常な第 6 世代カート(アルファサファイア)で、カートからの通常実行・SD コピーの復号・鍵の戻しを実機で確認済み(下の作業ログ)。壊れたカート・第 7 世代(SPI)・`.dec.sav` が出ないカートは未確認。
- ASR の版は `ci.yml` の VERSION(`build<N>-asr8-<commit>`)と `asrecovery.c` の `ASR_BUILD_TAG` にある。上げるときは両方と README をそろえる。
- テスト: `cd tests/asr && make check`(汎用 788・グルー 249・asr6 サルベージ 43・asr7 単体 39・save_ctr 40。save_ctr のテストは `libssl-dev` が要る)。CI が firm を作って Releases に出す(CI はテストを走らせない)。
- asr6: ポケモンの `main` を復元できなかったとき、(1) 暗号化されたままの `C:/<名前>.sav` を 2KiB ごとに調べ(`asr_raw_survey`)、暗号文でない割合を画面とレポートに出す、(2) 読める部分から `main` のコピーをブロック表で探して 1 つに組み立て(`asr_salvage`)、`0:/gm9/out/ASR_<tid>_<時刻> for NER/main` に書く(Checkpoint には書かない)。NER Pokémon Recovery でそのまま読める(PC 上で確認済み)。

- asr7: (1) カートで `C:/<名前>.dec.sav` が無い(GM9 がセーブの鍵を作れない)とき、`.sav` を選ぶと生データを 2 回読んで比べ、2KiB ごとの分類・データのある 128KB 領域・`.txt`・NCSD のセーブ暗号フラグをレポート `0:/gm9/out/ASR_<tid>_<時刻>_noDec.txt` に書く。送付用フォルダ `ASR_<tid>_<時刻> raw bundle/` は既定「いいえ」。カートと Checkpoint には書かない。(2) SD 上のコピー: `<TID>_v<NN>.dec.sav` はそのまま通常の処理へ。暗号化された `<TID>_v<NN>.sav` は、同じ名前の `-priv.bin`(同じカート。固有 ID が鍵 Y の材料)と `.3ds`/`.trim.3ds`(同じ版なら別カートでも可)があれば、`save_ctr.c` の鍵作成(`SetupCtrSaveKey` に分けた。カートの経路は同じコード)で鍵を作り、本体で復号し、DISA を確かめて隣に `.dec.sav` を書いてから通常の処理へ。終わったら `RefreshVCartSaveCrypto()` で挿してあるカートの鍵を戻す。CARD2 のみ(SPI の暗号化コピーは未対応)。
- asr8(流れの整理。`asrecovery.c` をほぼ書き直し、`AsrNoDec`/`AsrDecryptCopy`/`WriteReport`/`WriteGenReport` を 1 本の `AsrRunAll` にまとめた): 入力の判定 → **確認 1 回**(読むもの・出力フォルダ。B なら何も書かない)→ **事前チェック**(`PreflightRead`/`PreflightText`: 暗号化された生データがあれば `asr_raw_survey`。カートの `C:/<名前>.sav` は必ず 2 回読んで `asr_raw_compare`、SD の `.sav` は 1 回、`.dec.sav` コピーは隣の `.sav` があれば 1 回。SD タイトルと隣に `.sav` の無い `.dec.sav` は「not applicable (already decrypted)」。SPI は .txt の Save Type / ウェアレベリング / サイズ関係で判定し、ページ分類は参考のみ)→ **復号**(`DecryptStage`。カートは従来どおり GM9 の `.dec.sav` を読むだけ。SD の暗号化コピーは従来の鍵作成+`RefreshVCartSaveCrypto()`)→ 復元(ポケモン/汎用)→ **結果画面 1 回**(復号済み画像の保存は同じ画面で A/B、既定 B)。出力は実行ごとに `0:/gm9/out/ASR_<TID>_<時刻>/`: `report.txt`(CRLF、章は 1. input 2. preflight 3. decrypt / key source 4. recovery result 5. outputs written)、`raw/`(復号できないとき自動)、`<TID>_v<NN>.dec.sav`(SD の暗号化コピーの復号結果。元の隣には書かない。`AsrIsCandidate` がそのまま受け付けるので再実行できる)、`NER/main` か `NER/salvage_image.bin`、`files_UNVERIFIED/`(汎用モードで、ハッシュで検証できたファイルが 1 つも無いとき。Checkpoint には書かない)、任意の復号済み画像。Checkpoint の出力・名前・衝突時の選択は従来どおり(衝突時の「Cancel」は結果画面とレポートに書くだけ)。`asr_nodec_text` に引数 `mode` を追加(0 = 復号できない、1 = 復号できる CARD2 の事前チェック、2 = SPI)。
- ARM9 コード領域: asr8 で `__text_e` 0x0807EBD4(asr7 は 0x0807ECF4)、残り 5,164 B(asr7 は 4,876 B、上限 0x08080000)。DATAMEM(`.rodata` に README の入った vram0.tar を含む)は `__bss_end` 0x080FC084、残り 16,252 B(asr7 は 20,428 B。README を足すとここが減るので、README の追記は短く)。firm 913,408 B。
- 遠隔導入用 UniStore: `unistore/GodMode9_RefFix.unistore`(revision 2)。Universal-Updater で QR から追加し、「GodMode9 RefFix (最新版)」を選ぶと、`downloadRelease`(repo `noctis1008-wq/godmode9-with-cartridge-fixer`、asset 名 `^GodMode9_RefFix\.firm$`、`includePrereleases` false = GitHub の `/releases/latest`)で最新リリースの `GodMode9_RefFix.firm` を `sdmc:/luma/payloads/GodMode9_RefFix.firm` に保存する(通常の `GodMode9.firm` は上書きしない)。CI(`ci.yml` の最後の手順)がリリースを出したあと、`unistore/update_unistore.py` で項目の version(`build<N>`)と last_updated を書き換え、revision を 1 増やして、そのファイルだけを `[skip ci]` 付きでコミットする(Universal-Updater の「更新あり」の印のため)。この push は GITHUB_TOKEN なので CI を再び起動しない。**CI での書き換えは動作確認済み**(reffix-34 のあとに f2fc01f「UniStore: record build 34 [skip ci]」が作られ、新しいリリースは増えず、ループもしなかった)。Universal-Updater の実機では未確認。

## やり残し

- 実機での確認(とくに asr6/asr7/asr8 の画面の文字数が下画面に収まるか。asr8 の確認画面は、SD の暗号化コピーでファイルが足りないとき最大 18 行ほど)。
- asr8 の実機確認の残り: `.dec.sav` が出ないカートで `raw/` と `report.txt` が想定どおりか、2 回読みにかかる時間。build 38 で正常なカートの事前チェックが「Raw read check: OK」になるか。(カートの成功と結果画面 A での保存は 2026-12-19 に build 36 で確認済み)
- (2026-12-19 確認済み)asr7 の最重要の実機確認: 正常なカートで、`C:/<名前>.dec.sav` と、SD にコピーした `.sav` + `.trim.3ds` + `-priv.bin` から ASR が作った `.dec.sav` の SHA-256 が一致した。そのあとも `C:` の `.dec.sav` の SHA-256 は変わらず、カートからの再実行も成功(鍵の戻しも OK)。
- asr7 の生データ診断(2 回読み)を、`.dec.sav` が出ないカートで実機確認。
- 2026-12-15 に受け取ったアルファサファイアのカード: 2026-12-20 に再確認(build 38、生データの SHA-256 は毎回同じ edaba9fc…)。生データ 1 MiB のうち中身が違うページは 66 しかない: 固定パターン 1 種(`00 11 00 11…`、320 ページ)、先頭の見出しページ 1 種(12 バイト + 0x00、0x0 と 0x800)、128 KiB の暗号文ブロック 1 つ(0x60000 と 0xE0000、0x1000-0x1FFFF にも同じもの)。つまりカートは 128 KiB 単位の 3 か所に同じブロックを返している(アドレスの不良)。GM9 の鍵の鍵ストリーム(生データ XOR `.dec.sav`)で、そのブロックをどの 2 KiB 位置に当てても平文にならない(0x00 が最大 21/2048 バイト = 乱数並み)。この読み方では復元できるデータは無い。ASR の改善案: 事前チェックで「同じ内容の 128 KiB 領域(ミラー)」を検出して表示する。
- (asr8 で済み)汎用モードでも、すべての実行で生データの確認を出すようにした。
- UniStore での遠隔導入を実機(Universal-Updater)で確かめる。
- (確認済み)CI が UniStore を書き換えて push できること(f2fc01f、ループなし)。
- 流れの整理の残り(項目 1): カートの復号も `C:/<名前>.sav` から自前で行う 1 本の経路にして `RefreshVCartSaveCrypto()` をなくす。**asr7 の SD 復号が実機で `C:` の `.dec.sav` と一致すると確かめてから**。

---

## 作業ログ(新しいものが上)

### 2026-12-19 — Claude(実機テストの結果を記録)
- 運営者が Old 3DS・アルファサファイアのカート(CARD2、正常)で実機テスト。
- テスト 4(build 36): カートの `.sav` から実行 → FULLY VERIFIED(58/58 ブロック CRC OK)、Checkpoint に `main`、結果画面の A で `<TID>_v02.dec.sav` が実行フォルダに保存され、SHA-256 が `C:` の `.dec.sav` と一致。2 回読みは同一。事前チェックが 0xFF の未書き込み部分を chip damage と誤判定 → build 38 で修正。
- テスト 1: `C:` の `.sav`・`-priv.bin`・`.trim.3ds` を `0:/gm9/out` にコピーして SD のコピーから実行 → 実行フォルダの `.dec.sav` の SHA-256 が `C:` の `.dec.sav` と一致(SD 復号の経路は実機でカートと同じ結果)。
- テスト 2: その直後も `C:` の `.dec.sav` の SHA-256 は変わらず、カートからの再実行も成功(`RefreshVCartSaveCrypto()` の鍵の戻しは実機で OK)。
- これで「やり残し」の項目 1(カートの復号も `.sav` から自前で行う一本化)の前提だった実機確認がそろった。

### 2026-12-19 — Claude(事前チェック: 未書き込みの 0xFF を損傷と判定しない)
- やったこと: 運営者の実機テスト(build 36、正常なアルファサファイアのカート、FULLY VERIFIED)で、事前チェックが「chip damage」と出た。生データの 4% が all 0xFF(0x800-0xFFF、0x1800-0x1FFF、0x7C000-0x80FFF、0xFB000-末尾)と「other」1 ページ(0x1000-0x17FF)で、どれもゲームがまだ書いていない場所(IVFC L4 の unhashed 5 ブロック = 0x5000 とも一致)。CARD2 では書いていない場所は 0xFF で返るのが普通。`asr_raw_survey` に `ASR_PG_PART`(暗号文のあとページ末まで 0xFF)を足し、0xFF と PART は「未書き込み(正常)」として、損傷の判定(`ASR_PG_SUSPECT` = 固定パターン + 0x00 + other)から外した。サルベージでは PART ページを読めるページとして扱う。復元の処理は変えていない。
- 確かめたこと: `make check` 全部通過(グルー 252: 実機と同じ配置の合成データで「raw read looks intact」「Raw read check: OK」になる確認を追加)。固定パターン(00 11)の損傷判定のテストは従来どおり通る。firm は CI で作る。実機では未確認。
- 次の人へ: 運営者の了承を得て `reference-fix` に入れた(build 37)。実機で、正常なカートの事前チェックが「Raw read check: OK」になるか確かめる。

### 2026-12-19 — Claude(asr8: 結果画面の A で復号済み画像が保存されない不具合を修正)
- やったこと: 運営者の実機テスト(build 35、カートで成功 → 結果画面で A)で、実行フォルダに `report.txt` しかできなかった。原因は `asrecovery.c` の診断用画像の保存で、GodMode9 の `PathCopy`(第 1 引数は保存先の**フォルダ**。`<フォルダ>/<元の名前>` に書く)に保存先の**ファイル名**を渡していたこと(`<run>/<名前>.dec.sav/<名前>.dec.sav` に書こうとして失敗し、レポートには WRITE FAILED)。完全なパスを受け取る `PathMoveCopy(dp, R->dec, &fl, false)` に変更。版(asr8)と画面・出力は変えていない。
- テストの穴: `tests/asr/glue_host.c` の `PathCopy` のスタブが第 1 引数をファイル名として扱っていたため、テストが通っていた。スタブを GodMode9 と同じ意味(`PathCopy` = フォルダ、`PathMoveCopy` = 完全なパス)に直した。直したスタブで元のコードを動かすと 4 件失敗し(「asr8 cart success + diag: run folder layout ['report.txt']」は実機と同じ症状)、修正後は `make check` 全部通過(汎用 788・グルー 249・サルベージ 43・asr7 39・save_ctr 40)。
- 次の人へ: 実機で、カートの成功後に結果画面で A を押し、実行フォルダに `<TID>_v<NN>.dec.sav` ができて `C:` の `.dec.sav` と SHA-256 が一致するか確かめる。スタブを足すときは GodMode9 本体の引数の意味に合わせること。

### 2026-12-16 — Grok Bot(asr8: ASR の流れの整理)
- やったこと: 運営者の指示「合理化実行」により、提案した整理のうち 2〜5 を実装(1 = カートの復号経路の一本化は、asr7 の実機確認待ちのため手を付けていない。カートの復号経路は変えていない)。2: すべての入力で事前チェック(生データの確認。カートは常に 2 回読み)、診断への 3 つの入口を 1 段にまとめ、成功時もレポートに入れる。3: 実行ごとに 1 つの出力フォルダ `0:/gm9/out/ASR_<TID>_<時刻>/`(`report.txt` 1 つ、章の順番固定)。`raw/` は復号できないとき自動でコピー(約 1 MiB と小さいので確認なし。レポートに明記)。SD の暗号化コピーの `.dec.sav` は出力フォルダへ(元の `.sav` の隣には書かない)。4: 確認は最初の 1 回と、最後の結果画面 1 回(復号済み画像の保存はその画面の A/B、既定 B)。5: 汎用モードの失敗(ハッシュで検証できたファイルが 1 つも無い/何も読めない)では、取り出せたファイルをフォルダ構造のまま `files_UNVERIFIED/` に書き、Checkpoint には書かない。版を asr8 に(`ci.yml`・`ASR_BUILD_TAG`・README 英日・リリース本文)。
- 確かめたこと: `make check` 全部通過(汎用 788・グルー 249・サルベージ 43・asr7 39・save_ctr 40)。グルーは 147 → 249(新しい場合ごとに: フォルダの中身・`report.txt` の章の順番と CRLF・画面の数 2・Checkpoint の有無・カート/A:/B: への書き込みなし(glue_host が `C:` への書き込みも違反として止める)・元ファイルの隣に何も増えない・`0:/gm9/out` には実行フォルダだけ。確認画面で B なら何も書かない。出力フォルダの `.dec.sav` を選び直して再実行できる)。`make release` が通る。実機では未確認。
- 決めたこと: カートは常に 2 回読む(1 MiB 程度をもう 1 回読むだけで、接触不良とチップ故障を見分けられる唯一の方法)。汎用モードの「失敗」は「検証できたファイルが 1 つも無い」に広げた(以前は 1 つも検証できなくても Checkpoint に書いていた。ゴミを Checkpoint から復元してしまわないため)。一部でも検証できれば、従来どおり Checkpoint に書く。
- 次の人へ: 同じ秒に 2 回実行すると同じ出力フォルダを使う(実機ではまず起きない)。DATAMEM が README の分だけ減るので、README の追記は短くする。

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
