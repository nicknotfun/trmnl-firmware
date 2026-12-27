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
  bool cold = false, guarded = false, retained = false, requestAllowed = false, passive = false;
  int standbyGood = -1;
  int revision = -1, standby = -1, order = -1, spacing = -1, down = -1, downDelay = -1, active = -1;
  int standbyPins = -1, modem = -1, portDir = -1, polarity = -1, wifi = -1;
  int pg[5] = {-1, -1, -1, -1, -1};
  unsigned samples = 0;
  uint32_t startedMs = 0;
  XSupplySample before, loaded;

  static bool known(int id) { return id == 0x45 || id == 0x55 || id == 0x65 || id == 0x66; }
  static bool idle(int enabled, int pg) { return (enabled == 0 || enabled == 0x20) && pg == 0; }

  // BQ25616 PG is active low on P0_0. An uncertain power source must
  // not shorten the battery cooldown.
  template <class Bus> static bool externalPower(Bus &bus) {
    const int dir = bus.read(expander, 6);
    if (dir < 0 || !(dir & 1) || bus.read(expander, 4) != 0) return false;
    const int state = bus.read(expander, 0);
    return state >= 0 && !(state & 1);
  }

  // TCA9535 output latches alone cannot confirm the level at the pins.
  template <class Bus> static bool controlsMatch(Bus &bus, int expected) {
    const int config = bus.read(expander, 7);
    const int latch = bus.read(expander, 3);
    const int level = bus.read(expander, 1);
    // PWR_GOOD is open drain. Its pullup can read HIGH while the supply
    // is asleep. It is meaningful only after WAKEUP is asserted.
    const int mask = expected == 0 ? controls : controls | 0x40;
    return config >= 0 && (config & (controls | inputs)) == inputs && latch >= 0 && (latch & controls) == expected &&
           level >= 0 && (level & mask) == expected && bus.read(expander, 5) == 0;
  }

  // FastEPD's unchecked byte read can leave its destination undefined
  // on a NACK. Neither an error nor a high pin in sleep means power-good.
  template <class Bus> static bool readyPin(Bus &bus) {
    const int pins = bus.read(expander, 1);
    return pins >= 0 && (pins & (controls | 0x40)) == (controls | 0x40);
  }

  template <class Bus> static bool readyRegister(Bus &bus) {
    const int pg = bus.read(supply, 0x0f);
    return pg >= 0 && (pg & 0xfa) == 0xfa;
  }

  struct Shutdown {
    int enabled = -1, pg = -1, requested = -1, finalEnable = -1, finalGood = -1;
    int asleepPins = -1, probe = -1, sleepEnable = -1, sleepGood = -1;

    // A completed transfer has its own quiet interval and readback.
    // Default down strobes take 81 ms plus up to 100 ms for discharge.
    // Never issue a supply command in the successful draw path.
    template <class Bus> bool settle(Bus &bus) {
      bus.waitMs(200);
      if (!controlsMatch(bus, 0x20)) return false;
      finalEnable = bus.read(supply, 1);
      finalGood = bus.read(supply, 0x0f);
      return idle(finalEnable, finalGood);
    }

    // On startup failure, after the driver's falling PWRUP edge.
    // Keep WAKEUP high through the normal discharge. If a sequencer
    // stalled, request the documented global standby transition once.
    template <class Bus> void discharge(Bus &bus, bool allowRequest) {
      if (requested >= 0) return;
      bus.waitMs(260);
      if (!controlsMatch(bus, 0x20) || !known(bus.read(supply, 0x10))) return;
      enabled = finalEnable = bus.read(supply, 1);
      pg = finalGood = bus.read(supply, 0x0f);
      if (!allowRequest || idle(enabled, pg) || pg < 0 || enabled <= 0 || (enabled & 0xc0)) return;
      // TPS65185 §8.3.1 and §8.6.2. Don't replay a stale ENABLE or
      // change individual rail enables, even if a transaction failed.
      if (!controlsMatch(bus, 0x20) || bus.read(supply, 1) != enabled) return;
      requested = bus.requestStandby(static_cast<uint8_t>(enabled));
      bus.waitMs(260);
      finalEnable = bus.read(supply, 1);
      finalGood = bus.read(supply, 0x0f);
    }

    // An address ACK with WAKEUP low is unexpected. A NACK alone
    // never authorizes a retry. Check ENABLE and PG again on wake.
    template <class Bus> void observeSleep(Bus &bus) {
      probe = sleepEnable = sleepGood = -1;
      asleepPins = bus.read(expander, 1);
      if (asleepPins < 0 || (asleepPins & controls) || !controlsMatch(bus, 0)) return;
      probe = bus.probeSupply();
      if (probe == 0 && known(bus.read(supply, 0x10))) {
        sleepEnable = bus.read(supply, 1);
        sleepGood = bus.read(supply, 0x0f);
      }
    }
  };
  Shutdown initial, off;

  // Merely opening a USB serial connection must not change how a
  // healthy panel starts. Only a confirmed stalled supply, a previous
  // incomplete shutdown or a cold retry requires extra checks.
  template <class Bus> bool prepareStart(Bus &bus, bool previousFault) {
    guarded = cold || previousFault;
    if (!guarded && monitor) {
      initial.observeSleep(bus);
      guarded = initial.sleepEnable >= 0 && initial.sleepGood >= 0 && !idle(initial.sleepEnable, initial.sleepGood);
    }
    return !guarded || beforeWake(bus);
  }

  // Don't pulse any panel controls when the regulator is still busy
  // shutting down. A reset processor can encounter the same condition.
  template <class Bus> bool beforeWake(Bus &bus) {
    if (!prepare(bus)) return false;
    initial.observeSleep(bus);
    const int enabled = initial.sleepEnable;
    const int pgBefore = initial.sleepGood;
    if (initial.probe < 0) return false;
    if (initial.probe != 0) return initial.probe == 2; // address NACK in SLEEP
    if (enabled < 0 || pgBefore < 0) return false;
    if (idle(enabled, pgBefore) || (requestAllowed && !(enabled & 0xc0))) return true;
    retained = passive = true;
    stage = "pending";
    return false;
  }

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

  // Called on a guarded start, once WAKEUP is high but before PWRUP.
  // TPS65185 datasheet sections 8.4 and 8.6.11. Leave sequence order,
  // VCOM, voltage, down delays and nonvolatile storage untouched.
  template <class Bus> bool enterStandby(Bus &bus, bool allowSpacing = true) {
    stage = "standby";
    standby = bus.read(supply, 1);
    standbyGood = bus.read(supply, 0x0f);
    standbyPins = bus.read(expander, 1);
    polarity = bus.read(expander, 5);
    if (standbyPins < 0 || (standbyPins & controls) != 0x23 || polarity != 0 || !controlsMatch(bus, 0x23)) return false;
    revision = bus.read(supply, 0x10);
    if (revision < 0 || standby < 0 || standbyGood < 0) return false;
    if (!idle(standby, standbyGood)) {
      retained = true;
      stage = "retained";
      return false;
    }
    if (!allowSpacing) return true;
    order = bus.read(supply, 9);
    spacing = bus.read(supply, 10);
    down = bus.read(supply, 11);
    downDelay = bus.read(supply, 12);
    if (bus.read(supply, 1) != standby || bus.read(supply, 0x0f) != 0 || !controlsMatch(bus, 0x23)) return false;
    if (known(revision) && standby == 0 && order == 0xe4 && spacing == 0x55 && down == 0x1e && downDelay == 0xe0) {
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
