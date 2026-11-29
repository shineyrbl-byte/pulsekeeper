# Host build of the portable core + unit tests (macOS / Linux). The QNX build lives in qnx/.
CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined
SRC = ../core/pump.c ../core/timing.c ../core/plant.c ../core/occlusion.c

test: test_core
	./test_core

test_core: test_core.c $(SRC) ../core/*.h
	$(CC) $(CFLAGS) -o $@ test_core.c $(SRC) -lm

clean:
	rm -f test_core
.PHONY: test clean
