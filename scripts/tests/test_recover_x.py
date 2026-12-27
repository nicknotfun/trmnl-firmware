import contextlib
import importlib.util
import io
from pathlib import Path
import stat
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, call, patch


spec = importlib.util.spec_from_file_location("recover_x", Path(__file__).resolve().parents[1] / "recover_x.py")
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
PORT = "/dev/ttyACM0"
MAC = "02:23:45:67:89:AB"
ARGS = ["--port", PORT, "--mac", MAC]
RESET = ["--watchdog-reset", "--confirm-mac", "0223456789ab"]


@unittest.skipUnless(sys.platform == "linux", "Linux CDC ACM")
class RecoveryTests(unittest.TestCase):
    def setUp(self):
        self.stack = contextlib.ExitStack()
        self.addCleanup(self.stack.close)
        enter = self.stack.enter_context
        enter(contextlib.redirect_stderr(io.StringIO()))
        enter(contextlib.redirect_stdout(io.StringIO()))
        root = Path(enter(tempfile.TemporaryDirectory()))
        self.usb = root / "sys/class/tty/ttyACM0"
        (self.usb / "device").mkdir(parents=True)
        for name, value in {"idVendor": "303a", "idProduct": "1001", "devnum": "2",
                            "serial": MAC.lower(), "dev": "166:0"}.items():
            (self.usb / name).write_text(value + "\n")
        self.fd = root / "proc/1234/fd"
        self.fd.mkdir(parents=True)
        node = Mock()
        node.name = "ttyACM0"
        node.lstat.return_value = SimpleNamespace(st_mode=stat.S_IFCHR, st_rdev=166 << 8)
        enter(patch.object(tool, "Path", side_effect=lambda p: node if p == PORT else root / p[1:]))
        self.serial = MagicMock()
        self.link = self.serial.return_value.__enter__.return_value
        self.link.fileno.return_value = 4
        enter(patch("os.fstat", return_value=node.lstat.return_value))
        enter(patch("fcntl.ioctl"))
        self.rom = Mock(sync_stub_detected=False, GPIO_STRAP_REG=0x60004038,
                        GPIO_STRAP_SPI_BOOT_MASK=8, RTC_CNTL_OPTION1_REG=0x6000812C,
                        RTC_CNTL_FORCE_DOWNLOAD_BOOT_MASK=1)
        self.rom.get_security_info.return_value = {
            "chip_id": 9, "parsed_flags": {"SECURE_DOWNLOAD_ENABLE": False}}
        self.rom.read_mac.return_value = tuple(tool.mac(MAC))
        self.rom.uses_usb_jtag_serial.return_value = True
        self.regs = {0x60004038: 0, 0x6000812C: 0, 0x6000403C: 1}
        self.rom.read_reg.side_effect = self.regs.__getitem__
        self.loader = Mock(return_value=self.rom)
        self.esptool = SimpleNamespace(__version__="5.1.2")
        enter(patch.dict(sys.modules, {
            "esptool": self.esptool,
            "esptool.targets.esp32s3": SimpleNamespace(ESP32S3ROM=self.loader),
            "serial": SimpleNamespace(Serial=self.serial),
        }))

    def test_only_requests_watchdog_when_confirmed(self):
        queries = [call.sync(), call.get_security_info(), call.uses_usb_jtag_serial(),
                   call.read_mac(), call.read_reg(0x60004038), call.read_reg(0x6000812C),
                   call.read_reg(0x6000403C)]
        tool.main(ARGS)
        self.serial.assert_called_once_with(PORT, 115200, timeout=1, exclusive=True)
        self.loader.assert_called_once_with(self.link)
        self.assertEqual(self.rom.mock_calls, queries)
        self.rom.reset_mock()
        tool.main(ARGS + RESET)
        self.assertEqual(self.rom.mock_calls, queries + [call.watchdog_reset()])

    def refuse(self, args):
        with self.assertRaises(SystemExit) as raised:
            tool.main(args)
        self.assertNotEqual(raised.exception.code, 0)
        self.rom.watchdog_reset.assert_not_called()

    def test_requires_exact_port_and_confirmation(self):
        for argv in ([], ARGS[:2], ARGS[2:], ["--port", "socket://localhost:1"] + ARGS[2:],
                     ARGS[:-1] + ["89:ab"], ARGS + RESET[:1], ARGS + RESET[1:],
                     ARGS + RESET[:-1] + ["02:23:45:67:88:AB"], ARGS + ["--watch"]):
            with self.subTest(argv=argv):
                self.refuse(argv)
        self.serial.assert_not_called()

    def test_missing_busy_or_unverified_usb_never_opens(self):
        for name, value in (("idVendor", "9999"), ("idProduct", "9999"), ("serial", "1234"),
                            ("serial", "02:23:45:67:88:AB"), ("dev", "166:1")):
            with self.subTest(name=name):
                item = self.usb / name
                old = item.read_text()
                item.write_text(value)
                self.refuse(ARGS + RESET)
                item.write_text(old)
        (self.fd / "3").symlink_to(PORT)
        self.refuse(ARGS + RESET)
        (self.fd / "3").unlink()
        (self.usb / "serial").unlink()
        self.refuse(ARGS + RESET)
        self.serial.assert_not_called()

    def test_port_replaced_between_check_and_open(self):
        def replace_device():
            (self.usb / "devnum").write_text("3")
            return 4

        self.link.fileno.side_effect = replace_device
        self.refuse(ARGS + RESET)
        self.loader.assert_not_called()

    def test_refuses_bad_chip_transport_mac_or_boot_state(self):
        for key, value in ((0x60004038, 8), (0x6000812C, 1), (0x6000403C, 0)):
            with patch.dict(self.regs, {key: value}):
                self.refuse(ARGS + RESET)
        for obj, name, value in (
            (self.rom, "sync_stub_detected", True),
            (self.rom.get_security_info, "return_value", {"chip_id": 5}),
            (self.rom.get_security_info, "return_value",
             {"chip_id": 9, "parsed_flags": {"SECURE_DOWNLOAD_ENABLE": True}}),
            (self.rom.sync, "side_effect", RuntimeError("no reply")),
            (self.rom.read_mac, "return_value", (2, 0, 0, 0, 0, 1)),
            (self.rom.uses_usb_jtag_serial, "return_value", False),
            (self.esptool, "__version__", "4.8.1"),
        ):
            with self.subTest(name=name, value=value):
                original = getattr(obj, name)
                setattr(obj, name, value)
                try:
                    self.refuse(ARGS + RESET)
                finally:
                    setattr(obj, name, original)


if __name__ == "__main__":
    unittest.main()
