# Host-side tools (macOS / Linux): data generator for training, and the host simulator for dashboard development.
CC ?= cc
CFLAGS ?= -std=c11 -O2 -Wall -Wextra -Werror
CORE = ../core/pump.c ../core/plant.c ../core/occlusion.c ../core/timing.c
all: ../build/gen_data ../build/hostsim
../build/gen_data: gen_data.c $(CORE) | ../build
	$(CC) $(CFLAGS) -o $@ gen_data.c $(CORE) -lm
../build/hostsim: hostsim.c $(CORE) | ../build
	$(CC) $(CFLAGS) -o $@ hostsim.c $(CORE) -lm -lpthread
../build:
	mkdir -p $@
.PHONY: all
