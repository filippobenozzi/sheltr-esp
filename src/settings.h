#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include <map>
#include <vector>

#include "board_pins.h"

namespace cfg {

// Palette pastello delle stanze: stessi valori del portale.
extern const char *ROOM_PALETTE[10];
constexpr size_t ROOM_PALETTE_SIZE = 10;

struct ProfileEntry {
  String time = "00:00";     // luci / tapparelle: orario di scatto
  String from = "00:00";     // termostato: inizio fascia
  String to = "23:59";       // termostato: fine fascia
  String action = "off";     // luci: on/off - tapparelle: up/down
  float setpoint = 21.0f;    // termostato
  String mode = "winter";    // termostato: winter/summer
  uint8_t days = 0x7F;       // bit0 = lunedì ... bit6 = domenica
};

struct Profile {
  bool enabled = false;
  std::vector<ProfileEntry> entries;
};

struct Channel {
  uint8_t channel = 1;
  String name;
  String room = "Senza stanza";
  bool favorite = false;
  // Notifica di cambio stato: la invia il portale, il flag e' qui solo per tenerlo
  // sincronizzato in entrambe le direzioni (il dispositivo non invia notifiche).
  bool notifyOnChange = false;
  Profile profile;
};

// Passo di una sequenza: un'azione su un canale, seguita da un'attesa.
// `channelId` vuoto = passo di sola attesa.
struct SequenceStep {
  String channelId;
  String action;          // on | off | toggle | up | down | stop | level | setpoint | mode
  float value = 0.0f;     // livello dimmer (0-9) o setpoint (5-30)
  bool hasValue = false;
  String mode;            // winter | summer (termostati)
  uint16_t delaySec = 0;  // attesa dopo l'esecuzione del passo
};

// Pulsante virtuale: esegue una serie di passi, può essere assegnato a una stanza.
// Può partire da interfaccia, MQTT, orario, ingresso GPIO o comando sul bus.
struct Sequence {
  String id;
  String name;
  String room = "Senza stanza";
  bool favorite = false;
  uint16_t busTrigger = 0;  // 0 = disattivato; N = frame 0xAA con numero N (es. AA01)
  Profile schedule;         // orari di avvio (entry.time + entry.days)
  std::vector<SequenceStep> steps;
};

// Ingresso digitale: un contatto che avvia una sequenza.
// Nome, sequenza e notifica si impostano in Configurazione, i parametri elettrici in Sistema.
struct InputCfg {
  bool enabled = false;
  int8_t gpio = -1;
  bool pullup = true;      // resistenza interna di pull-up
  bool activeLow = true;   // contatto verso GND
  uint16_t debounceMs = 60;
  String name;
  String room = "Senza stanza";
  bool favorite = false;
  String sequenceId;
  // Notifica allo scatto: la invia il portale (il gateway pubblica solo l'evento).
  bool notifyOnChange = false;
  String notifyText;  // testo personalizzato; vuoto = testo predefinito
};

constexpr size_t INPUT_COUNT = 8;
constexpr size_t MAX_BOARDS = 32;

struct Board {
  String id;
  String name;
  String kind = "light";  // light | shutter | dimmer | thermostat
  uint8_t address = 1;
  uint8_t channelStart = 1;
  uint8_t channelEnd = 8;
  // Dispositivo Zigbee rappresentato da questa scheda (indirizzo IEEE, 16 cifre
  // esadecimali). Vuoto = scheda vera, collegata al bus.
  String zigbee;
  // Rele' o sonda a bordo rappresentati da questa scheda: "relay1", "relay2" o "probe".
  // Vuoto = non e' a bordo. Queste schede le crea e le toglie OnboardCfg.
  String onboard;
  // Termostati: stagione fissa ("winter", "summer", vuoto = si sceglie), temperatura e frecce
  // nascoste nel controllo, temperatura fissa (0 = nessuna, solo con le frecce nascoste).
  String fixedMode;
  bool hideSetpoint = false;
  float fixedSetpoint = 0.0f;
  std::vector<Channel> channels;
};

struct DeviceCfg {
  String id;  // UUID generato al primo avvio, non modificabile
  String name = SHELTR_PRODUCT_NAME;
};

struct AuthCfg {
  bool enabled = false;
  String username = "admin";
  String password = "cerebro";
  // Password della sezione Sistema (bus, rete, OTA, manutenzione): sempre richiesta.
  String systemPassword = "Algo1962";
};

struct BusCfg {
  int8_t tx = -1;
  int8_t rx = -1;
  int8_t de = -1;
  uint32_t baud = 9600;
  uint32_t timeoutMs = 1200;
  uint8_t retries = 2;
  uint16_t pollIntervalSec = 60;
};

struct NetworkCfg {
  String hostname = "cerebro";
  String wifiSsid;
  String wifiPassword;
  String apSsid;  // vuoto = Cerebro-<mac>
  String apPassword = "cerebro1234";
  bool apFallback = true;
  bool ethEnabled = SHELTR_HAS_ETHERNET;
  bool dhcp = true;
  String ip;
  String gateway;
  String subnet;
  String dns1;
  String dns2;
};

struct NtpCfg {
  bool enabled = true;
  String server = "pool.ntp.org";
  String tz = "CET-1CEST,M3.5.0,M10.5.0/3";  // Europa/Roma
};

// Orologio hardware DS3231 su I2C: tiene l'ora anche senza rete.
struct RtcCfg {
  bool enabled = SHELTR_RTC_ENABLED_DEFAULT;
  int8_t sda = SHELTR_RTC_SDA_DEFAULT;
  int8_t scl = SHELTR_RTC_SCL_DEFAULT;
  uint8_t address = 0x68;
};

// Aggiornamento firmware dal portale.
struct UpdateCfg {
  bool enabled = true;                     // controllo automatico
  String server = "smartdomocerebro.it";   // portale che distribuisce i firmware
  uint16_t checkIntervalHours = 12;        // 0 = solo controllo manuale
};

constexpr size_t RELAY_COUNT = 2;

// Rele' e sonda a bordo del Cerebro Remote: ognuno, se si usa, diventa una scheda.
struct OnboardCfg {
  String relays[RELAY_COUNT] = {"off", "off"};  // off | switch | thermostat (con la sonda)
  // Dopo un riavvio, o quando torna la corrente: 1 com'era, 0 spento, -1 non ancora scelto.
  int8_t remember[RELAY_COUNT] = {-1, -1};
  bool remembers(int relay) const { return relay >= 0 && static_cast<size_t>(relay) < RELAY_COUNT && remember[relay] == 1; }
  bool probe = false;          // la sonda si vede da sola fra i dispositivi
  float probeOffset = 0.0f;    // correzione della sonda, in gradi
  float differential = 0.3f;   // sotto (o sopra) il setpoint di quanto, prima di accendere
};

struct MqttCfg {
  bool enabled = false;
  String host;
  uint16_t port = 1883;
  String username;
  String password;
  String clientId;
  String baseTopic = "cerebro";
  bool discovery = true;
  String discoveryPrefix = "homeassistant";
  bool retain = true;
  uint8_t qos = 0;
  uint16_t stateIntervalSec = 30;
};

// Come si raggiunge il gateway TCP del portale: con la rete propria (WiFi/Ethernet) o
// attraverso un modulo USR DR154 collegato in RS485.
enum class CloudTransport : uint8_t { Tcp = 0, Usr = 1 };

// Seriale verso il modulo USR DR154, dove e' dedicata (LilyGO). Sul Cerebro Remote il modulo
// sta sul bus delle schede e questi valori non si usano.
struct UsrLinkCfg {
  int8_t tx = 1;
  int8_t rx = 3;
  int8_t de = -1;  // pin di direzione del transceiver RS485; -1 = automatico
  // Come il bus delle schede e la configurazione unica del portale: 9600 8N1.
  uint32_t baud = 9600;
};

struct CloudCfg {
  bool enabled = false;
  CloudTransport transport = CloudTransport::Tcp;
  UsrLinkCfg usr;
  // Indirizzo del portale (solo nome o IP) e porta del suo gateway dispositivi.
  String host;
  uint16_t port = 7700;
  // Assegnati dal portale quando il gateway viene aggiunto a una casa: vuoti finche'
  // e' "in attesa". La chiave la consegna il portale una volta sola e la si presenta
  // a ogni connessione: nessuno si puo' spacciare per questo gateway conoscendone il MAC.
  String instanceId;
  String instanceName = SHELTR_PRODUCT_NAME;
  String key;
  // Ultima revisione di impostazioni (preferiti/profili) applicata dal cloud: evita
  // che un messaggio vecchio sovrascriva modifiche fatte dopo in locale.
  uint32_t settingsRevision = 0;
};

// Aspetto dell'interfaccia web: vale per tutti quelli che la aprono.
struct UiCfg {
  String theme = "auto";  // light | dark | auto (segue il telefono o il computer)
};

// Alimentazione (dove la scheda la sente, vedi power.h).
struct PowerCfg {
  bool battery = SHELTR_HAS_POWER_SENSE;  // c'e' la batteria di riserva
  bool notify = true;                     // avvisa quando manca la corrente e quando torna
};

// Display del Cerebro Remote.
struct DisplayCfg {
  bool showPages = false;     // false = rete, indirizzo e Zigbee
  std::vector<String> pages;  // canali (<scheda>-c<n>), uno per pagina: termostati, prese e luci, sonde
};

// Notifiche via email mandate dal gateway stesso. Servono quando non c'e' il
// portale: se il gateway e' collegato al portale le notifiche le manda lui
// (conosce gli indirizzi di tutti gli utenti), altrimenti — se c'e' internet — le
// manda il gateway a questi indirizzi.
struct EmailCfg {
  bool enabled = false;
  String host;
  uint16_t port = 587;
  // ssl = TLS diretto (di solito porta 465), none = nessuna cifratura.
  // STARTTLS non c'e': non si puo' cifrare una connessione gia' aperta con la
  // libreria TLS dell'ESP32.
  String security = "ssl";
  String username;
  String password;
  String from;
  String fromName = SHELTR_PRODUCT_NAME;
  String recipients;  // uno o piu' indirizzi separati da virgola
};

struct Config {
  DeviceCfg device;
  AuthCfg auth;
  BusCfg bus;
  NetworkCfg network;
  NtpCfg ntp;
  RtcCfg rtc;
  UpdateCfg update;
  MqttCfg mqtt;
  CloudCfg cloud;
  EmailCfg email;
  UiCfg ui;
  PowerCfg power;
  DisplayCfg display;
  OnboardCfg onboard;
  std::map<String, String> roomColors;
  std::vector<Board> boards;
  std::vector<Sequence> sequences;
  std::vector<InputCfg> inputs;
  uint32_t revision = 0;
};

Config &config();

// Filesystem + caricamento configurazione. Se il file non esiste crea i default.
bool begin();
bool save();
bool filesystemMounted();
void resetDefaults(bool keepNetwork);

// La configurazione salvata, messa da parte prima di una modifica che potrebbe isolare il gateway:
// resta anche se si riavvia, finche' non la si toglie o non si torna a quella.
bool keepBackup();
bool hasBackup();
void dropBackup();
bool restoreBackup();  // dopo serve un riavvio
bool backupRestored();  // l'ultima modifica messa alla prova e' stata annullata

// Applica un documento JSON (dalla UI o da un backup) alla configurazione corrente.
bool applyJson(JsonObjectConst input, String &error);
void toJson(JsonObject out, bool includeSecrets);

// Serializza un profilo orario nel formato usato da UI e portale.
void profileJson(const Profile &profile, const String &kind, JsonObject out);

// Serializza una sequenza completa (passi e orari) per il portale.
void sequenceJson(const Sequence &sequence, JsonObject out);

// Stagione e temperatura fisse di un termostato (per gli altri moduli non aggiunge niente).
void fixedJson(const Board &board, JsonObject out);

// Applica le impostazioni arrivate dal portale: moduli (nomi, stanze, preferiti, notifiche,
// programmi orari), ingressi, sequenze, colori, polling e batteria. I moduli che il portale
// non nomina restano. Ritorna true se qualcosa e' cambiato (allora va salvato e ripubblicato).
bool applyCloudSettings(JsonObjectConst input);

// Toglie un modulo del bus (chiesto dal portale). I dispositivi Zigbee si tolgono dalla loro
// rete, rele' e sonda a bordo dalla configurazione del gateway.
bool removeBoard(const String &id);

// Toglie dal resto della configurazione i riferimenti ai canali di una scheda che si elimina:
// il display torna alla schermata di rete, e nelle sequenze le sue azioni spariscono lasciando
// le attese, cosi' il resto parte agli stessi tempi. Una sequenza che faceva solo quello resta,
// vuota. Ritorna gli id delle sequenze cambiate.
std::vector<String> dropBoardLinks(const String &boardId);

// Utility condivise
String slugify(const String &value, const String &fallback);
String cleanText(const String &value, const String &fallback);
uint8_t maxChannelsForKind(const String &kind);
String defaultChannelName(const String &kind, uint8_t channel);
String kindLabel(const String &kind);
String entityId(const String &boardId, uint8_t channel);
String roomColor(const String &room);
void setRoomColor(const String &room, const String &color);

Board *findBoard(const String &boardId);
Board *findBoardByAddress(uint8_t address);
Board *findBoardByZigbee(const String &ieee);
Board *findBoardOnboard(const String &key);
// true se a quell'indirizzo risponde un dispositivo Zigbee, non una scheda sul bus.
bool isZigbeeAddress(uint8_t address);
Channel *findChannel(const String &entityId, Board **boardOut);
Sequence *findSequence(const String &sequenceId);
Sequence *findSequenceByBusTrigger(uint16_t trigger);
std::vector<uint8_t> allAddresses();

// Identità del dispositivo: UUID generato una sola volta, non modificabile.
String newUuid();
// Identificativo hardware (MAC di fabbrica, 12 cifre esadecimali) con cui il gateway si
// presenta al portale, e il codice breve da cercare nel portale ("ESP-A1B2C3").
String deviceUid();
String deviceCode();
// "https://cloud.miodominio.it:7700/x" -> host "cloud.miodominio.it", porta 7700 (se indicata).
void parsePortalAddress(const String &value, String &host, uint16_t &port);

}  // namespace cfg
