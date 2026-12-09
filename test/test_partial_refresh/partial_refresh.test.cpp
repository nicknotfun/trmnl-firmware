#include <initializer_list>
#include <partial_refresh.h>
#include <unity.h>
#include <vector>

using namespace PartialRefresh;

void setUp() {}
void tearDown() {}

void test_direct_drive_geometry_matches_the_fast_epd_row_loop() {
  TEST_ASSERT_TRUE(supportsGeometry(1872, 1404));
  TEST_ASSERT_TRUE(supportsGeometry(960, 540));
  TEST_ASSERT_TRUE(supportsGeometry(1280, 720));
  TEST_ASSERT_FALSE(supportsGeometry(968, 540));
  TEST_ASSERT_FALSE(supportsGeometry(960, 4097));
  TEST_ASSERT_FALSE(supportsGeometry(0, 540));
  TEST_ASSERT_FALSE(supportsGeometry(960, 0));
}

void test_only_panel_sized_monochrome_pngs_are_eligible() {
  uint8_t png[33] = {137, 'P', 'N', 'G', 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 7, 80, 0, 0, 5, 124, 1};
  TEST_ASSERT_TRUE(nativeMono(png, sizeof(png), 1872, 1404));
  TEST_ASSERT_FALSE(nativeMono(png, 32, 1872, 1404));
  TEST_ASSERT_FALSE(nativeMono(nullptr, 33, 1872, 1404));
  TEST_ASSERT_FALSE(nativeMono(png, sizeof(png), 1404, 1872));
  TEST_ASSERT_FALSE(nativeMono(png, sizeof(png), 1871, 1404));
  for (int i : {0, 12, 24, 25, 28}) {
    png[i] ^= 1;
    TEST_ASSERT_FALSE(nativeMono(png, sizeof(png), 1872, 1404));
    png[i] ^= 1;
  }
}

void test_small_changes_in_both_directions_and_large_changes() {
  uint8_t before[10] = {};
  uint8_t after[10] = {};
  TEST_ASSERT_TRUE(compare(before, after, sizeof(before), 0) == Action::Skip);
  before[0] = 0xf0;
  after[9] = 0x0f;
  TEST_ASSERT_TRUE(compare(before, after, sizeof(before), 0) == Action::Partial); // exactly 10%
  after[9] = 0x1f;
  TEST_ASSERT_TRUE(compare(before, after, sizeof(before), 0) == Action::Full);
  TEST_ASSERT_TRUE(compare(nullptr, after, sizeof(before), 0) == Action::Full);
  TEST_ASSERT_TRUE(compare(after, after, sizeof(before), 0) == Action::Full);
  TEST_ASSERT_TRUE(compare(before, after, 0, 0) == Action::Full);
  TEST_ASSERT_TRUE(compare(before, after, SIZE_MAX / 8 + 1, 0) == Action::Full);
}

void test_first_wake_overlay_interaction_and_failure_never_restore() {
  History state{};
  TEST_ASSERT_FALSE(state.canRestore(true, true, false));
  state.commit(Action::Full, 42);
  TEST_ASSERT_TRUE(state.canRestore(true, true, false));
  TEST_ASSERT_FALSE(state.canRestore(false, true, false));
  TEST_ASSERT_FALSE(state.canRestore(true, false, false));
  TEST_ASSERT_FALSE(state.canRestore(true, true, true));
  state.valid = false; // no commit when the panel fails
  TEST_ASSERT_FALSE(state.canRestore(true, true, false));
}

void test_clean_on_eighth_change_without_charging_identical_frames() {
  History state{};
  state.commit(Action::Full, 42);
  uint8_t before[10] = {};
  uint8_t after[10] = {1};
  for (int i = 0; i < 7; ++i) {
    const Action action = compare(before, after, sizeof(before), state.partials);
    TEST_ASSERT_TRUE(action == Action::Partial);
    state.commit(action, i);
  }
  TEST_ASSERT_TRUE(compare(before, after, sizeof(before), state.partials) == Action::Clean);
  after[0] = 0;
  const Action same = compare(before, after, sizeof(before), state.partials);
  TEST_ASSERT_TRUE(same == Action::Skip);
  state.commit(same, 93);
  TEST_ASSERT_EQUAL_UINT32(93, state.checksum);
  TEST_ASSERT_EQUAL_UINT8(7, state.partials);
  state.commit(Action::Clean, 94);
  TEST_ASSERT_EQUAL_UINT8(0, state.partials);
}

void test_verified_rejects_invalid_or_aliased_buffers_before_reading() {
  const uint8_t before = 0, after = 1;
  TEST_ASSERT_TRUE(compareVerified(nullptr, &after, 1, 0).action == Action::Clean);
  TEST_ASSERT_TRUE(compareVerified(&before, nullptr, 1, 0).action == Action::Clean);
  TEST_ASSERT_TRUE(compareVerified(&before, &before, 1, 0).action == Action::Clean);
  TEST_ASSERT_TRUE(compareVerified(&before, &after, 0, 0).action == Action::Clean);
  TEST_ASSERT_TRUE(compareVerified(&before, &after, SIZE_MAX / 8 + 1, 0).action == Action::Clean);
}

void test_verified_cleans_at_twenty_percent() {
  const uint8_t before[5] = {};
  uint8_t after[5] = {0x7f}; // 7 of 40 pixels
  TEST_ASSERT_TRUE(compareVerified(before, after, sizeof(before), 0).action == Action::Partial);
  after[0] = 0xff;
  const Decision boundary = compareVerified(before, after, sizeof(before), 0);
  TEST_ASSERT_TRUE(boundary.action == Action::Clean);
  TEST_ASSERT_EQUAL_UINT32(8, boundary.changed);
  after[4] = 0x80;
  const Decision above = compareVerified(before, after, sizeof(before), 0);
  TEST_ASSERT_TRUE(above.action == Action::Clean);
  TEST_ASSERT_EQUAL_UINT32(9, above.changed);
}

void test_verified_skips_identical_frames_even_when_clean_is_due() {
  const uint8_t before = 0xff;
  uint8_t after = 0xfe;
  TEST_ASSERT_TRUE(compareVerified(&before, &after, 1, 6).action == Action::Partial);
  const Decision eighth = compareVerified(&before, &after, 1, 7);
  TEST_ASSERT_TRUE(eighth.action == Action::Clean);
  TEST_ASSERT_EQUAL_UINT32(1, eighth.changed);
  after = before;
  const Decision same = compareVerified(&before, &after, 1, 7);
  TEST_ASSERT_TRUE(same.action == Action::Skip);
  TEST_ASSERT_EQUAL_UINT32(0, same.changed);
}

void test_verified_sample_spans_every_row_without_changing_default_policy() {
  const size_t bytes = 1872 * 1404 / 8;
  const std::vector<uint8_t> before(bytes, 0x55);
  std::vector<uint8_t> after(bytes, 0x54);
  // Change one pixel per byte, then add changes in the opposite direction for a 13.4% total.
  for (size_t i = 0; i < 352191 - bytes; ++i)
    after[i] = 0x56;
  const Decision sample = compareVerified(before.data(), after.data(), bytes, 0);
  TEST_ASSERT_TRUE(sample.action == Action::Partial);
  TEST_ASSERT_EQUAL_UINT32(352191, sample.changed);
  TEST_ASSERT_TRUE(compare(before.data(), after.data(), bytes, 0) == Action::Full);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_direct_drive_geometry_matches_the_fast_epd_row_loop);
  RUN_TEST(test_only_panel_sized_monochrome_pngs_are_eligible);
  RUN_TEST(test_small_changes_in_both_directions_and_large_changes);
  RUN_TEST(test_first_wake_overlay_interaction_and_failure_never_restore);
  RUN_TEST(test_clean_on_eighth_change_without_charging_identical_frames);
  RUN_TEST(test_verified_rejects_invalid_or_aliased_buffers_before_reading);
  RUN_TEST(test_verified_cleans_at_twenty_percent);
  RUN_TEST(test_verified_skips_identical_frames_even_when_clean_is_due);
  RUN_TEST(test_verified_sample_spans_every_row_without_changing_default_policy);
  return UNITY_END();
}
