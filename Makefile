# Vigil — build entry points.
#   make test        host unit tests (simulator, Guardian detector, copilot model)
#   make desktop     dashboard dev harness for macOS/Linux (NOT the product)
#   make qnx         cross-compile the QNX 8.0 system (run inside tools/qnxenv)
#   make model       regenerate training data + retrain the copilot

CORE   := core/vitals.c core/sim.c core/detect.c core/features.c core/model.c core/state.c
HOSTCC ?= cc
PYTHON ?= python3
CFLAGS ?= -O2 -std=c11 -Wall -Wextra
BUILD  := build/host
SP     := build/model

.PHONY: test desktop qnx model clean

$(BUILD):
	mkdir -p $@

test: | $(BUILD)
	$(HOSTCC) $(CFLAGS) -o $(BUILD)/test_detect core/test_detect.c $(CORE) -lm
	$(HOSTCC) $(CFLAGS) -o $(BUILD)/test_copilot core/test_copilot.c $(CORE) -lm
	./$(BUILD)/test_detect
	./$(BUILD)/test_copilot

desktop: | $(BUILD)
	$(HOSTCC) $(CFLAGS) -o $(BUILD)/vigil-desktop desktop/vigil_desktop.c core/http.c $(CORE) -lm -lpthread

model: | $(BUILD)
	mkdir -p $(SP)
	$(HOSTCC) $(CFLAGS) -o $(BUILD)/featgen core/featgen.c core/vitals.c core/sim.c core/detect.c core/features.c -lm
	./$(BUILD)/featgen 700 111 > $(SP)/train.csv
	./$(BUILD)/featgen 150 999 > $(SP)/test.csv
	$(PYTHON) tools/train_copilot.py $(SP)/train.csv $(SP)/test.csv core/model_weights.h

qnx:
	$(MAKE) -C qnx

clean:
	rm -rf build
	$(MAKE) -C qnx clean
