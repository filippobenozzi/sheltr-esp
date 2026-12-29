#include "panel.h"

#include "board_pins.h"

#if SHELTR_HAS_DISPLAY

#include <vector>

#include "devices.h"
#include "display.h"
#include "pairing_screen.h"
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

using display::Screen;

Controls g_controls;
String g_target;  // canale della pagina che si guarda; vuoto = informazioni, o pagine spente
Screen g_screen = Screen::Network;
unsigned g_page = 0;
unsigned g_pages = 0;   // canali scelti che esistono ancora, piu' le informazioni; 0 = pagine spente
bool g_locked = false;  // niente temperatura da regolare: - e + cambiano pagina
uint32_t g_nextCheck = 0;
Controls::Order g_order;
String g_orderFor;
uint32_t g_runAt = 0;
String g_failedFor;  // vuoto = l'ultimo comando e' andato
uint32_t g_failedUntil = 0;
RestartChord g_chord;
int g_countdown = -1;       // quello che mostra il display; -1 = nessun conto
uint32_t g_restartAt = 0;   // 0 = nessun riavvio
PairingScreen g_pairing;
int g_pairingIn = -1;       // conto alla rovescia del pairing; -1 = nessuno
constexpr uint16_t PAIRING_S = 180;
// I tre tasti si premono insieme, ma non nello stesso istante; quello centrale puo' essere
// l'inizio di una pressione lunga.
constexpr uint32_t CHORD_WAIT_MS = 400;
constexpr uint32_t CENTER_WAIT_MS = Controls::LONG_PRESS_MS + 200;
constexpr uint32_t RESTART_SHOWN_MS = 900;  // il tempo di leggere lo zero

// Che cosa si vede nella pagina di un canale; Network = niente, non c'e' piu' o non e' da display.
Screen screenOf(const String &id, bool &locked) {
  cfg::Board *board = nullptr;
  locked = true;
  if (!id.length() || cfg::findChannel(id, &board) == nullptr || board == nullptr) return Screen::Network;
  if (board->kind == "light") return Screen::Switch;
  if (board->kind != "thermostat") return Screen::Network;
  if (devices::isProbe(*board)) return Screen::Probe;
  locked = board->hideSetpoint;
  return Screen::Thermostat;
}

// Conta le pagine e ritrova quella che si sta guardando; se non c'e' piu' si torna alla prima.
// In fondo ci sono sempre le informazioni. `step`: di quante pagine spostarsi.
void check(int step = 0) {
  g_nextCheck = millis() + TARGET_CHECK_MS;
  struct Page {
    String id;
    Screen screen;
    bool locked;
  };
  std::vector<Page> pages;
  if (cfg::config().display.showPages) {
    for (const String &id : cfg::config().display.pages) {
      bool locked = true;
      const Screen screen = screenOf(id, locked);
      if (screen != Screen::Network) pages.push_back({id, screen, locked});
    }
  }
  if (!pages.empty()) pages.push_back({"", Screen::Info, true});
  g_pages = pages.size();
  if (g_pages == 0) {
    g_page = 0;
    g_target = "";
    g_screen = Screen::Network;
    return;
  }
  unsigned page = 0;
  for (unsigned i = 0; i < g_pages; i++) {
    if (pages[i].id == g_target && pages[i].screen == g_screen) page = i;
  }
  g_page = (page + g_pages + step) % g_pages;
  g_target = pages[g_page].id;
  g_screen = pages[g_page].screen;
  g_locked = pages[g_page].locked;
}

bool isOn() {
  if (g_screen == Screen::Switch) {
    const devices::LightState *state = devices::lightState(g_target);
    return state != nullptr && state->isOn == 1;
  }
  const devices::ThermostatState *state = devices::thermostatState(g_target);
  return state == nullptr || state->isOn != 0;
}

// Esegue il comando in attesa.
void runOrder() {
  bool locked = false;
  const devices::CommandResult result =
      screenOf(g_orderFor, locked) == Screen::Switch
          ? devices::commandLight(g_orderFor, g_order.power == 1 ? "on" : "off")
          : devices::commandThermostat(g_orderFor, g_order.hasSetpoint, g_order.setpoint, "", g_order.power);
  g_order = Controls::Order();
  g_failedFor = result.ok ? String() : g_orderFor;
  g_failedUntil = millis() + ERROR_SHOWN_MS;
  if (!result.ok) log_w("Comando dal display: %s", result.error.c_str());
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

// Tenendo premuto il tasto centrale si puo' arrivare al pairing.
bool mayPair() { return !g_pairing.visible() && display::present() && zigbee::ready(); }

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
    // Le pressioni con cui si e' cominciato non devono comandare niente.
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

bool muted(int8_t gpio) {
  return g_chord.muted() || (gpio == PIN_SW2 && (g_pairingIn >= 0 || g_pairing.visible()));
}

uint32_t decideAfterMs(int8_t gpio) { return gpio == PIN_SW2 && mayPair() ? CENTER_WAIT_MS : CHORD_WAIT_MS; }

void loop() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_nextCheck) >= 0) check();
  g_pairing.update(zigbee::pairingLeft(), zigbee::joinedAt(), now);
  if (restartChord(now)) {
    g_pairingIn = -1;
    return;
  }

  const devices::ThermostatState *state =
      g_screen == Screen::Thermostat ? devices::thermostatState(g_target) : nullptr;
  Controls::Raw raw;
  raw.power = pressed(PIN_SW2);  // col display dritto, da sinistra: SW3, SW2, SW1
  if (active()) {
    raw.minus = pressed(PIN_SW3);
    raw.plus = pressed(PIN_SW1);
    raw.locked = g_locked;
    raw.passive = g_screen == Screen::Probe || g_screen == Screen::Info;
  }
  raw.covered = g_pairing.visible();
  raw.pairing = mayPair();
  const bool wasPending = g_controls.pending();
  const float before = g_controls.pendingSetpoint();
  g_controls.update(raw, isOn(), state == nullptr ? 21.0f : state->setpoint, now);
  if (g_controls.pending() != wasPending || g_controls.pendingSetpoint() != before) display::refresh();

  const int pairingIn = g_controls.countdown(now);
  if (pairingIn != g_pairingIn) {
    g_pairingIn = pairingIn;
    display::refresh();
  }
  String error;
  if (g_controls.takePair()) {
    if (!zigbee::pair(PAIRING_S, error)) g_controls.openInfo(now);  // li' si legge lo stato della rete Zigbee
    log_i("Pairing Zigbee dal tasto%s%s", error.length() ? ": " : "", error.c_str());
    display::refresh();
  }
  if (g_controls.takeClose()) {
    if (zigbee::pairingLeft() > 0) zigbee::pair(0, error);
    g_pairing.dismiss();
    display::refresh();
  }
  if (!active()) {  // i tasti sono ingressi (vedi inputs.cpp)
    g_controls.take();
    return;
  }

  const int turn = g_controls.takeTurn();
  if (turn != 0) g_controls.sendNow();
  const Controls::Order order = g_controls.take();
  if (order.ready) queue(order, now);
  if (turn != 0) {
    check(turn);
    display::refresh();
  }
  if (g_order.ready && static_cast<int32_t>(now - g_runAt) >= 0) runOrder();
}

void fill(display::View &view) {
  view.countdown = g_countdown >= 0 ? g_countdown : g_pairingIn;
  view.countdownToPairing = g_countdown < 0;

  view.pairing = g_pairing.visible();
  view.pairingLeft = zigbee::pairingLeft();
  zigbee::Joined joined;
  if (view.pairing && zigbee::joined(joined)) {
    view.found = joined.stage == "ready"    ? display::Found::Ready
                 : joined.stage == "failed" ? display::Found::Unknown
                                            : display::Found::Asking;
    view.foundName = (joined.stage == "ready" ? joined.name : joined.model).c_str();
    view.foundAddress = joined.address;
  }

  if (!active() || g_controls.info(millis())) return;
  view.page = g_page;
  view.pages = g_pages;
  if (g_screen == Screen::Info) {
    view.screen = Screen::Info;
    return;
  }
  cfg::Board *board = nullptr;
  const cfg::Channel *channel = cfg::findChannel(g_target, &board);
  if (channel == nullptr || board == nullptr) return;

  view.screen = g_screen;
  view.name = channel->name.c_str();
  view.locked = g_locked;
  view.reachable = devices::boardOnline(board->address);
  if (g_screen == Screen::Switch) {
    const devices::LightState *state = devices::lightState(g_target);
    view.known = state != nullptr && state->isOn >= 0;
    view.on = view.known && state->isOn == 1;
  } else if (const devices::ThermostatState *state = devices::thermostatState(g_target)) {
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
bool muted(int8_t) { return false; }
uint32_t decideAfterMs(int8_t) { return 0; }
void fill(display::View &) {}
}  // namespace panel

#endif
