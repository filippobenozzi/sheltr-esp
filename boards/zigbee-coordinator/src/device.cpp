#include "device.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace zb {

using namespace zcl;

namespace {

constexpr uint8_t CMD_POLL = 0x40;
constexpr uint8_t RELAYS[8] = {0x51, 0x52, 0x53, 0x54, 0x65, 0x66, 0x67, 0x68};
constexpr uint8_t ON = 0x41, OFF = 0x53, PULSE = 0x50, TOGGLE_SILENT = 0x54, TOGGLE = 0x55;
constexpr uint32_t PULSE_MS = 1500;  // quanto resta attivo l'ingresso di un tasto
constexpr uint8_t MODE_OFF = 0, MODE_COOL = 3, MODE_HEAT = 4;

bool contains(const std::vector<uint16_t> &list, uint16_t value) {
  return std::find(list.begin(), list.end(), value) != list.end();
}

bool startsWith(const std::string &text, const char *prefix) { return text.rfind(prefix, 0) == 0; }

// Alcuni sensori e tasti Aqara si presentano come interruttori (cluster On/Off server):
// senza questa eccezione un contatto magnetico comparirebbe come una luce.
bool inputByModel(const Device &device) {
  return startsWith(device.model, "lumi.sensor_") || startsWith(device.model, "lumi.remote") ||
         startsWith(device.model, "lumi.magnet") || startsWith(device.model, "lumi.motion");
}

// Dispositivi HA che comandano o misurano soltanto.
bool controllerId(uint16_t deviceId) {
  return deviceId <= 0x0001 || (deviceId >= 0x0003 && deviceId <= 0x0006) ||
         (deviceId >= 0x0103 && deviceId <= 0x0107) || deviceId == 0x0302 || deviceId == 0x0307 ||
         deviceId == 0x0402 || (deviceId >= 0x0800 && deviceId <= 0x0830);
}

// Una presa e' accesa o spenta, anche quando dichiara la luminosita' come le IKEA e le Innr: non
// deve comparire fra i dimmer. Quelle regolabili si presentano con un altro numero (0x010B).
bool plugEndpoint(const Device &device, const Endpoint &endpoint) {
  return endpoint.deviceId == 0x0009 || endpoint.deviceId == 0x0051 || endpoint.deviceId == 0x010A ||
         (endpoint.profile == 0xC05E && endpoint.deviceId == 0x0010) || startsWith(device.model, "TS011F") ||
         startsWith(device.model, "TS0121") || startsWith(device.model, "lumi.plug");
}

bool drivesOutput(const Device &device, const Endpoint &endpoint) {
  if (!endpoint.hasIn(CL_ONOFF) || inputByModel(device)) return false;
  return !(device.sleepy() && controllerId(endpoint.deviceId));
}

bool sensesInput(const Device &device, const Endpoint &endpoint) {
  if (endpoint.hasIn(CL_IAS_ZONE) || endpoint.hasIn(CL_OCCUPANCY)) return true;
  if (inputByModel(device)) return endpoint.hasIn(CL_ONOFF) || endpoint.hasIn(CL_MULTISTATE);
  return endpoint.hasOut(CL_ONOFF) || endpoint.hasOut(CL_SCENES);
}

uint8_t bitOf(uint8_t channel) {
  return channel >= 1 && channel <= 8 ? static_cast<uint8_t>(1 << (channel - 1)) : 0;
}

bool inputsAreButtons(const Device &device, const Endpoint *endpoint) {
  return endpoint != nullptr && !endpoint->hasIn(CL_IAS_ZONE) && !endpoint->hasIn(CL_OCCUPANCY) &&
         !startsWith(device.model, "lumi.sensor_magnet") && !startsWith(device.model, "lumi.magnet");
}

Change setInput(Device &device, uint8_t channel, bool active) {
  Change change;
  const uint8_t bit = bitOf(channel);
  if (bit == 0) return change;
  const bool before = (device.state.inputs & bit) != 0;
  if (before == active) return change;
  if (active) {
    device.state.inputs |= bit;
    change.pressed = bit;
  } else {
    device.state.inputs &= static_cast<uint8_t>(~bit);
  }
  change.state = true;
  return change;
}

// Un tasto non ha uno stato: l'ingresso si attiva e torna a riposo da solo.
Change press(Device &device, uint8_t channel, uint32_t now) {
  Change change;
  const uint8_t bit = bitOf(channel);
  if (bit == 0) return change;
  device.state.inputs |= bit;
  device.pulseMask |= bit;
  device.pulseUntil = now + PULSE_MS;
  change.state = true;
  change.pressed = bit;  // due pressioni ravvicinate valgono due
  return change;
}

int32_t scalePower(int64_t raw, uint32_t multiplier, uint32_t divisor, int32_t unit) {
  if (divisor == 0) divisor = 1;
  if (multiplier == 0) multiplier = 1;
  return static_cast<int32_t>(raw * multiplier * unit / divisor);
}

uint8_t boardType(const Device &device) {
  const size_t channels = device.channels.size();
  switch (device.kind) {
    case Kind::Light: return channels <= 1 ? 3 : channels == 2 ? 2 : channels <= 4 ? 1 : 10;
    case Kind::Dimmer: return 5;
    case Kind::Shutter: return channels <= 2 ? 6 : 11;
    case Kind::Thermostat:
    case Kind::Probe: return 8;
    case Kind::Input: return 4;
    default: return 0;
  }
}

ZclMessage clusterMessage(uint8_t endpoint, uint16_t cluster, uint8_t command, Bytes payload = {}) {
  ZclMessage message;
  message.endpoint = endpoint;
  message.cluster = cluster;
  message.command = command;
  message.payload = std::move(payload);
  return message;
}

Plan refuse(const std::string &reason) {
  Plan plan;
  plan.error = reason;
  return plan;
}

Plan planSwitch(const Device &device, uint8_t channel, uint8_t action) {
  if (device.kind != Kind::Light && device.kind != Kind::Dimmer) {
    return refuse("questo dispositivo non ha uscite da accendere");
  }
  if (channel < 1 || channel > device.channels.size()) return refuse("canale inesistente");
  const uint8_t endpoint = device.channels[channel - 1];
  const uint8_t bit = bitOf(channel);

  Plan plan;
  plan.after = device.state;
  plan.summer = device.summer;
  bool on = false;
  switch (action) {
    case ON: on = true; break;
    case OFF: on = false; break;
    case TOGGLE_SILENT: plan.reply = false;  // fallthrough
    case TOGGLE: on = (device.state.outputs & bit) == 0; break;
    case PULSE:
      on = true;
      plan.later.push_back(clusterMessage(endpoint, CL_ONOFF, 0x00));
      break;
    default: return refuse("azione non valida");
  }
  plan.messages.push_back(clusterMessage(endpoint, CL_ONOFF, on ? 0x01 : 0x00));
  if (on) plan.after.outputs |= bit;
  else plan.after.outputs &= static_cast<uint8_t>(~bit);
  if (on && device.kind == Kind::Dimmer && plan.after.rawLevel == 0) plan.after.rawLevel = 254;
  plan.ok = true;
  return plan;
}

Plan planLevel(const Device &device, uint8_t level) {
  if (device.kind != Kind::Dimmer || device.channels.empty()) {
    return refuse("questo dispositivo non e' un dimmer");
  }
  if (level > 9) return refuse("livello non valido (0-9)");
  Plan plan;
  plan.after = device.state;
  plan.summer = device.summer;
  const uint8_t endpoint = device.channels[0];
  if (level == 0) {
    // Off, non livello 0: la lampada conserva la luminosita' per la prossima accensione.
    plan.messages.push_back(clusterMessage(endpoint, CL_ONOFF, 0x00));
    plan.after.outputs &= 0xFE;
  } else {
    const uint8_t raw = levelToRaw(level);
    // Move to Level (with On/Off), transizione di 0,4 s
    plan.messages.push_back(clusterMessage(endpoint, CL_LEVEL, 0x04, {raw, 0x04, 0x00}));
    plan.after.rawLevel = raw;
    plan.after.outputs |= 0x01;
  }
  plan.ok = true;
  return plan;
}

Plan planShutter(const Device &device, uint8_t channel, uint8_t action) {
  if (device.kind != Kind::Shutter) return refuse("questo dispositivo non e' una tapparella");
  if (channel < 1 || channel > device.channels.size()) return refuse("canale inesistente");
  uint8_t command = 0;
  switch (action) {
    case 0x55: command = 0x00; break;  // su
    case 0x44: command = 0x01; break;  // giu'
    case 0x53: command = 0x02; break;  // stop
    default: return refuse("azione non valida");
  }
  Plan plan;
  plan.after = device.state;
  plan.summer = device.summer;
  plan.messages.push_back(clusterMessage(device.channels[channel - 1], CL_WINDOW, command));
  plan.ok = true;
  return plan;
}

ZclMessage thermostatWrite(uint8_t endpoint, std::vector<WriteValue> values) {
  ZclMessage message;
  message.endpoint = endpoint;
  message.cluster = CL_THERMOSTAT;
  message.write = true;
  message.values = std::move(values);
  return message;
}

// ------------------------------------------------------------ termostati Tuya

constexpr size_t MAX_DATAPOINTS = 64;

const tuya::Datapoint *known(const Device &device, uint8_t id) {
  for (const tuya::Datapoint &item : device.datapoints) {
    if (item.id == id) return &item;
  }
  return nullptr;
}

// Dall'unita' del termostato ai centesimi di grado. false = valore senza senso.
bool toHundredths(int32_t value, uint8_t scale, int16_t &out) {
  if (value > 0x7FFF && value <= 0xFFFF) value -= 0x10000;  // negativo su 16 bit
  if (value < -1000 || value > 1000) return false;
  const int32_t hundredths = value * 100 / scale;
  if (hundredths < -5000 || hundredths > 10000) return false;
  out = static_cast<int16_t>(hundredths);
  return true;
}

ZclMessage datapointWrite(const Device &device, uint8_t id, uint8_t type, int32_t value) {
  ZclMessage message;
  message.endpoint = device.channels[0];
  message.cluster = tuya::CLUSTER;
  message.datapoint.id = id;
  message.datapoint.type = type;
  message.datapoint.value = value;
  return message;
}

void planTuyaSetpoint(const Device &device, int16_t hundredths, Plan &plan) {
  const tuya::Thermostat &map = *device.tuyaMap;
  if (hundredths == 0) {
    plan.messages.push_back(datapointWrite(device, map.power, map.powerType, map.powerOff));
    plan.after.systemMode = MODE_OFF;
    return;
  }
  const bool turnOn = device.state.systemMode == MODE_OFF;
  if (turnOn) {
    plan.messages.push_back(datapointWrite(device, map.power, map.powerType, map.powerOn));
    plan.after.systemMode = device.summer ? MODE_COOL : MODE_HEAT;
    if (map.season != 0) {
      plan.messages.push_back(datapointWrite(device, map.season, tuya::T_ENUM,
                                             device.summer ? map.seasonCool : map.seasonHeat));
    }
  }
  // Col programma settimanale del termostato attivo il setpoint durerebbe solo fino alla
  // fascia oraria successiva: chi lo cambia da qui vuole che resti.
  const tuya::Datapoint *program = map.program != 0 ? known(device, map.program) : nullptr;
  if (program != nullptr && program->value != map.programManual && !(turnOn && map.program == map.power)) {
    plan.messages.push_back(datapointWrite(device, map.program, tuya::T_ENUM, map.programManual));
  }
  const int32_t value = (hundredths * map.setpointScale + 50) / 100;
  plan.messages.push_back(datapointWrite(device, map.setpoint, tuya::T_VALUE, value));
  plan.after.heatSetpoint = plan.after.coolSetpoint =
      static_cast<int16_t>(value * 100 / map.setpointScale);
}

Plan planSetpoint(const Device &device, uint8_t whole, uint8_t tenths) {
  if (device.kind == Kind::Probe) return refuse("e' una sonda: misura soltanto");
  if (device.kind != Kind::Thermostat || device.channels.empty()) {
    return refuse("questo dispositivo non e' un termostato");
  }
  Plan plan;
  plan.after = device.state;
  plan.summer = device.summer;
  const uint8_t endpoint = device.channels[0];
  if (device.tuyaMap != nullptr) {
    planTuyaSetpoint(device, static_cast<int16_t>(whole * 100 + std::min<uint8_t>(tenths, 9) * 10), plan);
  } else if (whole == 0 && tenths == 0) {
    // Setpoint zero = spento, come sulle schede.
    plan.messages.push_back(thermostatWrite(endpoint, {{0x001C, T_ENUM8, MODE_OFF}}));
    plan.after.systemMode = MODE_OFF;
  } else {
    const int16_t value = static_cast<int16_t>(whole * 100 + std::min<uint8_t>(tenths, 9) * 10);
    if (device.state.systemMode == MODE_OFF) {
      const uint8_t mode = device.summer ? MODE_COOL : MODE_HEAT;
      plan.messages.push_back(thermostatWrite(endpoint, {{0x001C, T_ENUM8, mode}}));
      plan.after.systemMode = mode;
    }
    const uint16_t attribute = device.summer ? 0x0011 : 0x0012;
    plan.messages.push_back(thermostatWrite(
        endpoint, {{attribute, T_S16, static_cast<uint64_t>(static_cast<uint16_t>(value))}}));
    (device.summer ? plan.after.coolSetpoint : plan.after.heatSetpoint) = value;
  }
  plan.ok = true;
  return plan;
}

Plan planSeason(const Device &device, uint8_t season) {
  if (device.kind != Kind::Thermostat || device.channels.empty()) {
    return refuse("questo dispositivo non e' un termostato");
  }
  Plan plan;
  plan.after = device.state;
  plan.summer = season == 0x01;
  const tuya::Thermostat *map = device.tuyaMap;
  if (device.heatingOnly()) {
    if (plan.summer) return refuse("questo termostato comanda solo il riscaldamento");
    plan.ok = true;  // l'inverno e' l'unica stagione che conosce
    return plan;
  }
  // Da spento cambia solo la stagione: si applichera' alla prossima accensione.
  if (device.state.systemMode != MODE_OFF) {
    const uint8_t mode = plan.summer ? MODE_COOL : MODE_HEAT;
    plan.messages.push_back(
        map != nullptr ? datapointWrite(device, map->season, tuya::T_ENUM,
                                        plan.summer ? map->seasonCool : map->seasonHeat)
                       : thermostatWrite(device.channels[0], {{0x001C, T_ENUM8, mode}}));
    plan.after.systemMode = mode;
  }
  plan.ok = true;
  return plan;
}

}  // namespace

std::string ieeeText(const Ieee &address) {
  char buffer[17];
  for (size_t i = 0; i < 8; i++) snprintf(buffer + i * 2, 3, "%02X", address[7 - i]);
  return std::string(buffer, 16);
}

bool parseIeee(const std::string &text, Ieee &out) {
  if (text.size() != 16) return false;
  for (size_t i = 0; i < 8; i++) {
    const std::string byte = text.substr(i * 2, 2);
    char *end = nullptr;
    const unsigned long value = strtoul(byte.c_str(), &end, 16);
    if (end == nullptr || *end != '\0') return false;
    out[7 - i] = static_cast<uint8_t>(value);
  }
  return true;
}

Frame makeFrame(uint8_t address, uint8_t command, const std::vector<uint8_t> &g) {
  Frame frame{};
  frame[0] = 0x49;
  frame[1] = address;
  frame[2] = command;
  for (size_t i = 0; i < g.size() && i < 10; i++) frame[3 + i] = g[i];
  frame[FRAME_LEN - 1] = 0x46;
  return frame;
}

const char *kindName(Kind kind) {
  switch (kind) {
    case Kind::Light: return "light";
    case Kind::Dimmer: return "dimmer";
    case Kind::Shutter: return "shutter";
    case Kind::Thermostat: return "thermostat";
    case Kind::Probe: return "probe";
    case Kind::Input: return "input";
    default: return "unknown";
  }
}

Kind kindFromName(const std::string &name) {
  for (Kind kind : {Kind::Light, Kind::Dimmer, Kind::Shutter, Kind::Thermostat, Kind::Probe,
                    Kind::Input}) {
    if (name == kindName(kind)) return kind;
  }
  return Kind::Unknown;
}

bool Endpoint::hasIn(uint16_t cluster) const { return contains(in, cluster); }
bool Endpoint::hasOut(uint16_t cluster) const { return contains(out, cluster); }

const Endpoint *Device::endpoint(uint8_t id) const {
  for (const Endpoint &item : endpoints) {
    if (item.id == id) return &item;
  }
  return nullptr;
}

uint8_t Device::channelOf(uint8_t id) const {
  for (size_t i = 0; i < channels.size(); i++) {
    if (channels[i] == id) return static_cast<uint8_t>(i + 1);
  }
  return 0;
}

uint8_t Device::tuyaEndpoint() const {
  for (const Endpoint &item : endpoints) {
    if (item.hasIn(tuya::CLUSTER)) return item.id;
  }
  return 0;
}

bool rememberDatapoint(Device &device, const tuya::Datapoint &item) {
  for (tuya::Datapoint &old : device.datapoints) {
    if (old.id != item.id) continue;
    const bool changed = old.value != item.value || old.type != item.type || old.length != item.length;
    old = item;
    return changed;
  }
  if (device.datapoints.size() >= MAX_DATAPOINTS) return false;
  device.datapoints.push_back(item);
  return true;
}

bool Device::heatingOnly() const {
  if (kind != Kind::Thermostat) return false;
  if (tuyaMap != nullptr) return tuyaMap->season == 0;
  return state.controlSequence == 2 || state.controlSequence == 3;
}

void classify(Device &device) {
  device.kind = Kind::Unknown;
  device.plug = false;
  device.channels.clear();
  device.tuyaMap = nullptr;
  if (device.tuyaEndpoint() != 0) {
    device.tuyaMap = tuya::thermostat(device.manufacturer);
    if (device.tuyaMap != nullptr) {
      device.kind = Kind::Thermostat;
      device.channels = {device.tuyaEndpoint()};
      return;
    }
  }
  std::vector<uint8_t> shutters, thermostats, switches, dimmers, probes, inputs;
  for (const Endpoint &item : device.endpoints) {
    // L'endpoint 242 e' il proxy Green Power, non un canale.
    if (item.id == 242) continue;
    if (item.hasIn(CL_WINDOW)) shutters.push_back(item.id);
    if (item.hasIn(CL_THERMOSTAT)) thermostats.push_back(item.id);
    if (drivesOutput(device, item)) {
      switches.push_back(item.id);
      if (plugEndpoint(device, item)) device.plug = true;
      else if (item.hasIn(CL_LEVEL)) dimmers.push_back(item.id);
    }
    if (item.hasIn(CL_TEMPERATURE)) probes.push_back(item.id);
    if (sensesInput(device, item)) inputs.push_back(item.id);
  }

  size_t limit = 8;
  if (!shutters.empty()) {
    device.kind = Kind::Shutter;
    device.channels = shutters;
    limit = 4;
  } else if (!thermostats.empty()) {
    device.kind = Kind::Thermostat;
    device.channels = {thermostats[0]};
  } else if (dimmers.size() == 1 && switches.size() == 1) {
    device.kind = Kind::Dimmer;
    device.channels = dimmers;
  } else if (!switches.empty()) {
    device.kind = Kind::Light;
    device.channels = switches;
  } else if (!probes.empty()) {
    // Sonda con eventuali ingressi (es. movimento + temperatura).
    device.kind = Kind::Probe;
    device.channels = inputs;
  } else if (!inputs.empty()) {
    device.kind = Kind::Input;
    device.channels = inputs;
  }
  if (device.channels.size() > limit) device.channels.resize(limit);
  device.plug = device.plug && device.kind == Kind::Light;
}

std::string defaultName(const Device &device) {
  const char *label = "Dispositivo";
  switch (device.kind) {
    case Kind::Light: label = device.plug ? "Presa" : device.channels.size() > 1 ? "Interruttore" : "Luce"; break;
    case Kind::Dimmer: label = "Dimmer"; break;
    case Kind::Shutter: label = "Tapparella"; break;
    case Kind::Thermostat: label = "Termostato"; break;
    case Kind::Probe: label = "Sonda"; break;
    case Kind::Input: label = "Sensore"; break;
    default: break;
  }
  return std::string(label) + " " + ieeeText(device.ieee).substr(12);
}

uint8_t levelFromRaw(uint8_t raw) {
  if (raw == 0) return 0;
  const int level = (raw * 9 + 127) / 254;
  return static_cast<uint8_t>(std::max(1, std::min(9, level)));
}

uint8_t levelToRaw(uint8_t level) {
  return static_cast<uint8_t>((std::min<int>(level, 9) * 254 + 4) / 9);
}

Frame pollFrame(const Device &device) {
  const State &state = device.state;
  std::vector<uint8_t> g(10, 0);
  g[0] = static_cast<uint8_t>(0x30 | boardType(device));  // release 3: polling esteso
  g[1] = state.outputs;
  if (device.kind == Kind::Thermostat) g[1] = state.heating ? 1 : 0;
  g[2] = static_cast<uint8_t>(~state.inputs);  // nel protocollo 0 = attivo
  if (device.kind == Kind::Dimmer) {
    g[3] = (state.outputs & 1) ? std::max<uint8_t>(1, levelFromRaw(state.rawLevel)) : 0;
  }
  const int tenths = (std::abs(static_cast<int>(state.temperature)) + 5) / 10;
  if (state.hasTemperature) {
    g[4] = static_cast<uint8_t>(tenths / 10);
    g[5] = static_cast<uint8_t>(tenths % 10);
  }
  g[6] = state.hasTemperature && state.temperature < 0 && tenths > 0 ? 0x2D : 0x2B;
  if (state.hasPower && state.powerW > 0) {  // decimi di kW
    g[7] = static_cast<uint8_t>(std::min<int32_t>(255, (state.powerW + 50) / 100));
  }
  if (device.kind == Kind::Thermostat && state.systemMode != MODE_OFF) {
    const int setpoint = std::max<int>(0, device.setpoint());
    g[8] = static_cast<uint8_t>(setpoint / 100);
    g[9] = static_cast<uint8_t>(setpoint % 100 / 10);  // G10 e' libero: ci stanno i decimi
  }
  return makeFrame(device.address, CMD_POLL, g);
}

Change applyAttributes(Device &device, uint8_t endpoint, uint16_t cluster,
                       const std::vector<Attribute> &attributes) {
  const Frame before = pollFrame(device);
  Change change;
  State &state = device.state;
  const uint8_t channel = device.channelOf(endpoint);
  const uint8_t bit = bitOf(channel);

  for (const Attribute &item : attributes) {
    const int64_t value = item.value;
    switch (cluster) {
      case CL_BASIC:
        if (item.id == 0x0004 && !item.text.empty()) device.manufacturer = item.text;
        if (item.id == 0x0005 && !item.text.empty()) device.model = item.text;
        // Alcuni produttori riempiono i campi con zeri o spazi.
        for (std::string *text : {&device.manufacturer, &device.model}) {
          const size_t end = text->find('\0');
          if (end != std::string::npos) text->resize(end);
          while (!text->empty() && text->back() == ' ') text->pop_back();
        }
        break;
      case CL_ONOFF:
        if (item.id != 0x0000 || !item.numeric) break;
        if (device.kind == Kind::Light || device.kind == Kind::Dimmer) {
          if (value) state.outputs |= bit;
          else state.outputs &= static_cast<uint8_t>(~bit);
        } else if (device.kind == Kind::Input || device.kind == Kind::Probe) {
          const Endpoint *source = device.endpoint(endpoint);
          if (!inputsAreButtons(device, source)) {
            change.pressed |= setInput(device, channel, value != 0).pressed;
          }
        }
        break;
      case CL_LEVEL:
        if (item.id == 0x0000 && item.numeric && device.kind == Kind::Dimmer) {
          state.rawLevel = static_cast<uint8_t>(std::min<int64_t>(254, value));
        }
        break;
      case CL_WINDOW:
        if (item.id == 0x0008 && item.numeric && value <= 100 && state.position != value) {
          state.position = static_cast<int16_t>(value);
          change.info = true;
        }
        break;
      case CL_THERMOSTAT:
        if (!item.numeric) break;
        if (item.id == 0x0000 && value != -32768) {
          state.temperature = static_cast<int16_t>(value);
          state.hasTemperature = true;
        } else if (item.id == 0x0008) {
          if (!state.hasRunning) state.heating = value > 0;
        } else if (item.id == 0x0011) {
          state.coolSetpoint = static_cast<int16_t>(value);
        } else if (item.id == 0x0012) {
          state.heatSetpoint = static_cast<int16_t>(value);
        } else if (item.id == 0x001B) {
          change.info = change.info || state.controlSequence != value;
          state.controlSequence = static_cast<uint8_t>(value);
        } else if (item.id == 0x001C) {
          state.systemMode = static_cast<uint8_t>(value);
          if (value == MODE_COOL) device.summer = true;
          if (value == MODE_HEAT) device.summer = false;
        } else if (item.id == 0x0029) {
          state.heating = (value & 0x03) != 0;  // caldo o freddo in corso
          state.hasRunning = true;
        }
        break;
      case CL_TEMPERATURE:
        if (item.id == 0x0000 && item.numeric && value != -32768) {
          state.temperature = static_cast<int16_t>(value);
          state.hasTemperature = true;
        }
        break;
      case CL_HUMIDITY:
        if (item.id == 0x0000 && item.numeric && value <= 10000 && state.humidity != value) {
          state.humidity = static_cast<int16_t>(value);
          change.info = true;
        }
        break;
      case CL_OCCUPANCY:
        if (item.id == 0x0000 && item.numeric) {
          change.pressed |= setInput(device, channel, (value & 1) != 0).pressed;
        }
        break;
      case CL_IAS_ZONE:
        if (item.id == 0x0002 && item.numeric) {
          change.pressed |= setInput(device, channel, (value & 0x03) != 0).pressed;
        }
        break;
      case CL_POWER:
        if (item.id == 0x0021 && item.numeric && value <= 200) {  // mezzi punti percentuali
          const int16_t battery = static_cast<int16_t>(value / 2);
          if (state.battery != battery) change.info = true;
          state.battery = battery;
        }
        break;
      case CL_ELECTRICAL:
        if (!item.numeric) break;
        if (item.id == 0x0604 && value > 0) device.acMultiplier = static_cast<uint32_t>(value);
        if (item.id == 0x0605 && value > 0) device.acDivisor = static_cast<uint32_t>(value);
        if (item.id == 0x050B && value != -32768) {
          state.powerW = scalePower(value, device.acMultiplier, device.acDivisor, 1);
          state.hasPower = true;
          change.info = true;
        }
        break;
      case CL_METERING:
        if (!item.numeric) break;
        if (item.id == 0x0301 && value > 0) device.meterMultiplier = static_cast<uint32_t>(value);
        if (item.id == 0x0302 && value > 0) device.meterDivisor = static_cast<uint32_t>(value);
        if (item.id == 0x0400) {
          // In kW secondo la scala dichiarata. Se c'e' anche la misura elettrica vale quella.
          const Endpoint *source = device.endpoint(endpoint);
          if (source != nullptr && source->hasIn(CL_ELECTRICAL)) break;
          state.powerW = scalePower(value, device.meterMultiplier, device.meterDivisor, 1000);
          state.hasPower = true;
          change.info = true;
        }
        break;
      default:
        break;
    }
  }
  change.state = pollFrame(device) != before;
  return change;
}

Change applyCommand(Device &device, uint8_t endpoint, uint16_t cluster, const Header &header,
                    const uint8_t *payload, size_t length, uint32_t now) {
  Change none;
  const uint8_t channel = device.channelOf(endpoint);
  if (cluster == CL_IAS_ZONE && header.fromServer && header.command == 0x00) {
    if (length < 2) return none;
    return setInput(device, channel, (payload[0] & 0x03) != 0);  // allarme 1 o 2
  }
  if (header.fromServer || channel == 0) return none;
  if (device.kind != Kind::Input && device.kind != Kind::Probe) return none;

  // Con un solo endpoint i tasti si distinguono dal comando: Accendi/Inverti = 1, Spegni = 2.
  const bool single = device.channels.size() == 1;
  if (cluster == CL_ONOFF) {
    switch (header.command) {
      case 0x00:  // Off
      case 0x40:  // Off con effetto
        return press(device, single ? 2 : channel, now);
      case 0x01:  // On
      case 0x02:  // Toggle
      case 0x42:  // On temporizzato
      case 0xFD:  // Tuya: pressione singola/doppia/lunga
        return press(device, channel, now);
      default:
        return none;
    }
  }
  if (cluster == CL_SCENES && header.command == 0x05 && length >= 3) {
    return press(device, single ? static_cast<uint8_t>(std::max(1, std::min(8, int(payload[2]))))
                                : channel, now);
  }
  return none;
}

Change applyDatapoints(Device &device, const std::vector<tuya::Datapoint> &items) {
  const Frame before = pollFrame(device);
  Change change;
  State &state = device.state;
  const tuya::Thermostat *map = device.tuyaMap;
  bool mode = false;

  for (const tuya::Datapoint &item : items) {
    if (item.id == 0) continue;
    const bool changed = rememberDatapoint(device, item);
    if (map == nullptr) {
      change.info = change.info || changed;  // modello sconosciuto: si mostrano e basta
      continue;
    }
    if (!item.numeric()) continue;
    int16_t degrees = 0;
    if (item.id == map->power) {
      const bool off = item.value == map->powerOff;
      if (off) state.systemMode = MODE_OFF;
      else if (state.systemMode == MODE_OFF || state.systemMode == 0xFF) {
        state.systemMode = device.summer ? MODE_COOL : MODE_HEAT;
      }
      mode = true;
    }
    if (item.id == map->season) mode = true;
    if (item.id == map->setpoint && toHundredths(item.value, map->setpointScale, degrees) && degrees > 0) {
      state.heatSetpoint = state.coolSetpoint = degrees;
    }
    if (item.id == map->temperature && toHundredths(item.value, map->temperatureScale, degrees)) {
      state.temperature = degrees;
      state.hasTemperature = true;
    }
    if (item.id == map->heating) {
      state.heating = item.value >= 0 && item.value < 8 && (map->heatingMask & (1 << item.value)) != 0;
    }
    if (item.id == map->battery && item.value >= 0 && item.value <= 100 && state.battery != item.value) {
      state.battery = static_cast<int16_t>(item.value);
      change.info = true;
    }
  }

  // Caldo o freddo vale solo da acceso: da spento la stagione e' quella scelta sul gateway.
  if (mode && map->season != 0 && state.systemMode != MODE_OFF) {
    const tuya::Datapoint *season = known(device, map->season);
    if (season != nullptr && (season->value == map->seasonCool || season->value == map->seasonHeat)) {
      device.summer = season->value == map->seasonCool;
      if (state.systemMode != 0xFF) state.systemMode = device.summer ? MODE_COOL : MODE_HEAT;
    }
  }
  change.state = pollFrame(device) != before;
  return change;
}

Change releasePulse(Device &device, uint32_t now) {
  Change change;
  if (device.pulseMask == 0 || static_cast<int32_t>(now - device.pulseUntil) < 0) return change;
  device.state.inputs &= static_cast<uint8_t>(~device.pulseMask);
  device.pulseMask = 0;
  change.state = true;
  return change;
}

Plan planCommand(const Device &device, const Frame &frame) {
  if (!device.ready) return refuse("dispositivo non ancora riconosciuto");
  const uint8_t command = frame[2];
  const uint8_t g1 = frame[3];
  const uint8_t g2 = frame[4];
  for (uint8_t i = 0; i < 8; i++) {
    if (command == RELAYS[i]) return planSwitch(device, static_cast<uint8_t>(i + 1), g1);
  }
  switch (command) {
    case 0x57: {  // tutti i rele' della scheda
      if (g1 != ON && g1 != OFF) return refuse("azione non valida");
      Plan all;
      all.after = device.state;
      all.summer = device.summer;
      for (size_t i = 1; i <= device.channels.size(); i++) {
        const Plan one = planSwitch(device, static_cast<uint8_t>(i), g1);
        if (!one.ok) return one;
        all.messages.insert(all.messages.end(), one.messages.begin(), one.messages.end());
        if (g1 == ON) all.after.outputs |= bitOf(static_cast<uint8_t>(i));
        else all.after.outputs &= static_cast<uint8_t>(~bitOf(static_cast<uint8_t>(i)));
      }
      all.ok = !all.messages.empty();
      if (!all.ok) all.error = "questo dispositivo non ha uscite da accendere";
      return all;
    }
    case 0x5B:
      return g1 == 0x53 ? planLevel(device, g2) : refuse("azione non valida");
    case 0x5C:
      return planShutter(device, g1, g2);
    case 0x5A:
      return planSetpoint(device, g1, g2);
    case 0x6B:
      return planSeason(device, g1);
    default:
      return refuse("comando non previsto per i dispositivi Zigbee");
  }
}

std::vector<uint16_t> stateAttributes(uint16_t cluster) {
  switch (cluster) {
    case CL_ONOFF:
    case CL_LEVEL:
    case CL_TEMPERATURE:
    case CL_HUMIDITY:
    case CL_OCCUPANCY: return {0x0000};
    case CL_WINDOW: return {0x0008};
    case CL_THERMOSTAT: return {0x0000, 0x0008, 0x0011, 0x0012, 0x001B, 0x001C, 0x0029};
    case CL_IAS_ZONE: return {0x0002};
    case CL_POWER: return {0x0021};
    case CL_ELECTRICAL: return {0x0604, 0x0605, 0x050B};
    case CL_METERING: return {0x0301, 0x0302, 0x0400};
    default: return {};
  }
}

std::vector<Reporting> reportsFor(uint16_t cluster) {
  switch (cluster) {
    case CL_ONOFF: return {{0x0000, T_BOOL, 0, 600, 0}};
    case CL_LEVEL: return {{0x0000, T_U8, 1, 600, 5}};
    case CL_WINDOW: return {{0x0008, T_U8, 1, 600, 1}};
    case CL_THERMOSTAT:
      return {{0x0000, T_S16, 10, 600, 20}, {0x0012, T_S16, 1, 600, 10}, {0x001C, T_ENUM8, 1, 600, 0}};
    case CL_TEMPERATURE: return {{0x0000, T_S16, 10, 600, 20}};
    case CL_HUMIDITY: return {{0x0000, T_U16, 30, 1800, 100}};
    case CL_OCCUPANCY: return {{0x0000, T_MAP8, 0, 600, 0}};
    case CL_POWER: return {{0x0021, T_U8, 3600, 43200, 2}};
    case CL_ELECTRICAL: return {{0x050B, T_S16, 5, 300, 10}};
    case CL_METERING: return {{0x0400, T_S24, 5, 300, 10}};
    default: return {};
  }
}

std::vector<Reporting> extraReportsFor(uint16_t cluster) {
  if (cluster != CL_THERMOSTAT) return {};
  return {{0x0029, T_MAP16, 1, 600, 0}, {0x0008, T_U8, 10, 600, 5}};  // sta scaldando, e quanto
}

}  // namespace zb
