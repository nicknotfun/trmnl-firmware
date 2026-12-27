#pragma once

#include <stdint.h>

// Read-only BQ27427 diagnostics. The caller owns the bus and samples at most
// twice per second. read16 handles the 66 us bus-free interval, returning an
// unsigned little-endian word or -1 on a failed/short transfer (TI SLUSEB5B).
struct XSupplySample {
  int millivolts = 0;
  int milliamps = 0; // AverageCurrent, positive when charging
  bool valid = false;

  template <class Bus> bool read(Bus &bus) {
    *this = XSupplySample{};
    const int voltage = bus.read16(0x55, 0x04);
    if (voltage < 2450 || voltage > 4500) return false; // BAT measurement range

    const int word = bus.read16(0x55, 0x10);
    if (word < 0 || word > 0xffff) return false;
    // Decode after checking the transaction. 0xffff means -1 mA.
    const int current = word >= 0x8000 ? word - 0x10000 : word;
    if (current < -4500 || current > 4500) return false; // beyond even the gauge's peak rating

    millivolts = voltage;
    milliamps = current;
    valid = true;
    return true;
  }
};
