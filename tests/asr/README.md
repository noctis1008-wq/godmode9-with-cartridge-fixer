# ASR host harness

`asr_host` runs `arm9/source/utils/asrcore.c` (the Advanced save recovery core) on a PC, with ASan/UBSan.
Input is a decrypted cartridge save as produced by GodMode9 (`C:/<name>.dec.sav`); output is the extracted `main`
and the same report the console writes.

    make SAV=/path/to/000400000011C500_v02.dec.sav TID=000400000011C500 test

Saves, `-priv.bin`, ROMs and extracted `main` files are private and must never be committed (they are not part of this repo).
