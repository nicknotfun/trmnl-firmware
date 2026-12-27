#include <initializer_list>
#include <unity.h>
#include <x_supply_sample.h>

struct Gauge {
  int voltage = 4015;
  int current = 0;
  int reads = 0;

  int read16(uint8_t address, uint8_t reg) {
    TEST_ASSERT_EQUAL_HEX8(0x55, address);
    TEST_ASSERT_EQUAL_HEX8(reads == 0 ? 0x04 : 0x10, reg);
    ++reads;
    return reg == 0x04 ? voltage : current;
  }
};

void test_battery_current_is_signed_and_distinct_from_a_failed_read() {
  for (int current : {-4500, -331, -1, 0, 287, 4500}) {
    Gauge bus;
    bus.current = static_cast<uint16_t>(current);
    XSupplySample sample;
    TEST_ASSERT_TRUE(sample.read(bus));
    TEST_ASSERT_TRUE(sample.valid);
    TEST_ASSERT_EQUAL_INT(4015, sample.millivolts);
    TEST_ASSERT_EQUAL_INT(current, sample.milliamps);
    TEST_ASSERT_EQUAL_INT(2, bus.reads);
  }
}

void test_voltage_measurement_limits_are_inclusive() {
  for (int voltage : {2450, 4500}) {
    Gauge bus;
    bus.voltage = voltage;
    XSupplySample sample;
    TEST_ASSERT_TRUE(sample.read(bus));
    TEST_ASSERT_EQUAL_INT(voltage, sample.millivolts);
  }
}

void test_bad_voltage_skips_current_and_invalidates_a_prior_sample() {
  for (int voltage : {-1, 0, 2449, 4501, 0xffff}) {
    Gauge bus;
    bus.current = 140;
    XSupplySample sample;
    TEST_ASSERT_TRUE(sample.read(bus));
    bus.voltage = voltage;
    bus.reads = 0;
    TEST_ASSERT_FALSE(sample.read(bus));
    TEST_ASSERT_FALSE(sample.valid);
    TEST_ASSERT_EQUAL_INT(0, sample.millivolts);
    TEST_ASSERT_EQUAL_INT(0, sample.milliamps);
    TEST_ASSERT_EQUAL_INT(1, bus.reads);
  }
}

void test_missing_or_impossible_current_discards_both_values() {
  for (int word : {-1, 4501, 0x7fff, 0x8000, 0x10000 - 4501, 0x10000}) {
    Gauge bus;
    bus.current = word;
    XSupplySample sample;
    TEST_ASSERT_FALSE(sample.read(bus));
    TEST_ASSERT_FALSE(sample.valid);
    TEST_ASSERT_EQUAL_INT(0, sample.millivolts);
    TEST_ASSERT_EQUAL_INT(0, sample.milliamps);
    TEST_ASSERT_EQUAL_INT(2, bus.reads);
  }
}

void setUp() {}
void tearDown() {}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_battery_current_is_signed_and_distinct_from_a_failed_read);
  RUN_TEST(test_voltage_measurement_limits_are_inclusive);
  RUN_TEST(test_bad_voltage_skips_current_and_invalidates_a_prior_sample);
  RUN_TEST(test_missing_or_impossible_current_discards_both_values);
  return UNITY_END();
}
