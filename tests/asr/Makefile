# Host harnesses for the Advanced save recovery core (asrcore.c) and the GodMode9 glue (asrecovery.c).
# No private data is part of the repo; the generic tests use synthetic images built by gensynth.py.
#   make SAV=/path/to/000400000011C500_v02.dec.sav TID=000400000011C500 test   (your own cart save, Pokemon path)
#   make check        generic-mode unit tests + glue tests (synthetic)
#   make fuzz         ASan/UBSan mutation fuzzer for the generic parser (synthetic seeds)
SRC := ../../arm9/source/utils
CFLAGS := -std=gnu11 -Wall -Wextra -O1 -g -fsanitize=address,undefined -I$(SRC)

asr_host: asr_host.c sha256_host.c $(SRC)/asrcore.c $(SRC)/asrcore.h
	$(CC) $(CFLAGS) -o $@ asr_host.c sha256_host.c $(SRC)/asrcore.c

gen_host: gen_host.c sha256_host.c $(SRC)/asrcore.c $(SRC)/asrcore.h
	$(CC) $(CFLAGS) -o $@ gen_host.c sha256_host.c $(SRC)/asrcore.c

salvage_host: salvage_host.c sha256_host.c $(SRC)/asrcore.c $(SRC)/asrcore.h
	$(CC) $(CFLAGS) -o $@ salvage_host.c sha256_host.c $(SRC)/asrcore.c

# fuzz binary: sanitizers abort on the first problem
gen_host_asan: gen_host.c sha256_host.c $(SRC)/asrcore.c $(SRC)/asrcore.h
	$(CC) -std=gnu11 -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined -I$(SRC) -o $@ gen_host.c sha256_host.c $(SRC)/asrcore.c

glue_host: glue_host.c gm9stub/gm9stub.h sha256_host.c $(SRC)/asrecovery.c $(SRC)/asrcore.c
	$(CC) -std=gnu11 -O1 -g -w -fsanitize=address,undefined -Igm9stub -I$(SRC) -o $@ glue_host.c sha256_host.c $(SRC)/asrcore.c

# runs the core on your own decrypted cart save (GodMode9 "C:/<name>.dec.sav"); never commit those files
test: asr_host
	@test -n "$(SAV)" -a -n "$(TID)" || { echo "set SAV=<dec.sav> TID=<16 hex digit title id>"; exit 2; }
	mkdir -p out && ./asr_host $(SAV) $(TID) out
	@echo "main and report.txt written to ./out (private data, do not share)"

check: gen_host glue_host salvage_host
	python3 test_generic.py ./gen_host
	python3 test_glue.py ./glue_host
	python3 test_salvage.py ./salvage_host

fuzz: gen_host_asan
	python3 fuzz_generic.py 3000 1

clean:
	rm -rf asr_host gen_host gen_host_asan glue_host salvage_host out __pycache__

.PHONY: test check fuzz clean
