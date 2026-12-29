#include "panel.h"

#include "board_pins.h"

#if SHELTR_HAS_DISPLAY

#include "devices.h"
#include "display.h"
#include "panel_controls.h"
#include "restart_chord.h"
#include "settings.h"
#include "zigbee_link.h"

namespace panel {

namespace {

constexpr uint32_t TARGET_CHECK_MS = 500;
constexpr uint32_t ERROR_SHOWN_MS = 4000;
// Il comando ferma il loop finche' la scheda non risponde: prima si lascia al display il
// tempo di dire che sta partendo.
constexpr uint32_t DRAW_FIRST_MS = 200;

Controls g_controls;
bool g_active = false;
bool g_locked = false;  // temperatura nascosta: i tasti - e + non la cambiano
uint32_t g_nextCheck = 0;
Controls::Order g_order;
uint32_t g_runAt = 0;
bool g_failed = false;
uint32_t g_failedUntil = 0;
RestartChord g_chord;
int g_countdown = -1;       // quello che mostra il display; -1 = nessun conto
uint32_t g_restartAt = 0;   // 0 = nessun riavvio
constexpr uint32_t RESTART_SHOWN_MS = 900;  // il tempo di leggere lo zero

const String &target() { return cfg::config().display.thermostat; }

void check() {
  g_nextCheck = millis() + TARGET_CHECK_MS;
  g_active = false;
  if (!cfg::config().display.showThermostat || !target().length()) return;
  cfg::Board *board = nullptr;
  if (cfg::findChannel(target(), &board) == nullptr || board == nullptr) return;
  g_active = board->kind == "thermostat" && !devices::isProbe(*board);
  g_locked = board->hideSetpoint;
}

bool pressed(int pin) { return digitalRead(pin) == LOW; }

// true finche' i tasti sono della combinazione di riavvio.
bool restartChord(uint32_t now) {
  if (g_restartAt != 0) {
    if (static_cast<int32_t>(now - g_restartAt) < 0) return true;
    log_w("Riavvio chiesto dai tre tasti");
    zigbee::restart();
    delay(100);
    ESP.restart();
  }
  const bool fired = g_chord.update(pressed(PIN_SW1), pressed(PIN_SW2), pressed(PIN_SW3), now);
  if (fired) g_restartAt = (now + RESTART_SHOWN_MS) | 1;
  const int countdown = fired ? 0 : g_chord.counting() ? g_chord.secondsLeft(now) : -1;
  if (countdown != g_countdown) {
    // Le pressioni con cui si e' cominciato non devono cambiare il termostato.
    if (g_countdown < 0) {
      g_controls = Controls();
      g_order = Controls::Order();
    }
    g_countdown = countdown;
    display::refresh();
  }
  return g_chord.muted() || fired;
}

}  // namespace

void begin() {
  for (int pin : {PIN_SW1, PIN_SW2, PIN_SW3}) pinMode(pin, INPUT_PULLUP);
  check();
}

void reconfigure() {
  g_controls = Controls();
  g_order = Controls::Order();
  begin();
}

bool active() { return g_active; }

bool isButton(int8_t gpio) { return gpio == PIN_SW1 || gpio == PIN_SW2 || gpio == PIN_SW3; }

bool ownsButton(int8_t gpio) { return g_active && isButton(gpio); }

bool buttonsMuted() { return g_chord.muted(); }

void loop() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_nextCheck) >= 0) check();
  if (restartChord(now) || !g_active) return;

  const devices::ThermostatState *state = devices::thermostatState(target());
  Controls::Raw raw;
  raw.minus = !g_locked && pressed(PIN_SW3);  // col display dritto, da sinistra: SW3, SW2, SW1
  raw.power = pressed(PIN_SW2);
  raw.plus = !g_locked && pressed(PIN_SW1);
  const bool wasPending = g_controls.pending();
  const float before = g_controls.pendingSetpoint();
  g_controls.update(raw, state == nullptr || state->isOn != 0, state == nullptr ? 21.0f : state->setpoint, now);
  if (g_controls.pending() != wasPending || g_controls.pendingSetpoint() != before) display::refresh();

  const Controls::Order order = g_controls.take();
  if (order.ready) {
    g_order = order;
    g_runAt = now + DRAW_FIRST_MS;
    g_failed = false;
    display::refresh();
  }
  if (!g_order.ready || static_cast<int32_t>(now - g_runAt) < 0) return;

  const devices::CommandResult result =
      devices::commandThermostat(target(), g_order.hasSetpoint, g_order.setpoint, "", g_order.power);
  g_order = Controls::Order();
  g_failed = !result.ok;
  g_failedUntil = millis() + ERROR_SHOWN_MS;
  if (!result.ok) log_w("Termostato dal display: %s", result.error.c_str());
  display::refresh();
}

bool fill(display::View &view) {
  view.countdown = g_countdown;
  if (!g_active || g_controls.info(millis())) return false;
  const devices::ThermostatState *state = devices::thermostatState(target());
  cfg::Board *board = nullptr;
  const cfg::Channel *channel = cfg::findChannel(target(), &board);
  if (channel == nullptr || board == nullptr) return false;

  view.thermostat = true;
  view.name = channel->name.c_str();
  view.locked = board->hideSetpoint;
  view.reachable = devices::boardOnline(board->address);
  if (state != nullptr) {
    view.hasRoom = state->hasTemperature;
    view.room = state->temperature;
    view.setpoint = state->setpoint;
    view.on = state->isOn != 0;
    view.running = state->isActive == 1;
    view.cooling = state->mode == "summer";
  }
  view.pending = g_controls.pending();
  if (view.pending) view.setpoint = g_controls.pendingSetpoint();
  view.sending = g_order.ready;
  if (view.sending) {
    // Si mostra gia' dove si sta andando.
    if (g_order.hasSetpoint) view.setpoint = g_order.setpoint;
    view.on = g_order.power != 0;
  }
  view.failed = g_failed && static_cast<int32_t>(millis() - g_failedUntil) < 0;
  return true;
}

}  // namespace panel

#else

namespace panel {
void begin() {}
void loop() {}
void reconfigure() {}
bool active() { return false; }
bool ownsButton(int8_t) { return false; }
bool isButton(int8_t) { return false; }
bool buttonsMuted() { return false; }
bool fill(display::View &) { return false; }
}  // namespace panel

#endif
