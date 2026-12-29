#pragma once

// I tre tasti tenuti premuti insieme per dieci secondi riavviano il gateway, con il conto alla
// rovescia sul display. Non dipende da Arduino: si prova sull'host (test/panel_host_test.cpp).
//
// Vale solo se i tre tasti si premono insieme partendo da lasciati: un tasto incastrato, o chi
// continua a tenerli premuti dopo il riavvio, non fa ripartire il conto.

#include <stdint.h>

namespace panel {

class RestartChord {
 public:
  static constexpr uint32_t HOLD_MS = 10000;
  static constexpr uint32_t TOGETHER_MS = 1500;  // dal primo all'ultimo tasto
  static constexpr uint32_t RELEASE_MS = 60;     // un rimbalzo non annulla

  // Ritorna true una volta sola, quando il conto arriva a zero.
  bool update(bool a, bool b, bool c, uint32_t now) {
    const bool all = a && b && c;
    if (!a && !b && !c) {
      if (!idle_) {
        idle_ = true;
        idleSince_ = now;
      }
      if (now - idleSince_ >= RELEASE_MS) {
        armed_ = true;
        counting_ = muted_ = false;
      }
      return false;
    }
    if (idle_) {
      idle_ = false;
      if (!counting_) firstAt_ = now;
    }
    if (counting_) {
      if (all) {
        heldAt_ = now;
        if (now - startedAt_ < HOLD_MS) return false;
        counting_ = false;
        return true;
      }
      if (now - heldAt_ >= RELEASE_MS) counting_ = false;  // lasciati prima: niente riavvio
      return false;
    }
    if (all && armed_) {
      armed_ = false;
      if (now - firstAt_ > TOGETHER_MS) return false;
      counting_ = muted_ = true;
      startedAt_ = heldAt_ = now;
    }
    return false;
  }

  bool counting() const { return counting_; }
  // I tasti sono di questa combinazione: finche' non si lasciano tutti non comandano altro.
  bool muted() const { return muted_; }
  int secondsLeft(uint32_t now) const {
    const uint32_t held = now - startedAt_;
    return held >= HOLD_MS ? 0 : static_cast<int>((HOLD_MS - held + 999) / 1000);
  }

 private:
  bool idle_ = false;
  bool armed_ = false;  // tutti lasciati almeno una volta
  bool counting_ = false;
  bool muted_ = false;
  uint32_t idleSince_ = 0;
  uint32_t firstAt_ = 0;
  uint32_t startedAt_ = 0;
  uint32_t heldAt_ = 0;
};

}  // namespace panel
