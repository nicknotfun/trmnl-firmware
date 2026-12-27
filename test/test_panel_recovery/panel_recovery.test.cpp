#include <initializer_list>
#include <panel_recovery.h>
#include <unity.h>
#include <vector>
#include <x_panel_retry.h>

using PartialRefresh::Action;
using Power = PanelRecovery::Power;

struct Attempt {
  Power result;
  uint32_t ms;
};

struct FakePanel {
  explicit FakePanel(std::initializer_list<Attempt> steps) : attempts(steps) {}
  std::vector<Attempt> attempts;
  std::vector<uint32_t> limits;
  std::vector<Action> transfers;
  uint32_t clock = 0;
  unsigned shutdowns = 0;
  unsigned discharges = 0;
  bool offOk = true;
  bool transferOk = true;

  uint32_t now() const { return clock; }
  Power powerOn(uint32_t timeout) {
    const auto i = limits.size();
    limits.push_back(timeout);
    if (i >= attempts.size()) return Power::Error;
    clock += attempts[i].ms;
    return attempts[i].result;
  }
  bool powerOff() {
    ++shutdowns;
    return offOk;
  }
  void wait(uint32_t ms) {
    TEST_ASSERT_EQUAL_UINT32(1, shutdowns);
    TEST_ASSERT_EQUAL_UINT32(2000, ms);
    ++discharges;
    clock += ms;
  }
  bool update(Action action) {
    transfers.push_back(action);
    return transferOk;
  }
};

void test_skip_touches_no_hardware_and_a_healthy_partial_stays_partial() {
  FakePanel panel{{Power::Ready, 33}};
  PanelRecovery wake;
  auto action = Action::Skip;
  TEST_ASSERT_TRUE(wake.present(panel, action));
  TEST_ASSERT_TRUE(panel.limits.empty());
  TEST_ASSERT_TRUE(panel.transfers.empty());
  TEST_ASSERT_EQUAL_UINT32(0, wake.lastAttemptMs());

  action = Action::Partial;
  TEST_ASSERT_TRUE(wake.present(panel, action));
  TEST_ASSERT_FALSE(wake.failed());
  TEST_ASSERT_EQUAL_UINT32(33, wake.lastAttemptMs());
  TEST_ASSERT_EQUAL_UINT32(1, panel.limits.size());
  TEST_ASSERT_EQUAL_UINT32(2000, panel.limits[0]);
  TEST_ASSERT_EQUAL_UINT32(0, panel.shutdowns);
  TEST_ASSERT_EQUAL_UINT32(1, panel.transfers.size());
  TEST_ASSERT_TRUE(panel.transfers[0] == Action::Partial);
}

void test_slow_panel_recovers_with_one_clean_full_refresh_even_across_clock_wrap() {
  FakePanel panel{{Power::Timeout, 2000}, {Power::Ready, 54000}};
  panel.clock = UINT32_MAX - 1000;
  PanelRecovery wake;
  auto action = Action::Partial;
  TEST_ASSERT_TRUE(wake.present(panel, action));
  TEST_ASSERT_FALSE(wake.failed());
  TEST_ASSERT_EQUAL_UINT32(1, panel.discharges);
  TEST_ASSERT_EQUAL_UINT32(2, panel.limits.size());
  TEST_ASSERT_EQUAL_UINT32(60000, panel.limits[1]);
  TEST_ASSERT_EQUAL_UINT32(58000, wake.lastAttemptMs());
  TEST_ASSERT_EQUAL_UINT32(1, panel.transfers.size());
  TEST_ASSERT_TRUE(panel.transfers[0] == Action::Clean);
  PartialRefresh::History history{1, 1, true};
  history.commit(action, 2);
  TEST_ASSERT_EQUAL_UINT8(0, history.partials);
}

void test_two_timeouts_block_images_cached_skips_and_status_until_next_wake() {
  FakePanel panel{{Power::Timeout, 2000}, {Power::Timeout, 60000}, {Power::Ready, 33}};
  PanelRecovery wake;
  auto logo = Action::Full;
  TEST_ASSERT_FALSE(wake.present(panel, logo));
  TEST_ASSERT_TRUE(wake.failed());
  TEST_ASSERT_TRUE(wake.failure() == PanelRecovery::Fault::Timeout);
  for (auto action : {Action::Clean, Action::Skip, Action::Partial, Action::Full})
    TEST_ASSERT_FALSE(wake.present(panel, action));
  TEST_ASSERT_EQUAL_UINT32(64000, wake.lastAttemptMs());
  TEST_ASSERT_EQUAL_UINT32(1, panel.discharges);
  TEST_ASSERT_EQUAL_UINT32(2, panel.shutdowns);
  TEST_ASSERT_EQUAL_UINT32(2, panel.limits.size());
  TEST_ASSERT_TRUE(panel.transfers.empty());
  PanelRecovery nextWake;
  TEST_ASSERT_TRUE(nextWake.present(panel, logo));
  TEST_ASSERT_EQUAL_UINT32(33, nextWake.lastAttemptMs());
}

void test_only_timeouts_with_a_successful_shutdown_allow_another_start() {
  for (auto failure : {Power::Error, Power::Timeout}) {
    FakePanel panel{{failure, 2000}};
    panel.offOk = failure != Power::Timeout;
    PanelRecovery wake;
    auto action = Action::Clean;
    TEST_ASSERT_FALSE(wake.present(panel, action));
    TEST_ASSERT_TRUE(wake.failed());
    TEST_ASSERT_EQUAL_UINT32(1, panel.limits.size());
    TEST_ASSERT_EQUAL_UINT32(0, panel.discharges);
    TEST_ASSERT_TRUE(panel.transfers.empty());
  }
}

void test_no_retry_after_pixel_transfer_error() {
  FakePanel panel{{Power::Ready, 20}};
  panel.transferOk = false;
  PanelRecovery wake;
  auto action = Action::Partial;
  TEST_ASSERT_FALSE(wake.present(panel, action));
  TEST_ASSERT_TRUE(wake.failed());
  TEST_ASSERT_TRUE(wake.failure() == PanelRecovery::Fault::Transfer);
  TEST_ASSERT_FALSE(wake.present(panel, action));
  TEST_ASSERT_EQUAL_UINT32(1, panel.shutdowns);
  TEST_ASSERT_EQUAL_UINT32(1, panel.limits.size());
  TEST_ASSERT_EQUAL_UINT32(1, panel.transfers.size());
}

void test_later_draw_has_only_a_short_trial_after_recovery() {
  FakePanel panel{{Power::Timeout, 2000}, {Power::Ready, 33}, {Power::Timeout, 2000}};
  PanelRecovery wake;
  auto action = Action::Full;
  TEST_ASSERT_TRUE(wake.present(panel, action));
  panel.clock += 30000; // alternate view
  TEST_ASSERT_FALSE(wake.present(panel, action));
  TEST_ASSERT_TRUE(wake.failed());
  TEST_ASSERT_EQUAL_UINT32(3, panel.limits.size());
  TEST_ASSERT_EQUAL_UINT32(2000, panel.limits[2]);
  TEST_ASSERT_EQUAL_UINT32(1, panel.discharges);
  TEST_ASSERT_EQUAL_UINT32(1, panel.transfers.size());
}

void test_server_may_shorten_but_never_extend_the_factory_timeout() {
  for (uint32_t timeout : {750U, 4000U, UINT32_MAX}) {
    FakePanel panel{{Power::Timeout, 750}, {Power::Ready, 10}};
    PanelRecovery wake;
    auto action = Action::Full;
    TEST_ASSERT_TRUE(wake.present(panel, action, timeout));
    TEST_ASSERT_EQUAL_UINT32(2, panel.limits.size());
    TEST_ASSERT_EQUAL_UINT32(timeout < 2000 ? timeout : 2000, panel.limits[0]);
    TEST_ASSERT_EQUAL_UINT32(timeout < 60000 ? timeout : 60000, panel.limits[1]);
  }
}

void test_two_slow_power_good_phases_cannot_start_another_long_wait() {
  // The pin and the register each have a separate timeout inside FastEPD.
  for (uint32_t elapsed : {65000U, 119000U}) {
    FakePanel panel{{Power::Timeout, 2000}, {Power::Ready, elapsed}, {Power::Timeout, 500}};
    PanelRecovery wake;
    auto action = Action::Full;
    TEST_ASSERT_TRUE(wake.present(panel, action));
    TEST_ASSERT_FALSE(wake.present(panel, action));
    TEST_ASSERT_TRUE(wake.failed());
    TEST_ASSERT_EQUAL_UINT32(elapsed == 65000 ? 3 : 2, panel.limits.size());
    if (elapsed == 65000)
      TEST_ASSERT_EQUAL_UINT32(500, panel.limits[2]);
    else
      TEST_ASSERT_TRUE(wake.failure() == PanelRecovery::Fault::Budget);
    TEST_ASSERT_EQUAL_UINT32(1, panel.transfers.size());
  }
}

void test_late_wifi_join_reserves_two_driver_waits_and_safe_shutdown() {
  TEST_ASSERT_EQUAL_UINT32(60000, PanelRecovery::allowedWait(60000, 9000, true));
  TEST_ASSERT_EQUAL_UINT32(50000, PanelRecovery::allowedWait(60000, 35000, true));
  TEST_ASSERT_EQUAL_UINT32(2000, PanelRecovery::allowedWait(2000, 35000, true));
  TEST_ASSERT_EQUAL_UINT32(0, PanelRecovery::allowedWait(60000, 135000, true));
  TEST_ASSERT_EQUAL_UINT32(30000, PanelRecovery::allowedWait(60000, 135000, false));
  TEST_ASSERT_EQUAL_UINT32(0, PanelRecovery::allowedWait(60000, UINT32_MAX, false));
  FakePanel panel{{Power::Timeout, 2000}, {Power::Budget, 0}};
  PanelRecovery wake;
  auto action = Action::Clean;
  TEST_ASSERT_FALSE(wake.present(panel, action));
  TEST_ASSERT_TRUE(wake.failure() == PanelRecovery::Fault::Budget);
  TEST_ASSERT_TRUE(panel.transfers.empty());
}

struct FakeBus {
  int direction = 0xc4;
  int outputs = 4;
  bool ignored = false;
  unsigned writes = 0;
  unsigned faultsRead = 0;
  int powerGood = 0xa2;
  void releaseInputs() {
    ++writes;
    if (!ignored) direction |= 0xc0;
  }
  int read(uint8_t addr, uint8_t reg) {
    if (addr == 0x20) return reg == 7 ? direction : reg == 3 ? outputs : 0x3f;
    if (addr != 0x68) return -1;
    if (reg == 0x0f) return powerGood;
    ++faultsRead;
    return reg == 7 ? 0 : 8;
  }
};

void test_expander_preserves_battery_pin_and_repairs_missing_inputs_only() {
  for (int battery : {0, 4}) {
    for (int inputs : {0, 0x40, 0x80, 0xc0}) {
      FakeBus bus;
      bus.direction = inputs | battery;
      XPanelRetry check;
      TEST_ASSERT_TRUE(check.prepare(bus));
      TEST_ASSERT_EQUAL_INT(0xc0 | battery, bus.direction);
      TEST_ASSERT_EQUAL_UINT32(inputs == 0xc0 ? 0 : 1, bus.writes);
      TEST_ASSERT_EQUAL(inputs != 0xc0, check.repaired);
      TEST_ASSERT_EQUAL_UINT32(0, bus.faultsRead);
    }
  }
}

void test_no_retry_with_an_unreadable_expander_or_unsafe_controls() {
  for (int bad : {-1, 1, 2, 8, 16, 32}) {
    FakeBus bus;
    XPanelRetry check;
    bus.direction = bad;
    TEST_ASSERT_FALSE(check.prepare(bus));
    bus.direction = 0;
    bus.outputs = bad;
    TEST_ASSERT_FALSE(check.prepare(bus));
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  }
  FakeBus bus;
  bus.direction = 0;
  bus.ignored = true;
  XPanelRetry check;
  TEST_ASSERT_FALSE(check.prepare(bus));
  TEST_ASSERT_FALSE(check.repaired);
}

void test_timeout_snapshot_distinguishes_rail_fault_and_missing_pmic() {
  FakeBus bus;
  XPanelRetry pin, reg;
  pin.snapshot(bus, false);
  TEST_ASSERT_EQUAL_STRING("pin", pin.stage);
  TEST_ASSERT_EQUAL_INT(0x3f, pin.pins);
  TEST_ASSERT_EQUAL_INT(0xa2, pin.good);
  TEST_ASSERT_EQUAL_INT(0, pin.int1);
  TEST_ASSERT_EQUAL_INT(8, pin.int2);
  bus.powerGood = -1;
  reg.snapshot(bus, true);
  TEST_ASSERT_EQUAL_STRING("register", reg.stage);
  TEST_ASSERT_EQUAL_INT(-1, reg.good);
  TEST_ASSERT_EQUAL_INT(-1, reg.int1);
  TEST_ASSERT_EQUAL_UINT32(2, bus.faultsRead);
  TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
}

struct StartBus {
  int standbyPins = 0x23;
  int latch = 0x23, direction = 0xc0, polarity = 0;
  int lowPins = 0xfe, lowDirection = 1, lowPolarity = 0;
  int revision = 0x65;
  int enabled = 0;
  int pg = 0;
  int sequence = 0xe4;
  int delay = 0x55;
  bool ignore = false;
  unsigned writes = 0, reads = 0;
  int secondEnable = -2, secondLatch = -2;
  int requestResult = 0, probeResult = 2, requestedEnable = -1;
  unsigned enableReads = 0, latchReads = 0, waits = 0, probes = 0, supplyReads = 0;
  uint32_t expectedWaitMs = 260;
  void releaseInputs() {
    ++writes;
    if (!ignore) direction |= 0xc0;
  }
  void waitMs(uint32_t ms) {
    TEST_ASSERT_EQUAL_UINT32(expectedWaitMs, ms);
    ++waits;
  }
  int probeSupply() {
    ++probes;
    return probeResult;
  }
  int requestStandby(uint8_t value) {
    TEST_ASSERT_EQUAL_UINT32(1, waits);
    TEST_ASSERT_EQUAL_UINT32(0, writes);
    ++writes;
    requestedEnable = value;
    if (!ignore && requestResult == 0) {
      enabled = 0x20;
      pg = 0;
    }
    return requestResult;
  }
  bool extendSpacing() {
    ++writes;
    if (!ignore) delay = 0xff;
    return true;
  }
  int read(uint8_t addr, uint8_t reg) {
    ++reads;
    if (addr == 0x20) {
      if (reg == 0) return lowPins;
      if (reg == 1) return standbyPins;
      if (reg == 3) return ++latchReads == 2 && secondLatch != -2 ? secondLatch : latch;
      if (reg == 4) return lowPolarity;
      if (reg == 5) return polarity;
      if (reg == 6) return lowDirection;
      if (reg == 7) return direction;
      return -1;
    }
    if (addr != 0x68) return -1;
    ++supplyReads;
    switch (reg) {
    case 1:
      return ++enableReads == 2 && secondEnable != -2 ? secondEnable : enabled;
    case 9:
      return sequence;
    case 10:
      return delay;
    case 11:
      return 0x1e;
    case 12:
      return 0xe0;
    case 15:
      return pg;
    case 16:
      return revision;
    default:
      return -1;
    }
  }
  int read16(uint8_t, uint8_t) { return -1; }
};

void test_standby_only_spaces_known_idle_factory_sequences() {
  StartBus bus;
  XPanelRetry check;
  TEST_ASSERT_TRUE(check.enterStandby(bus));
  TEST_ASSERT_TRUE(check.spaced);
  TEST_ASSERT_EQUAL_INT(0xff, bus.delay);
  TEST_ASSERT_EQUAL_UINT32(1, bus.writes);
  for (int i = 0; i < 4; ++i) {
    StartBus other;
    if (i == 0) other.enabled = 0x20;
    if (i == 1) other.revision = 0x77;
    if (i == 2) other.sequence = 0xe1;
    if (i == 3) other.delay = 0;
    XPanelRetry retry;
    TEST_ASSERT_TRUE(retry.enterStandby(other));
    TEST_ASSERT_FALSE(retry.spaced);
    TEST_ASSERT_EQUAL_UINT32(0, other.writes);
  }
  StartBus bad;
  bad.ignore = true;
  XPanelRetry failed;
  TEST_ASSERT_FALSE(failed.enterStandby(bad));
  TEST_ASSERT_FALSE(failed.spaced);
  for (int change : {-1, 0x23}) {
    StartBus changing;
    changing.secondEnable = change;
    XPanelRetry guard;
    TEST_ASSERT_FALSE(guard.enterStandby(changing));
    TEST_ASSERT_EQUAL_UINT32(0, changing.writes);
  }
}

void test_guarded_start_rejects_retained_rails_and_unverified_controls_even_without_spacing() {
  for (bool spacing : {true, false}) {
    for (int i = 0; i < 11; ++i) {
      StartBus bus;
      if (i == 0) bus.enabled = 0x23;
      if (i == 1) bus.pg = 0xaa;
      if (i == 2) bus.enabled = -1;
      if (i == 3) bus.pg = -1;
      if (i == 4) bus.revision = -1;
      if (i == 5) bus.standbyPins |= 8;
      if (i == 6) bus.standbyPins |= 0x40;
      if (i == 7) bus.latch = 0x20;
      if (i == 8) bus.direction = 0x80;
      if (i == 9) bus.polarity = 1;
      if (i == 10) bus.latch = -1;
      XPanelRetry retry;
      TEST_ASSERT_FALSE(retry.enterStandby(bus, spacing));
      TEST_ASSERT_EQUAL(i < 2, retry.retained);
      TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
    }
  }
}

void test_stalled_shutdown_requests_standby_once_and_rechecks_rails() {
  for (int value : {0x23, 0x22}) {
    StartBus bus;
    bus.standbyPins = 0xa4; // WAKEUP, unrelated battery and interrupt high
    bus.latch = 0x24;
    bus.direction = 0xc4;
    bus.enabled = value;
    bus.pg = value == 0x23 ? 0xaa : 0xa8;
    XPanelRetry::Shutdown off;
    off.discharge(bus, true);
    TEST_ASSERT_EQUAL_INT(value, off.enabled);
    TEST_ASSERT_EQUAL_INT(value == 0x23 ? 0xaa : 0xa8, off.pg);
    TEST_ASSERT_EQUAL_INT(value, bus.requestedEnable);
    TEST_ASSERT_EQUAL_INT(0, off.requested);
    TEST_ASSERT_EQUAL_INT(0x20, off.finalEnable);
    TEST_ASSERT_EQUAL_INT(0, off.finalGood);
    off.discharge(bus, true);
    TEST_ASSERT_EQUAL_UINT32(1, bus.writes);
    TEST_ASSERT_EQUAL_UINT32(2, bus.waits);
  }
}

void test_discharge_never_writes_on_healthy_or_unverified_shutdown() {
  for (int i = 0; i < 16; ++i) {
    StartBus bus;
    bus.latch = bus.standbyPins = 0x20;
    bus.enabled = 0x23;
    bus.pg = 0xaa;
    if (i == 0 || i == 1) {
      bus.enabled = i == 0 ? 0 : 0x20;
      bus.pg = 0;
    }
    if (i == 2) bus.enabled = 0;
    if (i == 3) bus.enabled = 0x83;
    if (i == 4) bus.enabled = 0x43;
    if (i == 5) bus.enabled = -1;
    if (i == 6) bus.pg = -1;
    if (i == 7) bus.revision = 0x21;
    if (i == 8) bus.revision = -1;
    if (i == 9) bus.standbyPins = 0x28;
    if (i == 10) bus.direction = -1;
    if (i == 11) bus.secondLatch = 0x28;
    if (i == 12) bus.secondEnable = 0x22;
    if (i == 13) bus.secondEnable = -1;
    if (i == 14) bus.polarity = -1;
    XPanelRetry::Shutdown off;
    off.discharge(bus, i != 15);
    TEST_ASSERT_EQUAL_UINT32(1, bus.waits);
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
    TEST_ASSERT_EQUAL_INT(-1, off.requested);
  }
}

void test_failed_or_ignored_standby_write_does_not_repeat_or_mask_retained_power() {
  for (int result : {0, 2, -1}) {
    StartBus bus;
    bus.latch = bus.standbyPins = 0x20;
    bus.enabled = 0x22;
    bus.pg = 0xa8;
    bus.ignore = true;
    bus.requestResult = result;
    XPanelRetry::Shutdown off;
    off.discharge(bus, true);
    TEST_ASSERT_EQUAL_UINT32(1, bus.writes);
    TEST_ASSERT_EQUAL_INT(result, off.requested);
    TEST_ASSERT_EQUAL_INT(0x22, off.finalEnable);
    TEST_ASSERT_EQUAL_INT(0xa8, off.finalGood);
    bus.latch = bus.standbyPins = 0x23;
    XPanelRetry retry;
    TEST_ASSERT_FALSE(retry.enterStandby(bus, false));
    TEST_ASSERT_TRUE(retry.retained);
    TEST_ASSERT_EQUAL_UINT32(1, bus.writes);
  }
}

void test_sleep_readback_requires_off_controls_ack_and_known_supply() {
  for (int i = 0; i < 7; ++i) {
    StartBus bus;
    bus.latch = 0;
    bus.standbyPins = 0x80;
    bus.probeResult = i == 1 ? 2 : i == 2 ? -1 : 0;
    bus.enabled = 0x23;
    bus.pg = 0xaa;
    if (i == 3) bus.revision = 0x77;
    if (i == 4) bus.latch = 0x20;
    if (i == 5) bus.standbyPins = 0x08;
    if (i == 6) bus.standbyPins = -1;
    XPanelRetry::Shutdown off;
    off.observeSleep(bus);
    TEST_ASSERT_EQUAL_INT(i < 4 ? bus.probeResult : -1, off.probe);
    TEST_ASSERT_EQUAL_UINT32(i < 4 ? 1 : 0, bus.probes);
    TEST_ASSERT_EQUAL_UINT32(i == 0 ? 3 : i == 3 ? 1 : 0, bus.supplyReads);
    TEST_ASSERT_EQUAL_INT(i == 0 ? 0x23 : -1, off.sleepEnable);
    TEST_ASSERT_EQUAL_INT(i == 0 ? 0xaa : -1, off.sleepGood);
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  }
}

void test_external_power_requires_verified_active_low_charger_input() {
  StartBus bus;
  TEST_ASSERT_TRUE(XPanelRetry::externalPower(bus));
  bus.lowPins = 0xff;
  TEST_ASSERT_FALSE(XPanelRetry::externalPower(bus));
  bus.lowPins = -1;
  TEST_ASSERT_FALSE(XPanelRetry::externalPower(bus));
  bus.lowPins = 0;
  bus.lowDirection = 0xff;
  TEST_ASSERT_TRUE(XPanelRetry::externalPower(bus));
  for (int invalid : {0, 0xfe, -1}) {
    bus.lowDirection = invalid;
    TEST_ASSERT_FALSE(XPanelRetry::externalPower(bus));
  }
  bus.lowDirection = 1;
  for (int invalid : {1, 0x80, -1}) {
    bus.lowPolarity = invalid;
    TEST_ASSERT_FALSE(XPanelRetry::externalPower(bus));
  }
  TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  TEST_ASSERT_EQUAL_UINT32(0, bus.supplyReads);
}

void test_sleep_nack_discards_previous_ack_and_supply_samples() {
  StartBus bus;
  bus.latch = bus.standbyPins = 0;
  bus.probeResult = 0;
  bus.enabled = 0x63;
  bus.pg = 0xaa;
  XPanelRetry::Shutdown off;
  off.observeSleep(bus);
  TEST_ASSERT_EQUAL_INT(0, off.probe);
  TEST_ASSERT_EQUAL_INT(0x63, off.sleepEnable);
  TEST_ASSERT_EQUAL_INT(0xaa, off.sleepGood);
  bus.probeResult = 2;
  off.observeSleep(bus);
  TEST_ASSERT_EQUAL_INT(2, off.probe);
  TEST_ASSERT_EQUAL_INT(-1, off.sleepEnable);
  TEST_ASSERT_EQUAL_INT(-1, off.sleepGood);
  bus.standbyPins = -1;
  off.observeSleep(bus);
  TEST_ASSERT_EQUAL_INT(-1, off.probe);
  TEST_ASSERT_EQUAL_UINT32(2, bus.probes);
  TEST_ASSERT_EQUAL_UINT32(3, bus.supplyReads);
}

void test_pending_standby_is_passive_even_when_a_request_would_otherwise_be_allowed() {
  for (int enabled : {0x62, 0x63}) {
    for (bool allowed : {false, true}) {
      StartBus bus;
      bus.latch = bus.standbyPins = 0;
      bus.probeResult = 0;
      bus.enabled = enabled;
      bus.pg = enabled == 0x62 ? 0xa8 : 0xaa;
      XPanelRetry check;
      check.requestAllowed = allowed;
      TEST_ASSERT_FALSE(check.beforeWake(bus));
      TEST_ASSERT_TRUE(check.passive);
      TEST_ASSERT_TRUE(check.retained);
      TEST_ASSERT_EQUAL_STRING("pending", check.stage);
      TEST_ASSERT_EQUAL_INT(enabled, check.initial.sleepEnable);
      TEST_ASSERT_EQUAL_INT(bus.pg, check.initial.sleepGood);
      TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
      TEST_ASSERT_EQUAL_UINT32(0, bus.waits);
      TEST_ASSERT_EQUAL_INT(0, bus.latch);
    }
  }
}

void test_retained_rails_can_only_enter_controlled_shutdown_when_authorized() {
  for (bool allowed : {false, true}) {
    StartBus bus;
    bus.latch = bus.standbyPins = 0;
    bus.probeResult = 0;
    bus.enabled = 0x22;
    bus.pg = 0xa8;
    XPanelRetry check;
    check.requestAllowed = allowed;
    TEST_ASSERT_EQUAL(allowed, check.beforeWake(bus));
    TEST_ASSERT_EQUAL(!allowed, check.passive);
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
    if (!allowed) continue;
    bus.latch = bus.standbyPins = 0x23;
    TEST_ASSERT_FALSE(check.enterStandby(bus));
    TEST_ASSERT_TRUE(check.retained);
    TEST_ASSERT_FALSE(check.spaced);
    bus.latch = bus.standbyPins = 0x20;
    check.off.discharge(bus, check.requestAllowed);
    TEST_ASSERT_EQUAL_UINT32(1, bus.writes);
    TEST_ASSERT_EQUAL_INT(0x22, bus.requestedEnable);
    TEST_ASSERT_EQUAL_INT(0, check.off.finalGood);
  }
}

void test_before_wake_requires_idle_ack_or_address_nack_and_valid_controls() {
  for (int result : {-1, 0, 1, 2, 3, 4, 5}) {
    StartBus bus;
    bus.latch = bus.standbyPins = 0;
    bus.probeResult = result;
    XPanelRetry check;
    TEST_ASSERT_EQUAL(result == 0 || result == 2, check.beforeWake(bus));
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  }
  for (int i = 0; i < 5; ++i) {
    StartBus bus;
    bus.latch = bus.standbyPins = 0;
    bus.probeResult = 0;
    if (i == 0) bus.revision = 0x77;
    if (i == 1) bus.enabled = -1;
    if (i == 2) bus.pg = -1;
    if (i == 3) bus.latch = 0x20;
    if (i == 4) bus.standbyPins = 0x48; // PWRUP remains asserted
    XPanelRetry check;
    check.requestAllowed = true;
    TEST_ASSERT_FALSE(check.beforeWake(bus));
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  }
}

void test_first_guarded_wake_can_repair_inputs_and_must_verify_them() {
  for (bool ignored : {false, true}) {
    StartBus bus;
    bus.direction = bus.latch = bus.standbyPins = 4; // unrelated battery pin
    bus.ignore = ignored;
    XPanelRetry check;
    TEST_ASSERT_EQUAL(!ignored, check.beforeWake(bus));
    TEST_ASSERT_EQUAL(!ignored, check.repaired);
    TEST_ASSERT_EQUAL_INT(ignored ? 4 : 0xc4, bus.direction);
    TEST_ASSERT_EQUAL_INT(4, bus.latch);
    TEST_ASSERT_EQUAL_UINT32(1, bus.writes);
    TEST_ASSERT_EQUAL_UINT32(ignored ? 0 : 1, bus.probes);
  }
}

void test_sleep_pullup_and_nack_on_healthy_usb_do_not_change_normal_startup() {
  for (bool monitor : {false, true}) {
    for (int start = 0; start < 3; ++start) {
      StartBus bus;
      bus.standbyPins = 0xc0; // Both open-drain inputs high on the sleeping X.
      bus.latch = 0;
      bus.probeResult = 2;
      TEST_ASSERT_TRUE(XPanelRetry::externalPower(bus));
      XPanelRetry check;
      check.monitor = monitor;
      check.cold = start == 1;
      TEST_ASSERT_TRUE(check.prepareStart(bus, start == 2));
      TEST_ASSERT_EQUAL(start != 0, check.guarded);
      TEST_ASSERT_FALSE(check.passive);
      TEST_ASSERT_FALSE(check.repaired);
      TEST_ASSERT_EQUAL_UINT32(monitor || start ? 1 : 0, bus.probes);
      TEST_ASSERT_EQUAL_UINT32(0, bus.supplyReads);
      TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
      TEST_ASSERT_FALSE(XPanelRetry::readyPin(bus));
    }
  }
}

void test_monitor_only_guards_a_confirmed_stalled_supply() {
  for (int i = 0; i < 5; ++i) {
    StartBus bus;
    bus.latch = 0;
    bus.standbyPins = 0xc0;
    bus.probeResult = i == 0 ? -1 : 0;
    if (i == 1) bus.revision = -1;
    if (i == 2) bus.enabled = -1;
    if (i == 3) bus.pg = -1;
    if (i == 4) bus.enabled = 0x20;
    XPanelRetry check;
    check.monitor = true;
    TEST_ASSERT_TRUE(check.prepareStart(bus, false));
    TEST_ASSERT_FALSE(check.guarded);
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  }
  for (int enabled : {0x62, 0x63}) {
    for (int start = 0; start < 3; ++start) {
      StartBus bus;
      bus.latch = 0;
      bus.standbyPins = 0x80;
      bus.probeResult = 0;
      bus.enabled = enabled;
      bus.pg = enabled == 0x62 ? 0xa8 : 0xaa;
      XPanelRetry check;
      check.monitor = start == 0;
      check.cold = start == 1;
      check.requestAllowed = true;
      TEST_ASSERT_FALSE(check.prepareStart(bus, start == 2));
      TEST_ASSERT_TRUE(check.guarded);
      TEST_ASSERT_TRUE(check.passive);
      TEST_ASSERT_TRUE(check.retained);
      TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
      TEST_ASSERT_EQUAL_UINT32(0, bus.waits);
    }
  }
}

void test_any_partial_power_good_readback_guards_an_otherwise_idle_start() {
  for (int bit = 1; bit <= 0x80; bit <<= 1) {
    StartBus bus;
    bus.latch = bus.standbyPins = 0;
    bus.probeResult = 0;
    bus.pg = bit;
    XPanelRetry check;
    check.monitor = true;
    TEST_ASSERT_FALSE(check.prepareStart(bus, false));
    TEST_ASSERT_TRUE(check.guarded);
    TEST_ASSERT_TRUE(check.passive);
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  }
}

void test_ready_checks_fail_closed_on_i2c_errors_or_missing_controls_and_rails() {
  StartBus bus;
  bus.standbyPins = bus.pg = -1;
  TEST_ASSERT_FALSE(XPanelRetry::readyPin(bus));
  TEST_ASSERT_FALSE(XPanelRetry::readyRegister(bus));
  for (int value = 0; value <= 255; ++value) {
    bus.standbyPins = bus.pg = value;
    const bool powered = value == 0x7b || value == 0x7f || value == 0xfb || value == 0xff;
    const bool allRails = value == 0xfa || value == 0xfb || value == 0xfe || value == 0xff;
    TEST_ASSERT_EQUAL(powered, XPanelRetry::readyPin(bus));
    TEST_ASSERT_EQUAL(allRails, XPanelRetry::readyRegister(bus));
  }
  TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
}

void test_completed_draw_waits_200_ms_and_only_observes_shutdown() {
  for (int i = 0; i < 9; ++i) {
    StartBus bus;
    bus.expectedWaitMs = 200;
    bus.latch = bus.standbyPins = 0x20;
    if (i == 1) bus.enabled = 0x20;
    if (i == 2) bus.enabled = 0x62;
    if (i == 3) bus.pg = 0xaa;
    if (i == 4) bus.enabled = -1;
    if (i == 5) bus.pg = -1;
    if (i == 6) bus.latch |= 8;
    if (i == 7) bus.standbyPins |= 0x40; // PWRGOOD still high with WAKEUP asserted
    if (i == 8) bus.direction = -1;
    XPanelRetry::Shutdown off;
    TEST_ASSERT_EQUAL(i < 2, off.settle(bus));
    TEST_ASSERT_EQUAL_UINT32(1, bus.waits);
    TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
    TEST_ASSERT_EQUAL_INT(-1, off.requested);
    TEST_ASSERT_EQUAL_INT(i < 6 ? bus.enabled : -1, off.finalEnable);
    TEST_ASSERT_EQUAL_INT(i < 6 ? bus.pg : -1, off.finalGood);
  }
}

void test_early_samples_bounded_and_only_with_usb_observer() {
  StartBus bus;
  XPanelRetry check;
  check.sample(bus, 400);
  TEST_ASSERT_EQUAL_UINT32(0, bus.reads);
  check.monitor = true;
  for (unsigned t = 0; t < 1500; ++t) {
    bus.pg = t < 100 ? 0xaa : 0xa8;
    check.sample(bus, t);
  }
  TEST_ASSERT_EQUAL_UINT32(5, check.samples);
  TEST_ASSERT_EQUAL_UINT32(6, bus.reads);
  TEST_ASSERT_EQUAL_UINT32(0, bus.writes);
  TEST_ASSERT_EQUAL_INT(0xaa, check.pg[2]);
  TEST_ASSERT_EQUAL_INT(0xa8, check.pg[3]);
}

void test_short_probe_has_no_second_start_or_discharge_delay() {
  FakePanel panel{{Power::Timeout, 2000}};
  PanelRecovery wake;
  auto action = Action::Clean;
  TEST_ASSERT_FALSE(wake.present(panel, action, 0, false));
  TEST_ASSERT_EQUAL_UINT32(1, panel.limits.size());
  TEST_ASSERT_EQUAL_UINT32(0, panel.discharges);
  TEST_ASSERT_EQUAL_UINT32(2000, wake.lastAttemptMs());
  TEST_ASSERT_EQUAL_UINT32(1, panel.shutdowns);
  TEST_ASSERT_TRUE(panel.transfers.empty());
}

void setUp() {}
void tearDown() {}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_skip_touches_no_hardware_and_a_healthy_partial_stays_partial);
  RUN_TEST(test_slow_panel_recovers_with_one_clean_full_refresh_even_across_clock_wrap);
  RUN_TEST(test_two_timeouts_block_images_cached_skips_and_status_until_next_wake);
  RUN_TEST(test_only_timeouts_with_a_successful_shutdown_allow_another_start);
  RUN_TEST(test_no_retry_after_pixel_transfer_error);
  RUN_TEST(test_later_draw_has_only_a_short_trial_after_recovery);
  RUN_TEST(test_server_may_shorten_but_never_extend_the_factory_timeout);
  RUN_TEST(test_two_slow_power_good_phases_cannot_start_another_long_wait);
  RUN_TEST(test_late_wifi_join_reserves_two_driver_waits_and_safe_shutdown);
  RUN_TEST(test_expander_preserves_battery_pin_and_repairs_missing_inputs_only);
  RUN_TEST(test_no_retry_with_an_unreadable_expander_or_unsafe_controls);
  RUN_TEST(test_timeout_snapshot_distinguishes_rail_fault_and_missing_pmic);
  RUN_TEST(test_standby_only_spaces_known_idle_factory_sequences);
  RUN_TEST(test_guarded_start_rejects_retained_rails_and_unverified_controls_even_without_spacing);
  RUN_TEST(test_stalled_shutdown_requests_standby_once_and_rechecks_rails);
  RUN_TEST(test_discharge_never_writes_on_healthy_or_unverified_shutdown);
  RUN_TEST(test_failed_or_ignored_standby_write_does_not_repeat_or_mask_retained_power);
  RUN_TEST(test_sleep_readback_requires_off_controls_ack_and_known_supply);
  RUN_TEST(test_external_power_requires_verified_active_low_charger_input);
  RUN_TEST(test_sleep_nack_discards_previous_ack_and_supply_samples);
  RUN_TEST(test_pending_standby_is_passive_even_when_a_request_would_otherwise_be_allowed);
  RUN_TEST(test_retained_rails_can_only_enter_controlled_shutdown_when_authorized);
  RUN_TEST(test_before_wake_requires_idle_ack_or_address_nack_and_valid_controls);
  RUN_TEST(test_first_guarded_wake_can_repair_inputs_and_must_verify_them);
  RUN_TEST(test_sleep_pullup_and_nack_on_healthy_usb_do_not_change_normal_startup);
  RUN_TEST(test_monitor_only_guards_a_confirmed_stalled_supply);
  RUN_TEST(test_any_partial_power_good_readback_guards_an_otherwise_idle_start);
  RUN_TEST(test_ready_checks_fail_closed_on_i2c_errors_or_missing_controls_and_rails);
  RUN_TEST(test_completed_draw_waits_200_ms_and_only_observes_shutdown);
  RUN_TEST(test_early_samples_bounded_and_only_with_usb_observer);
  RUN_TEST(test_short_probe_has_no_second_start_or_discharge_delay);
  return UNITY_END();
}
