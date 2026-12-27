#pragma once

#include <partial_refresh.h>
#include <stdint.h>

// RAM only. A deep sleep starts a new wake and permits another power-up.
class PanelRecovery {
public:
  enum class Power { Ready, Timeout, Error, Budget };
  enum class Fault { None, Budget, Timeout, Power, Transfer };
  static constexpr uint32_t factoryTimeoutMs = 60000;

  static uint32_t boundedTimeout(uint32_t ms) { return ms && ms < factoryTimeoutMs ? ms : factoryTimeoutMs; }
  static constexpr uint32_t wakeLimitMs(bool timer) { return timer ? 150000 : 210000; }

  // FastEPD can spend a full timeout on each of two checks. Reserve time
  // to transfer pixels and turn the supply off before the wake watchdog.
  static uint32_t allowedWait(uint32_t requested, uint32_t awakeMs, bool timer) {
    const uint32_t deadline = wakeLimitMs(timer) - 15000;
    return awakeMs < deadline ? smaller(requested, (deadline - awakeMs) / 2) : 0;
  }

  bool failed() const { return fault != Fault::None; }
  Fault failure() const { return fault; }
  uint32_t lastAttemptMs() const { return lastMs; }

  // A partial must become a clean full update after a cold restart. The
  // caller records the action actually completed, and only on success.
  template <class Panel>
  bool present(Panel &panel, PartialRefresh::Action &action, uint32_t timeoutMs = 0, bool allowLong = true) {
    if (failed()) return false;
    if (action == PartialRefresh::Action::Skip) return true;
    const uint32_t limit = boundedTimeout(timeoutMs);
    // FastEPD uses the same timeout twice, for the power-good pin and then
    // the register. Reserve both waits for every short attempt.
    const uint32_t trial = smaller(smaller(limit, trialMs), remainingMs / 2);
    if (!trial) return stop(panel, Fault::Budget);

    const uint32_t start = panel.now();
    Power result = panel.powerOn(trial);
    if (result == Power::Timeout && allowLong && !retried && panel.powerOff()) {
      retried = true;
      const uint32_t elapsed = panel.now() - start;
      if (elapsed < remainingMs && remainingMs - elapsed > dischargeMs) {
        // Match the X factory check's discharge delay. Give a slow board
        // one stock attempt. Its two blocking waits can exceed the budget,
        // so charge actual time and never allow another long attempt.
        panel.wait(dischargeMs);
        const uint32_t spent = panel.now() - start;
        if (spent < remainingMs) {
          result = panel.powerOn(smaller(limit, remainingMs - spent));
          if (result == Power::Ready) action = PartialRefresh::Action::Clean;
        }
      }
    }
    lastMs = panel.now() - start;
    remainingMs -= smaller(remainingMs, lastMs);
    // A transfer error can leave the pixels in an unknown state. Never
    // retry the transfer or start another draw (including a status screen).
    if (result == Power::Budget) return stop(panel, Fault::Budget);
    if (result != Power::Ready) return stop(panel, result == Power::Timeout ? Fault::Timeout : Fault::Power);
    if (!panel.update(action)) return stop(panel, Fault::Transfer);
    return true;
  }

private:
  static constexpr uint32_t trialMs = 2000;
  static constexpr uint32_t dischargeMs = 2000;
  uint32_t remainingMs = 70000;
  uint32_t lastMs = 0;
  bool retried = false;
  Fault fault = Fault::None;

  static uint32_t smaller(uint32_t a, uint32_t b) { return a < b ? a : b; }

  template <class Panel> bool stop(Panel &panel, Fault reason) {
    fault = reason;
    panel.powerOff();
    return false;
  }
};
