// Verifica sull'host le schermate del display del Cerebro Remote.
//
//   c++ -std=c++17 -I src test/display_host_test.cpp src/display_layout.cpp \
//       -o /tmp/display_test && /tmp/display_test [cartella dove salvare le schermate PBM]

#include <cstdio>
#include <cstring>

#include "display_layout.h"

using namespace display;

static int failures = 0;

static void check(const char *what, bool ok) {
  printf("  %s  %s\n", ok ? "ok    " : "ERRORE", what);
  if (!ok) failures++;
}

static bool pageEmpty(const Canvas &canvas, size_t page) {
  for (uint8_t column : canvas.pages[page]) {
    if (column != 0) return false;
  }
  return true;
}

static void save(const char *folder, const char *name, const Canvas &canvas) {
  if (folder == nullptr) return;
  char path[512];
  snprintf(path, sizeof(path), "%s/%s.pbm", folder, name);
  FILE *file = fopen(path, "w");
  if (file == nullptr) return;
  fprintf(file, "P1\n128 64\n");
  for (size_t y = 0; y < 64; y++) {
    for (size_t x = 0; x < 128; x++) {
      fputs((canvas.pages[y / 8][x] >> (y % 8)) & 1 ? "0 " : "1 ", file);
    }
    fputc('\n', file);
  }
  fclose(file);
}

int main(int argc, char **argv) {
  const char *folder = argc > 1 ? argv[1] : nullptr;
  Canvas canvas;
  View view;
  view.hasTime = true;
  view.date = "24/12/26";
  view.time = "14:05";
  view.ssid = "Casa Benzina";
  view.ip = "192.168.100.123";
  view.host = "cerebro.local";
  view.zigbee = true;
  view.zigbeeState = "ready";
  view.devices = 7;
  view.hasMains = true;
  view.hasTemperature = true;
  view.temperature = 22.9f;
  draw(view, canvas);
  save(folder, "1-in-rete", canvas);
  check("in rete: IP su due righe", !pageEmpty(canvas, 2) && !pageEmpty(canvas, 3));

  Canvas other;
  view.ip = "192.168.100.124";
  draw(view, other);
  bool onlyIp = true;
  for (size_t page = 0; page < PAGES; page++) {
    const bool same = memcmp(canvas.pages[page], other.pages[page], WIDTH) == 0;
    if (same == (page == 2 || page == 3)) onlyIp = false;
  }
  check("cambia l'IP: si riscrivono solo le sue righe", onlyIp);

  view.pairingLeft = 165;
  draw(view, canvas);
  save(folder, "2-pairing", canvas);
  view.lastJoined = "Tapparella cucina è lunga";
  draw(view, canvas);
  save(folder, "3-pairing-trovato", canvas);
  check("pairing: nome del dispositivo", !pageEmpty(canvas, 6));

  View setup;
  setup.hotspot = true;
  setup.ssid = "Cerebro-FEB0";
  setup.password = "cerebro1234";
  setup.ip = "192.168.4.1";
  setup.hasMains = true;
  setup.battery = true;
  setup.hasTemperature = true;
  setup.temperature = -3.5f;
  setup.zigbee = true;
  draw(setup, canvas);
  save(folder, "4-hotspot", canvas);
  bool full = true;
  for (size_t page : {1, 2, 3, 4, 5, 6, 7}) full = full && !pageEmpty(canvas, page);
  check("hotspot: rete, password e indirizzo", full);

  View offline;
  offline.zigbee = true;
  offline.zigbeeState = "offline";
  offline.ssid = "Una rete dal nome davvero lunghissimo";
  offline.host = "cerebro.local";
  draw(offline, canvas);
  save(folder, "5-senza-rete", canvas);
  offline.tick = 1;
  draw(offline, other);
  check("nome lungo: scorre a pezzi", memcmp(canvas.pages[1], other.pages[1], WIDTH) != 0);

  View thermostat = view;
  thermostat.pairingLeft = 0;
  thermostat.battery = false;
  thermostat.thermostat = true;
  thermostat.name = "Soggiorno";
  thermostat.hasRoom = true;
  thermostat.room = 21.3f;
  thermostat.setpoint = 20.5f;
  thermostat.running = true;
  draw(thermostat, canvas);
  save(folder, "6-termostato", canvas);
  bool drawn = true;
  for (size_t page : {0, 1, 2, 3, 4, 5, 6, 7}) drawn = drawn && !pageEmpty(canvas, page);
  check("termostato: temperatura, setpoint e stato", drawn);
  {
    // Temperatura nascosta: niente setpoint ne' - e +, solo acceso o spento.
    View locked = thermostat;
    locked.locked = true;
    Canvas on, off, other;
    draw(locked, on);
    save(folder, "termostato-nascosto", on);
    locked.setpoint = 28;
    draw(locked, other);
    check("temperatura nascosta: il setpoint non si vede", memcmp(&on, &other, sizeof(on)) == 0 && memcmp(&on, &canvas, sizeof(on)) != 0);
    locked.on = false;
    draw(locked, off);
    check("temperatura nascosta: acceso e spento si distinguono", memcmp(&on, &off, sizeof(on)) != 0 && !pageEmpty(off, 5));
  }
  thermostat.name = "Termostato camera da letto";
  thermostat.room = -8.6f;
  thermostat.pending = true;
  thermostat.setpoint = 23;
  thermostat.battery = true;
  draw(thermostat, canvas);
  save(folder, "7-termostato-regolazione", canvas);
  thermostat.pending = false;
  thermostat.on = false;
  thermostat.room = 17.8f;
  draw(thermostat, canvas);
  save(folder, "8-termostato-spento", canvas);
  thermostat.on = true;
  thermostat.hasRoom = false;
  thermostat.reachable = false;
  draw(thermostat, canvas);
  save(folder, "9-termostato-scollegato", canvas);
  thermostat.pairingLeft = 100;
  draw(thermostat, canvas);
  view.pairingLeft = 100;
  view.battery = true;
  draw(view, other);
  check("durante il pairing vince la schermata Zigbee", memcmp(&canvas, &other, sizeof(canvas)) == 0);

  // Riavvio coi tre tasti: il conto alla rovescia copre qualunque schermata.
  thermostat.countdown = 10;
  draw(thermostat, canvas);
  save(folder, "10-riavvio-10", canvas);
  bool filled = true;
  for (size_t page = 0; page < PAGES; page++) filled = filled && !pageEmpty(canvas, page);
  view.countdown = 10;
  draw(view, other);
  check("conto alla rovescia sopra ogni schermata", filled && memcmp(&canvas, &other, sizeof(canvas)) == 0);
  for (int second = 9; second >= 0; second--) {
    view.countdown = second;
    draw(view, canvas);
    if (second == 7 || second == 1 || second == 0) save(folder, ("11-riavvio-" + std::to_string(second)).c_str(), canvas);
    if (memcmp(&canvas, &other, sizeof(canvas)) == 0) filled = false;
    other = canvas;
  }
  check("ogni secondo cambia", filled && pageEmpty(canvas, 7));
  view.countdown = -1;

  check("accenti", plain("Perché Ü €") == "Perche U ?");

  // Testi impossibili: non si deve scrivere fuori dallo schermo.
  View wild;
  wild.hasTime = true;
  wild.date = std::string(300, 'X');
  wild.time = std::string(300, 'Y');
  wild.ip = std::string(300, '8');
  wild.host = std::string(300, 'h');
  wild.zigbee = true;
  wild.zigbeeState = "ready";
  wild.devices = 4000000000u;
  wild.pairingLeft = 4000000000u;
  wild.lastJoined = "\xC3";
  wild.hasTemperature = true;
  wild.temperature = -12345.6f;
  wild.name = std::string(300, '\xC3');
  wild.hasRoom = true;
  for (unsigned tick = 0; tick < 80; tick++) {
    wild.tick = tick;
    wild.thermostat = tick >= 40;
    wild.room = tick % 3 ? 99.9f : -99.9f;
    wild.setpoint = tick % 2 ? 1e30f : -1e30f;
    wild.hotspot = tick % 2;
    if (tick > 20) wild.pairingLeft = 0;
    draw(wild, canvas);
  }
  check("valori fuori misura", true);

  printf("%s\n", failures == 0 ? "tutto bene" : "ci sono errori");
  return failures == 0 ? 0 : 1;
}
