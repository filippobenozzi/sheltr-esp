// Profili orari dei termostati sul computer, con il motore vero (src/schedules.cpp).
// Si compila da una copia, cosi' gli #include trovano le controfigure in test/stubs:
//   mkdir -p /tmp/orari && cp src/schedules.* /tmp/orari
//   g++ -std=c++17 -I /tmp/orari -I test/stubs test/schedules_host_test.cpp /tmp/orari/schedules.cpp
#include "schedules.h"

#include <map>

#include "devices.h"
#include "sequences.h"
#include "settings.h"
#include "zigbee_link.h"

static uint32_t g_millis = 0;
static time_t g_now = 0;
static cfg::Config g_config;
static std::map<String, devices::ThermostatState> g_states;
static bool g_answers = true;
static bool g_heatingOnly = false;
static int g_commands = 0;
static int g_checks = 0;
static int g_errors = 0;

uint32_t millis() { return g_millis; }
time_t fakeTime(time_t *) { return g_now; }
cfg::Config &cfg::config() { return g_config; }
bool devices::timeSynced() { return true; }
const devices::ThermostatState *devices::thermostatState(const String &id) {
  auto found = g_states.find(id);
  return found == g_states.end() ? nullptr : &found->second;
}
devices::CommandResult devices::commandLight(const String &, const String &) { return {}; }
devices::CommandResult devices::commandShutter(const String &, const String &) { return {}; }
devices::CommandResult devices::commandThermostat(const String &id, bool, float setpoint, const String &mode,
                                                  int8_t power, bool) {
  g_commands++;
  CommandResult result;
  result.ok = g_answers && !(g_heatingOnly && mode == "summer");
  if (!result.ok) return result;
  ThermostatState &state = g_states[id];
  state.setpoint = setpoint;
  state.mode = mode;
  state.isOn = power == 0 ? 0 : 1;
  return result;
}
bool sequences::start(const String &, const String &, String &) { return true; }
bool zigbee::isHeatingOnly(const String &) { return g_heatingOnly; }

static void check(const char *what, bool ok) {
  g_checks++;
  if (ok) return;
  g_errors++;
  printf("  ERRORE: %s\n", what);
}

// Lunedi' 5 gennaio 2026, UTC. Fa girare il motore come il loop vero, un giro ogni 20 secondi.
static const time_t MONDAY = 1767571200;
static void at(int day, int hour, int minute) {
  const time_t target = MONDAY + ((day * 24L + hour) * 60 + minute) * 60;
  if (target < g_now) g_now = target;
  while (g_now < target) {
    g_now += 20;
    g_millis += 20000;
    schedules::loop();
  }
}

static devices::ThermostatState &wall() { return g_states["t-c1"]; }
static bool isOnAt(float setpoint) { return wall().isOn == 1 && std::fabs(wall().setpoint - setpoint) < 0.01f; }

static cfg::ProfileEntry band(const char *from, const char *to, float setpoint, uint8_t days = 0x7F) {
  cfg::ProfileEntry entry;
  entry.from = from;
  entry.to = to;
  entry.setpoint = setpoint;
  entry.days = days;
  return entry;
}

static cfg::Profile &setup(std::vector<cfg::ProfileEntry> entries) {
  cfg::Board board;
  board.id = "t";
  board.kind = "thermostat";
  board.address = 200;
  board.channels.resize(1);
  board.channels[0].profile.enabled = true;
  board.channels[0].profile.entries = std::move(entries);
  g_config.boards = {board};
  return g_config.boards[0].channels[0].profile;
}

int main() {
  setenv("TZ", "UTC", 1);
  tzset();
  g_now = MONDAY;
  cfg::Profile &profile = setup({band("06:30", "08:30", 21), band("17:00", "20:00", 21), band("20:00", "22:30", 21)});

  at(0, 6, 0);
  check("fuori fascia: antigelo", isOnAt(5));
  g_commands = 0;
  at(0, 6, 25);
  check("niente comandi inutili", g_commands == 0);
  wall().isOn = 0;
  wall().setpoint = 21;  // l'ultima temperatura e' proprio quella della fascia che arriva
  at(0, 6, 29);
  check("spento fuori fascia: resta spento", wall().isOn == 0 && g_commands == 0);
  at(0, 6, 31);
  check("inizia la fascia: si riaccende", isOnAt(21) && g_commands == 1);

  wall().isOn = 0;
  at(0, 8, 29);
  check("spento durante la fascia: resta spento", wall().isOn == 0 && g_commands == 1);
  at(0, 8, 31);
  check("finita la fascia: antigelo", isOnAt(5));
  at(0, 17, 1);
  wall().isOn = 0;
  at(0, 19, 59);
  check("spento nella fascia della sera", wall().isOn == 0);
  at(0, 20, 1);
  check("fascia attaccata con la stessa temperatura: si riaccende", isOnAt(21));

  // Il termostato non risponde all'inizio della fascia.
  at(1, 6, 0);
  wall().isOn = 0;
  g_answers = false;
  at(1, 7, 0);
  check("non risponde: ancora spento", wall().isOn == 0);
  g_answers = true;
  at(1, 7, 1);
  check("torna a rispondere: si accende", isOnAt(21));

  // A batteria: accettato subito, ma dopo un quarto d'ora non era mai arrivato.
  g_commands = 0;
  schedules::commandLost(200);
  wall().isOn = 0;
  at(1, 7, 2);
  check("accensione persa: si riprova", isOnAt(21) && g_commands == 1);
  wall().isOn = 0;
  schedules::commandLost(200);
  at(1, 7, 10);
  check("spegnimento perso: non si riaccende", wall().isOn == 0);
  wall().isOn = 1;
  schedules::commandLost(77);
  wall().isOn = 0;
  at(1, 7, 11);
  check("comando perso di un altro termostato: non c'entra", wall().isOn == 0);

  // Correzione a mano e stato cambiato: come prima, vale la fascia.
  wall().isOn = 1;
  wall().setpoint = 24;
  at(1, 7, 12);
  check("acceso con un altro valore: torna quello della fascia", isOnAt(21));

  // Profilo spento, riacceso, cambiato.
  profile.enabled = false;
  wall().isOn = 0;
  at(1, 17, 30);
  check("profilo disattivato: non tocca niente", wall().isOn == 0);
  profile.enabled = true;
  at(1, 17, 31);
  check("profilo attivato durante la fascia: si accende", isOnAt(21));
  profile.enabled = false;
  at(1, 17, 32);
  wall().isOn = 0;
  profile.enabled = true;
  at(1, 17, 33);
  check("disattivato e riattivato nella stessa fascia: si accende", isOnAt(21));
  wall().isOn = 0;
  profile.entries[1].setpoint = 19.5f;
  at(1, 17, 34);
  check("fascia modificata: vale come nuova", isOnAt(19.5f));

  // A cavallo della mezzanotte e tutto il giorno.
  setup({band("22:00", "06:00", 18)});
  at(2, 22, 1);
  check("notte: iniziata", isOnAt(18));
  wall().isOn = 0;
  at(3, 5, 59);
  check("notte: a mezzanotte e' la stessa fascia", wall().isOn == 0);
  at(3, 22, 1);
  check("la notte dopo si riaccende", isOnAt(18));
  setup({band("00:00", "00:00", 20)});
  at(4, 12, 0);
  wall().isOn = 0;
  at(4, 23, 59);
  check("tutto il giorno: resta spento oggi", wall().isOn == 0);
  at(5, 0, 1);
  check("tutto il giorno: domani si riaccende", isOnAt(20));

  // Solo riscaldamento con una fascia salvata come estate.
  g_heatingOnly = true;
  setup({band("08:00", "09:00", 22)}).entries[0].mode = "summer";
  at(5, 8, 1);
  check("solo caldo: la fascia vale in inverno", isOnAt(22) && wall().mode == "winter");

  g_heatingOnly = false;

  // Stagione e temperatura fisse: in ogni fascia quelle, fuori fascia fermo.
  setup({band("12:00", "13:00", 18)});
  g_config.boards[0].fixedSetpoint = 21.5f;
  at(5, 12, 1);
  check("temperatura fissa: vale nella fascia", isOnAt(21.5f) && wall().mode == "winter");
  at(5, 13, 1);
  check("temperatura fissa: fuori fascia antigelo", isOnAt(5) && wall().mode == "winter");
  g_config.boards[0].fixedMode = "summer";
  g_config.boards[0].fixedSetpoint = 0;
  at(6, 12, 1);
  check("sempre estate: la fascia raffresca", isOnAt(18) && wall().mode == "summer");
  at(6, 13, 1);
  check("sempre estate: fuori fascia non raffresca", isOnAt(30) && wall().mode == "summer");
  g_commands = 0;
  at(6, 14, 0);
  check("fuori fascia: un comando solo", g_commands == 0);

  // Stato mai letto: si comanda comunque.
  g_states.clear();
  setup({band("10:00", "11:00", 21)});
  at(7, 9, 0);
  g_states.clear();
  g_states["t-c1"];
  at(7, 10, 1);
  check("stato sconosciuto a inizio fascia: si accende", isOnAt(21));

  printf("%d verifiche, %d errori\n", g_checks, g_errors);
  return g_errors ? 1 : 0;
}
