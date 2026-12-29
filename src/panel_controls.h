#pragma once

// I tre tasti del Cerebro Remote quando il display mostra le pagine: da pressioni a comandi. Non dipende
// da Arduino: si prova sull'host (test/panel_host_test.cpp).
//
//   sinistra  -0,5 °C        centro  accende e spegne        destra  +0,5 °C
//
// I due esterni insieme passano alla pagina dopo, qualunque cosa mostri il display; tenendone
// premuto uno, ogni tocco dell'altro ne passa una. Dove non c'e' una temperatura da regolare
// (prese, sonde, informazioni) basta uno solo: - torna indietro, + va avanti. Vale quando lo si
// lascia: premuto potrebbe essere l'inizio dei due insieme.
//
// Tenendo premuto - o + si scorre veloci. Come nell'interfaccia web il valore parte dopo tre
// secondi di pausa, cosi' una regolazione di 3 gradi manda un comando solo.
//
// Tenendo premuto quello centrale parte un conto alla rovescia di dieci secondi: a zero si apre
// il pairing Zigbee, lasciandolo prima si rivede la schermata con rete e indirizzo. Finche' il
// display mostra il pairing i tasti non comandano altro, e quello centrale lo chiude.

#include <stdint.h>

namespace panel {

class Controls {
 public:
  struct Raw {
    bool minus = false;
    bool power = false;
    bool plus = false;
    bool locked = false;   // nessuna temperatura da cambiare: - e + servono solo per le pagine
    bool passive = false;  // niente da accendere: quello centrale serve solo tenuto premuto
    bool pairing = false;  // il pairing si puo' aprire
    bool covered = false;  // il display mostra il pairing
  };
  struct Order {
    bool ready = false;
    bool hasSetpoint = false;
    float setpoint = 0;
    int8_t power = -1;  // -1 = non cambia
  };

  static constexpr uint32_t DEBOUNCE_MS = 30;
  static constexpr uint32_t REPEAT_AFTER_MS = 600;
  static constexpr uint32_t REPEAT_EVERY_MS = 200;
  static constexpr uint32_t SEND_AFTER_MS = 3000;
  static constexpr uint32_t LONG_PRESS_MS = 1000;
  static constexpr uint32_t PAIRING_MS = 10000;
  static constexpr uint32_t ZERO_MS = 500;  // il tempo di leggere lo zero
  static constexpr uint32_t INFO_MS = 15000;
  static constexpr float STEP = 0.5f;
  static constexpr float MIN = 5.0f;
  static constexpr float MAX = 30.0f;

  // `isOn` e `setpoint`: com'e' adesso il termostato.
  void update(const Raw &raw, bool isOn, float setpoint, uint32_t now) {
    const bool minus = minus_.update(raw.minus, now);
    const bool plus = plus_.update(raw.plus, now);
    const bool power = power_.update(raw.power, now);

    if (minus_.released() || plus_.released()) stepped_ = false;
    if (raw.covered) {
      minus_.ignore();
      plus_.ignore();
    } else if ((minus || plus) && minus_.down() && plus_.down()) {
      const Key &first = minus ? plus_ : minus_;
      if (now - first.since() < REPEAT_AFTER_MS || first.ignored()) {
        // Il primo dei due aveva gia' cambiato la temperatura: come non detto.
        if (stepped_) {
          pending_ = pendingBefore_;
          value_ = valueBefore_;
        }
        turn_ = power_.down() ? 0 : 1;
        closeInfo();
      }
      stepped_ = false;
      minus_.ignore();
      plus_.ignore();
    } else if ((minus || plus) && info(now)) {
      closeInfo();  // il primo tocco chiude soltanto
      minus_.ignore();
      plus_.ignore();
    } else if (raw.locked) {
      if (minus_.tapped() != plus_.tapped() && !power_.down()) turn_ = plus_.tapped() ? 1 : -1;
    } else if (minus_.fires(minus, now) != plus_.fires(plus, now)) {
      stepped_ = true;
      pendingBefore_ = pending_;
      valueBefore_ = value_;
      const float base = pending_ ? value_ : setpoint;
      const int half = static_cast<int>(base * 2.0f + 0.5f) + (plus_.down() ? 1 : -1);
      value_ = clamp(static_cast<float>(half) * STEP);
      pending_ = true;
      sendAt_ = now + SEND_AFTER_MS;
    }

    if (power) longPress_ = false;
    const uint32_t held = now - power_.since();
    if (power_.down() && !longPress_ && !raw.covered && held >= LONG_PRESS_MS) {
      longPress_ = true;
      if (raw.pairing) counting_ = true;
      else openInfo(now);
    }
    if (counting_ && held >= LONG_PRESS_MS + PAIRING_MS + ZERO_MS) {
      counting_ = false;
      pair_ = true;
    }
    if (power_.released()) {
      if (counting_) {  // lasciato prima dello zero
        counting_ = longPress_ = false;
        openInfo(now);
      } else if (longPress_) {
        longPress_ = false;
      } else if (raw.covered) {
        close_ = true;
      } else if (info(now)) {
        closeInfo();
      } else if (!raw.passive) {
        order_ = Order();
        order_.ready = true;
        order_.power = isOn ? 0 : 1;
        if (!isOn && pending_) {  // accendere usa subito il valore scelto, spegnere lo annulla
          order_.hasSetpoint = true;
          order_.setpoint = value_;
        }
        pending_ = false;
      }
    }

    if (pending_ && (minus_.down() || plus_.down())) sendAt_ = now + SEND_AFTER_MS;
    if (pending_ && static_cast<int32_t>(now - sendAt_) >= 0) sendNow();
  }

  // La regolazione in attesa parte subito: si sta passando a un'altra pagina.
  void sendNow() {
    if (!pending_) return;
    order_ = Order();
    order_.ready = true;
    order_.hasSetpoint = true;
    order_.setpoint = value_;
    pending_ = false;
  }

  // Una volta sola: di quante pagine spostarsi (-1, 0, 1).
  int takeTurn() {
    const int turn = turn_;
    turn_ = 0;
    return turn;
  }
  // true una volta sola: va aperto il pairing, va chiuso.
  bool takePair() { return taken(pair_); }
  bool takeClose() { return taken(close_); }

  // Secondi che mancano al pairing; -1 = nessun conto in corso.
  int countdown(uint32_t now) const {
    if (!counting_) return -1;
    const uint32_t gone = now - power_.since() - LONG_PRESS_MS;
    return gone >= PAIRING_MS ? 0 : static_cast<int>((PAIRING_MS - gone + 999) / 1000);
  }

  void openInfo(uint32_t now) {
    info_ = true;
    infoUntil_ = now + INFO_MS;
  }

  // Comando da eseguire, una volta sola.
  Order take() {
    const Order order = order_;
    order_ = Order();
    return order;
  }

  bool pending() const { return pending_; }
  float pendingSetpoint() const { return value_; }
  bool info(uint32_t now) const { return info_ && static_cast<int32_t>(now - infoUntil_) < 0; }

 private:
  class Key {
   public:
    // true sul fronte di pressione.
    bool update(bool raw, uint32_t now) {
      released_ = false;
      if (raw != raw_) {
        raw_ = raw;
        changedAt_ = now;
      }
      if (raw_ == down_ || now - changedAt_ < DEBOUNCE_MS) return false;
      down_ = raw_;
      if (!down_) {
        released_ = true;
        clean_ = !ignored_;
        ignored_ = false;
        return false;
      }
      since_ = now;
      repeatAt_ = now + REPEAT_AFTER_MS;
      return true;
    }
    // true alla pressione e poi a ripetizione finche' si tiene premuto.
    bool fires(bool pressed, uint32_t now) {
      if (ignored_) return false;
      if (pressed) return true;
      if (!down_ || static_cast<int32_t>(now - repeatAt_) < 0) return false;
      repeatAt_ = now + REPEAT_EVERY_MS;
      return true;
    }
    void ignore() { ignored_ = down_; }
    bool ignored() const { return ignored_; }
    bool down() const { return down_; }
    bool released() const { return released_; }
    // Appena lasciato, e la pressione non era gia' servita ad altro.
    bool tapped() const { return released_ && clean_; }
    uint32_t since() const { return since_; }

   private:
    bool raw_ = false;
    bool down_ = false;
    bool released_ = false;
    bool ignored_ = false;
    bool clean_ = false;
    uint32_t changedAt_ = 0;
    uint32_t since_ = 0;
    uint32_t repeatAt_ = 0;
  };

  static float clamp(float value) { return value < MIN ? MIN : value > MAX ? MAX : value; }
  void closeInfo() { info_ = false; }
  static bool taken(bool &flag) {
    const bool was = flag;
    flag = false;
    return was;
  }

  Key minus_;
  Key power_;
  Key plus_;
  Order order_;
  bool pending_ = false;
  float value_ = 0;
  uint32_t sendAt_ = 0;
  bool stepped_ = false;  // il tasto ancora premuto ha appena cambiato la temperatura
  bool pendingBefore_ = false;
  float valueBefore_ = 0;
  int turn_ = 0;
  bool longPress_ = false;
  bool counting_ = false;
  bool pair_ = false;
  bool close_ = false;
  bool info_ = false;
  uint32_t infoUntil_ = 0;
};

}  // namespace panel
