#pragma once

#include <stdint.h>

// TCA9535 port 1 on TRMNL X. A set direction bit means input. FastEPD
// subsequently writes the whole port from its two shadow bytes.
struct XPanelPins {
  static constexpr uint8_t address = 0x20;
  static constexpr uint8_t levels = 1, outputs = 3, polarity = 5, config = 7;
  static constexpr uint8_t panel = 0x3b, wakeup = 0x20, gauge = 0x04, status = 0xc0;

  template <class Bus> static bool initialize(Bus &bus, uint8_t &latch, uint8_t &direction) {
    // Never leave a cached panel-on value or enable an unverified output
    // if init aborts and another expander user later writes the port.
    latch = 0;
    direction = 0xff;
    const int oldDirection = bus.read(address, config);
    const int oldLatch = bus.read(address, outputs);
    if (byteValid(oldDirection)) direction = oldDirection | status;
    if (byteValid(oldLatch)) latch = oldLatch & gauge;
    if (!byteValid(oldDirection) || !byteValid(oldLatch) || bus.read(address, polarity) != 0) return false;

    // A reset latch can read FF even though all pins are inputs. Only
    // retain WAKEUP if it was actually being driven high before the reset.
    const uint8_t driven = panel & ~oldDirection;
    if (driven & oldLatch & wakeup) {
      const int pins = bus.read(address, levels);
      if (!byteValid(pins) || !(pins & wakeup)) return false;
      const uint8_t held = latch | wakeup;
      if (!bus.writeExpander(outputs, held) || !matches(bus, held, oldDirection)) return false;
      // Default down strobes take 81 ms, followed by 100 ms discharge.
      bus.waitMs(200);
    }

    // Preload LOW before changing direction. Inputs may float, so check
    // their actual levels only after they become outputs.
    if (!bus.writeExpander(outputs, latch) || !matches(bus, latch, oldDirection)) return false;
    const uint8_t target = status | (oldDirection & gauge);
    if (oldDirection != target && !bus.writeExpander(config, target)) return false;
    if (!matches(bus, latch, target)) return false;
    direction = target;
    return true;
  }

private:
  static bool byteValid(int value) { return value >= 0 && value <= 0xff; }

  template <class Bus> static bool matches(Bus &bus, uint8_t latch, uint8_t direction) {
    if (bus.read(address, outputs) != latch || bus.read(address, config) != direction) return false;
    const int pins = bus.read(address, levels);
    return byteValid(pins) && ((pins ^ latch) & panel & ~direction) == 0;
  }
};
