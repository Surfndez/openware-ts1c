# ts1c_fw

Alternative firmware for the Miniware TS1C cordless soldering station (base and iron).
The first step is a hardware specification reverse-engineered from the stock firmware:
[docs/SPEC.md](docs/SPEC.md).

The stock Miniware firmware this work is based on is kept in `vendor/miniware/`;
all rights to it belong to Miniware.

## Station probe

`fw/probe/` is a tiny test image for the station (base) that goes in through the stock Miniware
USB-disk updater. It switches the dock power off, beeps, and enumerates as a USB device whose
vendor request reads any memory address; `tools/dump.py` uses that to read out the Miniware
bootloader (flash 0x0000-0x3FFF), which is not in the vendor files. Each step needs `make`,
`arm-none-eabi-gcc` (`/opt/homebrew/bin`), Python 3 and, for the dump, libusb (`brew install libusb`).

1. Build: `make probe` produces `fw/probe/build/ts1c_station_probe.hex`.
2. Flash: hold button B on the station, plug the station into a Linux computer, and copy the
   `.hex` onto the `TS1C_DFU` disk (USB 3344:3533) mounted as `msdos`:
   `mount -t msdos /dev/sdX /mnt && cp ts1c_station_probe.hex /mnt/PROBE1.HEX && sync && umount /mnt`.
   The station reconnects and the extension changes to `.rdy` if the updater accepted the image
   and to `.err` if it rejected it. The first file written after plugging in always ends as
   `.err`; copy the same image again under another name (`PROBE2.HEX`) without deleting the
   `.err` one, and the second copy ends as `.rdy`. Deleting the `.err` file before the second
   copy makes that copy fail too. On macOS the station shows up as ten copies of the disk and a
   second copy did not reach it.
3. After the file turns into `.rdy`, unplug the station for a couple of seconds and plug it back
   without holding the button. The probe enumerates as USB 1209:0001, beeps once on start and
   once more when the computer configures the USB device.
4. Dump: `make dump` creates `.venv` with pyusb on the first run and writes
   `boot_00000_03fff.bin`, `flash_00000_3ffff.bin` and `infoflash_40000_403ff.bin` into
   `vendor/miniware/dump/`; it also prints the decoded configuration word at 0x40010.
5. Back to the stock firmware: flash `TS1C_APP_Ctrl_User_H180_V160.hex` from
   `vendor/miniware/TS1CAPPV160.zip` the same way as in step 2, again twice.
