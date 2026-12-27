#pragma once

// Protocollo proprietario Tuya (cluster 0xEF00).
//
// I dispositivi "TS0601" non usano i cluster Zigbee standard: scambiano "datapoint"
// numerati (numero, tipo, valore) il cui significato cambia da un modello all'altro. Il
// modello si riconosce dal nome del produttore (_TZE204_...), e per ogni termostato la
// tabella in tuya.cpp dice quale datapoint e' la temperatura, quale il setpoint, ecc.

#include <string>
#include <vector>

#include "zcl.h"

namespace tuya {

using zcl::Bytes;

constexpr uint16_t CLUSTER = 0xEF00;

// Comandi del cluster
constexpr uint8_t CMD_DATA_REQUEST = 0x00;  // noi -> dispositivo: scrivi
constexpr uint8_t CMD_DATA_QUERY = 0x03;    // noi -> dispositivo: racconta tutto
constexpr uint8_t CMD_MCU_VERSION = 0x11;   // il dispositivo dice che versione e' (si e' acceso)
constexpr uint8_t CMD_SYNC_TIME = 0x24;     // il dispositivo chiede l'ora
constexpr uint8_t CMD_GATEWAY_STATUS = 0x25;  // il dispositivo chiede se siamo collegati
// Il dispositivo racconta dei datapoint: cambia il motivo, non il contenuto.
bool isReport(uint8_t command);

constexpr uint8_t T_RAW = 0, T_BOOL = 1, T_VALUE = 2, T_STRING = 3, T_ENUM = 4, T_BITMAP = 5;

struct Datapoint {
  uint8_t id = 0;
  uint8_t type = T_RAW;
  int32_t value = 0;     // per i tipi numerici
  uint16_t length = 0;   // byte ricevuti
  bool numeric() const { return type != T_RAW && type != T_STRING && length >= 1 && length <= 4; }
};

// Datapoint di un messaggio (due byte di sequenza e poi i record). Un record tronco
// interrompe la lettura: quelli prima restano validi.
std::vector<Datapoint> parse(const uint8_t *payload, size_t length);
// Contenuto di CMD_DATA_REQUEST per scrivere un datapoint.
Bytes encode(uint16_t sequence, const Datapoint &item);
// "1=1 16=205 65=[25]": per la console e per l'interfaccia.
std::string describe(const std::vector<Datapoint> &items);

// Dove un termostato tiene le sue grandezze. Datapoint 0 = non c'e'.
struct Thermostat {
  const char *makers;  // nomi dei produttori, separati da spazi

  uint8_t power;  // acceso/spento
  uint8_t powerType;
  uint8_t powerOn, powerOff;

  uint8_t setpoint, setpointScale;        // unita' per grado: 10 = decimi, 1 = gradi interi
  uint8_t temperature, temperatureScale;

  uint8_t heating;      // sta scaldando (o raffreddando)
  uint8_t heatingMask;  // bit n = il valore n significa "in funzione"

  uint8_t program;        // modo di funzionamento
  uint8_t programManual;  // valore che tiene il setpoint finche' non lo si cambia

  uint8_t season;  // caldo/freddo
  uint8_t seasonHeat, seasonCool;

  uint8_t battery;  // %

  uint8_t recountEnd = 0;  // ultimo datapoint che racconta dopo un rientro in rete; 0 = non si sa
};

// nullptr se il modello non e' in tabella.
const Thermostat *thermostat(const std::string &manufacturer);
// Quante righe ha la tabella e quali sono: per i test.
const std::vector<Thermostat> &thermostats();

}  // namespace tuya
