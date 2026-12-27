#pragma once

#include <stdint.h>

// Keep this zero-initialized in RTC memory across deep sleeps. The clock
// is the RTC microsecond counter, independent of Wi-Fi and wall time.
struct PanelCooldown {
  uint64_t dueUs;
  uint64_t startedUs;

  bool active() const { return dueUs != 0; }

  bool allowLong(uint64_t nowUs) const {
    // A restarted clock must not strand the panel behind an old deadline.
    return !active() || nowUs < startedUs || nowUs >= dueUs;
  }

  // Call only after the cold retry timed out. Intervening probes, taps
  // and power-source changes cannot move an existing deadline.
  void recordTimeout(uint64_t nowUs, bool usb) {
    if (!allowLong(nowUs)) return;
    const uint64_t waitUs = (usb ? 1ULL : 6ULL) * 3600 * 1000000;
    startedUs = nowUs;
    dueUs = nowUs > UINT64_MAX - waitUs ? UINT64_MAX : nowUs + waitUs;
  }

  // An elapsed deadline permits another attempt. Only a draw clears the fault.
  void recovered() {
    dueUs = 0;
    startedUs = 0;
  }
};
