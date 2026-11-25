# TS1C station probe: build the test image and dump the Miniware bootloader through it.

CROSS   := /opt/homebrew/bin/arm-none-eabi-
CC      := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
SIZE    := $(CROSS)size

PROBE_DIR := fw/probe
BUILD     := $(PROBE_DIR)/build
PROBE_ELF := $(BUILD)/ts1c_station_probe.elf
PROBE_HEX := $(BUILD)/ts1c_station_probe.hex

# __PACKED: the WCH header defaults it to the Keil keyword __packed; nothing here uses the packed structs.
CFLAGS  := -mcpu=cortex-m0 -mthumb -Os -Wall -Wextra -ffreestanding \
           -fno-unwind-tables -fno-asynchronous-unwind-tables \
           -ffunction-sections -fdata-sections \
           -Ivendor/wch -D__PACKED=
LDFLAGS := -mcpu=cortex-m0 -mthumb -nostdlib -T $(PROBE_DIR)/link.ld \
           -Wl,--gc-sections -Wl,-Map=$(BUILD)/ts1c_station_probe.map

VENV := .venv

.DEFAULT_GOAL := help

.PHONY: help probe dump clean

help:
	@echo "make probe   build $(PROBE_HEX)"
	@echo "make dump    read the station flash through the probe (needs it running on the station)"
	@echo "make clean   remove build output"

probe: $(PROBE_HEX)
	@$(SIZE) $(PROBE_ELF)

# objcopy writes segment records; tools/mkhex.py rewrites them as linear ones, like the stock hex.
$(PROBE_HEX): $(PROBE_ELF) tools/mkhex.py
	$(OBJCOPY) -O ihex -j .image -j .data -j .marker $< $(BUILD)/objcopy.hex
	python3 tools/mkhex.py $(BUILD)/objcopy.hex $@

$(PROBE_ELF): $(BUILD)/startup.o $(BUILD)/main.o $(PROBE_DIR)/link.ld
	$(CC) $(LDFLAGS) $(BUILD)/startup.o $(BUILD)/main.o -lgcc -o $@

$(BUILD)/%.o: $(PROBE_DIR)/%.S | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: $(PROBE_DIR)/%.c vendor/wch/CH579SFR.h | $(BUILD)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD):
	mkdir -p $@

# libusb comes from brew; point the dynamic loader at it.
dump: $(VENV)/bin/python
	DYLD_FALLBACK_LIBRARY_PATH=/opt/homebrew/lib $(VENV)/bin/python tools/dump.py

$(VENV)/bin/python:
	python3 -m venv $(VENV)
	$(VENV)/bin/pip install pyusb

clean:
	rm -rf fw/probe/build
