// Le schermate della guida del display, disegnate dallo stesso codice del firmware
// (src/display_layout.cpp). Le usa scripts/display_guide.py: per ognuna esce il nome e 64 righe
// di 128 punti.

#include <cstdio>
#include <string>

#include "display_layout.h"

using namespace display;

static void show(const char *name, const View &view) {
  Canvas canvas;
  draw(view, canvas);
  puts(name);
  for (size_t y = 0; y < 64; y++) {
    std::string row;
    for (size_t x = 0; x < WIDTH; x++) row += (canvas.pages[y / 8][x] >> (y % 8)) & 1 ? '1' : '0';
    puts(row.c_str());
  }
}

int main() {
  View network;
  network.hasTime = true;
  network.date = "29/12";
  network.time = "14:05";
  network.ssid = "Casa Rossi";
  network.ip = "192.168.1.42";
  network.host = "cerebro.local";
  network.zigbee = true;
  network.zigbeeState = "ready";
  network.devices = 7;
  network.hasMains = true;
  network.hasTemperature = true;
  network.temperature = 21.4f;
  show("rete", network);

  View hotspot;
  hotspot.hotspot = true;
  hotspot.ssid = "Cerebro-A1B2";
  hotspot.password = "esempio-123";
  hotspot.ip = "192.168.4.1";
  hotspot.hasMains = true;
  hotspot.hasTemperature = true;
  hotspot.temperature = 21.4f;
  hotspot.zigbee = true;
  show("hotspot", hotspot);

  View room = network;
  room.screen = Screen::Thermostat;
  room.name = "Soggiorno";
  room.hasRoom = true;
  room.room = 20.3f;
  room.setpoint = 21.0f;
  room.running = true;
  show("termostato", room);
  room.pages = 5;
  show("termostato-pagine", room);
  View second = room;
  second.page = 1;
  second.name = "Camera";
  second.room = 18.6f;
  second.setpoint = 18.5f;
  second.running = false;
  show("termostato-seconda", second);
  View other = room;
  other.pending = true;
  other.setpoint = 22.5f;
  show("termostato-invio", other);
  other = room;
  other.on = other.running = false;
  show("termostato-spento", other);
  other = room;
  other.locked = true;
  show("termostato-nascosto", other);

  View plug = room;
  plug.screen = Screen::Switch;
  plug.page = 2;
  plug.name = "Presa lampada";
  plug.on = true;
  show("presa-accesa", plug);
  plug.on = false;
  show("presa-spenta", plug);
  View probe = room;
  probe.screen = Screen::Probe;
  probe.page = 3;
  probe.name = "Sonda";
  probe.room = 21.4f;
  show("sonda", probe);
  View info = network;
  info.screen = Screen::Info;
  info.pages = 5;
  info.page = 4;
  info.cloud = "paired";
  info.firmware = "0.9.6";
  show("informazioni", info);

  View count = room;
  count.countdown = 7;
  count.countdownToPairing = true;
  show("conto-pairing", count);
  count.countdownToPairing = false;
  show("conto-riavvio", count);

  View pairing = room;
  pairing.pairing = true;
  pairing.pairingLeft = 172;
  show("pairing", pairing);
  pairing.pairingLeft = 148;
  pairing.found = Found::Asking;
  show("pairing-trovato", pairing);
  pairing.pairingLeft = 141;
  pairing.found = Found::Ready;
  pairing.foundName = "Presa 4F2A";
  pairing.foundAddress = 203;
  show("pairing-indirizzo", pairing);
  pairing.foundName = "Pulsante 1B07";
  pairing.foundAddress = 0;
  show("pairing-pulsante", pairing);
  pairing.found = Found::Unknown;
  pairing.foundName = "TS0601";
  show("pairing-sconosciuto", pairing);
  pairing.found = Found::None;
  pairing.pairingLeft = 0;
  show("pairing-niente", pairing);
  return 0;
}
