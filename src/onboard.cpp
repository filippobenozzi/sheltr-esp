#include "onboard.h"

#include "board_pins.h"

#if SHELTR_HAS_RELAYS

#include <Preferences.h>

#include "board_io.h"
#include "devices.h"
#include "onboard_unit.h"
#include "settings.h"

namespace onboard {

namespace {

constexpr uint32_t CHECK_MS = 500;
// La temperatura si racconta da sola solo quando si e' mossa: ogni volta il portale rilegge
// tutti i moduli. Il resto lo fa il polling normale.
constexpr uint32_t REPORT_MS = 60000;
constexpr int REPORT_TENTHS = 3;
constexpr const char *NAMESPACE = "onboard";

struct Slot {
  const char *key;
  int relay;  // -1 = la sonda
  uint8_t address;
  Unit unit;
  bool reachable;
  int reported;
  uint32_t reportedAt;
};

Slot g_slots[] = {
    {"relay1", 0, 0, Unit(), false, 0, 0},
    {"relay2", 1, 0, Unit(), false, 0, 0},
    {"probe", -1, 0, Unit(), false, 0, 0},
};
uint32_t g_nextCheck = 0;

Reading reading() {
  Reading out;
  float celsius = 0;
  out.valid = board_io::temperature(celsius);
  if (out.valid) out.tenths = static_cast<int>(lroundf(celsius * 10.0f));
  return out;
}

Slot *slotAt(uint8_t address) {
  if (address == 0) return nullptr;
  for (Slot &slot : g_slots) {
    if (slot.address == address && slot.unit.mode() != Unit::Mode::None) return &slot;
  }
  return nullptr;
}

Unit::Memory recall(const char *key) {
  Unit::Memory memory;
  Preferences prefs;
  if (!prefs.begin(NAMESPACE, true)) return memory;
  Unit::Memory saved;
  if (prefs.getBytesLength(key) == sizeof(saved) && prefs.getBytes(key, &saved, sizeof(saved)) == sizeof(saved)) memory = saved;
  prefs.end();
  return memory;
}

void remember(const Slot &slot) {
  Preferences prefs;
  if (!prefs.begin(NAMESPACE, false)) return;
  prefs.putBytes(slot.key, &slot.unit.memory(), sizeof(Unit::Memory));
  prefs.end();
}

void drive(const Slot &slot) {
  if (slot.relay >= 0) board_io::setRelay(slot.relay, slot.unit.relay());
}

const __FlashStringHelper *probeError() { return F("La sonda di temperatura non risponde"); }

// Aggiorna lo stato del gateway (e da li' MQTT, portale e display).
void report(Slot &slot, const Reading &probe) {
  uint8_t g[protocol::G_LEN];
  slot.reachable = slot.unit.poll(probe, g);
  slot.reported = probe.tenths;
  slot.reportedAt = millis();
  if (!slot.reachable) {
    devices::setBoardOnline(slot.address, false, probeError());
    return;
  }
  uint8_t raw[protocol::FRAME_LEN];
  protocol::build(slot.address, protocol::CMD_POLL, g, protocol::G_LEN, raw);
  protocol::Frame frame;
  if (protocol::parse(raw, frame)) devices::applyPollFrame(frame);
}

}  // namespace

void begin() { configChanged(); }

void configChanged() {
  for (Slot &slot : g_slots) {
    const cfg::Board *board = cfg::findBoardOnboard(slot.key);
    Unit::Mode mode = Unit::Mode::None;
    if (board != nullptr) {
      mode = slot.relay < 0 ? Unit::Mode::Probe : board->kind == "thermostat" ? Unit::Mode::Thermostat : Unit::Mode::Switch;
    }
    const uint8_t address = board != nullptr ? board->address : 0;
    if (mode == slot.unit.mode() && address == slot.address) continue;
    if (slot.address != 0 && slot.address != address) devices::setBoardOnline(slot.address, false, "");
    slot.address = address;
    if (mode != slot.unit.mode()) {
      // Cambiando funzione il rele' si apre: un termostato ricomincia da cio' che ricordava.
      slot.unit.setMode(mode, mode == Unit::Mode::Thermostat ? recall(slot.key) : Unit::Memory());
      drive(slot);
    }
    if (mode != Unit::Mode::None) report(slot, reading());
  }
}

void loop() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_nextCheck) < 0) return;
  g_nextCheck = now + CHECK_MS;

  const Reading probe = reading();
  const int differential = static_cast<int>(lroundf(cfg::config().onboard.differential * 10.0f));
  for (Slot &slot : g_slots) {
    const Unit::Mode mode = slot.unit.mode();
    if (mode != Unit::Mode::Thermostat && mode != Unit::Mode::Probe) continue;
    const bool switched = slot.unit.regulate(probe, differential, now);
    if (switched) {
      drive(slot);
      log_i("%s: %s a %.1f gradi", slot.key, slot.unit.relay() ? "acceso" : "spento", probe.tenths / 10.0f);
    }
    const bool moved = abs(probe.tenths - slot.reported) >= REPORT_TENTHS && now - slot.reportedAt >= REPORT_MS;
    if (switched || probe.valid != slot.reachable || (probe.valid && moved)) report(slot, probe);
  }
}

bool handles(uint8_t address) { return slotAt(address) != nullptr; }

SheltrBus::Result transact(const uint8_t *raw, bool waitResponse) {
  SheltrBus::Result result;
  result.requestHex = protocol::toHex(raw);
  result.retryable = false;  // la risposta e' gia' definitiva
  protocol::Frame request;
  Slot *slot = slotAt(raw[1]);
  if (slot == nullptr || !protocol::parse(raw, request)) {
    result.error = F("Comando non valido");
    return result;
  }
  uint8_t reply[protocol::FRAME_LEN];
  if (request.command == protocol::CMD_POLL) {
    uint8_t g[protocol::G_LEN];
    if (!slot->unit.poll(reading(), g)) {
      result.error = probeError();
      return result;
    }
    protocol::build(request.address, protocol::CMD_POLL, g, protocol::G_LEN, reply);
  } else {
    bool changed = false;
    if (!slot->unit.command(request.command, request.g, changed)) {
      result.error = slot->relay < 0 ? F("È una sonda: misura soltanto") : F("Comando non previsto per questo relè");
      return result;
    }
    if (changed) remember(*slot);
    // Un termostato decide subito: chi ha appena alzato la temperatura vede scattare il rele'.
    slot->unit.regulate(reading(), static_cast<int>(lroundf(cfg::config().onboard.differential * 10.0f)), millis());
    drive(*slot);
    memcpy(reply, raw, protocol::FRAME_LEN);  // come le schede vere: il comando ripetuto
  }
  result.ok = true;
  if (!waitResponse) return result;
  result.hasFrame = protocol::parse(reply, result.frame);
  result.responseHex = protocol::toHex(reply);
  return result;
}

}  // namespace onboard

#else

namespace onboard {
void begin() {}
void loop() {}
bool handles(uint8_t) { return false; }
SheltrBus::Result transact(const uint8_t *, bool) { return SheltrBus::Result(); }
void configChanged() {}
}  // namespace onboard

#endif
