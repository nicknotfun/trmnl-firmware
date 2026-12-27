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
  int revision = 0x65;
  int enabled = 0;
  int pg = 0;
  int sequence = 0xe4;
  int delay = 0x55;
  bool ignore = false;
  unsigned writes = 0, reads = 0;
  bool extendSpacing() {
    ++writes;
    if (!ignore) delay = 0xff;
    return true;
  }
  int read(uint8_t addr, uint8_t reg) {
    ++reads;
    if (addr == 0x20) return reg == 1 ? standbyPins : 0;
    switch (reg) {
    case 1:
      return enabled;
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
  for (int i = 0; i < 6; ++i) {
    StartBus other;
    if (i == 0) other.enabled = 0x80;
    if (i == 1) other.pg = 0xaa;
    if (i == 2) other.sequence = 0xe1;
    if (i == 3) other.revision = -1;
    if (i == 4) other.delay = 0;
    if (i == 5) other.standbyPins |= 8;
    XPanelRetry retry;
    TEST_ASSERT_EQUAL(i != 5, retry.enterStandby(other));
    TEST_ASSERT_FALSE(retry.spaced);
    TEST_ASSERT_EQUAL_UINT32(0, other.writes);
  }
  StartBus bad;
  bad.ignore = true;
  XPanelRetry failed;
  TEST_ASSERT_FALSE(failed.enterStandby(bad));
  TEST_ASSERT_FALSE(failed.spaced);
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
  RUN_TEST(test_early_samples_bounded_and_only_with_usb_observer);
  RUN_TEST(test_short_probe_has_no_second_start_or_discharge_delay);
  return UNITY_END();
}
