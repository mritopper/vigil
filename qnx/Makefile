# Cross-compile Vigil for QNX 8.0 with qcc (run inside the SDP environment: tools/qnxenv make qnx).
#   ARCH=aarch64le (default: QEMU aarch64 / Raspberry Pi) or ARCH=x86_64
ARCH    ?= aarch64le
CC      := qcc -Vgcc_nto$(ARCH)
CFLAGS  := -O2 -std=gnu11 -Wall -Wextra -Wno-unused-parameter -D_QNX_SOURCE
OUT     := ../build/qnx-$(ARCH)
CORE    := ../core/vitals.c ../core/sim.c ../core/detect.c ../core/features.c ../core/model.c ../core/state.c
COMMON  := common.c $(CORE)

BINS := $(OUT)/vitalsd $(OUT)/guardian $(OUT)/copilot $(OUT)/sentinel $(OUT)/gateway

all: $(BINS)

$(OUT):
	mkdir -p $@

$(OUT)/vitalsd: vitalsd.c $(COMMON) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OUT)/guardian: guardian.c $(COMMON) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OUT)/copilot: copilot.c $(COMMON) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OUT)/sentinel: sentinel.c $(COMMON) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $^ -lm
$(OUT)/gateway: gateway.c ../core/http.c $(COMMON) | $(OUT)
	$(CC) $(CFLAGS) -o $@ $^ -lm -lsocket

clean:
	rm -rf $(OUT)
