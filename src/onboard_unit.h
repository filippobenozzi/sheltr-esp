#pragma once

// Un rele' o la sonda a bordo del Cerebro Remote visti come una scheda del protocollo 1.6:
// comandi, risposta al polling e, per un rele' che fa da termostato, quando chiudere il
// contatto. Non dipende da Arduino: si prova sull'host (test/onboard_host_test.cpp).
//
// Nella risposta al polling G10 porta i decimi del setpoint, come per i dispositivi Zigbee, e
// nel bit 4 la stagione, che le schede vere non dicono.

#include <stdint.h>
#include <string.h>

namespace onboard {

// Sonda in decimi di grado, gia' corretta.
struct Reading {
  bool valid = false;
  int tenths = 0;
};

class Unit {
 public:
  enum class Mode : uint8_t { None, Switch, Thermostat, Probe };

  // Cio' che un termostato ricorda anche senza corrente.
  struct Memory {
    int16_t setpoint = 210;
    bool on = false;
    bool summer = false;
  };

  static constexpr uint8_t SEASON_BIT = 0x10;
  // Fra uno scatto automatico e l'altro: caldaia e contatti non vanno accesi e spenti di continuo.
  static constexpr uint32_t MIN_SWITCH_MS = 60000;
  static constexpr int MIN_SETPOINT = 50;
  static constexpr int MAX_SETPOINT = 300;

  Mode mode() const { return mode_; }
  bool relay() const { return relay_; }
  const Memory &memory() const { return memory_; }

  void setMode(Mode mode, const Memory &memory) {
    mode_ = mode;
    memory_ = memory;
    if (memory_.setpoint < MIN_SETPOINT || memory_.setpoint > MAX_SETPOINT) memory_.setpoint = Memory().setpoint;
    relay_ = false;
    commanded_ = true;
    switchedAt_ = 0;
  }

  // Esegue un comando del bus. false = questa scheda non lo prevede. `changed`: la memoria va salvata.
  bool command(uint8_t code, const uint8_t *g, bool &changed) {
    changed = false;
    if (mode_ == Mode::Switch) {
      if (code != 0x51 && code != 0x57) return false;  // canale 1, o tutti
      switch (g[0]) {
        case 0x41: relay_ = true; return true;
        case 0x53: relay_ = false; return true;
        case 0x54:
        case 0x55:
          if (code == 0x57) return false;
          relay_ = !relay_;
          return true;
        default: return false;
      }
    }
    if (mode_ != Mode::Thermostat) return false;
    Memory next = memory_;
    if (code == 0x5A) {
      const int tenths = g[0] * 10 + (g[1] > 9 ? 9 : g[1]);
      next.on = tenths > 0;
      if (next.on) next.setpoint = static_cast<int16_t>(tenths < MIN_SETPOINT ? MIN_SETPOINT : tenths > MAX_SETPOINT ? MAX_SETPOINT : tenths);
    } else if (code == 0x6B && g[0] <= 1) {
      next.summer = g[0] == 1;
    } else {
      return false;
    }
    changed = next.on != memory_.on || next.setpoint != memory_.setpoint || next.summer != memory_.summer;
    memory_ = next;
    commanded_ = commanded_ || changed;
    return true;
  }

  // Termostato: decide il rele'. Ritorna true se e' scattato. Senza sonda resta aperto.
  bool regulate(const Reading &probe, int differential, uint32_t now) {
    if (mode_ != Mode::Thermostat) return false;
    bool wanted = false;
    if (memory_.on && probe.valid) {
      // Quanto manca al setpoint: positivo = c'e' da scaldare (o da raffrescare).
      const int gap = memory_.summer ? probe.tenths - memory_.setpoint : memory_.setpoint - probe.tenths;
      wanted = gap >= (differential < 1 ? 1 : differential) || (relay_ && gap > 0);
      const bool recent = switchedAt_ != 0 && now - switchedAt_ < MIN_SWITCH_MS;
      if (wanted != relay_ && recent && !commanded_) wanted = relay_;
      commanded_ = false;
    }
    if (wanted == relay_) return false;
    relay_ = wanted;
    switchedAt_ = now ? now : 1;
    return true;
  }

  // G1..G10 della risposta al polling. false = la sonda serve e non risponde.
  bool poll(const Reading &probe, uint8_t *g) const {
    memset(g, 0, 10);
    if (mode_ == Mode::None) return false;
    const bool measures = mode_ != Mode::Switch;
    if (measures && !probe.valid) return false;
    g[0] = static_cast<uint8_t>(0x30 | (measures ? 8 : 3));  // release 3: 1IO o termostato
    g[1] = relay_ ? 1 : 0;
    g[2] = 0xFF;  // nessun ingresso attivo
    g[6] = 0x2B;
    if (measures) {
      const int size = probe.tenths < 0 ? -probe.tenths : probe.tenths;
      g[4] = static_cast<uint8_t>(size / 10);
      g[5] = static_cast<uint8_t>(size % 10);
      if (probe.tenths < 0) g[6] = 0x2D;
    }
    if (mode_ == Mode::Thermostat) {
      if (memory_.on) {
        g[8] = static_cast<uint8_t>(memory_.setpoint / 10);
        g[9] = static_cast<uint8_t>(memory_.setpoint % 10);
      }
      if (memory_.summer) g[9] |= SEASON_BIT;
    }
    return true;
  }

 private:
  Mode mode_ = Mode::None;
  Memory memory_;
  bool relay_ = false;
  bool commanded_ = false;  // appena regolato: si agisce subito
  uint32_t switchedAt_ = 0;
};

}  // namespace onboard
