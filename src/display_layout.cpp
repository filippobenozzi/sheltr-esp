#include "display_layout.h"

#include <stdio.h>
#include <string.h>

#include "font8x8_basic.h"

namespace display {

namespace {

constexpr char DEGREE = 0x7F;

uint8_t glyphColumn(char c, int x) {
  static const unsigned char degree[8] = {0x06, 0x09, 0x09, 0x06, 0, 0, 0, 0};
  const unsigned char *glyph = c == DEGREE ? degree : font8x8_basic[c & 0x7F];
  uint8_t column = 0;
  for (int y = 0; y < 8; y++) {
    if (glyph[y] & (1 << x)) column |= static_cast<uint8_t>(1 << y);
  }
  return column;
}

// Un testo piu' lungo della riga si mostra a pezzi, uno ogni 3 secondi.
std::string fit(const std::string &text, unsigned tick) {
  if (text.size() <= COLUMNS) return text;
  const size_t parts = (text.size() + COLUMNS - 1) / COLUMNS;
  return text.substr((tick % parts) * COLUMNS, COLUMNS);
}

size_t centered(const std::string &text) { return (WIDTH - text.size() * 8) / 2; }

void print(Canvas &out, size_t page, const std::string &text, size_t left) {
  for (size_t i = 0; i < text.size(); i++) {
    for (int x = 0; x < 8; x++) {
      const size_t column = left + i * 8 + static_cast<size_t>(x);
      if (column < WIDTH) out.pages[page][column] = glyphColumn(text[i], x);
    }
  }
}

void center(Canvas &out, size_t page, const std::string &text) { print(out, page, text, centered(text)); }

// Doppia altezza: si legge da lontano e ci sta un indirizzo IP completo.
void centerTall(Canvas &out, size_t page, const std::string &text) {
  const size_t left = centered(text);
  for (size_t i = 0; i < text.size(); i++) {
    for (int x = 0; x < 8; x++) {
      const uint8_t column = glyphColumn(text[i], x);
      uint16_t tall = 0;
      for (int y = 0; y < 8; y++) {
        if (column & (1 << y)) tall |= static_cast<uint16_t>(3 << (y * 2));
      }
      const size_t at = left + i * 8 + static_cast<size_t>(x);
      if (at >= WIDTH) continue;
      out.pages[page][at] = static_cast<uint8_t>(tall & 0xFF);
      out.pages[page + 1][at] = static_cast<uint8_t>(tall >> 8);
    }
  }
}

// Testo a sinistra e a destra della stessa riga.
void split(Canvas &out, size_t page, const std::string &left, const std::string &right) {
  print(out, page, left, 0);
  print(out, page, right, WIDTH - right.size() * 8);
}

std::string clip(const std::string &text) { return text.substr(0, COLUMNS); }

std::string zigbeeLine(const View &view) {
  if (view.zigbeeState == "ready") {
    return clip("Zigbee: " + std::to_string(view.devices) + (view.devices < 100 ? " disp." : ""));
  }
  if (view.zigbeeState == "starting") return "Zigbee: avvio";
  if (view.zigbeeState == "failed") return "Zigbee: guasto";
  return "Zigbee: assente";
}

}  // namespace

std::string plain(const std::string &utf8) {
  std::string out;
  for (size_t i = 0; i < utf8.size();) {
    const uint8_t byte = static_cast<uint8_t>(utf8[i]);
    if (byte < 0x80) {
      out += byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '?';
      i++;
      continue;
    }
    const size_t length = byte >= 0xF0 ? 4 : byte >= 0xE0 ? 3 : 2;
    char mapped = '?';
    if (byte == 0xC3 && i + 1 < utf8.size()) {
      // U+00C0..U+00FF
      static const char *const table =
          "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
      mapped = table[static_cast<uint8_t>(utf8[i + 1]) & 0x3F];
    }
    out += mapped;
    i += length;
  }
  return out;
}

void draw(const View &view, Canvas &out) {
  memset(&out, 0, sizeof(out));
  const std::string ssid = plain(view.ssid);

  split(out, 0, view.hasTime ? clip(view.date) : "Cerebro", view.hasTime ? clip(view.time) : "--:--");

  if (view.pairingLeft > 0) {
    // Mentre si aggancia un dispositivo l'IP resta visibile: l'interfaccia e' aperta li'.
    center(out, 1, clip(view.ip.empty() ? "rete assente" : view.ip));
    char left[24];
    snprintf(left, sizeof(left), "PAIRING %u:%02u", view.pairingLeft / 60, view.pairingLeft % 60);
    centerTall(out, 2, clip(left));
    center(out, 5, view.lastJoined.empty() ? "In ascolto..." : "Trovato:");
    if (!view.lastJoined.empty()) center(out, 6, fit(plain(view.lastJoined), view.tick));
  } else if (view.hotspot) {
    print(out, 1, "Rete WiFi:", 0);
    center(out, 2, fit(ssid, view.tick));
    print(out, 3, "Password:", 0);
    center(out, 4, view.password.empty() ? "(nessuna)" : fit(plain(view.password), view.tick));
    centerTall(out, 5, clip(view.ip));
  } else {
    if (view.ip.empty()) {
      center(out, 1, ssid.empty() ? "Nessuna rete" : fit(ssid, view.tick));
      centerTall(out, 2, "collegamento...");
    } else {
      center(out, 1, ssid.empty() ? "Rete locale" : fit(ssid, view.tick));
      centerTall(out, 2, clip(view.ip));
    }
    center(out, 4, fit(view.host, view.tick));
    if (view.zigbee) center(out, 5, zigbeeLine(view));
  }

  std::string temperature;
  if (view.hasTemperature) {
    char text[12];
    snprintf(text, sizeof(text), "%.1f%cC", static_cast<double>(view.temperature), DEGREE);
    temperature = text;
  }
  split(out, 7, !view.hasMains ? "" : view.battery ? "BATTERIA" : "RETE", temperature);
}

}  // namespace display
