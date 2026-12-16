# ASR host harnesses

Everything here runs on a PC with ASan/UBSan. **Saves, `-priv.bin`, ROMs and extracted files are private and must never be committed** (the repo has none; `.gitignore` blocks `*.sav`/`*.bin`).

## Pokémon path (asrcore.c, `asr_run`)

`asr_host` runs the core on a decrypted cartridge save as produced by GodMode9 (`C:/<name>.dec.sav`); output is the extracted `main` and the report.

    make SAV=/path/to/000400000011C500_v02.dec.sav TID=000400000011C500 test

## Generic mode (asrcore.c, `asr_generic_run`) — synthetic tests, no private data

- `gensynth.py` builds DISA/DIFI/IVFC/DPFS/SAVE-FS images from scratch (multi-file, nested dirs, odd sizes, empty files, many blocks, 1 or 2 partitions, previous-state copies, damage helpers).
- `gen_host.c` is the harness (`gen_host <dec.sav> <tid> <outdir> [--force-salvage]`): prints one JSON line per entry and writes the files.
- `test_generic.py` (788 checks): every damage pattern (current damaged / other good, both damaged, corrupt DIFI/DPFS/DISA headers, torn writes, bitmap flips), blank/unformatted/junk images, 128 KiB / 512 KiB / 1 MiB, odd and colliding names.
  Dual output (newest state + previous state) is covered too. The invariant checked everywhere: a byte range is never reported verified when it differs from the true data.
- `fuzz_generic.py` mutates synthetic (and optionally your own) images against an ASan/UBSan build; `make fuzz`.

## asr6: raw survey + partial main for NER Pokémon Recovery

`salvage_host <dec image> <tid> <out main> [raw .sav]` runs `asr_raw_survey` (on the raw cart read) and `asr_salvage`. `test_salvage.py` (synthetic ORAS-sized
mains from `test_salvage_lib.py`: block table, CRC16, encrypted PK6 entries) checks the survey classes, the rebuilt main against a byte-exact model,
taking a self-consistent block from the other copy (with its CRC16 written into the rebuilt table), no copy found, and no false Pokémon in random data.
Invariant: a byte of the rebuilt main is the true byte of a readable copy, or `0x00`.

## asr7: no .dec.sav, SD copies of cart dumps

- `asr7_host` (39 checks): GodMode9 dump names (`asr_dump_name`: `<16 hex>_v<NN>.dec.sav` / `.sav` only), the double-read compare (`asr_raw_compare`) and the no-`.dec.sav` diagnosis text (`asr_nodec_text`: ratios, 128 KiB regions, contact problem / chip damage / header-only failure / blank / file copy).
- `savectr_host` + `test_savectr.py` (40 checks): the REAL `arm9/source/gamecart/save_ctr.c` against host stand-ins (`ctrstub/`: header layouts, a synthetic AES key model, OpenSSL AES; needs `libssl-dev`). Synthetic `.3ds` / `-priv.bin` / plaintext; checks that the key Y from the dump path (`SetupCtrCard2SaveKeyFromDump` + `DecryptCtrCard2SaveBuffer`) equals the model and the live-cart path (`InitCtrCardSave` + `ReadDecryptedCtrCardSave` in odd chunks), byte-identical plaintext for keysel 1 / 2 / extra keysel / `.trim.3ds`, keysel 11 (O3DS refused, N3DS slot 0x1A), unknown keysel, non-CARD2, another cart's `-priv.bin` or another game version (no DISA), and a same-version `.3ds` from another cart (works).
- `test_glue.py` cases 12-19: cart without `.dec.sav` (report `_noDec.txt`, nothing written to the cart / Checkpoint, bundle only on request, `$ASR_FLAKY` = differing reads), DS cart / unreadable header, SD `.dec.sav` copy (generic and Pokémon path), encrypted SD `.sav` + `.trim.3ds` + `-priv.bin` (decrypted next to it, cart keys restored), missing `.3ds`, wrong key / non-CARD2 / key setup failure, and the menu entry on SD file names.
- asr8 (`test_glue.py`, block "asr8"): one run folder `0:/gm9/out/ASR_<tid>_<time>/` per run; checks per case (cart success, cart success + diagnostic image, cart without `.dec.sav`, SD `.dec.sav` copy, SD title save, SD encrypted copy + rerun from the run folder's `.dec.sav`, SD encrypted copy with missing files, Pokémon salvage, generic failure with partial files, generic failure with nothing extractable): exact folder layout, `report.txt` sections 1-5 in order + CRLF, prompt count (2 = one confirmation + one result screen), Checkpoint written or not, nothing written to `C:`/`A:`/`B:` (glue_host flags any write there) or next to the source files, only the run folder in `0:/gm9/out`; cancel at the confirmation writes nothing (`$ASR_NO` answers No to a prompt containing that text).

## GodMode9 glue (asrecovery.c)

`glue_host.c` compiles the real `asrecovery.c` against minimal stand-ins for the GodMode9 APIs (`gm9stub/`; `C:` and `0:` are plain folders) and drives `AdvancedSaveRecovery()`
with auto-answered prompts. `test_glue.py` checks the dual output (newest state + "(prev state)" folder, shared conflict prompt, identical states -> one folder), folder naming, file/dir writing, the clash prompt, the report, blank/unformatted/DS/missing-file handling and both partitions.

`test_glue.py` also covers digital (eShop) title saves on fake `A:`/`B:` drives (`$ASR_A`/`$ASR_B`; any write to them is flagged as a violation): generic and Pokémon routing, uppercase/lowercase hex path, missing TMD (fallback title name), missing/garbage save, the menu-entry path shapes (`glue_host --cand <path>`), and the CARD2 wording.

    make check      # generic tests + glue tests
    make fuzz       # sanitizer fuzzing of the generic parser
