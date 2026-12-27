"""Check a known TRMNL X in ROM download mode on Linux (esptool 5.x).

The default sends ROM SYNC and identification queries only. To request one
full restart, add --watchdog-reset and repeat the display MAC in --confirm-mac.
No firmware is loaded or written. A sleeping display may have no USB port.
"""

import argparse
import os
from pathlib import Path
import re
import stat
import sys


def mac(value):
    if not re.fullmatch(r"(?:[\da-fA-F]{2}:){5}[\da-fA-F]{2}|[\da-fA-F]{12}", value):
        raise ValueError("Expected the full six-byte display MAC")
    raw = bytes.fromhex(value.replace(":", ""))
    if not any(raw) or raw[0] & 1:
        raise ValueError("Expected a unicast display MAC")
    return raw


def identity(port, expected):
    node = Path(port)
    info = node.lstat()
    if not stat.S_ISCHR(info.st_mode):
        raise ValueError("Expected a direct serial device")
    tty = Path("/sys/class/tty") / node.name
    usb = (tty / "device").resolve(strict=True).parent
    if (tty / "dev").read_text().strip() != f"{os.major(info.st_rdev)}:{os.minor(info.st_rdev)}":
        raise ValueError("Device node does not match sysfs")
    if [(usb / key).read_text().strip() for key in ("idVendor", "idProduct")] != ["303a", "1001"]:
        raise ValueError("Expected Espressif USB Serial/JTAG")
    if mac((usb / "serial").read_text().strip()) != expected:
        raise ValueError("USB serial differs from the expected MAC")
    return usb, (usb / "devnum").read_text(), info.st_rdev


def require_idle(port, own_fd=None):
    # Advisory serial locks alone miss a running console reader.
    for process in Path("/proc").glob("[0-9]*"):
        try:
            for fd in (process / "fd").iterdir():
                if process.name == str(os.getpid()) and fd.name == str(own_fd):
                    continue
                try:
                    if os.readlink(fd) == port:
                        raise ValueError("Serial port is in use")
                except FileNotFoundError:
                    continue
        except (FileNotFoundError, ProcessLookupError):
            continue


def check_rom(rom, expected):
    # Avoid connect(), which also configures hardware watchdogs on this chip.
    rom.sync()
    if rom.sync_stub_detected:
        raise ValueError("A flasher stub is active")
    info = rom.get_security_info()
    if info["chip_id"] != 9 or info["parsed_flags"]["SECURE_DOWNLOAD_ENABLE"]:
        raise ValueError("Expected an ESP32-S3 in standard ROM download mode")
    if not rom.uses_usb_jtag_serial() or bytes(rom.read_mac()) != expected:
        raise ValueError("ROM transport or chip MAC mismatch")
    if rom.read_reg(rom.GPIO_STRAP_REG) & rom.GPIO_STRAP_SPI_BOOT_MASK:
        raise ValueError("The boot pin was high at reset")
    if rom.read_reg(rom.RTC_CNTL_OPTION1_REG) & rom.RTC_CNTL_FORCE_DOWNLOAD_BOOT_MASK:
        raise ValueError("Download mode was forced by software")
    if not rom.read_reg(0x6000403C) & 1:  # ESP32-S3 GPIO_IN_REG, live GPIO0
        raise ValueError("The boot pin is still low. Check the dock position")


def recover(port, expected, reset):
    import fcntl
    import termios
    import esptool
    import serial
    from esptool.targets.esp32s3 import ESP32S3ROM

    if not esptool.__version__.startswith("5."):
        raise ValueError("Use esptool 5.x")
    before = identity(port, expected)
    require_idle(port)
    with serial.Serial(port, 115200, timeout=1, exclusive=True) as link:
        fcntl.ioctl(link, termios.TIOCEXCL)
        require_idle(port, link.fileno())
        if os.fstat(link.fileno()).st_rdev != before[2] or identity(port, expected) != before:
            raise ValueError("USB device changed during open")
        rom = ESP32S3ROM(link)
        check_rom(rom, expected)
        if reset:
            # RTS alone leaves GPIO0 latched low. Only a full reset samples it again.
            rom.watchdog_reset()
            print("Restart requested. Verify the next two display check-ins.")
        else:
            print("Matched the display in ROM download mode. Boot pin released. No restart requested.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument("--port", required=True, help="Linux device, for example /dev/ttyACM0")
    parser.add_argument("--mac", required=True, type=mac, help="Full MAC from the TRMNL X inventory")
    parser.add_argument("--watchdog-reset", action="store_true")
    parser.add_argument("--confirm-mac", type=mac)
    args = parser.parse_args(argv)
    if sys.platform != "linux" or not re.fullmatch(r"/dev/ttyACM[0-9]+", args.port):
        parser.error("Specify a Linux /dev/ttyACM port")
    if args.confirm_mac != (args.mac if args.watchdog_reset else None):
        parser.error("Use --watchdog-reset and --confirm-mac with the matching MAC together")
    try:
        recover(args.port, args.mac, args.watchdog_reset)
    except (ImportError, OSError, RuntimeError, ValueError) as exc:
        parser.exit(1, f"Recovery stopped. {exc}\n")


if __name__ == "__main__":
    main()
