#pragma once

#include <stdint.h>

// One touch wake owns one temporary image. Only a successful panel draw starts
// its timer. Neither retrying the request nor touching another zone restarts it.
class AlternateView {
public:
  void request() {
    if (state == Idle) state = Requested;
  }

  bool requested() const { return state == Requested || state == Visible; }

  // True if the caller should keep this image out of the regular playlist.
  bool drawn(uint32_t now) {
    if (state == Requested) {
      shownAt = now;
      state = Visible;
    }
    return state == Visible;
  }

  uint32_t remaining(uint32_t now) const {
    const uint32_t elapsed = now - shownAt;
    return state == Visible && elapsed < duration ? duration - elapsed : 0;
  }

  bool expire(uint32_t now) {
    if (state != Visible || remaining(now)) return false;
    state = Returning;
    return true;
  }

  bool returning() const { return state == Returning; }

private:
  static constexpr uint32_t duration = 30000;
  enum { Idle, Requested, Visible, Returning } state = Idle;
  uint32_t shownAt = 0;
};
