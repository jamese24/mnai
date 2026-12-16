# SPDX-License-Identifier: Apache-2.0
# Keep exact -o mnai output basename for deterministic darwin-arm64 linker UUID and signature
CC ?= cc
CFLAGS ?= -std=c17 -Wall -Wextra -Werror -pedantic -O2
mnai: mnai.c mnai.h
	$(CC) $(CFLAGS) mnai.c -o mnai
clean:
	rm -f mnai
