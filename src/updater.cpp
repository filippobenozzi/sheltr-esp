#include "updater.h"

#include <HTTPClient.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <mbedtls/md.h>

#include <memory>

#include "json_utils.h"
#include "mqtt_bridge.h"
#include "net_manager.h"
#include "settings.h"
#include "version.h"


namespace updater {

namespace {

constexpr const char *ASSET_NAME = SHELTR_FW_ASSET;
constexpr const char *DEFAULT_SERVER = "smartdomocerebro.it";
constexpr const char *PATH = "/api/public/firmware/";

// Stato della macchina di aggiornamento, letto dall'interfaccia.
enum class State : uint8_t { Idle, Checking, Available, Downloading, Done, Failed };

volatile State g_state = State::Idle;
String g_error;
String g_latestVersion;
String g_latestNotes;
String g_latestSha256;
String g_publishedAt;
size_t g_latestSize = 0;
volatile uint32_t g_downloaded = 0;
uint32_t g_lastCheckAt = 0;
bool g_checkedOnce = false;
uint32_t g_nextCheckAt = 0;
uint32_t g_restartAt = 0;
TaskHandle_t g_task = nullptr;

// Aggiornamento chiesto dal portale: gli si racconta come va.
bool g_requested = false;
bool g_following = false;
State g_toldState = State::Idle;
uint8_t g_toldProgress = 0;

const char *stateName(State state) {
  switch (state) {
    case State::Checking: return "checking";
    case State::Available: return "available";
    case State::Downloading: return "downloading";
    case State::Done: return "done";
    case State::Failed: return "failed";
    default: return "idle";
  }
}

uint8_t progress() { return g_latestSize ? static_cast<uint8_t>((g_downloaded * 100ULL) / g_latestSize) : 0; }

// "smartdomocerebro.it" -> "https://smartdomocerebro.it/api/public/firmware/<scheda>". Con
// "http://" davanti si usa quello (portale di prova sulla rete locale).
String firmwareUrl() {
  String server = cfg::config().update.server;
  server.trim();
  while (server.endsWith("/")) server.remove(server.length() - 1);
  if (!server.length()) server = DEFAULT_SERVER;
  if (server.indexOf("://") < 0) server = String("https://") + server;
  return server + PATH + ASSET_NAME;
}

std::unique_ptr<WiFiClient> newClient(const String &url) {
  if (url.startsWith("http://")) return std::unique_ptr<WiFiClient>(new WiFiClient());
  // Nessuna verifica del certificato: senza NTP l'orologio può non essere ancora
  // sincronizzato e la validazione fallirebbe.
  std::unique_ptr<WiFiClientSecure> client(new WiFiClientSecure());
  client->setInsecure();
  client->setTimeout(15000);
  return std::unique_ptr<WiFiClient>(client.release());
}

void prepare(HTTPClient &http) {
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setConnectTimeout(12000);
  http.setTimeout(20000);
  http.setReuse(false);
}

// Impronta del file mentre arriva, con l'API che c'e' in entrambe le versioni di mbedTLS.
class Sha256 {
 public:
  Sha256() {
    mbedtls_md_init(&context_);
    ready_ = mbedtls_md_setup(&context_, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 0) == 0 &&
             mbedtls_md_starts(&context_) == 0;
  }
  ~Sha256() { mbedtls_md_free(&context_); }
  void add(const uint8_t *data, size_t length) { ready_ = ready_ && mbedtls_md_update(&context_, data, length) == 0; }
  String hex() {
    uint8_t digest[32];
    if (!ready_ || mbedtls_md_finish(&context_, digest) != 0) return String();
    char text[65];
    for (size_t i = 0; i < sizeof(digest); i++) snprintf(text + i * 2, 3, "%02x", digest[i]);
    return String(text);
  }

 private:
  mbedtls_md_context_t context_;
  bool ready_ = false;
};

// Scarica il firmware nella partizione OTA. Ritorna l'errore, vuoto se e' andato tutto bene.
String download() {
  const String url = firmwareUrl();
  std::unique_ptr<WiFiClient> client = newClient(url);
  HTTPClient http;
  prepare(http);
  if (!http.begin(*client, url)) return F("Connessione al portale non riuscita");

  const int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return String(F("Download non riuscito (HTTP ")) + code + ")";
  }
  const int contentLength = http.getSize();
  if (contentLength <= 0 || static_cast<size_t>(contentLength) != g_latestSize) {
    http.end();
    return F("Il portale ha mandato un file di dimensione diversa: riprova fra poco");
  }
  if (!Update.begin(contentLength)) {
    http.end();
    return String(F("Spazio OTA insufficiente: ")) + Update.errorString();
  }

  WiFiClient *stream = http.getStreamPtr();
  Sha256 sha;
  uint8_t buffer[1024];
  uint32_t written = 0;
  uint32_t idleSince = millis();
  String error;
  while (written < static_cast<uint32_t>(contentLength)) {
    const size_t available = stream->available();
    if (available == 0) {
      if (!http.connected()) break;
      if (millis() - idleSince > 20000) {
        error = F("Download interrotto: nessun dato dal portale");
        break;
      }
      delay(10);
      continue;
    }
    idleSince = millis();
    const size_t chunk = stream->readBytes(buffer, min(available, sizeof(buffer)));
    if (chunk == 0) continue;
    sha.add(buffer, chunk);
    if (Update.write(buffer, chunk) != chunk) {
      error = String(F("Scrittura firmware fallita: ")) + Update.errorString();
      break;
    }
    written += chunk;
    g_downloaded = written;
  }
  http.end();

  if (!error.length() && written != static_cast<uint32_t>(contentLength)) error = F("Download incompleto");
  if (!error.length() && sha.hex() != g_latestSha256) error = F("Il file scaricato è rovinato: riprova");
  if (error.length()) {
    Update.abort();
    return error;
  }
  if (!Update.end(true)) return String(F("Firmware non valido: ")) + Update.errorString();
  return String();
}

void installTask(void *) {
  g_error = download();
  if (g_error.length()) {
    g_state = State::Failed;
  } else {
    log_i("Aggiornamento dal portale completato (%s), riavvio", g_latestVersion.c_str());
    // Il tempo di dirlo al portale e all'interfaccia.
    g_restartAt = millis() + 4000;
    g_state = State::Done;
  }
  g_task = nullptr;
  vTaskDelete(nullptr);
}

bool fail(String &error, const String &text) {
  error = text;
  g_error = text;
  g_state = State::Failed;
  return false;
}

void tellPortal(const char *state) {
  JsonDocument doc;
  doc["type"] = "update";
  doc["state"] = state;
  doc["installed"] = SHELTR_FW_VERSION;
  if (g_latestVersion.length()) doc["version"] = g_latestVersion;
  doc["progress"] = progress();
  if (g_error.length()) doc["error"] = g_error;
  String payload;
  serializeJson(doc, payload);
  mqtt::publishEvent(payload);
}

// Richiesta dal portale: un passo a giro di loop, il download va per conto suo.
void follow() {
  if (g_requested && !busy()) {
    g_requested = false;
    g_following = true;
    g_toldProgress = 0;
    String error;
    if (!check(error)) {
      g_following = false;
      tellPortal("failed");
      return;
    }
    if (g_state != State::Available) {
      g_following = false;
      tellPortal("current");  // gia' l'ultima
      return;
    }
    g_toldState = State::Available;
    if (!startInstall(error)) {
      g_following = false;
      tellPortal("failed");
      return;
    }
  }
  if (!g_following) return;
  const State state = g_state;
  const uint8_t percent = progress();
  const bool moved = state == State::Downloading && percent >= g_toldProgress + 10;
  if (state == g_toldState && !moved) return;
  g_toldState = state;
  g_toldProgress = percent;
  tellPortal(stateName(state));
  if (state == State::Done || state == State::Failed) g_following = false;
}

}  // namespace

void begin() {
  // Primo controllo poco dopo l'avvio, quando la rete è già salita.
  g_nextCheckAt = millis() + 45000;
}

bool busy() {
  return g_state == State::Checking || g_state == State::Downloading || g_state == State::Done || g_task != nullptr;
}

bool check(String &error) {
  if (busy()) {
    error = F("Aggiornamento già in corso");
    return false;
  }
  if (!net::online()) return fail(error, F("Il gateway non ha una rete sua (WiFi o cavo): si aggiorna via USB"));

  g_state = State::Checking;
  g_error = "";

  const String url = firmwareUrl() + "/info";
  std::unique_ptr<WiFiClient> client = newClient(url);
  HTTPClient http;
  prepare(http);
  if (!http.begin(*client, url)) return fail(error, F("Connessione al portale non riuscita"));
  const int code = http.GET();
  const String body = code == HTTP_CODE_OK ? http.getString() : String();
  http.end();
  if (code == HTTP_CODE_NOT_FOUND) return fail(error, F("Il portale non ha un firmware per questa scheda"));
  if (code != HTTP_CODE_OK) {
    return fail(error, code > 0 ? String(F("Il portale ha risposto ")) + code : String(F("Portale non raggiungibile (rete o TLS)")));
  }

  JsonDocument doc(&SpiRamAllocator::instance());
  if (deserializeJson(doc, body)) return fail(error, F("Risposta del portale non leggibile"));
  const String version = doc["version"] | "";
  const String sha256 = doc["sha256"] | "";
  const size_t size = doc["size"] | 0;
  if (!version.length() || sha256.length() != 64 || size == 0) return fail(error, F("Risposta del portale non leggibile"));

  g_latestVersion = version;
  g_latestSha256 = sha256;
  g_latestSize = size;
  g_downloaded = 0;
  g_publishedAt = doc["publishedAt"] | "";
  g_latestNotes = String(doc["notes"] | "").substring(0, 240);
  g_lastCheckAt = millis();
  g_checkedOnce = true;
  g_state = version::newer(version.c_str(), SHELTR_FW_VERSION) ? State::Available : State::Idle;
  log_i("Controllo aggiornamenti: installata %s, disponibile %s", SHELTR_FW_VERSION, version.c_str());
  return true;
}

bool startInstall(String &error) {
  if (busy()) {
    error = F("Aggiornamento già in corso");
    return false;
  }
  if (!g_latestSha256.length()) {
    error = F("Esegui prima il controllo aggiornamenti");
    return false;
  }
  if (!net::online()) {
    error = F("Nessuna connessione di rete");
    return false;
  }

  g_error = "";
  g_downloaded = 0;
  g_state = State::Downloading;

  // Task dedicato: il download dura decine di secondi e il web server deve
  // continuare a rispondere per mostrare l'avanzamento.
  if (xTaskCreatePinnedToCore(installTask, "cerebro-ota", 12288, nullptr, 1, &g_task,
                              portNUM_PROCESSORS - 1) != pdPASS) {
    g_task = nullptr;
    return fail(error, F("Impossibile avviare il download"));
  }
  return true;
}

void requestUpdate() { g_requested = true; }

void loop() {
  follow();
  if (g_restartAt != 0 && static_cast<int32_t>(millis() - g_restartAt) > 0) {
    ESP.restart();
  }

  const cfg::UpdateCfg &settings = cfg::config().update;
  if (!settings.enabled || settings.checkIntervalHours == 0) return;
  if (busy()) return;
  if (static_cast<int32_t>(millis() - g_nextCheckAt) < 0) return;
  if (!net::online()) {
    g_nextCheckAt = millis() + 60000;  // riprova quando la rete torna
    return;
  }

  g_nextCheckAt = millis() + static_cast<uint32_t>(settings.checkIntervalHours) * 3600000UL;
  String error;
  check(error);
}

void statusJson(JsonObject out) {
  const cfg::UpdateCfg &settings = cfg::config().update;
  const State state = g_state;
  out["enabled"] = settings.enabled;
  out["server"] = settings.server;
  out["checkIntervalHours"] = settings.checkIntervalHours;
  out["installedVersion"] = SHELTR_FW_VERSION;
  out["state"] = stateName(state);
  out["checked"] = g_checkedOnce;
  out["lastCheckAgoMs"] = g_lastCheckAt ? millis() - g_lastCheckAt : 0;
  out["available"] = state == State::Available;
  out["latestRelease"] = g_latestVersion;
  out["latestName"] = g_latestVersion.length() ? String("Cerebro ") + g_latestVersion : String();
  out["notes"] = g_latestNotes;
  out["publishedAt"] = g_publishedAt;
  out["size"] = static_cast<uint32_t>(g_latestSize);
  out["downloaded"] = static_cast<uint32_t>(g_downloaded);
  out["progress"] = progress();
  out["error"] = g_error;
  out["restarting"] = g_restartAt != 0;
}

}  // namespace updater
