# QNX 8.0 build (run after: source ~/qnx800/qnxsdp-env.sh). Default target: aarch64le (QEMU on Apple Silicon, Raspberry Pi 5).
#   make            -> build/aarch64le/{pumpd,sensord,pkguard,hog,telemetryd}
#   make ARCH=x86_64
ARCH ?= aarch64le
ifeq ($(ARCH),x86_64)
  VARIANT := gcc_ntox86_64
else
  VARIANT := gcc_nto$(ARCH)
endif
CC := qcc -V$(VARIANT)
CFLAGS := -O2 -Wall -Wextra -std=gnu11 -I.. -D_QNX_SOURCE
OUT := ../build/$(ARCH)
CORE := ../core/pump.c ../core/timing.c ../core/occlusion.c ../core/plant.c
BINS := pumpd sensord pkguard hog telemetryd

all: $(addprefix $(OUT)/,$(BINS))

$(OUT)/pumpd: pumpd.c proto.h $(CORE) | $(OUT)
	$(CC) $(CFLAGS) -o $@ pumpd.c ../core/pump.c ../core/timing.c ../core/occlusion.c -lm
$(OUT)/sensord: sensord.c proto.h ../core/plant.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ sensord.c ../core/plant.c -lm
$(OUT)/pkguard: pkguard.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ pkguard.c
$(OUT)/hog: hog.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ hog.c
$(OUT)/telemetryd: telemetryd.c | $(OUT)
	$(CC) $(CFLAGS) -o $@ telemetryd.c -lsocket
$(OUT):
	mkdir -p $@
clean:
	rm -rf $(OUT)
.PHONY: all clean
