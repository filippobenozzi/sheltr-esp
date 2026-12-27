#pragma once

// Codifica e decodifica delle trame ZCL (Zigbee Cluster Library).
//
// Non dipende ne' da Arduino ne' dallo stack Zigbee: allo stack si chiede solo di
// trasportare i byte. Cosi' tutto quello che decide "cosa dire" ai dispositivi si puo'
// verificare sull'host (vedi test/zigbee_coordinator_host_test.cpp).

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

namespace zcl {

using Bytes = std::vector<uint8_t>;

// Cluster usati dal gateway
constexpr uint16_t CL_BASIC = 0x0000;
constexpr uint16_t CL_POWER = 0x0001;
constexpr uint16_t CL_SCENES = 0x0005;
constexpr uint16_t CL_ONOFF = 0x0006;
constexpr uint16_t CL_LEVEL = 0x0008;
constexpr uint16_t CL_MULTISTATE = 0x0012;
constexpr uint16_t CL_WINDOW = 0x0102;
constexpr uint16_t CL_THERMOSTAT = 0x0201;
constexpr uint16_t CL_TEMPERATURE = 0x0402;
constexpr uint16_t CL_HUMIDITY = 0x0405;
constexpr uint16_t CL_OCCUPANCY = 0x0406;
constexpr uint16_t CL_IAS_ZONE = 0x0500;
constexpr uint16_t CL_METERING = 0x0702;
constexpr uint16_t CL_ELECTRICAL = 0x0B04;

constexpr uint16_t PROFILE_HA = 0x0104;

// Comandi globali
constexpr uint8_t CMD_READ = 0x00;
constexpr uint8_t CMD_READ_RESPONSE = 0x01;
constexpr uint8_t CMD_WRITE = 0x02;
constexpr uint8_t CMD_WRITE_RESPONSE = 0x04;
constexpr uint8_t CMD_CONFIGURE_REPORTING = 0x06;
constexpr uint8_t CMD_CONFIGURE_REPORTING_RESPONSE = 0x07;
constexpr uint8_t CMD_REPORT = 0x0A;
constexpr uint8_t CMD_DEFAULT_RESPONSE = 0x0B;

// Tipi di dato
constexpr uint8_t T_BOOL = 0x10;
constexpr uint8_t T_MAP8 = 0x18;
constexpr uint8_t T_MAP16 = 0x19;
constexpr uint8_t T_U8 = 0x20;
constexpr uint8_t T_U16 = 0x21;
constexpr uint8_t T_U24 = 0x22;
constexpr uint8_t T_S16 = 0x29;
constexpr uint8_t T_S24 = 0x2A;
constexpr uint8_t T_ENUM8 = 0x30;
constexpr uint8_t T_STRING = 0x42;
constexpr uint8_t T_IEEE = 0xF0;

struct Header {
  bool clusterSpecific = false;
  bool manufacturerSpecific = false;
  bool fromServer = false;
  bool disableDefaultResponse = false;
  uint16_t manufacturer = 0;
  uint8_t sequence = 0;
  uint8_t command = 0;
  size_t length = 0;  // byte occupati dall'intestazione
};

bool parseHeader(const uint8_t *data, size_t length, Header &out);

struct Attribute {
  uint16_t id = 0;
  uint8_t type = 0;
  bool numeric = false;
  int64_t value = 0;
  std::string text;
};

// Attributi di un report (id, tipo, valore) e di una risposta di lettura (id, esito, ...).
// Un tipo sconosciuto interrompe la lettura: quello che c'era prima resta valido.
std::vector<Attribute> parseReport(const uint8_t *payload, size_t length);
std::vector<Attribute> parseReadResponse(const uint8_t *payload, size_t length);

struct WriteValue {
  uint16_t id;
  uint8_t type;
  uint64_t value;
};

struct Reporting {
  uint16_t id;
  uint8_t type;
  uint16_t minSec;
  uint16_t maxSec;
  uint32_t change;  // ignorato per i tipi discreti
};

Bytes readAttributes(uint8_t sequence, const std::vector<uint16_t> &ids);
Bytes writeAttributes(uint8_t sequence, const std::vector<WriteValue> &values);
Bytes configureReporting(uint8_t sequence, const std::vector<Reporting> &items);
// Comando di cluster, dal client (noi) al server (il dispositivo).
// quiet: il dispositivo risponde solo se c'e' un errore.
Bytes clusterCommand(uint8_t sequence, uint8_t command, const Bytes &payload = {}, bool quiet = false);
// Risposta standard a un messaggio ricevuto.
Bytes defaultResponse(const Header &received, uint8_t status);

}  // namespace zcl
