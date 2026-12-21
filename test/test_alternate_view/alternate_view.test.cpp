#include <alternate_view.h>
#include <initializer_list>
#include <unity.h>

void test_regular_images_are_cached_normally() {
  AlternateView view;
  TEST_ASSERT_FALSE(view.requested());
  TEST_ASSERT_FALSE(view.drawn(100));
  TEST_ASSERT_EQUAL_UINT32(0, view.remaining(100));
  TEST_ASSERT_FALSE(view.expire(60000));
  TEST_ASSERT_FALSE(view.returning());
}

void test_failed_or_delayed_request_does_not_start_clock() {
  AlternateView view;
  view.request();
  TEST_ASSERT_TRUE(view.requested());
  TEST_ASSERT_EQUAL_UINT32(0, view.remaining(50000));
  TEST_ASSERT_FALSE(view.expire(50000));
  TEST_ASSERT_FALSE(view.returning());
  TEST_ASSERT_TRUE(view.requested());
  TEST_ASSERT_TRUE(view.drawn(90000));
  TEST_ASSERT_EQUAL_UINT32(30000, view.remaining(90000));
}

void test_taps_and_refreshes_do_not_change_the_deadline() {
  AlternateView view;
  view.request();
  TEST_ASSERT_TRUE(view.drawn(4200));
  for (uint32_t elapsed : {1U, 6000U, 20000U, 29999U}) {
    view.request();
    TEST_ASSERT_TRUE(view.requested());
    TEST_ASSERT_TRUE(view.drawn(4200 + elapsed));
    TEST_ASSERT_EQUAL_UINT32(30000 - elapsed, view.remaining(4200 + elapsed));
    TEST_ASSERT_FALSE(view.expire(4200 + elapsed));
  }
  TEST_ASSERT_TRUE(view.expire(34200));
  TEST_ASSERT_FALSE(view.requested());
  TEST_ASSERT_TRUE(view.returning());
  TEST_ASSERT_FALSE(view.expire(34201));
  // A touch held over the deadline cannot restart this session.
  view.request();
  TEST_ASSERT_FALSE(view.requested());
  TEST_ASSERT_FALSE(view.drawn(35000));
}

void test_clock_rollover_during_overlay() {
  AlternateView view;
  view.request();
  TEST_ASSERT_TRUE(view.drawn(UINT32_MAX - 9999));
  TEST_ASSERT_EQUAL_UINT32(20000, view.remaining(0));
  TEST_ASSERT_FALSE(view.expire(19999));
  TEST_ASSERT_TRUE(view.expire(20000));
}

void setUp() {}
void tearDown() {}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_regular_images_are_cached_normally);
  RUN_TEST(test_failed_or_delayed_request_does_not_start_clock);
  RUN_TEST(test_taps_and_refreshes_do_not_change_the_deadline);
  RUN_TEST(test_clock_rollover_during_overlay);
  return UNITY_END();
}
