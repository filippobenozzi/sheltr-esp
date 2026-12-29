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
String g_target;         // termostato della pagina che si guarda; vuoto = modalita' spenta
unsigned g_page = 0;
unsigned g_pages = 0;    // quelli scelti che esistono ancora
bool g_locked = false;  // temperatura nascosta: i tasti - e + non la cambiano
uint32_t g_nextCheck = 0;
Controls::Order g_order;
String g_orderFor;
uint32_t g_runAt = 0;
String g_failedFor;  // vuoto = l'ultimo comando e' andato
uint32_t g_failedUntil = 0;
RestartChord g_chord;
int g_countdown = -1;       // quello che mostra il display; -1 = nessun conto
uint32_t g_restartAt = 0;   // 0 = nessun riavvio
constexpr uint32_t RESTART_SHOWN_MS = 900;  // il tempo di leggere lo zero

cfg::Board *thermostatBoard(const String &id) {
  cfg::Board *board = nullptr;
  if (!id.length() || cfg::findChannel(id, &board) == nullptr || board == nullptr) return nullptr;
  return board->kind == "thermostat" && !devices::isProbe(*board) ? board : nullptr;
}

// Conta le pagine e ritrova quella che si sta guardando; se non c'e' piu' si torna alla prima.
// `step` passa alla successiva.
void check(unsigned step = 0) {
  g_nextCheck = millis() + TARGET_CHECK_MS;
  const cfg::DisplayCfg &display = cfg::config().display;
  g_pages = 0;
  unsigned page = 0;
  if (display.showThermostat) {
    for (const String &id : display.thermostats) {
      if (thermostatBoard(id) == nullptr) continue;
      if (id == g_target) page = g_pages + step;
      g_pages++;
    }
  }
  g_page = g_pages == 0 ? 0 : page % g_pages;
  unsigned at = 0;
  String target;
  for (const String &id : display.thermostats) {
    const cfg::Board *board = g_pages == 0 ? nullptr : thermostatBoard(id);
    if (board == nullptr || at++ != g_page) continue;
    target = id;
    g_locked = board->hideSetpoint;
    break;
  }
  g_target = target;
}

// Esegue il comando in attesa.
void runOrder() {
  const devices::CommandResult result =
      devices::commandThermostat(g_orderFor, g_order.hasSetpoint, g_order.setpoint, "", g_order.power);
  g_order = Controls::Order();
  g_failedFor = result.ok ? String() : g_orderFor;
  g_failedUntil = millis() + ERROR_SHOWN_MS;
  if (!result.ok) log_w("Termostato dal display: %s", result.error.c_str());
  display::refresh();
}

void queue(const Controls::Order &order, uint32_t now) {
  if (g_order.ready) runOrder();  // ce n'era gia' uno: non si perde
  g_order = order;
  g_orderFor = g_target;
  g_runAt = now + DRAW_FIRST_MS;
  g_failedFor = "";
  display::refresh();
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

bool active() { return g_pages > 0; }

bool isButton(int8_t gpio) { return gpio == PIN_SW1 || gpio == PIN_SW2 || gpio == PIN_SW3; }

bool ownsButton(int8_t gpio) { return active() && isButton(gpio); }

bool buttonsMuted() { return g_chord.muted(); }

void loop() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_nextCheck) >= 0) check();
  if (restartChord(now) || !active()) return;

  const devices::ThermostatState *state = devices::thermostatState(g_target);
  Controls::Raw raw;
  raw.minus = pressed(PIN_SW3);  // col display dritto, da sinistra: SW3, SW2, SW1
  raw.power = pressed(PIN_SW2);
  raw.plus = pressed(PIN_SW1);
  raw.locked = g_locked;
  const bool wasPending = g_controls.pending();
  const float before = g_controls.pendingSetpoint();
  g_controls.update(raw, state == nullptr || state->isOn != 0, state == nullptr ? 21.0f : state->setpoint, now);
  if (g_controls.pending() != wasPending || g_controls.pendingSetpoint() != before) display::refresh();

  const bool turn = g_controls.takeTurn() && g_pages > 1;
  if (turn) g_controls.sendNow();
  const Controls::Order order = g_controls.take();
  if (order.ready) queue(order, now);
  if (turn) {
    check(1);
    display::refresh();
  }
  if (g_order.ready && static_cast<int32_t>(now - g_runAt) >= 0) runOrder();
}

bool fill(display::View &view) {
  view.countdown = g_countdown;
  if (!active() || g_controls.info(millis())) return false;
  const devices::ThermostatState *state = devices::thermostatState(g_target);
  cfg::Board *board = nullptr;
  const cfg::Channel *channel = cfg::findChannel(g_target, &board);
  if (channel == nullptr || board == nullptr) return false;

  view.thermostat = true;
  view.name = channel->name.c_str();
  view.page = g_page;
  view.pages = g_pages;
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
  view.sending = g_order.ready && g_orderFor == g_target;
  if (view.sending) {
    // Si mostra gia' dove si sta andando.
    if (g_order.hasSetpoint) view.setpoint = g_order.setpoint;
    view.on = g_order.power != 0;
  }
  view.failed = g_failedFor == g_target && static_cast<int32_t>(millis() - g_failedUntil) < 0;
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
