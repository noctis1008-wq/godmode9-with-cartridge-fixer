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

## GodMode9 glue (asrecovery.c)

`glue_host.c` compiles the real `asrecovery.c` against minimal stand-ins for the GodMode9 APIs (`gm9stub/`; `C:` and `0:` are plain folders) and drives `AdvancedSaveRecovery()`
with auto-answered prompts. `test_glue.py` checks the dual output (newest state + "(prev state)" folder, shared conflict prompt, identical states -> one folder), folder naming, file/dir writing, the clash prompt, the report, blank/unformatted/DS/missing-file handling and both partitions.

`test_glue.py` also covers digital (eShop) title saves on fake `A:`/`B:` drives (`$ASR_A`/`$ASR_B`; any write to them is flagged as a violation): generic and Pokémon routing, uppercase/lowercase hex path, missing TMD (fallback title name), missing/garbage save, the menu-entry path shapes (`glue_host --cand <path>`), and the CARD2 wording.

    make check      # generic tests + glue tests
    make fuzz       # sanitizer fuzzing of the generic parser
