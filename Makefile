# TS1C firmware (station or iron): the resident loader, the application, and flashing over USB.

CROSS   := /opt/homebrew/bin/arm-none-eabi-
CC      := $(CROSS)gcc
AR      := $(CROSS)ar
OBJCOPY := $(CROSS)objcopy
OBJDUMP := $(CROSS)objdump
NM      := $(CROSS)nm
SIZE    := $(CROSS)size

# The board (BOARD=station or BOARD=iron) sits on USB of this host; tools/ts1c.py runs there.
STATION_HOST ?= root@10.31.41.232
SSH          := /usr/bin/ssh -o BatchMode=yes
REMOTE_DIR   := ts1c_fw

BOARD ?= station
ifeq ($(filter $(BOARD),station iron),)
$(error BOARD must be station or iron, not '$(BOARD)')
endif

# BTLOG=1: the debug build, whose Bluetooth only broadcasts the log (ble_log.c) in place of the board's role. It has its
# own output directory: make 3.81 compares whole seconds, so a relink in the same directory could be skipped.
BTLOG ?=
BLE_ROLE_OBJ := $(if $(filter 1,$(BTLOG)),ble_log.o,ble_iron.o ble_station.o)

# PDTEST=1: the PD test build (pd.c): the station's wanted voltage alternates every 5 s while the iron is out of the dock,
# the iron's steps 9, 12 and 5 V with no charge while a source is on USB-C; its own output directory too, for the same reason.
PDTEST ?=

BUILD := build/$(BOARD)$(if $(filter 1,$(BTLOG)),-btlog)$(if $(filter 1,$(PDTEST)),-pdtest)
BTLOG_DEF := $(if $(filter 1,$(BTLOG)),-DBTLOG)
PDTEST_DEF := $(if $(filter 1,$(PDTEST)),-DPDTEST)

# Identifies one build of the application: the loader reports it back after a flash.
IMAGE_ID := $(shell date +%s)

# __PACKED: the WCH header defaults it to the Keil keyword __packed; nothing here uses the packed structs.
CFLAGS  := -mcpu=cortex-m0 -mthumb -Os -Wall -Wextra -ffreestanding -MMD -MP \
           -fno-unwind-tables -fno-asynchronous-unwind-tables \
           -ffunction-sections -fdata-sections \
           -Ivendor/wch -D__PACKED= -DBOARD_$(if $(filter iron,$(BOARD)),IRON,STATION) $(BTLOG_DEF) $(PDTEST_DEF)

LOADER_OBJ := $(addprefix $(BUILD)/loader/,main.o flash.o board.o usb.o startup.o)
# ble_iron.c, sense.c, charge.c, ble_station.c, oled.c, fonts.c, home_station.c, ui_station.c, settings_station.c and
# dock_station.c compile to nothing on the other board (BOARD_IRON, BOARD_STATION); i2c.c, pd.c and pd_msg.c are both's.
APP_OBJ    := $(addprefix $(BUILD)/app/,main.o fault.o log.o board.o usb.o flash.o mem.o settings_station.o \
                ble.o $(BLE_ROLE_OBJ) adc.o sense.o i2c.o charge.o heat.o oled.o fonts.o home_station.o \
                ui_station.o dock_station.o pd.o pd_msg.o startup.o)

APP_HEX    := $(BUILD)/app/ts1c_app.hex
INSTALL_HEX := $(BUILD)/ts1c_install.hex

# The WCH BLE library V2.10 (armcc), the same for both boards; see the rule below.
BLE_LIB_SRC := vendor/wch/ble/CH57xBLE.lib
BLE_LIB     := build/blelib/libch57xble.a

# Every allocatable section of an image must be one that objcopy copies into the hex (.image, .blelib,
# .image_hi, .data) or one that takes no flash (.bss, .noinit): a section the link scripts do not name, like
# armcc's i.* before they were listed, links without complaint and is missing from the hex.
check_sections = $(OBJDUMP) -h $(1) | awk '/^ *[0-9]+ / { name = $$2; getline; \
    if (/ALLOC/ && name !~ /^\.(image|blelib|image_hi|data|bss|noinit)$$/) { print "$(1): stray allocatable section " name; bad = 1 } } \
    END { exit bad }' || { rm -f $(1); exit 1; }

.DEFAULT_GOAL := help

.PHONY: help loader app fonts screens pdtest flash info heat input log log-follow btlog fault dump screen station-env clean FORCE

help:
	@echo "BOARD=station (default) or BOARD=iron selects the board for every target below, e.g. make loader BOARD=iron"
	@echo "BTLOG=1 with make app or make flash builds the debug application into build/<board>-btlog/: its Bluetooth only broadcasts the log, no link (make btlog)"
	@echo "PDTEST=1 with make app or make flash builds the PD test application into build/<board>[-btlog]-pdtest/: the station's wanted voltage alternates every 5 s between the rule's and 5 V with the iron out of the dock, the iron's steps 9, 12 and 5 V with no charge while a source is on USB-C"
	@echo "make loader   build $(INSTALL_HEX): loader and app for the one-time install through the Miniware USB disk"
	@echo "make app      build $(APP_HEX)"
	@echo "make fonts    regenerate fw/app/fonts.c and fonts.h from vendor/fonts/ and fw/app/dial_ring.h"
	@echo "make screens  draw the station's home screens in every test state and the menu with the firmware's code on this computer (host cc, Pillow) into build/screens/"
	@echo "make pdtest   build and run the host test of fw/app/pd_msg.c (the PD messages, the choice of a PDO by either rule, CRC-32) on this computer"
	@echo "make flash    build the app and flash it over USB through $(STATION_HOST) (STATION_HOST=user@host to change)"
	@echo "make info     print what the board reports over USB (loader or app, image id, reset reason)"
	@echo "make heat     iron only: MODE=off (default), rtip, otg, pulse or reg switches the heating (tip resistance, SC8815 reverse 12 V, one 100 ms heater pulse in otg, hold TEMP=1..400 deg C in reg)"
	@echo "make input    station only: KEY=enc+N or enc-N (N encoder steps), a or b (a short press) feeds the user interface; dock-out, dock-in, dock-auto forces the dock sensor"
	@echo "make log      print the application log kept in the board RAM"
	@echo "make log-follow  follow the application log over USB (Ctrl-C to stop)"
	@echo "make btlog    follow the log a BTLOG=1 build broadcasts, with the Bluetooth adapter of $(STATION_HOST) (Ctrl-C to stop)"
	@echo "make fault    print the recorded fault of the application, if any"
	@echo "make screen   station only: read the display framebuffer (oled_fb, found in the last built ELF) over USB into $(BUILD)/screen.png"
	@echo "make dump     read the station flash over USB (BOARD=station only) into vendor/miniware/dump/"
	@echo "make clean    remove build output"

loader: $(INSTALL_HEX)
	@$(SIZE) $(BUILD)/loader/ts1c_loader.elf $(BUILD)/app/ts1c_app.elf

app: $(APP_HEX)
	@$(SIZE) $(BUILD)/app/ts1c_app.elf

# The station screens' fonts and the tables of home screen Dial: generated C, committed (the fonts depend on FreeType).
fonts:
	python3 tools/mkfont.py
	python3 tools/mkdial.py

# The station's drawing built for this computer (tools/screens/harness.c includes ui_station.c and settings_station.c);
# -Wno-asm-operand-widths: board.h's Cortex-M inline assembly, in functions the host never calls.
SCREENS_HARNESS := build/screens/harness

$(SCREENS_HARNESS): tools/screens/harness.c fw/app/ui_station.c fw/app/settings_station.c fw/app/home_station.c \
                    fw/app/oled.c fw/app/fonts.c $(wildcard fw/app/*.h fw/common/*.h)
	mkdir -p $(@D)
	cc -O1 -Wall -Wextra -Wno-asm-operand-widths -DBOARD_STATION -D__PACKED= -Ifw/app -Ivendor/wch -Ivendor/wch/ble \
	    tools/screens/harness.c fw/app/home_station.c fw/app/oled.c fw/app/fonts.c -o $@

screens: $(SCREENS_HARNESS)
	python3 tools/screens.py $< build/screens

# The PD messages built for this computer (tools/pdtest/pd_msg_test.c and fw/app/pd_msg.c), run at once.
PDTEST_BIN := build/pdtest/pd_msg_test

$(PDTEST_BIN): tools/pdtest/pd_msg_test.c fw/app/pd_msg.c fw/app/pd_msg.h
	mkdir -p $(@D)
	cc -O1 -Wall -Wextra -Ifw/app tools/pdtest/pd_msg_test.c fw/app/pd_msg.c -o $@

pdtest: $(PDTEST_BIN)
	$<

# objcopy writes segment records; tools/mkhex.py rewrites them as linear ones, like the stock hex.
$(APP_HEX): $(BUILD)/app/objcopy.hex tools/mkhex.py
	python3 tools/mkhex.py $@ $<

$(INSTALL_HEX): $(BUILD)/loader/objcopy.hex $(BUILD)/app/objcopy.hex tools/mkhex.py
	python3 tools/mkhex.py $@ $(BUILD)/loader/objcopy.hex $(BUILD)/app/objcopy.hex

$(BUILD)/loader/ts1c_loader.elf: $(LOADER_OBJ) fw/loader/link.ld fw/common/image.ld
	$(CC) -mcpu=cortex-m0 -mthumb -nostdlib -Wl,-L,fw/common -T fw/loader/link.ld \
	    -Wl,--gc-sections -Wl,-Map=$(BUILD)/loader/ts1c_loader.map $(LOADER_OBJ) -lgcc -o $@
	@$(call check_sections,$@)

$(BUILD)/app/ts1c_app.elf: $(APP_OBJ) $(BLE_LIB) fw/app/link.ld fw/common/image.ld
	$(CC) -mcpu=cortex-m0 -mthumb -nostdlib -Wl,-L,fw/common -T fw/app/link.ld \
	    -Wl,--gc-sections -Wl,-Map=$(BUILD)/app/ts1c_app.map $(APP_OBJ) $(BLE_LIB) -lgcc -o $@
	@$(call check_sections,$@)

# binutils 2.46 rejects the members of the armcc archive ("local symbol at index ... >= sh_info");
# objcopy rewrites each member without touching its code or relocations, ar packs them again.
$(BLE_LIB): $(BLE_LIB_SRC)
	rm -rf build/blelib
	mkdir -p build/blelib/obj
	cd build/blelib/obj && $(AR) x $(CURDIR)/$(BLE_LIB_SRC)
	for m in build/blelib/obj/*.o; do $(OBJCOPY) $$m $$m || exit 1; done
	$(AR) rcs $@ build/blelib/obj/*.o

# Every image builds its own object files from its own directory and fw/common.
define image_rules
$(BUILD)/$(1)/%.o: fw/$(1)/%.c | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
$(BUILD)/$(1)/%.o: fw/common/%.c | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
$(BUILD)/$(1)/%.o: fw/common/%.S | $(BUILD)/$(1)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
$(BUILD)/$(1)/objcopy.hex: $(BUILD)/$(1)/ts1c_$(1).elf
	$$(OBJCOPY) -O ihex -j .image -j .blelib -j .image_hi -j .data $$< $$@
$(BUILD)/$(1):
	mkdir -p $$@
endef
$(foreach image,loader app,$(eval $(call image_rules,$(image))))

# The application includes the BLE library header.
$(BUILD)/app/%.o: CFLAGS += -Ivendor/wch/ble

# The image id is assembled into the vector table: rebuild it on every make.
$(BUILD)/app/startup.o: CFLAGS += -DIMAGE_ID=$(IMAGE_ID)
$(BUILD)/app/startup.o: FORCE

FORCE:

-include $(wildcard $(BUILD)/*/*.d)

# ---- Station host ---------------------------------------------------------------

# Create the venv with pyusb on the host once.
station-env:
	$(SSH) $(STATION_HOST) 'mkdir -p $(REMOTE_DIR) && cd $(REMOTE_DIR) && \
	    { test -x .venv/bin/python || python3 -m venv .venv; } && \
	    { .venv/bin/python -c "import usb.core" 2>/dev/null || .venv/bin/pip install pyusb; }'

# rsync -R keeps the repository layout under $(REMOTE_DIR)/.
flash: $(APP_HEX) station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(APP_HEX) $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) flash $(APP_HEX)'

info: station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) info'

MODE ?= off
TEMP ?=
KEY ?=

heat: station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) heat $(MODE) $(TEMP)'

input: station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) input $(KEY)'

log: station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) log'

# ssh -tt: a pty on the host even without a local terminal, so Ctrl-C or a dropped connection ends
# ts1c.py there instead of leaving it polling the board.
log-follow: station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) -tt $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) log -f'

# The host's python3: tools/btlog.py needs no packages, only root for the raw HCI socket.
btlog:
	rsync -aR -e '$(SSH)' tools/btlog.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) -tt $(STATION_HOST) 'cd $(REMOTE_DIR) && python3 tools/btlog.py --board $(BOARD)'

fault: station-env
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) fault'

dump: $(if $(filter iron,$(BOARD)),,station-env)
ifeq ($(BOARD),iron)
	@echo "make dump works for the station only: the iron's bootloader is not dumped" >&2; exit 1
else
	rsync -aR -e '$(SSH)' tools/ts1c.py tools/dump.py $(STATION_HOST):$(REMOTE_DIR)/
	$(SSH) $(STATION_HOST) 'cd $(REMOTE_DIR) && .venv/bin/python tools/dump.py'
	mkdir -p vendor/miniware/dump
	rsync -a -e '$(SSH)' $(STATION_HOST):$(REMOTE_DIR)/vendor/miniware/dump/ vendor/miniware/dump/
endif

# The address of oled_fb comes from the ELF built last: it is the running image's if that is what was flashed.
screen: $(if $(filter iron,$(BOARD)),,station-env)
ifeq ($(BOARD),iron)
	@echo "make screen works for the station only: the iron has no display" >&2; exit 1
else
	addr=$$($(NM) $(BUILD)/app/ts1c_app.elf | awk '$$3 == "oled_fb" { print "0x" $$1 }'); \
	test -n "$$addr" || { echo "oled_fb is not in $(BUILD)/app/ts1c_app.elf: run make app first" >&2; exit 1; }; \
	rsync -aR -e '$(SSH)' tools/ts1c.py $(STATION_HOST):$(REMOTE_DIR)/ && \
	$(SSH) $(STATION_HOST) "cd $(REMOTE_DIR) && .venv/bin/python tools/ts1c.py --board $(BOARD) screen $$addr screen.png" && \
	rsync -a -e '$(SSH)' $(STATION_HOST):$(REMOTE_DIR)/screen.png $(BUILD)/screen.png
endif

clean:
	rm -rf build
