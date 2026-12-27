#pragma once

#include <stdint.h>
#include <x_supply_sample.h>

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
  bool monitor = false, spaced = false;
  int revision = -1, standby = -1, order = -1, spacing = -1, down = -1, downDelay = -1, active = -1;
  int standbyPins = -1, modem = -1, portDir = -1, polarity = -1, wifi = -1;
  int pg[5] = {-1, -1, -1, -1, -1};
  unsigned samples = 0;
  uint32_t startedMs = 0;
  XSupplySample before, loaded;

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

  // Called only on the cold retry, once WAKEUP is high but before PWRUP.
  // TPS65185 datasheet sections 8.4 and 8.6.11. Leave sequence order,
  // VCOM, voltage, down delays and nonvolatile storage untouched.
  template <class Bus> bool enterStandby(Bus &bus) {
    stage = "standby";
    standbyPins = bus.read(expander, 1);
    polarity = bus.read(expander, 5);
    if (standbyPins < 0 || (standbyPins & controls) != 0x23 || polarity != 0) return false;
    revision = bus.read(supply, 0x10);
    standby = bus.read(supply, 1);
    order = bus.read(supply, 9);
    spacing = bus.read(supply, 10);
    down = bus.read(supply, 11);
    downDelay = bus.read(supply, 12);
    const bool known = revision == 0x45 || revision == 0x55 || revision == 0x65 || revision == 0x66;
    if (known && standby == 0 && order == 0xe4 && spacing == 0x55 && down == 0x1e && downDelay == 0xe0 &&
        bus.read(supply, 0x0f) == 0) {
      // Spread the four inrush events from 6 to 12 ms apart for this
      // attempt only. SLEEP resets the volatile UPSEQ1 register.
      stage = "spacing";
      if (!bus.extendSpacing() || bus.read(supply, 10) != 0xff) return false;
      spaced = true;
    }
    stage = "startup";
    return true;
  }

  template <class Bus> void sample(Bus &bus, uint32_t elapsed) {
    static constexpr uint32_t times[] = {0, 22, 60, 180, 1200};
    if (!monitor || samples >= 5 || elapsed < times[samples]) return;
    pg[samples++] = bus.read(supply, 0x0f);
    if (samples == 4) active = bus.read(supply, 1);
    if (samples == 5) loaded.read(bus);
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
