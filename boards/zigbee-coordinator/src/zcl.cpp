#include "zcl.h"

namespace zcl {

namespace {

// Byte occupati da un valore di lunghezza fissa; 0 = lunghezza variabile o tipo ignoto.
size_t fixedSize(uint8_t type) {
  if (type >= 0x08 && type <= 0x0F) return type - 0x08 + 1;  // data8..64
  if (type == T_BOOL) return 1;
  if (type >= 0x18 && type <= 0x1F) return type - 0x18 + 1;  // bitmap8..64
  if (type >= 0x20 && type <= 0x27) return type - 0x20 + 1;  // uint8..64
  if (type >= 0x28 && type <= 0x2F) return type - 0x28 + 1;  // int8..64
  switch (type) {
    case 0x30: return 1;   // enum8
    case 0x31: return 2;   // enum16
    case 0x38: return 2;   // semi
    case 0x39: return 4;   // float
    case 0x3A: return 8;   // double
    case 0xE0:             // ora
    case 0xE1:             // data
    case 0xE2: return 4;   // UTC
    case 0xE8:             // cluster id
    case 0xE9: return 2;   // attributo id
    case 0xEA: return 4;   // BACnet OID
    case T_IEEE: return 8;
    case 0xF1: return 16;  // chiave
    default: return 0;
  }
}

bool isSigned(uint8_t type) { return type >= 0x28 && type <= 0x2F; }

// Solo i tipi analogici portano la soglia di variazione nella configurazione dei report.
bool isAnalog(uint8_t type) {
  return (type >= 0x20 && type <= 0x2F) || (type >= 0x38 && type <= 0x3A) ||
         (type >= 0xE0 && type <= 0xE2);
}

void append(Bytes &out, uint64_t value, size_t size) {
  for (size_t i = 0; i < size; i++) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

uint16_t readU16(const uint8_t *data) {
  return static_cast<uint16_t>(data[0] | (data[1] << 8));
}

// Legge il valore a partire da data[index]. false = tipo ignoto o dati insufficienti.
bool readValue(const uint8_t *data, size_t length, size_t &index, Attribute &out) {
  const size_t size = fixedSize(out.type);
  if (size > 0) {
    if (index + size > length) return false;
    if (size <= 8 && out.type != 0x38 && out.type != 0x39 && out.type != 0x3A) {
      uint64_t raw = 0;
      for (size_t i = 0; i < size; i++) raw |= static_cast<uint64_t>(data[index + i]) << (8 * i);
      if (isSigned(out.type) && size < 8 && (raw & (1ULL << (8 * size - 1)))) {
        raw |= ~0ULL << (8 * size);
      }
      out.value = static_cast<int64_t>(raw);
      out.numeric = true;
    }
    index += size;
    return true;
  }
  if (out.type == 0x41 || out.type == T_STRING) {
    if (index >= length) return false;
    size_t count = data[index++];
    if (count == 0xFF) count = 0;  // stringa non valida
    if (index + count > length) return false;
    out.text.assign(reinterpret_cast<const char *>(data + index), count);
    index += count;
    return true;
  }
  if (out.type == 0x43 || out.type == 0x44) {
    if (index + 2 > length) return false;
    size_t count = readU16(data + index);
    index += 2;
    if (count == 0xFFFF) count = 0;
    if (index + count > length) return false;
    out.text.assign(reinterpret_cast<const char *>(data + index), count);
    index += count;
    return true;
  }
  return false;
}

}  // namespace

bool parseHeader(const uint8_t *data, size_t length, Header &out) {
  if (length < 3) return false;
  const uint8_t control = data[0];
  if ((control & 0x03) > 1) return false;
  out = Header();
  out.clusterSpecific = (control & 0x03) == 1;
  out.manufacturerSpecific = (control & 0x04) != 0;
  out.fromServer = (control & 0x08) != 0;
  out.disableDefaultResponse = (control & 0x10) != 0;
  size_t index = 1;
  if (out.manufacturerSpecific) {
    if (length < 5) return false;
    out.manufacturer = readU16(data + 1);
    index = 3;
  }
  out.sequence = data[index++];
  out.command = data[index++];
  out.length = index;
  return true;
}

std::vector<Attribute> parseReport(const uint8_t *payload, size_t length) {
  std::vector<Attribute> out;
  size_t index = 0;
  while (index + 3 <= length) {
    Attribute attribute;
    attribute.id = readU16(payload + index);
    attribute.type = payload[index + 2];
    index += 3;
    if (!readValue(payload, length, index, attribute)) break;
    out.push_back(attribute);
  }
  return out;
}

std::vector<Attribute> parseReadResponse(const uint8_t *payload, size_t length) {
  std::vector<Attribute> out;
  size_t index = 0;
  while (index + 3 <= length) {
    Attribute attribute;
    attribute.id = readU16(payload + index);
    const uint8_t status = payload[index + 2];
    index += 3;
    if (status != 0) continue;  // attributo non disponibile: nessun valore da leggere
    if (index >= length) break;
    attribute.type = payload[index++];
    if (!readValue(payload, length, index, attribute)) break;
    out.push_back(attribute);
  }
  return out;
}

Bytes readAttributes(uint8_t sequence, const std::vector<uint16_t> &ids) {
  Bytes out = {0x10, sequence, CMD_READ};
  for (uint16_t id : ids) append(out, id, 2);
  return out;
}

Bytes writeAttributes(uint8_t sequence, const std::vector<WriteValue> &values) {
  Bytes out = {0x10, sequence, CMD_WRITE};
  for (const WriteValue &item : values) {
    append(out, item.id, 2);
    out.push_back(item.type);
    append(out, item.value, fixedSize(item.type));
  }
  return out;
}

Bytes configureReporting(uint8_t sequence, const std::vector<Reporting> &items) {
  Bytes out = {0x10, sequence, CMD_CONFIGURE_REPORTING};
  for (const Reporting &item : items) {
    out.push_back(0x00);  // direzione: il dispositivo manda i report
    append(out, item.id, 2);
    out.push_back(item.type);
    append(out, item.minSec, 2);
    append(out, item.maxSec, 2);
    if (isAnalog(item.type)) append(out, item.change, fixedSize(item.type));
  }
  return out;
}

Bytes clusterCommand(uint8_t sequence, uint8_t command, const Bytes &payload, bool quiet) {
  Bytes out = {static_cast<uint8_t>(quiet ? 0x11 : 0x01), sequence, command};
  out.insert(out.end(), payload.begin(), payload.end());
  return out;
}

Bytes defaultResponse(const Header &received, uint8_t status) {
  Bytes out;
  uint8_t control = 0x10;
  if (!received.fromServer) control |= 0x08;  // rispondiamo nella direzione opposta
  if (received.manufacturerSpecific) control |= 0x04;
  out.push_back(control);
  if (received.manufacturerSpecific) append(out, received.manufacturer, 2);
  out.push_back(received.sequence);
  out.push_back(CMD_DEFAULT_RESPONSE);
  out.push_back(received.command);
  out.push_back(status);
  return out;
}

}  // namespace zcl
