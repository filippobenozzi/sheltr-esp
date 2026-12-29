#include "cloud_link.h"

#include <HardwareSerial.h>
#include <WiFi.h>

#include <deque>
#include <iterator>

#include "board_pins.h"
#include "bus.h"
#include "link_codec.h"
#include "net_manager.h"
#include "settings.h"

namespace cloudlink {

namespace {

constexpr uint32_t CONNECT_TIMEOUT_MS = 5000;
constexpr uint32_t MIN_BACKOFF_MS = 2000;
constexpr uint32_t MAX_BACKOFF_MS = 60000;
constexpr uint32_t PING_TCP_MS = 60000;
constexpr uint32_t PING_MODULE_MS = 300000;
// Conferma del portale: la rete mobile e' lenta, e sul modulo si aggiunge la seriale.
constexpr uint32_t ACK_TCP_MS = 10000;
constexpr uint32_t ACK_MODULE_MS = 12000;
// Il portale si e' appena fatto sentire: la radio del modulo e' sveglia, la conferma arriva in
// un paio di secondi. Se non arriva si e' persa, e si ripete prima.
constexpr uint32_t ACK_MODULE_AWAKE_MS = 3000;
constexpr uint32_t AWAKE_MS = 15000;
constexpr uint8_t MAX_TRIES = 4;
constexpr uint32_t LINE_FREE_MS = 300;
constexpr uint32_t RETRY_LATER_MS = 60000;
constexpr uint8_t MAX_COLLISIONS = 8;
// Pausa fra una trama e l'altra verso il modulo: gli lascia svuotare il buffer e lascia
// passare i comandi verso le schede quando la linea e' la stessa.
constexpr uint32_t MODULE_FRAME_GAP_MS = 20;
constexpr size_t MAX_OUT_ITEMS = 96;
constexpr size_t MAX_OUT_BYTES = 48 * 1024;
constexpr size_t MAX_IN_ITEMS = 32;
constexpr uint32_t DUPLICATE_WINDOW_MS = 90000;
// Attraverso il modulo, dopo un comando si aspetta il suo esito prima di partire con un messaggio lungo.
constexpr uint32_t OUTCOME_FIRST_MS = 1500;

struct Outgoing {
  String sub;
  String payload;
  uint16_t id = 0;
  uint8_t tries = 0;
  uint32_t notBefore = 0;
  bool kept = false;  // non puo' andare perso: si ripete finche' il portale lo conferma
};

struct Incoming {
  String sub;
  std::string payload;
};

struct Seen {
  uint16_t id = 0;
  uint16_t crc = 0;
  uint32_t at = 0;
};

// Quello che serve al task, copiato: la configurazione vera appartiene al loop principale.
struct Settings {
  bool enabled = false;
  bool module = false;
  String host;
  uint16_t port = 7700;
  cfg::UsrLinkCfg usr;
};

MessageHandler g_handler = nullptr;
SemaphoreHandle_t g_mutex = nullptr;

// ---- condivisi fra task e loop, protetti da g_mutex
Settings g_settings;
uint32_t g_generation = 0;
std::deque<Outgoing> g_out;
std::deque<Incoming> g_in;
std::string g_busBytes;  // messaggi del portale divisi da Bus, da decodificare
String g_lastError;

// ---- scritti da una parte sola, letti da entrambe
volatile bool g_enabled = false;
volatile bool g_module = false;
volatile bool g_open = false;
volatile Access g_access = Access::Unknown;
volatile uint32_t g_session = 0;
volatile uint32_t g_lastRxAt = 0;
uint32_t g_sent = 0;
uint32_t g_received = 0;
uint32_t g_repeated = 0;
uint32_t g_collisions = 0;
uint32_t g_lost = 0;
uint32_t g_connectFailures = 0;

// ---- solo del task
WiFiClient g_tcp;
HardwareSerial *g_serial = nullptr;  // seriale dedicata al modulo (LilyGO)
linkcodec::Decoder *g_decoder = nullptr;
Settings g_current;
uint32_t g_currentGeneration = 0;
uint16_t g_messageId = 0;
uint32_t g_connectedAt = 0;
uint32_t g_nextAttempt = 0;
uint32_t g_backoffMs = MIN_BACKOFF_MS;
Outgoing g_flying;  // messaggio che aspetta la conferma
volatile bool g_waitingAck = false;
volatile bool g_sending = false;  // un messaggio preso dalla coda sta partendo
uint32_t g_ackDeadline = 0;
uint32_t g_lastByteAt = 0;
uint32_t g_lastOrderAt = 0;  // 0 = nessun comando in attesa di esito
bool g_writeFailed = false;
Seen g_seen[8];
size_t g_seenNext = 0;

class Lock {
 public:
  Lock() { xSemaphoreTake(g_mutex, portMAX_DELAY); }
  ~Lock() { xSemaphoreGive(g_mutex); }
};

bool sharedBus() { return SHELTR_USR_ON_BUS && g_current.module; }

void setError(const String &text) {
  Lock lock;
  g_lastError = text;
}

bool due(uint32_t at) { return static_cast<int32_t>(millis() - at) >= 0; }

// Presentazione, ping e conferme non aspettano di essere in una casa.
bool isControl(const String &sub) { return sub == "hello" || sub == "ping" || sub == "ack"; }
// Il TCP consegna da solo; sulla linea del modulo due trasmissioni si possono scontrare.
bool wantsAck(const Outgoing &item) { return !isControl(item.sub) && (g_current.module || item.kept); }

void queueAck(const char *sub, uint16_t id) {
  Outgoing item;
  item.sub = "ack";
  item.payload = String(sub) + "|" + id;
  Lock lock;
  g_out.push_front(item);
}

// Un messaggio ripetuto perche' si e' persa la nostra conferma non va eseguito due volte.
bool alreadySeen(uint16_t id, const uint8_t *payload, size_t length) {
  const uint16_t crc = linkcodec::crc16(payload, length);
  const uint32_t now = millis();
  for (const Seen &item : g_seen) {
    if (item.at && item.id == id && item.crc == crc && now - item.at < DUPLICATE_WINDOW_MS) return true;
  }
  Seen &slot = g_seen[g_seenNext];
  slot.id = id;
  slot.crc = crc;
  slot.at = now | 1;
  g_seenNext = (g_seenNext + 1) % (sizeof(g_seen) / sizeof(g_seen[0]));
  return false;
}

void onDecoded(const char *name, const uint8_t *payload, size_t length, uint16_t id, void *) {
  const String sub(name);
  const bool order = sub == "claimed" || sub == "cmd" || sub == "settings" || sub == "action";
  // "who": il portale chiede chi c'e' dietro il modulo, si risponde presentandosi.
  const bool question = sub == "who";
  if (!order && !question && sub != "ack") return;  // es. l'eco dei nostri messaggi sulla linea del modulo
  g_received++;
  g_lastRxAt = millis() | 1;

  if (sub == "ack") {
    // "<sotto-topic>|<numero>"; i portali piu' vecchi mandano solo il sotto-topic.
    const String text = String(reinterpret_cast<const char *>(payload), static_cast<unsigned int>(length));
    if (g_waitingAck && (text == g_flying.sub || text == g_flying.sub + "|" + g_flying.id)) {
      g_waitingAck = false;
      g_flying = Outgoing();
    }
    return;
  }
  if (g_current.module && !question) {
    // Sulla linea il portale non sa se siamo riusciti a leggerlo.
    {
      Lock lock;
      if (g_in.size() >= MAX_IN_ITEMS) return;  // niente conferma: lo ripetera'
    }
    queueAck(name, id);
    if (alreadySeen(id, payload, length)) return;
  }
  if (g_current.module && sub == "cmd") g_lastOrderAt = millis() | 1;
  Incoming item;
  item.sub = sub;
  item.payload.assign(reinterpret_cast<const char *>(payload), length);
  Lock lock;
  g_in.push_back(std::move(item));
}

void onBusBytes(const uint8_t *data, size_t length) {
  Lock lock;
  if (g_busBytes.length() < 8192) g_busBytes.append(reinterpret_cast<const char *>(data), length);
}

void writeFrame(const char *frame, size_t length, void *) {
  if (g_writeFailed) return;
  if (sharedBus()) {
    for (uint8_t attempt = 0; attempt < MAX_COLLISIONS; attempt++) {
      if (Bus.sendLink(frame, length)) {
        delay(MODULE_FRAME_GAP_MS);
        return;
      }
      g_collisions++;
      delay(40 + esp_random() % 160);
    }
    g_writeFailed = true;
    return;
  }
  if (g_current.module) {
    if (g_serial == nullptr) return;
    const int8_t de = g_current.usr.de;
    if (de >= 0) {
      digitalWrite(de, HIGH);  // driver RS485 in trasmissione
      delayMicroseconds(50);
    }
    g_serial->write(reinterpret_cast<const uint8_t *>(frame), length);
    g_serial->flush();
    if (de >= 0) {
      delayMicroseconds(50);
      digitalWrite(de, LOW);  // torna in ascolto
    }
    delay(MODULE_FRAME_GAP_MS);
    return;
  }
  if (!g_tcp.connected() || g_tcp.write(reinterpret_cast<const uint8_t *>(frame), length) != length) {
    g_writeFailed = true;
  }
}

void clearSession() {
  g_access = Access::Unknown;
  g_lastRxAt = 0;
  g_decoder->reset();
  // Il messaggio rimasto a meta' torna in coda, tranne gli stati: dopo la presentazione si
  // rimandano comunque tutti, aggiornati.
  Lock lock;
  if (g_waitingAck && g_flying.kept) {
    g_flying.tries = 0;
    g_flying.notBefore = 0;
    g_out.push_front(g_flying);
  }
  g_waitingAck = false;
  g_flying = Outgoing();
  g_in.clear();  // risposte della connessione di prima
  for (auto it = g_out.begin(); it != g_out.end();) it = it->kept ? it + 1 : g_out.erase(it);
}

void closeTransport() {
  if (g_open || g_tcp.connected()) g_tcp.stop();
  Bus.onLink(nullptr);
  if (g_serial != nullptr) {
    g_serial->end();
    delete g_serial;
    g_serial = nullptr;
    if (g_current.usr.de >= 0) pinMode(g_current.usr.de, INPUT);
  }
  if (g_open) clearSession();
  g_open = false;
}

void opened() {
  clearSession();
  g_connectedAt = millis();
  g_session = g_session + 1;
  g_open = true;
}

void openModule() {
  if (sharedBus()) {
    {
      Lock lock;
      g_busBytes.clear();
    }
    Bus.onLink(onBusBytes);
    opened();
    log_i("Collegamento al portale col DR154 sul bus RS485");
    return;
  }
  const cfg::UsrLinkCfg &usr = g_current.usr;
  g_serial = new HardwareSerial(2);
  g_serial->setRxBufferSize(4096);  // solo a seriale chiusa
  g_serial->begin(usr.baud, SERIAL_8N1, usr.rx, usr.tx);
  if (usr.de >= 0) {
    pinMode(usr.de, OUTPUT);
    digitalWrite(usr.de, LOW);
  }
  opened();
  log_i("Collegamento al portale via DR154: TX=%d RX=%d DE=%d baud=%u", usr.tx, usr.rx, usr.de, usr.baud);
}

// Si riprova sempre piu' di rado; un po' a caso, cosi' dopo un guasto del portale non
// tornano tutti insieme. L'attesa si azzera solo quando il portale ci ha riconosciuti: chi
// viene rifiutato non deve ricollegarsi ogni secondo.
void retryLater() {
  g_nextAttempt = millis() + g_backoffMs + esp_random() % (g_backoffMs / 4 + 1);
  g_backoffMs = min<uint32_t>(g_backoffMs * 2, MAX_BACKOFF_MS);
}

void connectTcp() {
  if (!g_current.host.length()) {
    setError(F("indirizzo del portale mancante"));
    return;
  }
  if (!due(g_nextAttempt) || !net::online()) return;
  if (!g_tcp.connect(g_current.host.c_str(), g_current.port, CONNECT_TIMEOUT_MS)) {
    g_connectFailures++;
    setError(String(F("portale non raggiungibile (")) + g_current.host + ":" + g_current.port + ")");
    retryLater();
    log_w("Portale non raggiungibile: %s:%u", g_current.host.c_str(), g_current.port);
    return;
  }
  g_tcp.setNoDelay(true);
  retryLater();  // vale se la connessione cade prima di essere riconosciuti
  setError("");
  opened();
  log_i("Collegato al portale %s:%u", g_current.host.c_str(), g_current.port);
}

void receive() {
  uint8_t buffer[256];
  if (sharedBus()) {
    std::string bytes;
    {
      Lock lock;
      bytes.swap(g_busBytes);
    }
    if (bytes.empty()) return;
    g_lastByteAt = millis();
    g_decoder->feed(reinterpret_cast<const uint8_t *>(bytes.data()), bytes.length());
    return;
  }
  if (g_current.module) {
    while (g_serial != nullptr && g_serial->available() > 0) {
      const size_t got = g_serial->readBytes(buffer, min(sizeof(buffer), static_cast<size_t>(g_serial->available())));
      if (got == 0) break;
      g_lastByteAt = millis();
      g_decoder->feed(buffer, got);
    }
    return;
  }
  while (g_tcp.available() > 0) {
    {
      Lock lock;  // il loop principale e' indietro: il portale aspetta (ci pensa il TCP)
      if (g_in.size() >= MAX_IN_ITEMS) return;
    }
    const int got = g_tcp.read(buffer, sizeof(buffer));
    if (got <= 0) break;
    g_lastByteAt = millis();
    g_decoder->feed(buffer, static_cast<size_t>(got));
  }
}

// Prossimo messaggio che si puo' mandare adesso.
bool take(Outgoing &item) {
  if (g_lastOrderAt != 0 && millis() - g_lastOrderAt >= OUTCOME_FIRST_MS) g_lastOrderAt = 0;
  Lock lock;
  for (auto it = g_out.begin(); it != g_out.end(); ++it) {
    if (!isControl(it->sub) && (g_waitingAck || g_access != Access::Paired || !due(it->notBefore))) continue;
    if (g_lastOrderAt != 0 && it->sub == "event" && !it->kept) continue;
    item = std::move(*it);
    it = g_out.erase(it);
    // Gli stati in coda partono insieme, finche' stanno in una trama: ogni messaggio in piu'
    // costa un'andata e ritorno col portale.
    if (item.sub == "pub") g_lastOrderAt = 0;
    while (item.sub == "pub" && it != g_out.end()) {
      if (it->sub != "pub") {
        ++it;
        continue;
      }
      if (item.payload.length() + it->payload.length() > linkcodec::CHUNK_BYTES) break;
      item.payload += it->payload;
      item.id = 0;  // il contenuto e' cambiato: per il portale e' un messaggio nuovo
      it = g_out.erase(it);
    }
    return true;
  }
  return false;
}

void giveBack(Outgoing &item) {
  if (++item.tries >= MAX_TRIES) {
    if (!item.kept) {
      g_lost++;
      return;
    }
    item.tries = 0;
    item.notBefore = millis() + RETRY_LATER_MS;
  }
  Lock lock;
  if (item.sub == "config") {
    for (const Outgoing &other : g_out) {
      if (other.sub == item.sub) return;  // ce n'e' gia' una piu' recente
    }
  }
  g_out.push_front(std::move(item));
}

void sendNext() {
  Outgoing item;
  if (!take(item)) return;
  if (item.id == 0) {
    g_messageId = static_cast<uint16_t>((g_messageId % 0xFFFF) + 1);
    item.id = g_messageId;  // resta lo stesso se si ripete: il portale scarta i doppioni
  }
  g_writeFailed = false;
  if (!linkcodec::encode(item.sub.c_str(), reinterpret_cast<const uint8_t *>(item.payload.c_str()),
                         item.payload.length(), item.id, writeFrame, nullptr, sharedBus())) {
    g_lost++;
    return;
  }
  if (g_writeFailed) {
    if (!g_current.module) {
      setError(F("connessione interrotta"));
      g_tcp.stop();
    }
    if (!isControl(item.sub)) giveBack(item);
    return;
  }
  g_sent++;
  if (!wantsAck(item)) return;
  g_flying = std::move(item);
  g_waitingAck = true;
  const bool awake = g_lastRxAt != 0 && millis() - g_lastRxAt < AWAKE_MS;
  g_ackDeadline = millis() + (!g_current.module ? ACK_TCP_MS : awake ? ACK_MODULE_AWAKE_MS : ACK_MODULE_MS);
}

void transmit() {
  const uint32_t silence = millis() - g_lastByteAt;
  // Il portale sta mandando un messaggio lungo: sulla linea del modulo parla uno alla volta.
  if (g_current.module && g_decoder->assembling() && silence < 1500) return;
  // Basta che in questo momento non stia parlando: finche' non ripetiamo il portale non vede gli
  // esiti e rimanda i comandi, e un silenzio lungo non arriverebbe mai.
  if (g_waitingAck && due(g_ackDeadline) && silence > LINE_FREE_MS) {
    g_waitingAck = false;
    g_repeated++;
    Outgoing item = std::move(g_flying);
    g_flying = Outgoing();
    giveBack(item);
  }
  g_sending = true;
  sendNext();
  g_sending = false;
}

void step() {
  Settings next;
  bool changed = false;
  {
    Lock lock;
    if (g_generation != g_currentGeneration) {
      g_currentGeneration = g_generation;
      g_lastError = "";
      next = g_settings;
      changed = true;
    }
  }
  if (changed) {
    closeTransport();  // con le impostazioni di prima: i pin del modulo sono quelli
    g_current = next;
    g_nextAttempt = millis() + 300;
    g_backoffMs = MIN_BACKOFF_MS;
  }
  if (!g_current.enabled) return;

  if (g_access == Access::Pending || g_access == Access::Paired) g_backoffMs = MIN_BACKOFF_MS;

  if (g_current.module) {
    if (!g_open) openModule();
  } else {
    if (g_open && !g_tcp.connected()) {
      closeTransport();
      retryLater();
    }
    if (!g_open) {
      connectTcp();
      return;
    }
  }
  receive();
  transmit();

  // Collegato ma muto da troppo: la connessione e' morta anche se il TCP non lo sa.
  const uint32_t since = g_lastRxAt ? g_lastRxAt : g_connectedAt;
  if (!g_current.module && millis() - since > PING_TCP_MS * 5 / 2) {
    log_w("Portale: nessuna risposta, mi ricollego");
    setError(F("nessuna risposta dal portale"));
    closeTransport();
    retryLater();
  }
}

void task(void *) {
  for (;;) {
    step();
    delay(g_open ? 10 : 100);
  }
}

}  // namespace

void begin(MessageHandler handler) {
  g_handler = handler;
  g_mutex = xSemaphoreCreateMutex();
  g_decoder = new linkcodec::Decoder(onDecoded, nullptr);
  // A caso: dopo un riavvio il portale non deve scambiare i messaggi nuovi per ripetizioni.
  g_messageId = static_cast<uint16_t>(esp_random());
  reload();
  xTaskCreate(task, "portale", 7168, nullptr, 1, nullptr);
}

void reload() {
  const cfg::CloudCfg &cloud = cfg::config().cloud;
  Lock lock;
  g_settings.enabled = cloud.enabled;
  g_settings.module = cloud.transport == cfg::CloudTransport::Usr;
  g_settings.host = cloud.host;
  g_settings.port = cloud.port;
  g_settings.usr = cloud.usr;
  g_enabled = cloud.enabled;
  g_module = g_settings.module;
  g_access = Access::Unknown;
  g_generation++;
  if (!cloud.enabled) g_out.clear();
}

void loop() {
  while (true) {
    Incoming item;
    {
      Lock lock;
      if (g_in.empty()) return;
      item = std::move(g_in.front());
      g_in.pop_front();
    }
    if (g_handler != nullptr) {
      g_handler(item.sub, reinterpret_cast<const uint8_t *>(item.payload.data()), item.payload.length());
    }
  }
}

bool send(const String &sub, String payload, bool keep) {
  if (!g_enabled) return false;
  if (payload.length() > linkcodec::MAX_MESSAGE_BYTES) {
    log_w("Messaggio '%s' troppo grande per il portale (%u byte)", sub.c_str(), payload.length());
    return false;
  }
  Outgoing item;
  item.sub = sub;
  item.kept = keep && (sub == "event" || sub == "config");
  size_t bytes = payload.length();
  item.payload = std::move(payload);
  Lock lock;
  if (sub != "pub" && sub != "event") {
    // Presentazione, configurazione, ping: conta solo l'ultima.
    for (auto it = g_out.begin(); it != g_out.end();) it = it->sub == sub ? g_out.erase(it) : it + 1;
  }
  // Coda piena (portale irraggiungibile): si perdono prima gli stati, poi gli eventi vecchi.
  for (const Outgoing &other : g_out) bytes += other.payload.length();
  while (!g_out.empty() && (g_out.size() >= MAX_OUT_ITEMS || bytes > MAX_OUT_BYTES)) {
    auto victim = g_out.begin();
    for (auto it = g_out.begin(); it != g_out.end(); ++it) {
      if (it->sub == "pub") {
        victim = it;
        break;
      }
    }
    bytes -= victim->payload.length();
    g_out.erase(victim);
    g_lost++;
  }
  // L'esito di un comando non aspetta dietro alla configurazione chiesta dal portale, che
  // attraverso il modulo ci mette diversi secondi.
  auto at = g_out.end();
  while (sub == "pub" && at != g_out.begin() && std::prev(at)->sub == "event" && !std::prev(at)->kept) --at;
  g_out.insert(at, std::move(item));
  return true;
}

void setAccess(Access access) { g_access = access; }

bool open() { return g_enabled && g_open; }

uint32_t session() { return g_session; }

bool alive() {
  if (!open() || g_lastRxAt == 0) return false;
  return millis() - g_lastRxAt < pingIntervalMs() * 5 / 2;
}

bool idle() {
  Lock lock;
  return g_out.empty() && !g_waitingAck && !g_sending;
}

bool enabled() { return g_enabled; }

bool viaModule() { return g_module; }

uint32_t pingIntervalMs() { return g_module ? PING_MODULE_MS : PING_TCP_MS; }

void statusJson(JsonObject out) {
  out["enabled"] = enabled();
  out["transport"] = viaModule() ? "usr" : "tcp";
  out["open"] = open();
  out["alive"] = alive();
  out["sent"] = g_sent;
  out["received"] = g_received;
  out["repeated"] = g_repeated;
  out["collisions"] = g_collisions;
  out["lost"] = g_lost;
  out["connectFailures"] = g_connectFailures;
  out["lastRxAgoMs"] = g_lastRxAt ? millis() - g_lastRxAt : 0;
  if (g_decoder != nullptr) {
    out["droppedFrames"] = g_decoder->droppedFrames();
    out["crcErrors"] = g_decoder->crcErrors();
  }
  Lock lock;
  out["host"] = g_settings.host;
  out["port"] = g_settings.port;
  out["queued"] = static_cast<uint32_t>(g_out.size());
  if (g_settings.module && SHELTR_USR_ON_BUS && Bus.stuckLow()) {
    out["lastError"] = F("la linea RS485 del modulo e' ferma: controlla i 12 V e i fili A e B");
  } else {
    out["lastError"] = g_lastError;
  }
}

}  // namespace cloudlink
