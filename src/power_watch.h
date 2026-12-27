#pragma once

// Quando avvisare che manca (e che e' tornata) la corrente. Non dipende da Arduino: si prova
// sull'host (test/panel_host_test.cpp).

#include <stdint.h>

namespace power {

class Watch {
 public:
  enum class Event : uint8_t { None, Lost, Restored };

  // Uno sfarfallio non e' un blackout: si avvisa se la situazione dura.
  static constexpr uint32_t CONFIRM_MS = 10000;

  Event update(bool battery, uint32_t nowMs) {
    if (!started_) {
      // All'accensione si prende atto: chi alimenta la scheda dalla USB o la riavvia
      // durante un blackout non deve ricevere un avviso.
      started_ = true;
      battery_ = confirmed_ = battery;
      changedAt_ = nowMs;
      return Event::None;
    }
    if (battery != battery_) {
      battery_ = battery;
      changedAt_ = nowMs;
    }
    if (battery_ == confirmed_ || nowMs - changedAt_ < CONFIRM_MS) return Event::None;
    confirmed_ = battery_;
    if (confirmed_) {
      lostAt_ = changedAt_;
      outage_ = true;
      return Event::Lost;
    }
    // Tornata: lo si dice solo a chi sapeva che mancava.
    if (!outage_) return Event::None;
    outage_ = false;
    durationMs_ = changedAt_ - lostAt_;
    return Event::Restored;
  }

  uint32_t lostAt() const { return lostAt_; }
  uint32_t durationMs() const { return durationMs_; }

 private:
  bool started_ = false;
  bool battery_ = false;
  bool confirmed_ = false;
  bool outage_ = false;
  uint32_t changedAt_ = 0;
  uint32_t lostAt_ = 0;
  uint32_t durationMs_ = 0;
};

}  // namespace power
