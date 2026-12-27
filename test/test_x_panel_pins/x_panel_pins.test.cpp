#include <unity.h>
#include <x_panel_pins.h>

struct Port {
  int latch = 0xff, dir = 0xff, floating = 0xff, polarity = 0;
  int reads = 0, writes = 0, waits = 0, badRead = 0, badWrite = 0, ignoredWrite = 0;
  int badValue = -1, lastVerified = -1;
  uint8_t cachedLatch = 0xff, cachedDir = 0;
  int originalLatch = 0, originalDir = 0;

  int read(uint8_t addr, uint8_t reg) {
    TEST_ASSERT_EQUAL_HEX8(0x20, addr);
    if (++reads == badRead) return badValue;
    switch (reg) {
    case 1: return ((floating & dir) | (latch & ~dir)) ^ polarity;
    case 3: return lastVerified = latch;
    case 5: return polarity;
    case 7: return dir;
    default: TEST_FAIL_MESSAGE("Unexpected register read"); return -1;
    }
  }

  bool writeExpander(uint8_t reg, uint8_t value) {
    TEST_ASSERT_TRUE(reg == 3 || reg == 7);
    if (reg == 3) {
      TEST_ASSERT_EQUAL_HEX8(originalLatch & 4, value & 4);
      TEST_ASSERT_EQUAL_HEX8(0, value & 0x1b);
      if (value & 0x20) {
        TEST_ASSERT_TRUE((originalLatch & ~originalDir & 0x20) != 0);
        TEST_ASSERT_EQUAL(0, writes);
      }
    } else {
      TEST_ASSERT_EQUAL_HEX8(0xc0 | (originalDir & 4), value);
      TEST_ASSERT_TRUE(lastVerified >= 0);
      TEST_ASSERT_EQUAL_HEX8(0, lastVerified & 0x3b);
    }
    if (++writes == badWrite) return false;
    if (writes == ignoredWrite) return true;
    if (reg == 3) {
      latch = value;
      lastVerified = -1;
    } else {
      dir = value;
    }
    return true;
  }

  void waitMs(uint32_t ms) {
    TEST_ASSERT_EQUAL_UINT32(200, ms);
    TEST_ASSERT_EQUAL_INT(0, waits);
    TEST_ASSERT_EQUAL_INT(originalDir, dir);
    TEST_ASSERT_EQUAL_HEX8(0x20, latch & 0x3b);
    TEST_ASSERT_EQUAL_INT(latch, lastVerified);
    ++waits;
  }

  bool boot() {
    originalDir = dir;
    originalLatch = latch;
    return XPanelPins::initialize(*this, cachedLatch, cachedDir);
  }

  void checkSafeCache() {
    TEST_ASSERT_EQUAL_HEX8(0, cachedLatch & 0x3b);
    TEST_ASSERT_EQUAL_HEX8(0xc0, cachedDir & 0xc0);
    TEST_ASSERT_EQUAL_HEX8(0, originalDir & ~cachedDir & 0x3b);
  }
};

void test_reset_latch_never_drives_a_high_control() {
  Port bus;
  TEST_ASSERT_TRUE(bus.boot());
  TEST_ASSERT_EQUAL_INT(0, bus.waits);
  TEST_ASSERT_EQUAL_INT(2, bus.writes);
  TEST_ASSERT_EQUAL_HEX8(4, bus.latch);
  TEST_ASSERT_EQUAL_HEX8(0xc4, bus.dir);
  TEST_ASSERT_EQUAL_HEX8(bus.latch, bus.cachedLatch);
  TEST_ASSERT_EQUAL_HEX8(bus.dir, bus.cachedDir);
}

void test_battery_and_wakeup_independent_of_floating_input_levels() {
  for (int dir = 0; dir <= 0xff; ++dir) {
    for (int latch = 0; latch <= 0xff; ++latch) {
      Port bus;
      bus.dir = dir;
      bus.latch = latch;
      bus.floating = (dir ^ latch) & 1 ? 0xff : 0;
      TEST_ASSERT_TRUE(bus.boot());
      TEST_ASSERT_EQUAL_INT((latch & ~dir & 0x20) ? 1 : 0, bus.waits);
      TEST_ASSERT_EQUAL_HEX8(latch & 4, bus.latch);
      TEST_ASSERT_EQUAL_HEX8(0xc0 | (dir & 4), bus.dir);
      TEST_ASSERT_EQUAL_HEX8(bus.latch, bus.cachedLatch);
      TEST_ASSERT_EQUAL_HEX8(bus.dir, bus.cachedDir);
    }
  }
}

void test_interrupted_start_discharges_before_low_and_second_boot_is_idle() {
  Port bus;
  bus.latch = 0x3f;
  bus.dir = 0xc4;
  TEST_ASSERT_TRUE(bus.boot());
  TEST_ASSERT_EQUAL_INT(1, bus.waits);
  TEST_ASSERT_EQUAL_INT(2, bus.writes);
  bus.waits = bus.writes = 0;
  TEST_ASSERT_TRUE(bus.boot());
  TEST_ASSERT_EQUAL_INT(0, bus.waits);
  TEST_ASSERT_EQUAL_INT(1, bus.writes);
}

void test_all_bus_errors_abort_without_arming_new_outputs_in_cache() {
  Port reference;
  reference.dir = 0xdf; // only WAKEUP driven, so all three writes matter
  TEST_ASSERT_TRUE(reference.boot());
  TEST_ASSERT_EQUAL_INT(3, reference.writes);
  for (int i = 1; i <= reference.reads; ++i) {
    Port bus;
    bus.dir = 0xdf;
    bus.badRead = i;
    TEST_ASSERT_FALSE(bus.boot());
    bus.checkSafeCache();
    if (i <= 4) TEST_ASSERT_EQUAL_INT(0, bus.writes);
  }
  for (int i = 1; i <= reference.writes; ++i) {
    for (int ignored = 0; ignored < 2; ++ignored) {
      Port bus;
      bus.dir = 0xdf;
      if (ignored) bus.ignoredWrite = i;
      else bus.badWrite = i;
      TEST_ASSERT_FALSE(bus.boot());
      TEST_ASSERT_EQUAL_INT(i, bus.writes);
      bus.checkSafeCache();
    }
  }
}

void test_polarity_or_physical_pin_mismatch_blocks_initialization() {
  Port inverted;
  inverted.polarity = 8;
  TEST_ASSERT_FALSE(inverted.boot());
  TEST_ASSERT_EQUAL_INT(0, inverted.writes);
  Port wakeLow;
  wakeLow.dir = 0xc0;
  wakeLow.badRead = 4;
  wakeLow.badValue = 0;
  TEST_ASSERT_FALSE(wakeLow.boot());
  TEST_ASSERT_EQUAL_INT(0, wakeLow.writes);
  Port stuck;
  stuck.badRead = 9; // physical input after direction change
  stuck.badValue = 8;
  TEST_ASSERT_FALSE(stuck.boot());
  stuck.checkSafeCache();
  Port reset;
  reset.badRead = 5; // config changed during latch verification
  reset.badValue = 0;
  TEST_ASSERT_FALSE(reset.boot());
  TEST_ASSERT_EQUAL_INT(1, reset.writes);
  reset.checkSafeCache();
}

void setUp() {}
void tearDown() {}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_reset_latch_never_drives_a_high_control);
  RUN_TEST(test_battery_and_wakeup_independent_of_floating_input_levels);
  RUN_TEST(test_interrupted_start_discharges_before_low_and_second_boot_is_idle);
  RUN_TEST(test_all_bus_errors_abort_without_arming_new_outputs_in_cache);
  RUN_TEST(test_polarity_or_physical_pin_mismatch_blocks_initialization);
  return UNITY_END();
}
