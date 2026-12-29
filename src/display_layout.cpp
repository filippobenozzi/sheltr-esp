#include "display_layout.h"

#include <stdio.h>
#include <string.h>

#include <vector>

#include "font5x7.h"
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

// Carattere piccolo e proporzionale, per le righe dove devono stare in due. Le cifre restano
// tutte larghe uguali: l'ora non balla.
size_t smallGlyph(char c, const uint8_t *&columns) {
  if (c < 0x20 || c > 0x7E) c = '?';
  columns = font5x7[c - 0x20];
  if (c == ' ') return 3;
  size_t from = 0;
  size_t to = 5;
  if (c < '0' || c > '9') {
    while (from < 4 && columns[from] == 0) from++;
    while (to > from + 1 && columns[to - 1] == 0) to--;
  }
  columns += from;
  return to - from;
}

size_t smallWidth(const std::string &text) {
  size_t width = 0;
  const uint8_t *columns;
  for (char c : text) width += smallGlyph(c, columns) + 1;
  return width == 0 ? 0 : width - 1;
}

void small(Canvas &out, size_t page, const std::string &text, size_t left) {
  for (char c : text) {
    const uint8_t *columns;
    const size_t width = smallGlyph(c, columns);
    for (size_t x = 0; x < width; x++) {
      if (left + x < WIDTH) out.pages[page][left + x] = columns[x];
    }
    left += width + 1;
  }
}

// Come fit(), ma a misura di pixel e senza spezzare le parole, se ci stanno.
std::string fitSmall(const std::string &text, unsigned tick, size_t width) {
  if (smallWidth(text) <= width) return text;
  std::vector<std::string> parts;
  for (size_t at = 0; at < text.size();) {
    size_t length = 1;
    while (at + length < text.size() && smallWidth(text.substr(at, length + 1)) <= width) length++;
    const size_t space = at + length < text.size() ? text.rfind(' ', at + length) : std::string::npos;
    if (space != std::string::npos && space > at) length = space - at;
    parts.push_back(text.substr(at, length));
    at += length;
    while (at < text.size() && text[at] == ' ') at++;
  }
  return parts[tick % parts.size()];
}

// Disegni da 16 righe: il bit alto e' il pixel di sinistra.
constexpr uint16_t FLAME[16] = {
    0b0000001000000000, 0b0000001100000000, 0b0000001110000000, 0b0000011111000000,
    0b0000011111000000, 0b0000111111100000, 0b0001111111101000, 0b0011111111111000,
    0b0011111111111100, 0b0111111011111100, 0b0111110011111110, 0b0111110001111110,
    0b0111100000111110, 0b0011100000111100, 0b0001110001111000, 0b0000111111100000,
};
constexpr uint16_t SNOWFLAKE[16] = {
    0b0000000100000000, 0b0000010101000000, 0b0010001110001000, 0b0010000100001000,
    0b1111000100011110, 0b0001100100110000, 0b0100110101100100, 0b0010011111001000,
    0b1111111111111110, 0b0010011111001000, 0b0100110101100100, 0b0001100100110000,
    0b1111000100011110, 0b0010000100001000, 0b0010001110001000, 0b0000010101000000,
};
constexpr uint16_t BATTERY[16] = {
    0, 0, 0, 0, 0b0111111111110000, 0b0100000000010000, 0b0101110000011100, 0b0101110000011100,
    0b0101110000011100, 0b0101110000011100, 0b0100000000010000, 0b0111111111110000, 0, 0, 0, 0,
};

void icon(Canvas &out, size_t page, size_t left, const uint16_t (&rows)[16]) {
  for (size_t y = 0; y < 16; y++) {
    for (size_t x = 0; x < 16; x++) {
      if (rows[y] & (0x8000 >> x)) out.pages[page + y / 8][left + x] |= static_cast<uint8_t>(1 << (y % 8));
    }
  }
}

// Un pallino per pagina, pieno quello della pagina che si guarda; se sono tante, "7/12".
// `right`: la colonna dove finiscono.
void pageMarks(Canvas &out, size_t page, unsigned current, unsigned total, size_t right = WIDTH) {
  if (total < 2) return;
  if (total > 6) {
    const std::string text = std::to_string(current + 1) + "/" + std::to_string(total);
    const size_t width = smallWidth(text);
    if (width < right) small(out, page, text, right - width);
    return;
  }
  static const uint8_t ring[5] = {0x1C, 0x22, 0x22, 0x22, 0x1C};
  static const uint8_t disc[5] = {0x1C, 0x3E, 0x3E, 0x3E, 0x1C};
  for (unsigned i = 0; i < total; i++) {
    memcpy(out.pages[page] + right - (total - i) * 7 + 2, i == current ? disc : ring, sizeof(ring));
  }
}

// Numero grande, 24 pixel di altezza: la temperatura si legge da lontano. Le cifre sono
// disegnate a segmenti, piu' pulite del carattere normale ingrandito.
size_t bigWidth(char c) { return c == '.' || c == ':' ? 9 : c == '1' ? 8 : c == '-' ? 14 : 19; }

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
  if (c == ':') {
    fill(1, 1 + T, 6, 6 + T);
    fill(1, 1 + T, H - 6 - T, H - 6);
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

void centerBig(Canvas &out, size_t page, const std::string &text, bool degree) {
  size_t width = 0;
  for (char c : text) width += bigWidth(c);
  const size_t total = width + (degree ? 8 : 0);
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
  for (int x = 0; degree && x < 8; x++) {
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

// In cima il nome a sinistra (a pezzi, se e' lungo), giorno e ora a destra.
void header(const View &view, Canvas &out, const std::string &name) {
  const std::string when = view.hasTime ? view.date.substr(0, 5) + " " + view.time.substr(0, 5) : "";
  const size_t clock = smallWidth(when);
  small(out, 0, when, WIDTH - clock);
  small(out, 0, fitSmall(name, view.tick, WIDTH - clock - (clock ? 6 : 0)), 0);
}

// In fondo l'indirizzo, che lascia il posto a quello che c'e' da sapere, e i pallini delle pagine.
void footer(const View &view, Canvas &out) {
  small(out, 7,
        view.sending         ? "Invio..."
        : view.failed        ? "Non risponde"
        : view.pending       ? "Invio tra poco"
        : !view.reachable    ? "Non collegato"
        : view.ip.empty()    ? "Rete assente"
                             : view.ip.substr(0, 15),
        0);
  pageMarks(out, 7, view.page, view.pages);
}

// Sopra i tasti di lato che cosa fanno, in mezzo `text`.
void keys(Canvas &out, char left, const std::string &text, char right) {
  const size_t room = COLUMNS - 2;
  const std::string middle = text.substr(0, room);
  std::string line = left + std::string((room - middle.size()) / 2, ' ') + middle;
  line.resize(COLUMNS - 1, ' ');
  centerTall(out, 5, line + right);
}

// Dove non c'e' niente da regolare - e + sfogliano le pagine.
void browse(const View &view, Canvas &out, const std::string &text) {
  keys(out, view.pages > 1 ? '<' : ' ', text, view.pages > 1 ? '>' : ' ');
}

void centerRoom(const View &view, Canvas &out) {
  if (view.hasRoom && view.room > -100 && view.room < 100) centerBig(out, 1, degrees(view.room), true);
  else centerTall(out, 2, "--.-");
}

void drawThermostat(const View &view, Canvas &out) {
  header(view, out, plain(view.name));
  centerRoom(view, out);
  // Ai lati del numero, sopra - e +. In pausa non si mostra niente.
  if (view.battery && view.hasBattery) icon(out, 2, 0, BATTERY);
  if (view.on && view.running && view.reachable) icon(out, 2, WIDTH - 16, view.cooling ? SNOWFLAKE : FLAME);

  // Sopra i tasti: quello di sinistra abbassa, quello di destra alza.
  if (view.locked) browse(view, out, view.on ? "ACCESO" : "SPENTO");
  else keys(out, '-', view.on || view.pending ? "Set " + degrees(view.setpoint) + DEGREE : "SPENTO", '+');
  footer(view, out);
}

// Un interruttore a levetta alto come il numero dei termostati: pieno e a destra = acceso, vuoto e
// a sinistra = spento, senza levetta = non si sa.
void centerToggle(Canvas &out, size_t page, bool on, bool known) {
  constexpr int W = 52;
  constexpr int H = 24;
  constexpr int R = H / 2;
  const size_t left = (WIDTH - W) / 2;
  // Distanza (al quadrato, in mezzi pixel) dal centro di un cerchio alto quanto l'interruttore.
  const auto away = [](int x, int y, int center) {
    const int dx = 2 * (x - center) + 1;
    const int dy = 2 * (y - R) + 1;
    return dx * dx + dy * dy;
  };
  const auto within = [](int distance, int radius) { return distance <= 4 * radius * radius; };
  for (int x = 0; x < W; x++) {
    uint32_t column = 0;
    for (int y = 0; y < H; y++) {
      const int nearest = away(x, y, x < R ? R : x >= W - R ? W - R : x);
      const bool body = within(nearest, R);
      const bool border = body && !within(nearest, R - 2);
      const bool knob = known && within(away(x, y, on ? W - R : R), R - 5);
      if (known && on ? body && !knob : border || knob) column |= 1UL << y;
    }
    const uint32_t lowered = column << 4;
    for (size_t i = 0; i < 4; i++) {
      out.pages[page + i][left + static_cast<size_t>(x)] = static_cast<uint8_t>(lowered >> (i * 8));
    }
  }
}

void drawSwitch(const View &view, Canvas &out) {
  header(view, out, plain(view.name));
  centerToggle(out, 1, view.on, view.known);
  if (view.battery && view.hasBattery) icon(out, 2, 0, BATTERY);
  browse(view, out, !view.known ? "---" : view.on ? "ACCESO" : "SPENTO");
  footer(view, out);
}

void drawProbe(const View &view, Canvas &out) {
  header(view, out, plain(view.name));
  centerRoom(view, out);
  if (view.battery && view.hasBattery) icon(out, 2, 0, BATTERY);
  browse(view, out, "Temperatura");
  footer(view, out);
}

// Una riga delle informazioni: che cosa a sinistra, com'e' a destra.
void infoLine(const View &view, Canvas &out, size_t page, const char *label, const std::string &value) {
  const size_t from = smallWidth(label) + 6;
  const std::string text = fitSmall(value, view.tick, WIDTH - from);
  small(out, page, label, 0);
  small(out, page, text, WIDTH - smallWidth(text));
}

void drawInfo(const View &view, Canvas &out) {
  header(view, out, "Info");
  const std::string ssid = plain(view.ssid);
  if (view.hotspot) {
    infoLine(view, out, 1, "Rete WiFi", ssid);
    infoLine(view, out, 2, "Password", view.password.empty() ? "nessuna" : plain(view.password));
  } else {
    infoLine(view, out, 1, "Rete", view.ip.empty() ? "in collegamento" : ssid.empty() ? "via cavo" : ssid);
    infoLine(view, out, 2, "Nome", view.host);
  }
  infoLine(view, out, 3, "IP", view.ip.empty() ? "nessuno" : view.ip);
  // Finche' va aggiunto a una casa si alternano lo stato e il codice da scrivere nel portale.
  infoLine(view, out, 4, "Portale",
           view.cloud == "paired"    ? "collegato"
           : view.cloud == "pending" ? view.tick % 2 ? view.cloudCode : "da aggiungere"
           : view.cloud == "denied"  ? "rifiutato"
           : view.cloud == "off"     ? "spento"
                                     : "non collegato");
  if (view.zigbee) {
    infoLine(view, out, 5, "Zigbee",
             view.zigbeeState == "starting" ? "avvio"
             : view.zigbeeState != "ready"  ? "guasto"
             : view.missing > 0 ? std::to_string(view.devices) + ", " + std::to_string(view.missing) + " assent" + (view.missing == 1 ? "e" : "i")
                                : std::to_string(view.devices) + " dispositiv" + (view.devices == 1 ? "o" : "i"));
  }
  if (view.hasMains) infoLine(view, out, 6, "Corrente", !view.battery ? "presente" : view.hasBattery ? "a batteria" : "dalla USB");
  // In fondo, sopra i tasti di lato, come si sfoglia.
  small(out, 7, view.pages > 1 ? "<  v" + view.firmware : "v" + view.firmware, 0);
  if (view.pages < 2) return;
  small(out, 7, ">", WIDTH - smallWidth(">"));
  pageMarks(out, 7, view.page, view.pages, WIDTH - 10);
}

void centerSmall(Canvas &out, size_t page, const std::string &text) {
  const size_t width = smallWidth(text);
  small(out, page, text, width < WIDTH ? (WIDTH - width) / 2 : 0);
}

// Il pairing: quanto resta, poi che cosa si e' trovato e l'indirizzo che ha preso. In fondo, sopra
// il tasto centrale, che cosa fa.
void drawPairing(const View &view, Canvas &out) {
  char left[12] = "";
  if (view.pairingLeft > 0) snprintf(left, sizeof(left), "%u:%02u", view.pairingLeft / 60 % 100, view.pairingLeft % 60);
  small(out, 0, "Pairing Zigbee", 0);

  if (view.found == Found::None) {
    if (view.pairingLeft > 0) {
      centerBig(out, 1, left, false);
      center(out, 5, "In ascolto...");
    } else {
      center(out, 3, "Nessun");
      center(out, 4, "dispositivo");
    }
  } else {
    small(out, 0, left, WIDTH - smallWidth(left));
    const std::string name = fit(plain(view.foundName), view.tick);
    if (view.found == Found::Asking) {
      centerTall(out, 2, "Trovato!");
      centerSmall(out, 5, "Lo sto riconoscendo...");
    } else if (view.found == Found::Unknown) {
      center(out, 2, "Trovato, ma non");
      center(out, 3, "riconosciuto");
      center(out, 5, name);
    } else {
      center(out, 1, name);
      if (view.foundAddress > 0) {
        centerSmall(out, 2, "indirizzo AlgoDomo");
        centerBig(out, 3, std::to_string(view.foundAddress % 1000), false);
      } else {
        centerSmall(out, 3, "Tasto o sensore:");
        centerSmall(out, 4, "scegli il suo scenario");
        centerSmall(out, 5, "dalla pagina web");
      }
    }
  }
  centerSmall(out, 7, view.pairingLeft > 0 ? "chiudi" : "ok");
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
    const std::string what = view.countdownToPairing ? "PAIRING" : "RIAVVIO";
    center(out, 0, view.countdown > 0 ? what + " FRA" : what);
    centerHuge(out, std::to_string(view.countdown > 99 ? 99 : view.countdown));
    if (view.countdown > 0) center(out, 7, view.countdownToPairing ? "Lascia: rete" : "Lascia: annulla");
    return;
  }
  if (view.pairing) {
    drawPairing(view, out);
    return;
  }
  switch (view.screen) {
    case Screen::Thermostat: drawThermostat(view, out); return;
    case Screen::Switch: drawSwitch(view, out); return;
    case Screen::Probe: drawProbe(view, out); return;
    case Screen::Info: drawInfo(view, out); return;
    case Screen::Network: break;
  }
  const std::string ssid = plain(view.ssid);

  split(out, 0, view.hasTime ? clip(view.date) : "Cerebro", view.hasTime ? clip(view.time) : "--:--");

  if (view.hotspot) {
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
