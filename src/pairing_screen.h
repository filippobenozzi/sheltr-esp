#pragma once

// Per quanto il display mostra il pairing Zigbee: finche' la rete e' aperta, poi il tempo di
// leggere che cosa e' stato trovato e con quale indirizzo. Non dipende da Arduino: si prova
// sull'host (test/panel_host_test.cpp).

#include <stdint.h>

namespace panel {

class PairingScreen {
 public:
  static constexpr uint32_t RESULT_MS = 60000;
  static constexpr uint32_t NOTHING_MS = 5000;  // "Nessun dispositivo"

  // `left`: secondi di pairing rimasti; `foundAt`: ultima novita' sul dispositivo trovato, 0 = nessuno.
  void update(uint16_t left, uint32_t foundAt, uint32_t now) {
    if (left > 0) {
      open_ = true;
      visible_ = true;
    } else if (open_) {
      open_ = false;
      until_ = now + (foundAt != 0 ? RESULT_MS : NOTHING_MS);
    } else if (visible_ && foundAt != 0 && foundAt != foundAt_) {
      until_ = now + RESULT_MS;  // riconosciuto a rete appena chiusa
    } else if (visible_ && static_cast<int32_t>(now - until_) >= 0) {
      visible_ = false;
    }
    foundAt_ = foundAt;
  }

  // Chiusa col tasto: chi legge ha finito.
  void dismiss() { open_ = visible_ = false; }
  bool visible() const { return visible_; }

 private:
  bool open_ = false;
  bool visible_ = false;
  uint32_t until_ = 0;
  uint32_t foundAt_ = 0;
};

}  // namespace panel
