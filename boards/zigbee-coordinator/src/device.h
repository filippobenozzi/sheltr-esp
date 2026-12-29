#pragma once

// Un dispositivo Zigbee visto come una scheda AlgoDomo.
//
// Ogni dispositivo occupa un indirizzo; i suoi endpoint diventano i canali della
// scheda. Qui sta tutta la conversione: dagli attributi Zigbee allo stato, dallo stato
// al frame di polling 0x40, dai comandi AlgoDomo ai comandi Zigbee.
// Nessuna dipendenza da Arduino: si verifica sull'host.

#include <array>
#include <string>
#include <vector>

#include "tuya.h"
#include "zcl.h"

namespace zb {

using Ieee = std::array<uint8_t, 8>;  // come nello stack: byte meno significativo per primo

std::string ieeeText(const Ieee &address);  // 16 cifre esadecimali
bool parseIeee(const std::string &text, Ieee &out);

constexpr size_t FRAME_LEN = 14;
using Frame = std::array<uint8_t, FRAME_LEN>;
Frame makeFrame(uint8_t address, uint8_t command, const std::vector<uint8_t> &g = {});

enum class Kind : uint8_t { Unknown, Light, Dimmer, Shutter, Thermostat, Probe, Input };
const char *kindName(Kind kind);
Kind kindFromName(const std::string &name);

struct Endpoint {
  uint8_t id = 0;
  uint16_t profile = 0;
  uint16_t deviceId = 0;
  std::vector<uint16_t> in;   // cluster server: quello che il dispositivo sa fare
  std::vector<uint16_t> out;  // cluster client: quello che il dispositivo comanda
  bool hasIn(uint16_t cluster) const;
  bool hasOut(uint16_t cluster) const;
};

struct State {
  uint8_t outputs = 0;  // bit per canale, 1 = acceso
  uint8_t inputs = 0;   // bit per canale, 1 = attivo (nel frame e' invertito)
  uint8_t rawLevel = 0;  // 0..254
  bool hasTemperature = false;
  int16_t temperature = 0;  // centesimi di grado
  int16_t heatSetpoint = 0;
  int16_t coolSetpoint = 0;
  uint8_t systemMode = 0xFF;  // 0 = spento, 3 = freddo, 4 = caldo, 0xFF = sconosciuto
  uint8_t controlSequence = 0xFF;  // 2 e 3 = solo riscaldamento, 0xFF = sconosciuto
  bool heating = false;
  bool hasRunning = false;  // dice se e' in funzione (0x0029): la richiesta di calore non conta
  bool hasPower = false;
  int32_t powerW = 0;
  int16_t humidity = -1;  // centesimi di %
  int16_t battery = -1;   // %
  int16_t position = -1;  // tapparella, % di chiusura
};

struct Device {
  Ieee ieee{};
  uint16_t shortAddress = 0xFFFF;
  uint8_t capability = 0;
  uint8_t address = 0;  // indirizzo AlgoDomo; 0 = nessuno
  std::string name;
  std::string manufacturer;
  std::string model;
  Kind kind = Kind::Unknown;
  bool plug = false;  // e' una presa: per il resto un interruttore come gli altri
  std::vector<Endpoint> endpoints;
  std::vector<uint8_t> channels;  // endpoint del canale 1, 2, ...
  // Primo scenario AAnn emesso quando l'ingresso 1 si attiva (ingresso 2 -> nn+1, ...).
  uint8_t scenario = 0;
  bool summer = false;
  // Scala delle misure di potenza (dichiarata dal dispositivo).
  uint32_t acMultiplier = 1, acDivisor = 1;
  uint32_t meterMultiplier = 1, meterDivisor = 1;
  // Termostato Tuya: il significato dei suoi datapoint (nullptr = parla Zigbee standard).
  const tuya::Thermostat *tuyaMap = nullptr;

  // Stato, non salvato
  State state;
  bool ready = false;  // riconosciuto: si puo' comandare
  bool online = false;
  uint8_t lqi = 0;
  uint32_t lastSeen = 0;
  uint32_t pulseUntil = 0;  // ingressi impulsivi (tasti): quando tornano a riposo
  uint8_t pulseMask = 0;
  std::vector<tuya::Datapoint> datapoints;  // ultimo valore di ogni datapoint Tuya ricevuto

  // I dispositivi a batteria dormono: ricevono i comandi quando si svegliano. Lo dicono
  // all'aggancio; un termostato Tuya con la carica fra i datapoint e' a batteria comunque.
  bool sleepy() const {
    return (capability & 0x08) == 0 || (tuyaMap != nullptr && tuyaMap->battery != 0);
  }
  // Termostato che non ha il freddo: "estate" non esiste.
  bool heatingOnly() const;
  int16_t setpoint() const { return summer ? state.coolSetpoint : state.heatSetpoint; }
  const Endpoint *endpoint(uint8_t id) const;
  // Canale (da 1) dell'endpoint; 0 se non ne ha uno.
  uint8_t channelOf(uint8_t endpoint) const;
  // Endpoint col protocollo proprietario Tuya; 0 se non lo usa.
  uint8_t tuyaEndpoint() const;
  // Tuya a batteria: se gli si scrive mentre racconta il suo stato puo' riavviarsi in
  // continuazione (visto da Z2S_Library sul BOT-R9V). Si parla solo quando tace.
  bool delicate() const { return sleepy() && tuyaEndpoint() != 0; }
};

// Dagli endpoint e dal modello ricava tipo e canali.
void classify(Device &device);
std::string defaultName(const Device &device);

// Livello AlgoDomo (0-9) <-> livello Zigbee (0-254).
uint8_t levelFromRaw(uint8_t raw);
uint8_t levelToRaw(uint8_t level);

// Frame 0x40 con lo stato del dispositivo, come lo darebbe una scheda.
Frame pollFrame(const Device &device);

// Effetto di un messaggio ricevuto dal dispositivo.
struct Change {
  bool state = false;   // il frame di polling e' cambiato
  bool info = false;    // e' cambiato qualcosa che si vede solo nell'interfaccia
  uint8_t pressed = 0;  // ingressi appena attivati (bit per canale)
};

Change applyAttributes(Device &device, uint8_t endpoint, uint16_t cluster,
                       const std::vector<zcl::Attribute> &attributes);
// Comando spontaneo (telecomandi, sensori IAS).
Change applyCommand(Device &device, uint8_t endpoint, uint16_t cluster, const zcl::Header &header,
                    const uint8_t *payload, size_t length, uint32_t now);
Change releasePulse(Device &device, uint32_t now);
// Datapoint raccontati da un dispositivo Tuya.
Change applyDatapoints(Device &device, const std::vector<tuya::Datapoint> &items);
// Annota il valore senza cambiare lo stato. true se e' nuovo.
bool rememberDatapoint(Device &device, const tuya::Datapoint &item);

// Traduzione di un comando AlgoDomo.
struct ZclMessage {
  uint8_t endpoint = 0;
  uint16_t cluster = 0;
  bool write = false;  // scrittura di attributi invece di comando di cluster
  uint8_t command = 0;
  zcl::Bytes payload;
  std::vector<zcl::WriteValue> values;
  tuya::Datapoint datapoint;  // scrittura di un datapoint Tuya, se ha un numero
};

struct Plan {
  bool ok = false;
  std::string error;
  bool reply = true;             // 0x54 non vuole risposta
  std::vector<ZclMessage> messages;
  State after;                   // stato se il dispositivo conferma
  bool summer = false;
  std::vector<ZclMessage> later; // seconda meta' di un impulso
};

Plan planCommand(const Device &device, const Frame &frame);

// Attributi da leggere per conoscere lo stato, e report da chiedere, per un cluster.
std::vector<uint16_t> stateAttributes(uint16_t cluster);
std::vector<zcl::Reporting> reportsFor(uint16_t cluster);
// Report in piu', da chiedere a parte: chi non li ha non deve rifiutare anche gli altri.
std::vector<zcl::Reporting> extraReportsFor(uint16_t cluster);

}  // namespace zb
