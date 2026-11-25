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
2. Flash: hold button B on the station, plug the station into the computer, and copy the `.hex`
   onto the `TS1C_DFU` disk (`cp fw/probe/build/ts1c_station_probe.hex /Volumes/TS1C_DFU/`).
   The extension changes to `.rdy` if the updater accepted the image and to `.ERR` if it
   rejected it. On `.ERR`, copy the same file once more without deleting the `.ERR` one: IronOS
   reports that this often helps with the Miniware updater of the TS100.
3. After the file turns into `.rdy`, unplug the station and plug it back without holding the
   button. The probe beeps once on start and once more when the computer configures the USB
   device; if the second beep does not come within a few seconds, replug it again.
4. Dump: `make dump` creates `.venv` with pyusb on the first run and writes
   `boot_00000_03fff.bin`, `flash_00000_3ffff.bin` and `infoflash_40000_403ff.bin` into
   `vendor/miniware/dump/`; it also prints the decoded configuration word at 0x40010.
