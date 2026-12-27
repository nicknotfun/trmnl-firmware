#include <panel_cooldown.h>
#include <type_traits>
#include <unity.h>

static_assert(std::is_trivial<PanelCooldown>::value, "RTC state must not run a constructor on wake");
static constexpr uint64_t hour = 3600000000ULL;

void test_initial_state_and_usb_deadline_do_not_imply_recovery() {
  PanelCooldown state{};
  TEST_ASSERT_FALSE(state.active());
  TEST_ASSERT_TRUE(state.allowLong(0));
  state.recordTimeout(0, true);
  TEST_ASSERT_TRUE(state.active());
  TEST_ASSERT_FALSE(state.allowLong(0));
  TEST_ASSERT_FALSE(state.allowLong(hour - 1));
  TEST_ASSERT_TRUE(state.allowLong(hour));
  TEST_ASSERT_TRUE(state.allowLong(hour + 1));
  TEST_ASSERT_TRUE(state.active());
}

void test_short_wakes_and_changing_power_do_not_move_battery_deadline() {
  PanelCooldown state{};
  const uint64_t start = 9 * hour;
  state.recordTimeout(start, false);
  for (unsigned i = 1; i < 360; ++i) {
    // A retained value copied across timer and manual wakes.
    PanelCooldown next = state;
    const uint64_t now = start + i * (hour / 60);
    TEST_ASSERT_FALSE(next.allowLong(now));
    next.recordTimeout(now, i % 2 == 0);
    TEST_ASSERT_TRUE(next.dueUs == start + 6 * hour);
    state = next;
  }
  TEST_ASSERT_FALSE(state.allowLong(start + 6 * hour - 1));
  TEST_ASSERT_TRUE(state.allowLong(start + 6 * hour));
}

void test_failed_periodic_probe_rearms_from_its_completion_with_current_power() {
  PanelCooldown state{};
  state.recordTimeout(123, true);
  state.recordTimeout(hour, false);
  TEST_ASSERT_TRUE(state.dueUs == hour + 123);
  const uint64_t completion = hour + 64000000ULL;
  state.recordTimeout(completion, false);
  TEST_ASSERT_FALSE(state.allowLong(completion + 6 * hour - 1));
  TEST_ASSERT_TRUE(state.allowLong(completion + 6 * hour));
  state.recordTimeout(completion + 6 * hour, true);
  TEST_ASSERT_TRUE(state.dueUs == completion + 7 * hour);
}

void test_actual_draw_can_recover_during_cooldown_or_after_deadline() {
  PanelCooldown state{};
  state.recordTimeout(hour, false);
  TEST_ASSERT_FALSE(state.allowLong(2 * hour));
  state.recovered();
  TEST_ASSERT_FALSE(state.active());
  TEST_ASSERT_TRUE(state.allowLong(2 * hour));
  state.recordTimeout(2 * hour, true);
  TEST_ASSERT_TRUE(state.allowLong(4 * hour));
  TEST_ASSERT_TRUE(state.active());
  state.recovered();
  TEST_ASSERT_FALSE(state.active());
}

void test_rtc_jump_allows_a_retry_without_assuming_a_successful_draw() {
  PanelCooldown state{};
  state.recordTimeout(2 * hour, true);
  TEST_ASSERT_TRUE(state.allowLong(2 * hour - 1));
  TEST_ASSERT_TRUE(state.active());
  state.recordTimeout(12, false);
  TEST_ASSERT_FALSE(state.allowLong(13));
  TEST_ASSERT_TRUE(state.allowLong(12 + 6 * hour));
  TEST_ASSERT_TRUE(state.allowLong(100 * hour));
  TEST_ASSERT_TRUE(state.active());
}

void test_counter_wrap_does_not_clear_the_fault_or_block_future_attempts() {
  PanelCooldown state{};
  state.recordTimeout(UINT64_MAX - hour + 1, true);
  TEST_ASSERT_TRUE(state.active());
  TEST_ASSERT_FALSE(state.allowLong(UINT64_MAX - 1));
  TEST_ASSERT_TRUE(state.allowLong(0));
  state.recordTimeout(0, false);
  TEST_ASSERT_FALSE(state.allowLong(hour));
  TEST_ASSERT_TRUE(state.allowLong(6 * hour));
}

void setUp() {}
void tearDown() {}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_initial_state_and_usb_deadline_do_not_imply_recovery);
  RUN_TEST(test_short_wakes_and_changing_power_do_not_move_battery_deadline);
  RUN_TEST(test_failed_periodic_probe_rearms_from_its_completion_with_current_power);
  RUN_TEST(test_actual_draw_can_recover_during_cooldown_or_after_deadline);
  RUN_TEST(test_rtc_jump_allows_a_retry_without_assuming_a_successful_draw);
  RUN_TEST(test_counter_wrap_does_not_clear_the_fault_or_block_future_attempts);
  return UNITY_END();
}
