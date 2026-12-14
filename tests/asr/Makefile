# Host harness for the Advanced save recovery core (asrcore.c). No private data is part of the repo.
# usage: make SAV=/path/to/000400000011C500_v02.dec.sav TID=000400000011C500 test
SRC := ../../arm9/source/utils
CFLAGS := -std=gnu11 -Wall -Wextra -O1 -g -fsanitize=address,undefined -I$(SRC)

asr_host: asr_host.c sha256_host.c $(SRC)/asrcore.c $(SRC)/asrcore.h
	$(CC) $(CFLAGS) -o $@ asr_host.c sha256_host.c $(SRC)/asrcore.c

# runs the core on your own decrypted cart save (GodMode9 "C:/<name>.dec.sav"); never commit those files
test: asr_host
	@test -n "$(SAV)" -a -n "$(TID)" || { echo "set SAV=<dec.sav> TID=<16 hex digit title id>"; exit 2; }
	mkdir -p out && ./asr_host $(SAV) $(TID) out
	@echo "main and report.txt written to ./out (private data, do not share)"

clean:
	rm -rf asr_host out

.PHONY: test clean
