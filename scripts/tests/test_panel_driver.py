"""Verify where the callbacks actually run inside the pinned X driver."""

from pathlib import Path
import runpy
import unittest


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / ".pio/libdeps/TRMNL_X_local_verified/FastEPD/src/FastEPD.inl"
instrument = runpy.run_path(str(ROOT / "scripts/extra/panel_timeout.py"))["instrument"]


@unittest.skipUnless(SOURCE.is_file(), "install the verified X dependencies first")
class PanelDriverTests(unittest.TestCase):
    def setUp(self):
        self.src = SOURCE.read_bytes()
        self.driver = instrument(self.src).decode()
        self.power = self.driver.split("int EPDiyV7EinkPower(void *pBBEP, int bOn)\n{")[1].split(
            "} /* EPDiyV7EinkPower() */")[0]

    def test_setup_cannot_drive_reset_latches_or_status_pins(self):
        setup = self.driver.split("int EPDiyV7IOInit(void *pBBEP)\n{")[1].split("return BBEP_SUCCESS;")[0]
        self.assertIn("trmnlPanelInitPins(ioRegs[3], ioRegs[7])", setup)
        self.assertNotIn("bbepPCA9535PinMode", setup)
        self.assertNotIn("bbepPCA9535DigitalWrite", setup)
        self.assertEqual(self.driver.count("if (pin >= 8 && !trmnlPanelPinsReady) return;"), 2)

    def test_checks_and_discharge_bracket_physical_transitions(self):
        markers = ["if (bOn == pState->pwr_on)", "!trmnlPanelPinsReady || !trmnlPanelPrepare()",
                   "ioSPV, 1", "13, 1", "!trmnlPanelStandby()", "11, 1", "12, 1",
                   "!trmnlPanelReadyPin()", "trmnlPanelTimeout(false)", "ucTemp[1] = 0x3f",
                   "!trmnlPanelReadyRegister()", "trmnlPanelTimeout(true)", "11, 0", "12, 0",
                   "9, 0", "trmnlPanelDischarge();", "13, 0", "trmnlPanelAsleep();", "pState->pwr_on = 0;"]
        offsets = [self.power.index(marker) for marker in markers]
        self.assertEqual(sorted(offsets), offsets)
        self.assertNotIn("bbepPCA9535DigitalRead(14)", self.power)
        self.assertNotIn("u8Value", self.power)
        self.assertEqual(self.power.count("return BBEP_ERROR_TIMED_OUT;"), 2)

    def test_unsupported_driver_revision_refused(self):
        with self.assertRaises(ValueError):
            instrument(self.src + b"\n")
