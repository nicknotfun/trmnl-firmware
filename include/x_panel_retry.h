#pragma once

#include <stdint.h>

// A TCA9535 direction bit of one means input. Only the upper bank drives
// panel power. Bit 2 belongs to the battery gauge and must be preserved.
struct XPanelRetry {
  static constexpr uint8_t expander = 0x20;
  static constexpr uint8_t supply = 0x68;
  static constexpr uint8_t controls = 0x3b; // OE, GMOD, PWRUP, VCOM_CTRL, WAKEUP
  static constexpr uint8_t inputs = 0xc0;   // PWRGOOD and nINT
  int direction = -1, outputs = -1, pins = -1, good = -1, int1 = -1, int2 = -1;
  const char *stage = "bus";
  bool repaired = false;

  template <class Bus> bool prepare(Bus &bus) {
    direction = bus.read(expander, 7);
    outputs = bus.read(expander, 3);
    if (direction < 0 || outputs < 0) return false;
    stage = "controls";
    if ((outputs & controls) || (direction & controls)) return false;
    if ((direction & inputs) != inputs) {
      // A missed direction write during initialization can leave PWRGOOD
      // driven low. Only release the two inputs, with all controls off.
      stage = "direction";
      bus.releaseInputs();
      if (bus.read(expander, 7) != (direction | inputs) || bus.read(expander, 3) != outputs) return false;
      repaired = true;
    }
    stage = "ready";
    return true;
  }

  // Only called on a terminal timeout, with USB attached and the touch
  // controller excluded. INT1/2 clear on read. Never use them to allow a draw.
  template <class Bus> void snapshot(Bus &bus, bool registerWait) {
    stage = registerWait ? "register" : "pin";
    pins = bus.read(expander, 1);
    good = bus.read(supply, 0x0f);
    if (good >= 0) {
      int1 = bus.read(supply, 7);
      int2 = bus.read(supply, 8);
    }
  }
};
