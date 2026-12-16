> **This is a modified version: GodMode9 Cartridge Fixer + "Fix with reference image" (RefFix) + "Advanced save recovery" (ASR).**
> It is based on [skawo/GodMode9-with-Cartridge-Fixer](https://github.com/skawo/GodMode9-with-Cartridge-Fixer) 2.00,
> which is based on [d0k3/GodMode9](https://github.com/d0k3/GodMode9). All credit for those goes to their authors.
> The additions are **experimental and not yet proven on real hardware**: a full repair confirmed by Verify has not
> been completed yet. Use it only on cartridges that are already broken, and keep your own backups.
> Download: [GodMode9_RefFix.firm](https://github.com/noctis1008-wq/godmode9-with-cartridge-fixer/releases/latest/download/GodMode9_RefFix.firm)
> · [What changed](#changes-in-this-version-reffix) · [Advanced save recovery](#advanced-save-recovery-asr--セーブデータ高度復旧) · Japanese summary: [日本語](#日本語の概要)

<h1>Nintendo 3DS Cartridge Fixer</h1>

3DS cartridges contain a NAND flash chip, which, if unused for long periods of time, may become corrupted. Thankfully, the controller chip has an error correction function which can restore the corrupted data. 

This fork of GodMode 9 has been edited to make more extensive use of this functionality; the program can now scan the cartridge for errors, and if they're found, will re-read the offending chunk of data while running the refresh function until it hopefully corrects itself. If your cartridge appears to load infinitely, or frequently crashes from non-gameplay-related reasons, this tool has a chance to fix it.

<h2>Warning: This is EXPERIMENTAL software. This might not fix your cartridge, and while it shouldn't make them worse, there are no guarantees.</h2>

## Changes in this version (RefFix)

Everything from the original Cartridge Fixer 2.00 is unchanged and still available. Added:

| Change | Files |
|---|---|
| **Fix with reference image**: compares the cartridge with a verified `.3ds` or a `.crh` hash file sector by sector (0x200 bytes) and re-reads with refresh only the sectors that differ, round-robin | `arm9/source/utils/cartref.c/.h` (engine), `arm9/source/utils/cartfixref.c/.h` (GodMode9 front end), `arm9/source/godmode.c` (menu) |
| **.crh reference hash files** (~1/64 of the image): NCSD/NCCH headers + 8 bytes of SHA-256 per sector; created on a PC (`tools/make_crh.py`) or from a healthy cartridge (**Create reference hash (.crh)**) | `arm9/source/utils/cartrefhash.h`, `tools/make_crh.py` |
| Decrypted reference images are supported (cartridge data is decrypted before comparing) | `cartfixref.c` |
| Safety checks: per-partition match of layout and NCCH header, warning when a quarter or more of all sectors differ, decryption self-test | `cartfixref.c` |
| Pause/resume (`SD:/gm9/out/cartref_<titleid>.dat`), auto start 10 s after the scan, optional auto retry rounds, time estimate, fixed-per-round history | `cartfixref.c`, `cartref.c` |
| Detailed log in `SD:/luma/payloads/log/`; file browser starts in `SD:/luma/payloads/hash/` | `cartfixref.c` |
| `CTR_GetRefreshCount()` | `arm9/source/gamecart/command_ctr.c/.h` |
| Host unit tests for the engine and the `.crh` format | `tests/cartref/` |
| **Advanced save recovery (ASR)**: reads the save of a Pokémon cartridge (X/Y/OR/AS/Sun/Moon/Ultra Sun/Ultra Moon) and writes the game's `main` to Checkpoint's save folder, switching to salvage mode if the save is damaged ([details](#advanced-save-recovery-asr--セーブデータ高度復旧)) | `arm9/source/utils/asrcore.c/.h` (parsing and recovery), `arm9/source/utils/asrecovery.c/.h` (GodMode9 front end), `arm9/source/godmode.c` (menu) |
| `__assert_func` replaced by a plain `abort()` (newlib's printed to `stderr` - the null device on the 3DS - and pulled the whole integer printf engine into the ARM9 code region): frees ~10.9 KB of the 512 KB ARM9 code limit | `arm9/source/utils/assertstub.c` |
| Lua's `stderr` message macro is a no-op (stderr was always discarded on the 3DS); this keeps newlib's second printf engine out of the ARM9 code region, which ASR would otherwise overflow | `arm9/source/lua/lauxlib.h` |
| **ASR generic mode**: any 3DS cartridge title (no per-title support): automatic flash detection, every file of the save extracted with its folders, each file verified against the IVFC hash tree | `arm9/source/utils/asrcore.c` (generic section), `asrecovery.c` |
| **ASR for digital (eShop) titles**: the save on the SD card (`[A/B]:/title/00040000/<id>/data/00000001.sav`) is handled like a cartridge save (Pokémon dedicated path or generic mode); CARD2 wording | `asrecovery.c`, `asrcore.c` (default-layout size guard) |
| **ASR raw survey + partial main for NER Pokémon Recovery (asr6)**: when a Pokémon save cannot be recovered, the raw cart read is checked page by page (is it really encrypted save data?) and a partial, UNVERIFIED `main` is rebuilt from the readable copies for NER Pokémon Recovery / PKHeX ([details](#when-recovery-fails-raw-check-and-partial-data-asr6)) | `asrcore.c` (`asr_raw_survey`, `asr_salvage`), `asrecovery.c` |
| **ASR without `.dec.sav` and from SD copies (asr7)**: when GodMode9 cannot set up a cart's save crypto (no `.dec.sav`), the raw `.sav` is diagnosed instead (page classes, 128 KiB regions, two reads compared, report, optional bundle for a rescuer); copies of cart dumps on the SD card can be recovered: `<titleid>_v<NN>.dec.sav`, or the encrypted `<titleid>_v<NN>.sav` + `.3ds`/`.trim.3ds` + `-priv.bin` (decrypted on the console with the same key code as for the cart) ([details](#no-decsav-and-save-copies-on-the-sd-card-asr7)) | `asrecovery.c`, `asrcore.c` (`asr_dump_name`, `asr_raw_compare`, `asr_nodec_text`), `gamecart/save_ctr.c` (key setup from a buffer), `virtual/vcart.c` |
| **ASR: one flow, one output folder per run (asr8)**: one confirmation and one result screen; raw read check (preflight, two reads on a cart) in every report; every by-product of a run in `0:/gm9/out/ASR_<titleid>_<time>/` (`report.txt` with 5 sections, `raw/` copied automatically when nothing can be decrypted, `NER/`, `files_UNVERIFIED/` when generic mode cannot verify a single file, the decrypted SD copy); nothing is written next to the source files ([details](#one-flow-one-output-folder-per-run-asr8)) | `asrecovery.c` |
| Host test harness for the ASR core and glue (synthetic images only) | `tests/asr/` |
| CI ships `GodMode9_RefFix.firm` and publishes it as a release (version string `build<N>-asr8-<commit>`) | `.github/workflows/ci.yml` |

**Notes and risks**

- The repair relies on the same cartridge refresh command as the original fixer and sends it many times. Its long-term effect on cartridges is unknown.
- Do **not** share `.crh` files: besides hashes they contain copies of the game's NCSD/NCCH headers. Make your own from your own cartridge or dump.
- Do not share game images (`.3ds`) either.

## 日本語の概要

この版は、GodMode9 Cartridge Fixer 2.00 に「Fix with reference image（正常なデータとの照合による修復）」を追加した**実験的な改造版**です。実機で最後まで修復しVerifyが通った例はまだありません。すでに壊れたカートリッジにだけ使い、バックアップを取ってから使ってください。

- 正常な `.3ds`（暗号化・復号済みどちらでも可）か、`.crh` ハッシュファイルと照合し、違うセクタだけをリフレッシュしながら読み直します。
- `.crh` はPC（`tools/make_crh.py`）か、正常なカートリッジ（「Create reference hash (.crh)」）から作れます。`SD:/luma/payloads/hash/` に置くと選びやすくなります。
- 中断・再開、スキャン後の自動開始、自動リトライ、残り時間の目安、ラウンドごとの修復数の表示に対応しています。
- すべてのセクタが直ったら、自動でVerifyして結果をログに記録し、30秒後に電源を切ります（A：すぐ切る、B：取り消し）。
- ログは `SD:/luma/payloads/log/` に保存されます。
- `.crh` や `.3ds` は他人と共有しないでください。
- ポケモンのセーブ復旧機能「Advanced save recovery」（X/Y/ORAS/SM/USUM対応。他の3DSソフトも汎用モードで全ファイル取り出し可）も内蔵しています。詳しくは[こちら](#advanced-save-recovery-asr--セーブデータ高度復旧)。

## Usage

1. Install **Luma CFW** if it is not already installed.

2. Download the compiled `.firm` file from the **Releases** section and copy it to:

   ```text
   SD:/luma/payloads/
   ```
2. Download the `.lua` file from the **Releases** section and copy it to:

   ```text
   SD:/gm9/luascripts
   ```
   (Create the folder if it doesn't exist)
   
3. Insert the SD card into the 3DS, then power it on while holding **START**.

4. If a payload menu appears, select **GodMode Refresh firm**.  
   If no menu appears, continue normally.

5. Select:

   ```text
   GAMECART
   ```

6. A list of files should appear.

   - If no files are shown:
     - Remove and reinsert the game cartridge
     - Try again

7. Select the file ending in:

   ```text
   .3ds
   ```

   **Do not select:**

   ```text
   .trim.3ds
   ```

8. Select:

   ```text
   NCSD image options...
   ```

9. Select:

   ```text
   Verify
   ```

This checks whether the cartridge has this specific type of corruption or whether a different issue is causing the problem.

### If verification succeeds

If you're experiencing an issue while playing the game, then it's not related to the cartridge itself. Try to delete and re-download the update data (if there is any). Issue could also be related to your Luma CFW settings/Locale Settings for this particular game. Could also be your save file (make sure to back up the save with Checkpoint before trying to delete it!)

### If verification fails

1. Return to:

   ```text
   NCSD image options
   ```

2. Select:

   ```text
   Fix cartridge corruption
   ```

3. If **Fix cartridge corruption** is missing:

   You likely launched the standard version of GodMode9 instead of the refresh version.

   Confirm the refresh `.firm` file is located at:

   ```text
   SD:/luma/payloads/
   ```

   Then relaunch it.

### After the repair process finishes

1. Return to:

   ```text
   NCSD image options
   ```

2. Select:

   ```text
   Verify
   ```

If verification succeeds, the repair is complete. To help the cartridge stays fixed:

1. Return to the main GodMode9 screen and press HOME.
2. Select

   ```text
   Lua Scripts
   ```
3. Select the CartRefresher lua script, and follow the prompts on-screen.


If verification still fails, run **Fix cartridge corruption** again. Some cartridges require multiple repair passes before they become stable.

If verification persistently fails, and fixed chunk/unfixable chunk plateaus, **try leaving the cartridge inserted into the console on the Home Menu in Sleep Mode for a day, then try running the process again.**

---

## Fix with reference image (faster)

If you have a **verified .3ds of the same game and version** (it does not have to come from the same cartridge), you can use it as a reference:

1. Copy the reference `.3ds` anywhere on the SD card.
   - Not enough space on the SD card? Create a small **hash file** on a PC instead (about 1/64 of the image size) and copy that: `python3 tools/make_crh.py game.3ds` → `game.crh`. It works the same way.
2. In `[C:] GAMECART`, press A on the `.3ds` file, then choose **Fix with reference image**.
3. Select the reference file (`.3ds` or `.crh`). The file browser opens in `SD:/luma/payloads/hash/` if that folder exists, so that is a good place for `.crh` files. Each partition is checked: only partitions whose layout and NCCH header match the cartridge are used (a different update partition is skipped and reported).
4. Optionally verify the reference first (recommended).
5. The cartridge is compared with the reference sector by sector (0x200 bytes). Only the sectors that differ are re-read with the refresh command, round-robin, until each one reads correctly 5 times in a row without refresh.

**Making a reference from a healthy cartridge:** insert a good cartridge of the same game, press A on its `.3ds` in `[C:] GAMECART` and choose **Create reference hash (.crh)**. It is written to `SD:/luma/payloads/hash/<product code>_<title id>.crh`. Hashes made this way are of the encrypted cartridge data, so no decryption is needed when fixing (the fastest option).

Why it is faster: the classic fixer can only check data against the game's own hashes, and some areas (ExeFS files such as `code.bin`) have one hash for several MB, so the whole area is re-read on every attempt. With a reference, only the damaged sectors are touched.

- After the scan, the repair starts automatically after 10 seconds (A: start now, B: cancel).
- **Adaptive read strategies**: every attempt reads the bad sectors in one of six ways (normal, wide 4 KB block, refresh + 5 ms wait, double refresh, single sector, one refresh + up to 8 plain reads). The time each one gets follows how many sectors it fixes per second on this cartridge; near misses count too, at each way's own rate of turning them into fixes (so a way with many near misses but few fixes is not overrated). Results fade with a half-life of one hour, so the choice follows what works on the sectors that are left. Every way keeps at least 3%. What was learned is kept in `gm9/out/reffix_learn.dat` and used (scaled down) as the starting point for the next cartridge. The screen shows the way getting the most time ("Method"); the log lists all of them at every round end.
- **Near misses** (a refreshed read that matched but did not survive the confirmation reads) are counted per sector. Sectors that have had one are worked on every pass, the others every 8th pass; a near miss also adds up to 8 attempts right away.
- **Auto retry** (chosen before each run, remembered): when a round ends with sectors still unfixable or skipped, they are reset and the next round starts right away (B pauses at any time).
- When every sector has been fixed (nothing left to retry), the cartridge is verified automatically (same check as GodMode9's Verify, without prompts), the result is written to the log, and the console powers off after 30 seconds (A: now, B: cancel).
- The screen shows a rough estimate of the time left, based on how fast sectors have been resolved so far.
- The two bottom rows show how many sectors each round fixed (newest 10; `*` = the running round).
- **B** pauses. Progress is saved to `SD:/gm9/out/cartref_<titleid>.dat` after every pass; run the option again to resume.
- A detailed log (settings, scan speed, where the bad sectors are, a summary per pass, the result per sector) is written to `SD:/luma/payloads/log/` and updated after every pass.
- Settings are fixed at the values the repair logs support (stuck limit 50, 2500 attempts per sector per round, autoskip on, rounds of at least 5 minutes); they no longer come from the classic fixer's `fixer.cfg`.
- Run **Verify** afterwards. Partitions marked as different still need the classic **Fix cartridge corruption**.

## Advanced save recovery (ASR) / セーブデータ高度復旧

**English.** ASR extracts the Pokémon `main` save file straight from a game cartridge and stores it where the 3DS save manager
[Checkpoint](https://github.com/FlagBrew/Checkpoint) expects it, so you can import it with Checkpoint. If the cartridge save is damaged, ASR switches to a *salvage mode* on its own
(it tries the previous copy of the data, checks every block CRC and repairs what it can) and tells you how far the result can be trusted.
No `boot9.bin`, ROM or PC is needed: GodMode9 already decrypts the cartridge save, ASR only parses it.

How to use:

1. Insert the cartridge, open `[C:] GAMECART`.
2. Press **A** on the cartridge's `.sav` (or `-priv.bin`) file and choose **Advanced save recovery** (listed after "Open containing folder").
3. Confirm. The cartridge is only read, never written.
4. The result is saved as `0:/3ds/Checkpoint/saves/<game folder>/advanced save recovery/main`.
   The game folder is the one Checkpoint uses (`0x<id> <English title>`); an existing matching folder is reused, otherwise it is created.
   If a `main` is already there you can choose a timestamped new folder, overwrite, or cancel. When salvage mode finds the previous state of the save too,
   it is stored next to it in `advanced save recovery (prev state)`.
5. Every run writes one folder `0:/gm9/out/ASR_<titleid>_<time>/` with `report.txt` (also when recovery fails) and every by-product (see [asr8](#one-flow-one-output-folder-per-run-asr8)).
   On the result screen ASR can optionally save the decrypted save image for diagnostics into that folder (default: No).

Supported games: Pokémon **X, Y, Omega Ruby, Alpha Sapphire** (Gen 6) and **Sun, Moon, Ultra Sun, Ultra Moon** (Gen 7; SPI cartridges with wear leveling).

### Digital (eShop) titles: the save on the SD card (asr5)

ASR also works on the save of a **digitally installed** title. GodMode9 decrypts these saves transparently on the SD drives, so ASR reads a plain DISA container (no wear leveling, no save chip, no `-priv.bin` needed; the 0x10-byte CMAC at the start is ignored).

1. In GodMode9 open `[A:] SYSNAND VIRTUAL` (SysNAND SD data) or `[B:] EMUNAND VIRTUAL` (EmuNAND SD data), then go to
   `title/00040000/<8 hex digits of the title ID>/data/` (for example `A:/title/00040000/0011c500/data/`, Alpha Sapphire).
   The file is **`00000001.sav`**. Upper/lower case does not matter.
2. Press **A** on `00000001.sav` and choose **Advanced save recovery**. The entry only appears for exactly this path shape (`[A|B]:/title/00040000/<8 hex>/data/00000001.sav`).
3. Everything else works as for a cartridge: Pokémon X/Y/OR/AS/Sun/Moon/Ultra Sun/Ultra Moon digital titles use the dedicated path (`main` + game CRC checks), every other title uses generic mode. The report says "SD title save of a digital title" and the drive. The SD files are only read, never written. The result goes to Checkpoint's folder (`0x<id> <English title>`; the title is read from the title's TMD/SMDH if present, otherwise a fallback name such as "Unknown" is used) exactly like the cartridge output, including the "(prev state)" folder.
4. Note: the title manager's "Open title folder" opens `content/`, one level next to `data/`; go up once and enter `data/`.

Cartridges whose GodMode9 `.txt` says **CARD2** (all Gen 6 Pokémon cartridges) work as before; prompts and report now say "CARD2" instead of "save chip".

### Generic mode (any 3DS cartridge title)

If the cartridge is **not** one of the Pokémon titles above, ASR switches to *generic mode* by itself. No per-game support is needed:

1. **Flash detection (automatic).** Before anything is read, ASR shows what GodMode9 reports for the save chip (type SPI/CARD2, chip ID, size), whether SPI *wear leveling* is present
   (resolved by GodMode9; ASR also reads the block map to name its version), and whether the flash is blank. A blank flash (all `0xFF`) or an unformatted/foreign save is reported as such and nothing is written to Checkpoint.
2. **Extraction.** ASR parses the save container (DISA → DIFI → IVFC → DPFS → SAVE file system, both partitions if present) and extracts **every** file with its folders, e.g.
   `0:/3ds/Checkpoint/saves/<0x<id> <English title>>/advanced save recovery/<folders>/<files>` (the second partition goes to `partB/`). The Checkpoint folder lookup, naming and the
   "new folder / overwrite / cancel" prompt are the same as for Pokémon. Entries whose block chain is broken are listed in the report but nothing is extracted for them.
3. **Verification (hash tree only).** ASR knows nothing about the game, so the only proof it can give is the save's own IVFC SHA-256 hash tree. Every data block of every file is checked. Each file ends up as:
   - **FULLY VERIFIED**: every block of the file matches its hash in the latest save state.
   - **RECOVERED FROM PREVIOUS COPY (verified)**: the latest copy of some block did not match, but the other (older) DPFS copy does. The data is hash-verified but **older**.
   - **UNVERIFIED**: some bytes match neither copy (or the hash tree / file system metadata themselves could not be trusted). The exact byte ranges are listed in the report; the file is still written (current copy), so you can inspect it, but do not trust those bytes.
     Verification works in 4 KiB hash blocks, so a bad block can also mark neighbouring small files that share the block.
4. **Salvage is automatic.** If the normal check fails, ASR picks, block by block, between the current and the other DPFS copy using the hashes, and recovers from damaged DIFI/DPFS headers using the second header copy or (only for 1 MiB saves) the default ORAS/XY layout. It never claims verification it does not have.
5. The report `0:/gm9/out/ASR_<titleid>_<time>/report.txt` contains the flash facts, the save state used, the log and a per-file table (verdict, size, unverified ranges). The optional diagnostic `.dec.sav` prompt (default: No) is the same as in the Pokémon path.

6. **Newest state + previous state (asr4).** When salvage mode finds two save states (the container keeps the newest and the previous one), ASR now saves **both** if they differ:
   - `advanced save recovery/` = the **newest** save state. Parts that could not be verified are marked UNVERIFIED in the report/screen (they are still written so you can inspect them).
   - `advanced save recovery (prev state)/` = the **complete previous** save state (an older, hash-verified copy), written the same way as the Pokémon path stores its previous state.
   - Naming and the "new folder / overwrite / cancel" prompt cover both folders (the "(prev state)" folder gets the same timestamp). If the two states are identical, only one copy is written; in normal mode (everything verified) there is no second folder.
   - The report has one table per folder and marks every file `[same in the other state]`, `[DIFFERS from the other state]` or `[only in this state]`, so you can see per file which state it came from. The on-screen summary names both folders.
   - If the newest state has no usable file list at all, the previous state becomes the main result.
   - Why the newest state goes to the main folder: unlike the Pokémon path, generic mode has no game CRCs to prove the newest data bad, so it does not throw it away; the Pokémon path (which does) is unchanged.

Not covered: **DS / DSi cartridges** (different save format; ASR says so and stops). Generic mode does not know game checksums, so a file can be "FULLY VERIFIED" yet still be
semantically damaged by the game itself; for Pokémon titles the dedicated path additionally uses the game's CRC16 blocks and can sometimes prove more than generic mode.
The Pokémon path and its output are unchanged by generic mode.

### When recovery fails: raw check and partial data (asr6)

If no `main` can be recovered from a Pokémon cartridge save, ASR now does two more things before it gives up (read-only as always):

1. **Raw check.** It looks at the save exactly as it came from the cart (`C:/<name>.sav`, still encrypted) in 2 KiB pages. On a CARD2 cart every page of a written save is ciphertext and looks random. Pages that do not (the same fixed pattern on many pages, all `0xFF`/`0x00`, other plain data) **did not come back from the cart as save data**: no key or parser can recover them. The prompt says how much of the save area is affected ("Not a software error"), and the report lists the page ranges.
2. **Partial data for NER Pokémon Recovery.** It looks for copies of the game's `main` in the readable parts by their block table (the container keeps two copies), rebuilds one `main` block by block (a block whose CRC16 matches in some copy is taken whole from that copy; otherwise page by page from readable pages; unreadable bytes become `0x00`) and counts the Pokémon whose own checksum is valid. The file goes to `0:/gm9/out/ASR_<titleid>_<time>/NER/main` (or `NER/salvage_image.bin` when no copy of the `main` was found but Pokémon were). Open it in **NER Pokémon Recovery** (or PKHeX) to take out what survived. It is **UNVERIFIED** and is never written to the Checkpoint folder: do not restore it to the game as is.

Checked on a PC with synthetic data (`tests/asr/test_salvage.py`) and with a public test `main` damaged like a real cart (62% of the save area unreadable): NER Pokémon Recovery read the rebuilt `main` normally, with box positions, bag and trainer data.

> **Status (asr6):** The core was checked on a PC against real Gen 6 data and a real Ultra Moon `main` (39/39 block CRCs).
> **Hardware verification of this firm is still pending**, in particular on a real Gen 7 cartridge (the Gen 7 save container layout is assumed to equal Gen 6)
> and salvage on a really corrupted cartridge. If something fails, please share the report file. Your save, `-priv.bin`, ROM and `main` are private: never post them.

### No .dec.sav, and save copies on the SD card (asr7)

**No `.dec.sav` on the cart.** GodMode9 lists `C:/<name>.dec.sav` only when it could build the cart's save key from the cart header. When it is missing but `C:/<name>.sav` is there, selecting the `.sav` (or `-priv.bin`) no longer just stops: ASR offers a **raw diagnosis** (read-only, nothing is decrypted, nothing goes to the cart or to Checkpoint):

- the raw save is read **twice** and compared page by page. Reads that differ point to a **contact / communication problem** (clean the contacts, re-insert, dump again); identical reads with non-save pages point to **chip damage**; identical reads where everything looks like ciphertext point to a **header-only failure** (the save itself looks intact);
- the 2 KiB pages are classified (ciphertext / fixed pattern such as `00 11 00 11` / all 0x00 / all 0xFF) and the 128 KiB regions that hold data are listed;
- the cart info (`.txt`), the NCSD save-crypto flags from the `.3ds` header and the SHA-256 of both reads go into the report `0:/gm9/out/ASR_<titleid>_<time>/report.txt`;
- since asr8 `.sav`, `-priv.bin` and `.txt` (and the second read if it differed) are copied automatically to `0:/gm9/out/ASR_<titleid>_<time>/raw/` so the folder can be sent to a rescuer.

**Copies on the SD card.** Copy the cart files from `C:` to the SD card (keep GodMode9's names, e.g. `000400000011C500_v02.dec.sav`). Selecting one of them now shows **Advanced save recovery** too (only files named `<16-digit title ID>_v<number>.dec.sav` / `.sav`; other files are not affected):

- `<titleid>_v<NN>.dec.sav` (decrypted): recovered like the cart (Pokémon path / generic mode / salvage), output to the same places. The title ID comes from the file name; a `.3ds`/`.trim.3ds` with the same name is used for the title name.
- `<titleid>_v<NN>.sav` (encrypted, CARD2 carts such as Pokémon X/Y/OR/AS): needs, next to it with the same name, the **`-priv.bin` of the same cart** (its unique ID is part of the key) and a **`.3ds` or `.trim.3ds` of the same game version** (it may come from another good cart of the same version). ASR builds the save key with the same code GodMode9 uses for an inserted cart, decrypts the copy on the console, checks that the result is a save container (DISA) and writes `<titleid>_v<NN>.dec.sav` into the run folder (since asr8; not next to the source), then runs the normal recovery. The report says that the key came from the file header. If the decryption does not give a save (other game version, another cart's `-priv.bin`, damaged data), or a file is missing, the raw diagnosis above is run on the copy instead. SD copies of SPI-flash saves (encrypted) are not supported.

> **Status (asr7):** checked on a PC only: the real key code (`gamecart/save_ctr.c`) runs in a host test with synthetic keys and gives the same key and the same plaintext for the cart path and the SD path. **On real hardware it still has to be confirmed that the SD `.sav` + `.3ds` + `-priv.bin` decryption gives exactly the same file as `C:/<name>.dec.sav` of a working cart.**

### One flow, one output folder per run (asr8)

Every run, whatever was selected, now goes: **one confirmation** (what is read, output folder; **B** = nothing is written) → **preflight**: raw read check of the encrypted save when there is one (cart `C:/<name>.sav` always read twice; SD `.sav` copies once; SD title saves and `.dec.sav` copies without a raw `.sav`: "not applicable (already decrypted)"; SPI flash: page classes for information only) → **decrypt** (cart path unchanged) → **recovery** → **one result screen**, which also offers **A = save the decrypted image for diagnostics** (default **B = no**). When nothing can be decrypted, the run ends after the preflight.

Each run writes `0:/gm9/out/ASR_<titleid>_<time>/`: `report.txt` (CRLF; sections 1. input, 2. preflight, 3. decrypt / key source, 4. recovery result, 5. outputs written), `raw/` (`.sav`, `-priv.bin`, `.txt`, `read2_…` if the reads differed; copied automatically when decryption was not possible), `<titleid>_v<NN>.dec.sav` (decrypted SD copy: no longer written next to the source; select it to rerun), `NER/main` or `NER/salvage_image.bin` (Pokémon, no verified `main`), `files_UNVERIFIED/` (generic mode when not a single file passes the hash tree; never Checkpoint; "nothing extractable" is reported), and the optional decrypted image. Verified results go to Checkpoint as before. Nothing is written to the cart or next to the selected files.

**日本語.** 「Advanced save recovery」は、ポケモンのカートリッジからセーブデータ本体（`main`）を直接取り出し、Checkpoint の保存フォルダに書き出す機能です。
カートリッジのセーブが壊れている場合は自動で修復（サルベージ）モードに切り替え、前の世代のデータやブロックごとのCRCを使って復元し、どこまで確実かを表示します。
`boot9.bin` やROM、PCは不要です。

使い方:

1. カートリッジを挿して `[C:] GAMECART` を開きます。
2. カートリッジの `.sav`（または `-priv.bin`）を選んで **A** を押し、**Advanced save recovery** を選びます（「Open containing folder」の次に表示されます）。
3. 確認して実行します。カートリッジは読み取りのみで、書き込みません。
4. 結果は `0:/3ds/Checkpoint/saves/<ゲームのフォルダ>/advanced save recovery/main` に保存されます。すでに `main` がある場合は、新しいフォルダに保存するか、上書きするか、中止するかを選べます。
5. 実行ごとに `0:/gm9/out/ASR_<タイトルID>_<時刻>/` というフォルダを1つ作り、レポート `report.txt`（失敗した場合も出力されます）と、ほかの出力をすべてそこに入れます（asr8 の節を参照）。結果画面で、診断用に復号済みセーブ画像も保存するかを選べます（既定は「いいえ」）。

対応ソフト: ポケモン **X・Y・オメガルビー・アルファサファイア**、**サン・ムーン・ウルトラサン・ウルトラムーン**。

### 汎用モード（Pokémon以外の3DSソフト）

対応リストにない3DSカートリッジでは、**自動的に汎用モード**になります。ソフトごとの対応は不要です。

1. **フラッシュの自動判定。** 読み取り前に、GodMode9が報告するセーブチップの種類（SPI/CARD2）・チップID・サイズ、SPIのウェアレベリングの有無（GodMode9が解決済み。ASRはブロックマップからバージョンも判定）、フラッシュが空白かどうかを表示します。空白（すべて `0xFF`）や未フォーマットのセーブは、その旨を表示して終了し、Checkpointには何も書きません。
2. **取り出し。** セーブコンテナ（DISA → DIFI → IVFC → DPFS → SAVE ファイルシステム、パーティションが2つあれば両方）を解析し、**すべてのファイル**をフォルダ構造のまま `0:/3ds/Checkpoint/saves/<0x<ID> <英語タイトル>>/advanced save recovery/` 以下に書き出します（2つ目のパーティションは `partB/`）。Checkpointのフォルダ検索・命名と「新しいフォルダ／上書き／中止」の選択はポケモンの場合と同じです。ブロック連鎖が壊れているファイルはレポートに載りますが、中身は取り出されません。
3. **検証（ハッシュツリーのみ）。** ゲームの中身は分からないため、証拠にできるのはセーブ自身のIVFC SHA-256ハッシュツリーだけです。各ファイルのすべてのデータブロックを検査し、ファイルごとに次のように判定します。
   - **FULLY VERIFIED**: 最新世代のすべてのブロックがハッシュと一致。
   - **RECOVERED FROM PREVIOUS COPY (verified)**: 最新のブロックは不一致だが、もう一方（古い世代）のDPFSコピーがハッシュと一致。検証済みですが**古いデータ**です。
   - **UNVERIFIED**: どちらのコピーにも一致しないバイトがある（またはハッシュツリー／ファイルシステム情報自体が信頼できない）。該当するバイト範囲をレポートに記載します。ファイルは（現在のコピーで）書き出されますが、その範囲は信用しないでください。検証は4KiBのハッシュブロック単位なので、同じブロックを共有する小さなファイルも巻き込まれることがあります。
4. **サルベージは自動。** 通常の検査に失敗した場合、ハッシュを使ってブロックごとに現在／もう一方のDPFSコピーを自動選択し、DIFI/DPFSヘッダが壊れていても、もう一方のヘッダ控えや既定レイアウトで復旧を試みます。検証できていないものを「検証済み」とは決して表示しません。
5. レポート `0:/gm9/out/ASR_<タイトルID>_<時刻>/report.txt` には、フラッシュの情報、使用したセーブ世代、ログ、ファイルごとの表（判定・サイズ・未検証範囲）が入ります。診断用の `.dec.sav` の保存確認（既定は「いいえ」）はポケモンの場合と同じです。

6. **最新の状態＋1つ前の状態（asr4）。** サルベージ時にセーブコンテナ内の2世代（最新と1つ前）が見つかり、内容が異なる場合は**両方**を保存します。
   - `advanced save recovery/` = **最新**のセーブ状態。検証できなかった部分はレポートと画面で UNVERIFIED と表示されます（確認用に書き出しもされます）。
   - `advanced save recovery (prev state)/` = **1つ前のセーブ状態の完全なコピー**（古いがハッシュ検証済み）。ポケモン専用パスが1つ前の状態を保存するのと同じ方法です。
   - フォルダ名と「新しいフォルダ／上書き／中止」の選択は両方のフォルダに適用されます（「(prev state)」フォルダにも同じ日時が付きます）。2つの状態が同一なら1つだけ、通常モード（すべて検証済み）なら2つ目のフォルダは作られません。
   - レポートにはフォルダごとの表があり、各ファイルに `[same in the other state]`（もう一方と同じ）／`[DIFFERS from the other state]`（異なる）／`[only in this state]`（この状態にだけある）が付くので、ファイルごとにどちらの状態かが分かります。画面の結果表示にも両方のフォルダ名が出ます。
   - 最新状態のファイル一覧がまったく使えない場合は、1つ前の状態がメインになります。
   - 最新の状態をメインにする理由: 汎用モードにはゲームのCRCがないため、ポケモン専用パスのように「最新データは壊れている」と断定して捨てることができません。ポケモン専用パスの動作は変わりません。

#### ダウンロード版（eShop）のセーブ（asr5）

ダウンロード版ソフトのセーブ（SDカード内）にも使えます。GodMode9はA:/B:ドライブでこのセーブを自動的に復号するため、ASRは平文のDISAをそのまま読みます（ウェアレベリングなし・セーブチップなし・`-priv.bin`不要。先頭0x10バイトのCMACは無視します）。

1. GodMode9で `[A:] SYSNAND VIRTUAL`（本体SDデータ）または `[B:] EMUNAND VIRTUAL` を開き、`title/00040000/<タイトルIDの下位8桁>/data/` へ移動します（例: `A:/title/00040000/0011c500/data/` = アルファサファイア）。ファイル名は **`00000001.sav`** です（大文字・小文字は区別しません）。
2. `00000001.sav` で **A** を押し、**Advanced save recovery** を選びます。メニュー項目は `[A|B]:/title/00040000/<8桁の16進>/data/00000001.sav` という形のパスのときだけ表示されます。
3. 以降はカートリッジと同じです。ポケモンX/Y/ORAS/SM/USUMのダウンロード版は専用パス（`main`＋ゲームのCRC検査）、それ以外は汎用モードで動きます。レポートには「SD title save of a digital title」とドライブが記載されます。SD上のファイルは読み取りのみで、書き込みません。出力先はカートリッジと同じCheckpointのフォルダ（`0x<id> <英語タイトル>`。タイトル名はそのタイトルのTMD/SMDHから取得し、無い場合は「Unknown」などの代替名）で、「(prev state)」フォルダも同様です。
4. 注意: タイトルマネージャーの「Open title folder」は `content/` を開きます。`data/` はその一つ隣なので、一つ上に戻って `data/` に入ってください。

GodMode9の`.txt`が **CARD2** と表示するカートリッジ（第6世代のポケモンはすべてCARD2）は従来どおり動作し、画面とレポートに「save chip」ではなく「CARD2」と表示されます。

対象外: **DS／DSiカートリッジ**（セーブ形式が異なります。その旨を表示して終了）。汎用モードはゲームのチェックサムを知らないため、「FULLY VERIFIED」でもゲーム側で壊れている可能性は残ります。ポケモンでは専用パスがゲームのCRC16も使うため、汎用モードより多くを証明できることがあります。ポケモンの処理と出力は汎用モードの追加で変わりません。

#### 復元できなかったとき: 生データの確認と、不完全なデータの書き出し（asr6）

ポケモンのセーブから `main` を復元できなかった場合、ASRはあきらめる前に次の2つを行います（読み取りのみ）。

1. **生データの確認。** カートリッジから読んだままの（暗号化されたままの）`C:/<名前>.sav` を2KiBごとに調べます。CARD2のカートリッジでは、書き込まれたセーブはすべて暗号文なのでランダムに見えます。そう見えない部分（同じ固定パターンが何ページも続く、全部 `0xFF`/`0x00` など）は、**カートリッジがセーブデータとして返さなかった部分**で、鍵や解析では取り戻せません。画面にはその割合（「Not a software error」）、レポートには範囲を表示します。
2. **NER Pokémon Recovery 用の不完全なデータ。** 読める部分から、ブロック表を手がかりに `main` のコピー（コンテナに2つあります）を探し、ブロックごとに1つの `main` に組み立てます（CRC16が合うブロックはそのコピーから丸ごと、合わなければ読めるページから。どのコピーでも読めないバイトは `0x00`）。自分のチェックサムが合うポケモンの数も数えます。ファイルは `0:/gm9/out/ASR_<タイトルID>_<時刻>/NER/main` に保存されます（`main` のコピーが見つからずポケモンだけ見つかった場合は `salvage_image.bin`）。**NER Pokémon Recovery**（またはPKHeX）で開いて、残っているものを取り出してください。**未検証**のデータなので、Checkpointのフォルダには書きません。そのままゲームに戻さないでください。

#### .dec.sav が出ないとき・SDカード上のコピーから復元（asr7）

**カートリッジで `.dec.sav` が出ないとき。** GodMode9は、カートリッジのヘッダーからセーブの鍵を作れたときだけ `C:/<名前>.dec.sav` を表示します。これが無くても `C:/<名前>.sav` があれば、`.sav`（または `-priv.bin`）を選ぶと**生データの診断**ができるようになりました（読み取りのみ。復号はせず、カートリッジにもCheckpointにも書きません）。

- 生データを**2回**読んで比べます。毎回違えば**接触不良・通信の問題**（端子を掃除して挿し直し、もう一度吸い出す）、毎回同じでセーブでないページがあれば**チップの故障**、毎回同じで全部が暗号文に見えれば**ヘッダーだけの問題**（セーブ本体は無事に見える）と考えられます。
- 2KiBごとに、暗号文・固定パターン（`00 11 00 11` など）・全部0x00・全部0xFFに分け、データのある128KB領域を表示します。
- カートリッジ情報（`.txt`）、`.3ds` のヘッダーにあるセーブ暗号の設定値、2回の読み取りのSHA-256を、レポート `0:/gm9/out/ASR_<タイトルID>_<時刻>/report.txt` に書きます。
- asr8 からは、`.sav`・`-priv.bin`・`.txt`（2回の読み取りが違えば2回目も）を自動で `0:/gm9/out/ASR_<タイトルID>_<時刻>/raw/` にまとめます。このフォルダを修復する人に送れば済みます。

**SDカード上のコピーから。** `C:` のファイルをSDカードにコピーします（`000400000011C500_v02.dec.sav` のようなGodMode9の名前のまま）。そのファイルを選ぶと、**Advanced save recovery** が表示されます（`<16桁のタイトルID>_v<番号>.dec.sav` / `.sav` という名前のファイルだけ。ほかのファイルには影響しません）。

- `<タイトルID>_v<NN>.dec.sav`（復号済み）: カートリッジと同じように復元し（ポケモン専用の処理・汎用モード・サルベージ）、同じ場所に保存します。タイトルIDはファイル名から読みます。同じ名前の `.3ds`/`.trim.3ds` があれば、ソフト名に使います。
- `<タイトルID>_v<NN>.sav`（暗号化されたまま。ポケモンX・Y・OR・ASなどCARD2のカートリッジ）: 同じフォルダに同じ名前で、**同じカートリッジの `-priv.bin`**（カートリッジ固有のIDが鍵の材料です）と、**同じ版のソフトの `.3ds` か `.trim.3ds`**（同じ版なら別の正常なカートリッジから取ったものでも可）が必要です。カートリッジを挿したときと同じコードで鍵を作り、本体の中で復号し、セーブの入れ物（DISA）になっているかを確かめてから、隣に `<タイトルID>_v<NN>.dec.sav` を書き出し、通常の復元を行います。レポートには「鍵はファイルのヘッダーから作った」と書きます。復号してもセーブにならない場合（版が違う、別のカートリッジの `-priv.bin`、データの破損）や、ファイルが足りない場合は、代わりに上の生データの診断をします。SPIフラッシュのカートリッジの暗号化された `.sav` には対応していません。

**注意（asr7）:** 確認はPC上だけです。実際の鍵のコード（`gamecart/save_ctr.c`）を、テスト用の鍵でPC上で動かし、カートリッジの経路とSDの経路で同じ鍵・同じ復号結果になることを確かめました。**実機で、正常なカートリッジの `C:/<名前>.dec.sav` と、SD上の `.sav` + `.3ds` + `-priv.bin` から作ったものが1バイトも違わないかの確認がまだです。**

#### 1つの流れ・実行ごとに1つの出力フォルダ（asr8）

何を選んでも、**最初に1回確認**（読むもの・出力先。**B** なら何も書かない）→ **事前チェック**（暗号化された生データがあれば確認。カートの `C:/<名前>.sav` は必ず2回読んで比較、SDの `.sav` は1回。ダウンロード版と `.sav` の無い `.dec.sav` は「not applicable (already decrypted)」。SPIフラッシュは参考表示のみ）→ **復号**（カートの経路は従来どおり）→ **復元** → **最後に結果画面1回**（**A** = 診断用に復号済み画像も保存、既定は **B** = 保存しない）の順です。復号できなければ事前チェックのあと終わります。

出力はすべて `0:/gm9/out/ASR_<タイトルID>_<時刻>/` に入ります: `report.txt`（CRLF。1. 入力 2. 事前チェック 3. 復号・鍵 4. 復元結果 5. 書き出したもの）、`raw/`（復号できなかったとき自動でコピー。`.sav`・`-priv.bin`・`.txt`、読み取りが違えば `read2_…`）、`<タイトルID>_v<NN>.dec.sav`（SDの暗号化コピーの復号結果。元の隣には書かない。選び直せば再実行できる）、`NER/main` か `NER/salvage_image.bin`（ポケモンで検証済み `main` が無いとき）、`files_UNVERIFIED/`（汎用モードでハッシュ検査に通るファイルが1つも無いとき。Checkpoint には書かない）、選んだときの復号済み画像。検証できた結果は従来どおり Checkpoint へ。カートと選んだファイルの隣には書きません。

**注意:** 実機での動作確認はまだです（汎用モードも未確認）。特に第7世代（サン・ムーン・USUM）はPC上での検証のみです。うまくいかない場合はレポートファイルを共有してください。セーブデータ、`-priv.bin`、ROM、`main` は公開しないでください。

## Options

Selecting **Fix cartridge corruption** opens a pre-flight screen where the behaviour is configured:

- **Autoskip bad blocks** - automatically skip a block once the retry limit is reached.
- **Write fix report** - save a log of fixed/unfixable blocks to `gm9/out/fix_report_*.txt`.
- **Refresh on every read** - perform a refresh on every block read (not recommended; very slow).
- **Retry limit** - re-reads before a block is offered for skipping (or auto-skipped). Presets:
  100 (Fast), 250, 500 (Default), 1000 (Patient), 2500 (Very patient), 10000 (Extreme).
- **Stuck limit** - identical failed reads before a block is declared unfixable. Presets:
  25, 50 (Default), 100, 200.

Controls: **UP/DOWN** select, **LEFT/RIGHT** change/toggle, **A** start, **B** cancel,
**X** reset to defaults. During the fix, **B** aborts the fix and holding **Y** skips a
block once the retry limit is exceeded. The chosen settings are remembered in
`gm9/out/fixer.cfg` and reused next time.

## Tracking Repair Progress

To determine whether the cartridge is improving, observe the "unfixable chunks" number. This number is increased whenever a chunk cannot be fixed, or whenever it's manually skipped.

Compare the number after each repair pass:

   - If the number of bad blocks decreases after each run, the cartridge is improving. Continue the repair process.
   - If the number of bad blocks does not decrease after **2–3 attempts**, those blocks are likely permanent and probably will not improve with additional runs.

1. Enable **Write fix report** in the pre-flight screen to log progress:

   ```text
   Fix cartridge corruption
   ```

2. A log of bad blocks will be created at:

   ```text
   SD:/gm9/out/
   ```

<b>This will take a while. As in, it can take more than a day for heavily corrupted carts. You can close the 3DS while this is happening.</b><br>​ The time it takes to restore a cartridge depends on how corrupted it is. The ETA shown in the program assumes all blocks will pass on first try - it does not show how long the fixing will actually take. You will also likely have to run the process multiple times before it fully stabilises - each subsequent run should take less time, though.

As long as the "Current hash" value is changing, the program is doing its thing. If "Current hash" stops updating, the refresh function has stopped working and that block will be skipped after the **Stuck limit** without change (default 50). You can try enabling **Refresh on every read** in the pre-flight screen to see if it helps that block recover. 

There is a possibility that a block will never fix itself despite 'current hash' continuing to update - after the configured **Retry limit** (default 500), an option to skip fixing the current chunk (by holding Y) is provided. That being said, it can take many more retries to fix a chunk, so only skip the chunk if you're sure it's stuck.

<b>Though not proven, I am not sure that simply inserting the cartridge into the console ocassionally is enough to preserve its longevity: to be safe, I think the console should actually go through all the data blocks at least once. Running the GodMode9 verify function periodically (every couple years or so) should extend the cartridge's longevity.</b>

From testing, it seems some games are more affected than the others. It seems the games that come up most often, and thus are most prone to this, are:

- Persona Q​
- Pokemon X and Y​
- Pokemon Omega Ruby and Alpha Sapphire​
- Super Smash Bros. for Nintendo 3DS​
- Mario Kart 7​
- Fire Emblem Echoes​
- Fire Emblem Fates​

Less often mentioned, but still pop up quite frequently:
- Codename S.T.E.A.M
- Puzzle & Dragons Z + Super Mario Bros. Edition
- Kirby: Planet Robobot
- Mario & Luigi: Paper Jam
- Tomodachi Life
- Yokai Watch

<b>Credits:</b><br>
Skawo - Programming<br>
themmj - Rebasing to newest GodMode9<br>
glauberlima - Bug fixes<br>
RoadrunnerWMC - Help<br>
Pleasehelpme2 - Testing<br>
BreadLoaf - Testing<br>

<br><br><br><br><br><br><br><br>Original readme follows below.<br><br><br><br><br><br><br><br>
# ![GodMode9](https://github.com/d0k3/GodMode9/blob/master/resources/logo.png)
_A full access file browser for the 3DS console_ :godmode:

GodMode9 is a full access file browser for the Nintendo 3DS console, giving you access to your SD card, to the FAT partitions inside your SysNAND and EmuNAND and to basically anything else. Among other functionality (see below), you can copy, delete, rename files and create folders.


## Warning
__This is powerful stuff__, it provides you with the means to do basically any thinkable modification to any system data available on the 3DS console. However, precautions are taken so you don't accidentally damage the data of your console. The write permissions system protects you by providing warnings and forces you to enter an unlock sequence for enabling write permissions. It is not possible to overwrite or modify any important stuff without such unlock sequences and it is not possible to accidentally unlock something.

__As always, be smart, keep backups, just to be safe__.


## Quick start guide
The recommended bootloader for use with GodMode9 is [fastboot3DS](https://github.com/derrekr/fastboot3DS). There are [known issues for some users](https://github.com/d0k3/GodMode9/issues/466) when using the standard setup based on [boot9strap](https://github.com/SciresM/boot9strap) and [Luma3DS](https://github.com/AuroraWright/Luma3DS). If you insist on using that setup follow the instructions found in a [certain guide](https://3ds.hacks.guide). Here's how to set up GodMode9 (and fastboot3DS) up quickly:
* Download [OpenFirmInstaller](https://github.com/d0k3/OpenFirmInstaller/releases/tag/v0.0.9) and follow the quick setup instructions found there.
* Copy the `gm9` folder from the release archive to your SD card. Then, get good versions of `seeddb.bin` and `encTitleKeys.bin` from somewhere (don't ask me!) and put these two files into `sd:/gm9/support` (optional but recommended for full functionality).
* It is also recommended you setup the RTC clock if you're running GodMode9 for the first time. Find the option via HOME button -> `More...`. Also keep in mind that you should fix your system OS clock afterwards. While you're in the `More...` menu, you may also set screen brightness to a fixed value of your choosing and manually calibrate the touch screen (*not recommended* - try the automatic configuration first).
* Helpful hint #1: Go [here](https://3ds.hacks.guide/godmode9-usage) for step by steps on doing some common tasks in GodMode9. Especially users coming from Decrypt9WIP or Hourglass9 may find this to be helpful.
* Helpful hint #2: __Never unlock the red write permission level unless you know exactly what you're doing__. You will notice that prompt when it comes up, it features a completely red screen. It is recommended you stay on the yellow permission level or below at all times to be completely safe. Also read more on the write permissions system below.

You may now run GodMode9 via holding the X Button (or any other button you chose) at startup. See below for a list of stuff you can do with it.


## Buttons in GodMode9
GodMode9 is designed to be intuitive, buttons leading to the results you'd expect. However, some stuff may not be obvious at first glance. So, here's a quick, incomplete rundown of what each button / button combo does.
* __\<A> button__: The \<A> button is the 'confirm' / 'choose' button. It confirms prompts and selects entries in menus. In the main file view, it pulls up a submenu for files and opens directories (use \<R+A> on directories for a submenu, also including the invaluable title search). In the hexviewer, \<A> switches into edit mode.
* __\<B> button__: The \<B> button is the 'cancel' / 'return' button. Use it to leave menus without action, hold it on file operations to cancel said file operations.
* __\<X> button__: In the main file view, the \<X> button deletes (marked) files. With \<R+X> files are renamed.
* __\<Y> button__: In the main file view, the \<Y> button copies and pastes files. With \<R+Y> you can create folders and dummy files.
* __\<L> button__: The \<L> button is the 'mark' button. Use it with \<LEFT> / \<RIGHT> to mark / unmark all files in a folder, hold it and use \<UP> / \<DOWN> to select multiple files.
* __\<R> button__: The \<R> button is the 'switch' button. It switches buttons to their secondary function. Notable exceptions are \<R+L> for a screenshot (works almost anywhere), \<R+LEFT> / \<R+RIGHT> to switch panes and \<R+DOWN> to reload the file listing.
* __\<START> button__: Use the \<START> button to reboot from GodMode9. Use \<R+START> to poweroff your 3DS.
* __\<SELECT> button__: The \<SELECT> button clears or restores the clipboard (depending on if it's empty or not).
* __\<HOME> button__: The \<HOME> button enters the HOME menu, including the scripts / payloads submenus, options for formatting the SD, setting the RTC, and more. The \<POWER> button is an alternative way of entering the HOME menu.
* __\<R+UP> combo__: This little known keycombo, when held at startup, pauses the GodMode9 boot so that you can stare at the splash screen for a little longer.
* __\<R+LEFT> combo__: If you have installed GodMode9 as your bootloader, this keycombo enters the bootmenu. Hold on startup! If you built GodMode9 as SALTMODE and have it as a bootloader, the keycombo is simply the \<START> button.


## How to build this / developer info
Build `GodMode9.firm` via `make firm`. This requires [firmtool](https://github.com/TuxSH/firmtool), [Python 3.5+](https://www.python.org/downloads/) and [devkitARM](https://sourceforge.net/projects/devkitpro/) installed).

You may run `make release` to get a nice, release-ready package of all required files. To build __SafeMode9__ (a bricksafe variant of GodMode9, with limited write permissions) instead of GodMode9, compile with `make FLAVOR=SafeMode9`. To switch screens, compile with `make SWITCH_SCREENS=1`. For additional customization, you may choose the internal font by replacing `font_default.frf` inside the `data` directory. You may also hardcode the brightness via `make FIXED_BRIGHTNESS=x`, whereas `x` is a value between 0...15.

Further customization is possible by hardcoding `aeskeydb.bin` (just put the file into the `data` folder when compiling). All files put into the `data` folder will turn up in the `V:` drive, but keep in mind there's a hard 3MB limit for all files inside, including overhead. A standalone script runner is compiled by providing `autorun.gm9` (again, in the `data` folder) and building with `make SCRIPT_RUNNER=1`. There's more possibility for customization, read the Makefiles to learn more.

To build a .firm signed with SPI boot keys (for ntrboot and the like), run `make NTRBOOT=1`. You may need to rename the output files if the ntrboot installer you use uses hardcoded filenames. Some features such as boot9 / boot11 access are not currently available from the ntrboot environment.


## Bootloader mode
Same as [boot9strap](https://github.com/SciresM/boot9strap) or [fastboot3ds](https://github.com/derrekr/fastboot3DS), GodMode9 can be installed to the system FIRM partition ('FIRM0'). When executed from a FIRM partition, GodMode9 will default to bootloader mode and try to boot, in order, `FIRM from FCRAM` (see [A9NC](https://github.com/d0k3/A9NC/releases)), `0:/bootonce.firm` (will be deleted on a successful boot), `0:/boot.firm`, `1:/boot.firm`. In bootloader mode, hold R+LEFT on boot to enter the boot menu. *Installing GodMode9 to a FIRM partition is only recommended for developers and will overwrite [boot9strap](https://github.com/SciresM/boot9strap) or any other bootloader you have installed in there*.


## Write permissions system
GodMode9 provides a write permissions system, which will protect you from accidentally damaging your system, losing data and/or modifying important system data. To unlock a write permission, an unlock sequence must be entered. This is not possible by accident. The write permission system is based on colors and the top bar on the top screen will change color according to the current write permission level. No permission above the yellow level can be unlocked on SafeMode9.
* __Green:__ Modification to system files is not possible on this permission level. You can't edit or delete savegames and installed data. However, keep in mind that any non-system related or custom stuff on your SD card is not protected.
* __Yellow:__ You can modify system files on this permission level. Data that is unique to your console and cannot be gotten from anywhere else is still not modifiable. Any damages you introduce can be fixed in software, but loss of savegames and installed data is possible if you are not careful. __A NAND backup is highly recommended starting at this level.__
* __Orange:__ This is similar to the yellow permission level, but, in addition, allows edits to console unique data. Any damages you introduce are still fixable in software, but if you play around with this, __having a NAND backup is an absolute requirement__.
* __Red:__ The highest regular permission level. There are no limits to system file edits, and if you are not careful enough, you can brick your console and/or remove your A9LH/B9S installation. Bricks on this level may only be fixable in hardware. __If you don't have a NAND backup at this point, you seem to have a deathwish for your console__.
* __Blue:__ This permission level is reserved for edits to system memory. While, most likely, nothing bad at all will happen, consequences of edits can be unforeseen. There is even a (albeit very small) chance of bricking your console, maybe even permanently. __Tread with caution on this level__.


## Support files
For certain functionality, GodMode9 may need 'support files'. Support files should be placed into either `0:/gm9/support` or `1:/gm9/support`. Support files contain additional information that is required in decryption operations. A list of support files, and what they do, is found below. Please don't ask for support files - find them yourself.
* __`aeskeydb.bin`__: This should contain 0x25keyX, 0x18keyX and 0x1BkeyX to enable decryption of 7x / Secure3 / Secure4 encrypted NCCH files, 0x11key95 / 0x11key96 for FIRM decrypt support and 0x11keyOTP / 0x11keyIVOTP for 'secret' sector 0x96 crypto support. Entrypoints other than [boot9strap](https://github.com/SciresM/boot9strap) or [fastboot3ds](https://github.com/derrekr/fastboot3DS) may require a aeskeydb.bin file. This is now included in standard releases of GM9. No need to hunt down the file!
* __`seeddb.bin`__: This file is optional and required to decrypt and mount seed-encrypted NCCHs and CIAs (if the seed in question is not installed to your NAND). Note that your seeddb.bin must also contain the seed for the specific game you need to decrypt.
* __`encTitleKeys.bin`__ / __`decTitleKeys.bin`__: These files are optional and provide titlekeys, which are required to decrypt and install contents downloaded from CDN (for DSi and 3DS content).
* __`TwlBlowfishKeyDev.bin`__: This should contain the dev DSi blowfish key. It is optional and required to dump DSi developer or factory cartridges with dev software flashed on them.


## Drives in GodMode9
GodMode9 provides access to system data via drives, a listing of what each drive contains and additional info follows below. Some of these drives are removable (such as drive `7:`), some will only turn up if they are available (drive `8:` and everything associated with EmuNAND, f.e.). Information on the 3DS console file system is also found on [3Dbrew.org](https://3dbrew.org/wiki/Flash_Filesystem).
* __`0: SDCARD`__: The SD card currently inserted into the SD card slot. The `0:/Nintendo 3DS` folder contains software installs and extdata and is specially protected via the write permission system. The SD card can be unmounted from the root directory via the R+B buttons, otherwise the SD card is always available.
* __`1: SYSNAND CTRNAND`__: The CTRNAND partition on SysNAND. This contains your 3DS console's operating system and system software installs. Data in here is protected by the write permissions system.
* __`2: SYSNAND TWLN`__: The TWLN partition on SysNAND. This contains your 3DS console's TWL mode operating system and system software installs. Data in here is protected by the write permissions system.
* __`3: SYSNAND TWLP`__: The TWLP partition on SysNAND. This contains photos taken while in TWL mode.
* __`A: SYSNAND SD`__: This drive is used for special access to data on your SD card. It actually links to a subfolder inside `0:/Nintendo 3DS` and contains software and extdata installed to SD from SysNAND. Crypto in this folder is handled only when accessed via the `A:` drive (not from `0:`). This is protected by the write permissions system.
* __`S: SYSNAND VIRTUAL`__: This drive provides access to all partitions of the SysNAND, some of them critical for base system functionality. This is protected by the write permissions system, but, when unlocked, modifications can brick the system.
* __`4: EMUNAND CTRNAND`__: Same as `1:`, but handles the CTRNAND on EmuNAND. For multi EmuNAND setups, the currently active EmuNAND partition can be switched via the HOME menu.
* __`5: EMUNAND TWLN`__: Same as `2`, but handles TWLN on EmuNAND. No write protection here, cause this partition is never used on EmuNAND.
* __`6: EMUNAND TWLP`__: Same as `3`, but handles TWLP on EmuNAND.
* __`B: EMUNAND SD`__: Same as `A:`, but handles the `0:/Nintendo 3DS` subfolder associated with EmuNAND. In case of linked NANDs, this is identical with `A:`. This is also protected by the write permissions system.
* __`E: EMUNAND VIRTUAL`__: Same as `S:`, but handles system partitions on EmuNAND. No bricking risk here as EmuNAND is never critical to system functionality.
* __`7: FAT IMAGE / IMGNAND CTRNAND`__: This provides access to mounted FAT images. When a NAND image is mounted, it provides access to the mounted NAND image's CTRNAND.
* __`8: BONUS DRIVE / IMGNAND TWLN`__: This provides access to the bonus drive on SysNAND. The bonus drive can be setup via the HOME menu on 3DS consoles that provide the space for it. When a NAND image is mounted, this provides access to the mounted NAND image's TWLN.
* __`9: RAM DRIVE / IMGNAND TWLP`__: This provides access to the RAM drive. All data stored inside the RAM drive is temporary and will be wiped after a reboot. When a NAND image is mounted, this provides access to the mounted NAND image's TWLP.
* __`I: IMGNAND VIRTUAL`__: When a NAND image is mounted, this provides access to the partitions inside the NAND image.
* __`C: GAMECART`__: This is read-only and provides access to the game cartridge currently inserted into the cart slot. This can be used for dumps of CTR and TWL mode cartridges. Flash cards are supported only to a limited extent.
* __`G: GAME IMAGE`__: CIA/NCSD/NCCH/EXEFS/ROMFS/FIRM images can be accessed via this drive when mounted. This is read-only.
* __`K: AESKEYDB IMAGE`__: An `aeskeydb.bin` image can be mounted and accessed via this drive. The drive shows all keys inside the aeskeydb.bin. This is read-only.
* __`T: TICKET.DB IMAGE / BDRI IMAGE`__: Ticket database files can be mounted and accessed via this drive. This provides easy and quick access to all tickets inside the `ticket.db`. This drive also provides access to other BDRI images, such as the Title database (`title.db`).
* __`M: MEMORY VIRTUAL`__: This provides access to various memory regions. This is protected by a special write permission, and caution is advised when doing modifications inside this drive. This drive also gives access to `boot9.bin`, `boot11.bin` (boot9strap only) and `otp.mem` (sighaxed systems only).
* __`V: VRAM VIRTUAL`__: This drive resides in the first VRAM bank and contains files essential to GodMode9. The font (in FRF format), the splash logo (in PNG format) and the readme file are found there, as well as any file that is provided inside the `data` folder at build time. This is read-only.
* __`Y: TITLE MANAGER`__: The title manager is accessed via the HOME menu and provides easy access to all installed titles.
* __`Z: LAST SEARCH`__: After a search operation, search results are found inside this drive. The drive can be accessed at a later point to return to the former search results.


## Digital preservation
GodMode9 is one of the most important tools for digital preservation of 3DS content data. Here's some stuff you should know:
* __Dumping game cartridges (size < 4GiB)__: Game cartridges turn up inside the `C:` drive (see above). For most carts all you need to do is copy the `.3DS` game image to some place of your choice. Game images dumped by GodMode9 contain no identifying info such as private headers or savegames. Private headers can be dumped in a separate image.
* __Dumping game cartridges (size = 4GiB)__: Everything written above applies here as well. However, the FAT32 file system (which is what the 3DS uses) is limited to _4GiB - 1byte_. Take note that the `.3DS` game image, as provided by GodMode9 actually misses the last byte in these cases. That byte is 0xFF and unused in all known cases. It is not required for playing the image. If you need to check, we also provide split files (`.000`, `.001)`, which contain all the data. If you need a valid checksum for the `.3DS` game image, append a 0xFF byte before checking.
* __Building CIAs (all types)__: You may convert compatible file types (game images, installed content, CDN content) to the CIA installable format using the A button menu. To get a list of installed content, press HOME, select `Title manager` and choose a drive. Take note that `standard` built CIAs are decrypted by default (decryption allows better compression by ZIP and 7Z). If you should need an encrypted CIA for some reason, apply the encryption to the CIA afterwards.
* __Building CIAs (legit type)__: Installed content can be built as `legit` or `standard` CIA. Legit CIAs preserve more of the original data and are thus recommended for preservation purposes. When building legit CIAs, GodMode9 keeps the original crypto and tries to find a genuine, signature-valid ticket. If it doesn't find one on your system, it will use a generic ticket instead. If it only finds a personalized one, it still offers to use a generic ticket. It is not recommended to use personalized tickets - only choose this if you know what you're doing.
* __Checking CIAs__: You may also check your CIA files with the builtin `CIA checker tool`. Legit CIAs with generic tickets are identified as `Universal Pirate Legit`, which is the recommended preservation format where `Universal Legit` is not available. Note: apart from system titles, `Universal Legit` is only available for a handful of preinstalled games from special edition 3DS consoles.


## What you can do with GodMode9
With the possibilites GodMode9 provides, not everything may be obvious at first glance. In short, __GodMode9 includes improved versions of basically everything that Decrypt9 has, and more__. Any kind of dumps and injections are handled via standard copy operations and more specific operations are found inside the A button menu. The A button menu also works for batch operations when multiple files are selected. For your convenience a (incomplete!) list of what GodMode9 can do follows below.

### Basic functionality
* __Manage files on all your data storages__: You wouldn't have expected this, right? Included are all standard file operations such as copy, delete, rename files and create folders. Use the L button to mark multiple files and apply file operations to multiple files at once.
* __Make screenshots__: Press R+L anywhere. Screenshots are stored in PNG format.
* __Use multiple panes__: Press R+left|right. This enables you to stay in one location in the first pane and open another in the second pane.
* __Search drives and folders__: Just press R+A on the drive / folder you want to search.
* __Compare and verify files__: Press the A button on the first file, select `Calculate SHA-256`. Do the same for the second file. If the two files are identical, you will get a message about them being identical. On the SDCARD drive (`0:`) you can also write an SHA file, so you can check for any modifications at a later point.
* __Hexview and hexedit any file__: Press the A button on a file and select `Show in Hexeditor`. A button again enables edit mode, hold the A button and press arrow buttons to edit bytes. You will get an additional confirmation prompt to take over changes. Take note that for certain files, write permissions can't be enabled.
* __View text files in a text viewer__: Press the A button on a file and select `Show in Textviewer` (only shows up for actual text files). You can enable wordwrapped mode via R+Y, and navigate around the file via R+X and the dpad.
* __Chainload FIRM payloads__: Press the A button on a FIRM file, select `FIRM options` -> `Boot FIRM`. Keep in mind you should not run FIRMs from dubious sources and that the write permissions system is no longer in place after booting a payload.
* __Chainload FIRM payloads from a neat menu__: The `payloads` menu is found inside the HOME button menu. It provides any FIRM found in `0:/gm9/payloads` for quick chainloading.
* __Inject a file to another file__: Put exactly one file (the file to be injected from) into the clipboard (via the Y button). Press A on the file to be injected to. There will be an option to inject the first file into it.

### Scripting functionality
* __Run .gm9 scripts from anywhere on your SD card__: You can run scripts in .gm9 format via the A button menu. .gm9 scripts use a shell-like language and can be edited in any text editor. For an overview of usable commands have a look into the sample scripts included in the release archive. *Don't run scripts from untrusted sources.*
* __Run .gm9 scripts via a neat menu__: Press the HOME button, select `More...` -> `Scripts...`. Any script you put into `0:/gm9/scripts` (subdirs included) will be found here. Scripts ran via this method won't have the confirmation at the beginning either.

### SD card handling
* __Format your SD card / setup an EmuNAND__: Press the HOME button, select `More...` -> `SD format menu`. This also allows to setup a RedNAND (single/multi) or GW type EmuNAND on your SD card. You will get a warning prompt and an unlock sequence before any operation starts.
* __Handle multiple EmuNANDs__: Press the HOME button, select `More...` -> `Switch EmuNAND` to switch between EmuNANDs / RedNANDs. (Only available on multi EmuNAND / RedNAND systems.)
* __Run it without an SD card / unmount the SD card__: If no SD card is found, you will be offered to run without the SD card. You can also unmount and remount your SD card from the file system root at any point.
* __Direct access to SD installed contents__: Just take a look inside the `A:`/`B:` drives. On-the-fly-crypto is taken care for, you can access this the same as any other content.
* __Set (and use) the RTC clock__: For correct modification / creation dates in your file system, you need to setup the RTC clock first. Press the HOME Button and select `More...` to find the option. Keep in mind that modifying the RTC clock means you should also fix system OS time afterwards.

### Game file handling
* __List titles installed on your system__: Press HOME and select `Title manager`. This will also work via R+A for `CTRNAND` and `A:`/`B:` drives. This will list all titles installed in the selected location.
* __Install titles to your system__: Just press A on any file you want installed and select `Install game image` from the submenu. Works with NCCH / NCSD / CIA / DSiWare SRLs / 3DS CDN TMDs / DSi CDN TMDs / NUS TMDs.
* __(Batch) Uninstall titles from your system__: Most easily done via the HOME menu `Title manager`. Just select one or more titles and find the option inside the `Manage title...` submenu.
* __Build CIAs from NCCH / NCSD (.3DS) / SRL / TMD__: Press A on the file you want converted and the option will be shown. Installed contents are found most easily via the HOME menu `Title manager`. Where applicable, you will also be able to generate legit CIAs. Note: this works also from a file search and title listing.
* __Dump CXIs / NDS from TMD (installed contents)__: This works the same as building CIAs, but dumps decrypted CXIs or NDS rom dumps instead. Note: this works also from a file search and title listing.
* __Decrypt, encrypt and verify NCCH / NCSD / CIA / BOSS / FIRM images__: Options are found inside the A button menu. You will be able to decrypt/encrypt to the standard output directory or (where applicable) in place.
* __Decrypt content downloaded from CDN / NUS__: Press A on the file you want decrypted. For this to work, you need at least a TMD file (`encTitlekeys.bin` / `decTitlekeys.bin` also required, see _Support files_ below) or a CETK file. Either keep the names provided by CDN / NUS, or rename the downloaded content to `(anything).nus` or `(anything).cdn` and the CETK to `(anything).cetk`.
* __Batch mode for the above operations__: Just select multiple files of the same type via the L button, then press the A button on one of the selected files.
* __Access any file inside NCCH / NCSD / CIA / FIRM / NDS images__: Just mount the file via the A button menu and browse to the file you want. For CDN / NUS content, prior decryption is required for full access.
* __Rename your NCCH / NCSD / CIA / NDS / GBA files to proper names__: Find this feature inside the A button menu. Proper names include title id, game name, product code and region.
* __Trim NCCH / NCSD / NDS / GBA / FIRM / NAND images__: This feature is found inside the A button menu. It allows you to trim excess data from supported file types. *Warning: Excess data may not be empty, bonus drives are stored there for NAND images, NCSD card2 images store savedata there, for FIRMs parts of the A9LH exploit may be stored there*.
* __Dump 3DS / NDS / DSi type retail game cartridges__: Insert the cartridge and take a look inside the `C:` drive. You may also dump private headers from 3DS game cartridges. The `C:` drive also gives you read/write access to the saves on the cartridges. Note: For 4GiB cartridges, the last byte is not included in the .3ds file dump. This is due to restrictrions of the FAT32 file system.

### NAND handling
* __Directly mount and access NAND dumps or standard FAT images__: Just press the A button on these files to get the option. You can only mount NAND dumps from the same console.
* __Restore NAND dumps while keeping your A9LH / sighax installation intact__: Select `Restore SysNAND (safe)` from inside the A button menu for NAND dumps.
* __Restore / dump NAND partitions or even full NANDs__: Just take a look into the `S:` (or `E:`/ `I:`) drive. This is done the same as any other file operation.
* __Transfer CTRNAND images between systems__: Transfer the file located at `S:/ctrnand_full.bin` (or `E:`/ `I:`). On the receiving system, press A, select `CTRNAND Options...`, then `Transfer to NAND`.
* __Embed an essential backup right into a NAND dump__: This is available in the A button menu for NAND dumps. Essential backups contain NAND header, `movable.sed`, `LocalFriendCodeSeed_B`, `SecureInfo_A`, NAND CID and OTP. If your local SysNAND does not contain an embedded backup, you will be asked to do one at startup. To update the essential SysNAND backup at a later point in time, press A on `S:/nand.bin` and select `NAND image options...` -> `Update embedded backup`.
* __Install an AES key database to your NAND__: For `aeskeydb.bin` files the option is found in `aeskeydb.bin options` -> `Install aeskeydb.bin`. Only the recommended key database can be installed (see above). With an installed key database, it is possible to run the GodMode9 bootloader completely from NAND.
* __Install FIRM files to your NAND__: Found inside the A button menu for FIRM files, select `FIRM options` -> `Install FIRM`. __Use this with caution__ - installing an incompatible FIRM file will lead to a __brick__. The FIRMs signature will automagically be replaced with a sighax signature to ensure compatibility.
* __Actually use that extra NAND space__: You can set up a __bonus drive__ via the HOME menu, which will be available via drive letter `8:`. (Only available on systems that have the extra space.)
* __Fix certain problems on your NANDs__: You can fix CMACs for a whole drive (works on `A:`, `B:`, `S:` and `E:`) via an entry in the R+A button menu, or even restore borked NAND headers back to a functional state (inside the A button menu of borked NANDs and available for `S:/nand_hdr.bin`). Recommended only for advanced users!

### System file handling
* __Check and fix CMACs (for any file that has them)__: The option will turn up in the A button menu if it is available for a given file (f.e. system savegames, `ticket.db`, etc...). This can also be done for multiple files at once if they are marked.
* __Mount ticket.db files and dump tickets__: Mount the file via the A button menu. Tickets are sorted into `eshop` (stuff from eshop), `system` (system tickets), `unknown` (typically empty) and `hidden` (hidden tickets, found via a deeper scan) categories. All tickets displayed are legit, fake tickets are ignored
* __Inject any NCCH CXI file into Health & Safety__: The option is found inside the A button menu for any NCCH CXI file. NCCH CXIs are found, f.e. inside of CIAs. Keep in mind there is a (system internal) size restriction on H&S injectable apps.
* __Inject and dump GBA VC saves__: Find the options to do this inside the A button menu for `agbsave.bin` in the `S:` drive. Keep in mind that you need to start the specific GBA game on your console before dumping / injecting the save. _To inject a save it needs to be in the clipboard_.
* __Dump a copy of boot9, boot11 & your OTP__: This works on sighax, via boot9strap only. These files are found inside the `M:` drive and can be copied from there to any other place.

### Support file handling
* __Build `decTitleKeys.bin` / `encTitleKeys.bin` / `seeddb.bin`__: Press the HOME button, select `More...` -> `Build support files`. `decTitleKeys.bin` / `encTitleKeys.bin` can also be created / merged from tickets, `ticket.db` and merged from other `decTitleKeys.bin` / `encTitleKeys.bin` files via the A button menu.
* __Build, mount, decrypt and encrypt `aeskeydb.bin`__: AES key databases can be merged from other `aeskeydb.bin` or build from legacy `slot??Key?.bin` files. Just select one or more files, press A on one of them and then select `Build aeskeydb.bin`. Options for mounting, decrypting and encrypting are also found in the A button menu.


## License
You may use this under the terms of the GNU General Public License GPL v2 or under the terms of any later revisions of the GPL. Refer to the provided `LICENSE.txt` file for further information.

## Contact info
You can chat directly with us via IRC @ #GodMode9 on [libera.chat](https://web.libera.chat/#GodMode9) or [Discord](https://discord.gg/BRcbvtFxX4)!

## Credits
This tool would not have been possible without the help of numerous people. Thanks go to (in no particular order)...
* **Archshift**, for providing the base project infrastructure
* **Normmatt**, for sdmmc.c / sdmmc.h and gamecart code, and for being of great help on countless other occasions
* **Cha(N)**, **Kane49**, and all other FatFS contributors for [FatFS](http://elm-chan.org/fsw/ff/00index_e.html)
* **Wolfvak** for ARM11 code, FIRM binary launcher, exception handlers, PCX code, Makefile and for help on countless other occasions
* **SciresM** for helping me figure out RomFS and for boot9strap
* **SciresM**, **Myria**, **Normmatt**, **TuxSH** and **hedgeberg** for figuring out sighax and giving us access to bootrom
* **ihaveamac** for first developing the simple CIA generation method and for being of great help in porting it
* **wwylele** and **aspargas2** for documenting and implementing the DISA, DIFF, and BDRI formats
* **dratini0** for savefile management, based on [TWLSaveTool](https://github.com/TuxSH/TWLSaveTool/)
* **b1l1s** for helping me figure out A9LH compatibility
* **Gelex** and **AuroraWright** for helping me figure out various things
* **stuckpixel** for the new 6x10 font and help on various things
* **Al3x_10m** for help with countless hours of testing and useful advice
* **WinterMute** for helping me with his vast knowledge on everything gamecart related
* **profi200** for always useful advice and helpful hints on various things
* **windows-server-2003** for the initial implementation of if-else-goto in .gm9 scripts
* **Kazuma77** for pushing forward scripting, for testing and for always useful advice
* **TurdPooCharger** for being one of the most meticulous software testers around
* **JaySea**, **YodaDaCoda**, **liomajor**, **Supster131**, **imanoob**, **Kasher_CS** and countless others from freenode #Cakey and the GBAtemp forums for testing, feedback and helpful hints
* **Shadowhand** for being awesome and [hosting my nightlies](https://d0k3.secretalgorithm.com/)
* **Plailect** for putting his trust in my tools and recommending this in [The Guide](https://3ds.guide/)
* **SirNapkin1334** for testing, bug reports and for hosting the original GodMode9 Discord server
* **Lilith Valentine** for testing and helpful advice
* **Project Nayuki** for [qrcodegen](https://github.com/nayuki/QR-Code-generator)
* **Amazingmax fonts** for the Amazdoom font
* The fine folks on **the official GodMode9 IRC channel and Discord server**
* The fine folks on **freenode #Cakey**
* All **[3dbrew.org](https://www.3dbrew.org/wiki/Main_Page) editors**
* Everyone I possibly forgot, if you think you deserve to be mentioned, just contact us!
