#pragma once

// Impaginazione del display 128x64 del Cerebro Remote: da cosa c'e' da dire ai pixel.
// Non dipende da Arduino, cosi' le schermate si possono guardare e verificare sull'host
// (test/display_host_test.cpp).

#include <stddef.h>
#include <stdint.h>

#include <string>

namespace display {

constexpr size_t PAGES = 8;     // righe di 8 pixel
constexpr size_t WIDTH = 128;
constexpr size_t COLUMNS = 16;  // caratteri per riga

struct View {
  bool hasTime = false;
  std::string date;  // "24/12/26"
  std::string time;  // "14:05"

  bool hotspot = false;  // configurazione via WiFi: si mostrano rete e password
  std::string ssid;      // hotspot, oppure rete a cui si e' collegati
  std::string password;
  std::string ip;        // vuoto = non collegato
  std::string host;      // "cerebro.local"

  bool zigbee = false;
  std::string zigbeeState;  // ready | starting | failed | offline
  unsigned devices = 0;
  unsigned pairingLeft = 0;  // secondi
  std::string lastJoined;

  bool hasMains = false;
  bool battery = false;
  bool hasTemperature = false;
  float temperature = 0;

  unsigned tick = 0;  // avanza di uno ogni 3 s: scorre i testi troppo lunghi
};

struct Canvas {
  uint8_t pages[PAGES][WIDTH];
};

void draw(const View &view, Canvas &out);

// Testo mostrabile: le lettere accentate perdono l'accento, il resto diventa '?'.
std::string plain(const std::string &utf8);

}  // namespace display
