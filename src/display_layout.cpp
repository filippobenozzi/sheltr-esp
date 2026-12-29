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
std::string fit(const std::string &text, unsigned tick, size_t columns = COLUMNS) {
  if (text.size() <= columns) return text;
  const size_t parts = (text.size() + columns - 1) / columns;
  return text.substr((tick % parts) * columns, columns);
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

// Numero grande, 24 pixel di altezza: la temperatura si legge da lontano. Le cifre sono
// disegnate a segmenti, piu' pulite del carattere normale ingrandito.
size_t bigWidth(char c) { return c == '.' ? 9 : c == '1' ? 8 : c == '-' ? 14 : 19; }

void bigChar(uint32_t (&columns)[WIDTH], size_t left, char c) {
  constexpr int W = 16;
  constexpr int H = 24;
  constexpr int T = 4;  // spessore
  const auto fill = [&](int x0, int x1, int y0, int y1) {
    for (int x = x0; x < x1; x++) {
      if (left + static_cast<size_t>(x) >= WIDTH) continue;
      for (int y = y0; y < y1; y++) columns[left + static_cast<size_t>(x)] |= 1UL << y;
    }
  };
  if (c == '.') {
    fill(1, 1 + T, H - T, H);
    return;
  }
  if (c == '1') {
    fill(0, T, 1, H - 1);
    return;
  }
  if (c == '-') {
    fill(0, 11, H / 2 - T / 2, H / 2 + T / 2);
    return;
  }
  // Segmenti: alto, alto destra, basso destra, basso, basso sinistra, alto sinistra, centro.
  static const uint8_t segments[10] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F};
  const uint8_t lit = segments[c - '0'];
  const int middle = H / 2;
  if (lit & 0x01) fill(1, W - 1, 0, T);
  if (lit & 0x02) fill(W - T, W, 1, middle);
  if (lit & 0x04) fill(W - T, W, middle, H - 1);
  if (lit & 0x08) fill(1, W - 1, H - T, H);
  if (lit & 0x10) fill(0, T, middle, H - 1);
  if (lit & 0x20) fill(0, T, 1, middle);
  if (lit & 0x40) fill(1, W - 1, middle - T / 2, middle + T / 2);
}

void centerBig(Canvas &out, size_t page, const std::string &text) {
  size_t width = 0;
  for (char c : text) width += bigWidth(c);
  const size_t total = width + 8;  // piu' il simbolo dei gradi
  size_t left = total < WIDTH ? (WIDTH - total) / 2 : 0;
  uint32_t columns[WIDTH] = {};
  for (char c : text) {
    if (left < WIDTH) bigChar(columns, left, c);
    left += bigWidth(c);
  }
  for (size_t x = 0; x < WIDTH; x++) {
    const uint32_t lowered = columns[x] << 4;  // mezza riga piu' giu': non tocca ne' sopra ne' sotto
    for (size_t i = 0; i < 4; i++) out.pages[page + i][x] = static_cast<uint8_t>(lowered >> (i * 8));
  }
  for (int x = 0; x < 8; x++) {
    const size_t at = left + static_cast<size_t>(x);
    if (at < WIDTH) out.pages[page][at] |= static_cast<uint8_t>(glyphColumn(DEGREE, x) << 4);
  }
}

// Numero a tutto schermo, 48 pixel di altezza fra la riga in cima e quella in fondo.
void centerHuge(Canvas &out, const std::string &text) {
  size_t width = 0;
  for (char c : text) width += bigWidth(c);
  width -= text.empty() ? 0 : bigWidth(text.back()) - (text.back() == '1' ? 4 : 16);
  size_t left = width * 2 < WIDTH ? (WIDTH / 2 - width) / 2 : 0;
  uint32_t columns[WIDTH] = {};
  for (char c : text) {
    if (left < WIDTH) bigChar(columns, left, c);
    left += bigWidth(c);
  }
  for (size_t x = 0; x < WIDTH; x++) {
    for (size_t y = 0; y < 48; y++) {
      if (columns[x / 2] & (1UL << (y / 2))) out.pages[1 + y / 8][x] |= static_cast<uint8_t>(1 << (y % 8));
    }
  }
}

// Testo a sinistra e a destra della stessa riga.
void split(Canvas &out, size_t page, const std::string &left, const std::string &right) {
  print(out, page, left, 0);
  print(out, page, right, WIDTH - right.size() * 8);
}

std::string clip(const std::string &text) { return text.substr(0, COLUMNS); }

std::string degrees(float value) {
  char text[16];
  snprintf(text, sizeof(text), "%.1f", static_cast<double>(value));
  return text;
}

void drawThermostat(const View &view, Canvas &out) {
  // Il nome a sinistra (a pezzi, se e' lungo) e l'ora a destra.
  split(out, 0, fit(plain(view.name), view.tick, COLUMNS - 6), view.hasTime ? view.time.substr(0, 5) : "");

  if (view.hasRoom && view.room > -100 && view.room < 100) centerBig(out, 1, degrees(view.room));
  else centerTall(out, 2, "--.-");

  // Sopra i tasti: quello di sinistra abbassa, quello di destra alza.
  if (view.locked) {
    centerTall(out, 5, view.on ? "ACCESO" : "SPENTO");
  } else {
    const std::string value = view.on || view.pending ? "Set " + degrees(view.setpoint) + DEGREE : "SPENTO";
    const size_t room = COLUMNS - 2;
    const size_t before = value.size() < room ? (room - value.size()) / 2 : 0;
    std::string line = "-" + std::string(before, ' ') + value.substr(0, room);
    line.resize(COLUMNS - 1, ' ');
    centerTall(out, 5, line + "+");
  }

  const std::string state = view.sending      ? "Invio..."
                            : view.failed     ? "Non risponde"
                            : view.pending    ? "Invio tra poco"
                            : !view.reachable ? "Non collegato"
                            : !view.on        ? ""
                            : !view.running   ? "In pausa"
                            : view.cooling    ? "Raffresca"
                                              : "Riscalda";
  const bool room4 = state.size() <= COLUMNS - 5;
  split(out, 7, state, view.battery && view.hasBattery && room4 ? "BATT" : "");
}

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
  if (view.countdown >= 0) {
    center(out, 0, view.countdown > 0 ? "RIAVVIO FRA" : "RIAVVIO");
    centerHuge(out, std::to_string(view.countdown > 99 ? 99 : view.countdown));
    center(out, 7, view.countdown > 0 ? "Lascia: annulla" : "");
    return;
  }
  if (view.thermostat && view.pairingLeft == 0) {
    drawThermostat(view, out);
    return;
  }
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
  split(out, 7, !view.hasMains ? "" : !view.battery ? "RETE" : view.hasBattery ? "BATTERIA" : "USB", temperature);
}

}  // namespace display
