// Verifica sull'host il coordinatore Zigbee del Cerebro Remote: pairing, riconoscimento,
// conversione in schede AlgoDomo, comandi con conferma, presenza dei dispositivi.
//
//   c++ -std=c++17 -Wall -Wextra -I boards/zigbee-coordinator/src \
//       test/zigbee_coordinator_host_test.cpp boards/zigbee-coordinator/src/zcl.cpp \
//       boards/zigbee-coordinator/src/device.cpp boards/zigbee-coordinator/src/tuya.cpp \
//       boards/zigbee-coordinator/src/coordinator.cpp -o /tmp/zigbee_test && /tmp/zigbee_test

#include <cstdio>
#include <functional>
#include <map>

#include "coordinator.h"
#include "menu.h"

using namespace zb;
using namespace zcl;

static int failures = 0;
static int checks = 0;

static void check(const std::string &what, bool ok) {
  checks++;
  if (ok) return;
  failures++;
  printf("  ERRORE  %s\n", what.c_str());
}

static std::string hex(const Frame &frame) {
  std::string out;
  char buffer[4];
  for (uint8_t byte : frame) {
    snprintf(buffer, sizeof(buffer), "%02X ", byte);
    out += buffer;
  }
  return out;
}

// Un dispositivo finto: tiene i suoi attributi e risponde come farebbe quello vero.
struct Fake {
  Ieee ieee{};
  uint16_t shortAddress = 0;
  uint8_t capability = 0x8E;  // alimentato
  std::vector<Endpoint> endpoints;
  std::map<std::pair<uint16_t, uint16_t>, std::pair<uint8_t, int64_t>> attributes;
  std::string manufacturer = "ACME", model = "Test-1";
  bool alive = true;
  bool acknowledge = true;
  bool rejects = false;      // risponde "non supportato" ai comandi
  int answersToSkip = 0;     // richieste ignorate (radio disturbata)
  std::vector<std::pair<uint16_t, Bytes>> received;
  std::vector<uint16_t> bound;
  bool left = false;
  // Tuya: datapoint numero -> (tipo, valore). Alla scrittura risponde ripetendo il valore.
  std::map<uint8_t, std::pair<uint8_t, int32_t>> points;
  int32_t roundTo = 0;       // passo del setpoint
  int32_t limit = 0;         // setpoint massimo: oltre, tiene quello di prima
  int lostReports = 0;       // risposte in cui il messaggio coi valori principali va perso
  // Tuya a batteria: dopo un rientro racconta tutto da solo, in piu' messaggi; il BOT-R9V si
  // riavvia se in quel momento riceve una richiesta o un comando.
  std::vector<std::pair<uint32_t, std::vector<uint8_t>>> telling;  // quando, quali datapoint
  bool fragile = false;
  int loops = 0;
  bool restarted = false;
  bool asleep = false;        // non sente l'ordine di uscire dalla rete
  bool silentReturn = false;  // rientra senza raccontare niente
  bool echoes = true;         // conferma le scritture
  bool mute = false;          // esegue i comandi senza confermarli
  bool reports = false;       // racconta da solo quando cambia
  bool silentReads = false;   // non risponde alle letture
};

class FakeRadio : public Radio {
 public:
  std::vector<Fake *> devices;
  std::vector<std::function<void(Coordinator &)>> events;
  std::vector<uint8_t> permits;

  Fake *at(uint16_t shortAddress) {
    for (Fake *item : devices) {
      if (item->shortAddress == shortAddress && !item->left) return item;
    }
    return nullptr;
  }
  bool answers(Fake *item) {
    if (item == nullptr || !item->alive) return false;
    if (item->answersToSkip > 0) {
      item->answersToSkip--;
      return false;
    }
    return true;
  }

  void permitJoin(uint8_t seconds) override { permits.push_back(seconds); }
  void requestEndpoints(uint16_t s) override {
    Fake *item = at(s);
    if (!answers(item)) return;
    std::vector<uint8_t> ids;
    for (const Endpoint &e : item->endpoints) ids.push_back(e.id);
    events.push_back([s, ids](Coordinator &c) { c.onEndpoints(s, true, ids); });
  }
  void requestDescriptor(uint16_t s, uint8_t id) override {
    Fake *item = at(s);
    if (!answers(item)) return;
    for (const Endpoint &e : item->endpoints) {
      if (e.id == id) events.push_back([s, e](Coordinator &c) { c.onDescriptor(s, true, e); });
    }
  }
  void bind(uint16_t s, const Ieee &, uint8_t, uint16_t cluster) override {
    Fake *item = at(s);
    if (!answers(item)) return;
    item->bound.push_back(cluster);
    events.push_back([s](Coordinator &c) { c.onBound(s, true); });
  }
  void leave(uint16_t s, const Ieee &) override {
    leaves++;
    if (Fake *item = at(s)) item->left = !item->asleep;  // chi dorme non sente
  }
  int leaves = 0, searches = 0, introductions = 0;
  bool ownerOf(uint16_t s, Ieee &ieee) override {
    Fake *item = at(s);
    if (item == nullptr || !stackKnows) return false;
    ieee = item->ieee;
    return true;
  }
  bool stackKnows = true;
  void locate(const Ieee &ieee) override {
    searches++;
    for (Fake *item : devices) {
      if (item->ieee != ieee || item->left || !item->alive) continue;
      const uint16_t s = item->shortAddress;
      events.push_back([ieee, s](Coordinator &c) { c.onLocated(ieee, s); });
    }
  }
  void introduce(uint16_t s) override {
    introductions++;
    Fake *item = at(s);
    if (!answers(item)) return;
    const Ieee ieee = item->ieee;
    const uint8_t capability = item->capability;
    events.push_back([ieee, s, capability](Coordinator &c) { c.onAnnounce(ieee, s, capability); });
  }
  Ieee localAddress() override { return {1, 2, 3, 4, 5, 6, 7, 8}; }

  static void put(Bytes &out, uint64_t value, size_t size) {
    for (size_t i = 0; i < size; i++) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
  }
  static size_t sizeOf(uint8_t type) {
    switch (type) {
      case T_U16: case T_S16: case T_MAP16: return 2;
      case T_U24: case T_S24: return 3;
      case T_IEEE: return 8;
      default: return 1;
    }
  }

  void reply(uint16_t s, uint8_t endpoint, uint16_t cluster, Bytes data) {
    events.push_back([=](Coordinator &c) {
      c.onMessage(s, endpoint, cluster, data.data(), data.size(), 180);
    });
  }

  void send(uint16_t s, uint8_t endpoint, uint16_t cluster, const Bytes &data) override {
    Fake *item = at(s);
    if (item == nullptr) return;
    item->received.push_back({cluster, data});
    if (!answers(item)) return;
    Header header;
    if (!parseHeader(data.data(), data.size(), header)) return;
    const uint8_t *payload = data.data() + header.length;
    const size_t size = data.size() - header.length;
    const bool answer = (header.clusterSpecific && (header.command == 0x24 || header.command == 0x25)) ||
                        (!header.clusterSpecific && header.command == CMD_DEFAULT_RESPONSE);
    if (item->fragile && !item->telling.empty() && !answer) {
      item->loops++;
      item->restarted = true;
      return;
    }
    if (header.clusterSpecific && cluster == tuya::CLUSTER) {
      if (!item->acknowledge) return;
      Bytes out = {0x09, 0x70, 0x02, 0x00, 0x01};
      auto tell = [&out, item](uint8_t id) {
        const auto &point = item->points[id];
        const size_t bytes = point.first == tuya::T_VALUE ? 4 : 1;
        out.insert(out.end(), {id, point.first, 0, static_cast<uint8_t>(bytes)});
        for (size_t i = bytes; i-- > 0;) out.push_back(static_cast<uint8_t>(point.second >> (8 * i)));
      };
      if (header.command == tuya::CMD_DATA_QUERY) {
        // Come quello vero: la risposta e' divisa in piu' messaggi.
        const bool lost = item->lostReports > 0 && item->lostReports-- > 0;
        for (const auto &point : item->points) {
          if (!lost || point.first > 100) tell(point.first);
        }
      } else if (header.command == tuya::CMD_DATA_REQUEST) {
        for (const tuya::Datapoint &written : tuya::parse(payload, size)) {
          int32_t value = written.value;
          if (written.type == tuya::T_VALUE && item->roundTo > 0) value = value / item->roundTo * item->roundTo;
          if (written.type != tuya::T_VALUE || item->limit == 0 || value <= item->limit) {
            item->points[written.id] = {written.type, value};
          }
          if (item->echoes) tell(written.id);
        }
      } else {
        return;
      }
      if (out.size() > 5) reply(s, endpoint, cluster, out);
      return;
    }
    if (header.clusterSpecific) {
      if (!item->acknowledge) return;
      const uint8_t status = item->rejects ? 0x81 : 0x00;
      if (status == 0 && cluster == CL_ONOFF) {
        auto &value = item->attributes[{CL_ONOFF, 0}];
        value = {T_BOOL, header.command == 2 ? !value.second : header.command == 1};
        if (item->reports) {
          reply(s, endpoint, cluster, {0x18, 0x55, CMD_REPORT, 0x00, 0x00, T_BOOL, static_cast<uint8_t>(value.second)});
        }
      }
      if (item->mute) return;
      reply(s, endpoint, cluster, {0x18, header.sequence, CMD_DEFAULT_RESPONSE, header.command, status});
      return;
    }
    if (header.command == CMD_READ && item->silentReads) return;
    if (header.command == CMD_READ) {
      Bytes out = {0x18, header.sequence, CMD_READ_RESPONSE};
      for (size_t i = 0; i + 1 < size; i += 2) {
        const uint16_t id = static_cast<uint16_t>(payload[i] | (payload[i + 1] << 8));
        put(out, id, 2);
        if (cluster == CL_BASIC && (id == 4 || id == 5)) {
          const std::string &text = id == 4 ? item->manufacturer : item->model;
          out.push_back(0);
          out.push_back(T_STRING);
          out.push_back(static_cast<uint8_t>(text.size()));
          out.insert(out.end(), text.begin(), text.end());
          continue;
        }
        auto found = item->attributes.find({cluster, id});
        if (found == item->attributes.end()) {
          out.push_back(0x86);  // attributo non supportato
          continue;
        }
        out.push_back(0);
        out.push_back(found->second.first);
        put(out, static_cast<uint64_t>(found->second.second), sizeOf(found->second.first));
      }
      reply(s, endpoint, cluster, out);
    } else if (header.command == CMD_WRITE) {
      if (!item->acknowledge) return;
      if (!item->rejects && size >= 4) {
        const uint16_t id = static_cast<uint16_t>(payload[0] | (payload[1] << 8));
        int64_t value = payload[3];
        if (sizeOf(payload[2]) == 2) value |= payload[4] << 8;
        item->attributes[{cluster, id}] = {payload[2], value};
      }
      reply(s, endpoint, cluster,
            {0x18, header.sequence, CMD_WRITE_RESPONSE, static_cast<uint8_t>(item->rejects ? 0x87 : 0)});
    } else if (header.command == CMD_CONFIGURE_REPORTING) {
      reply(s, endpoint, cluster, {0x18, header.sequence, CMD_CONFIGURE_REPORTING_RESPONSE, 0x00});
    }
  }
};

class FakeHost : public Host {
 public:
  std::vector<Frame> frames;
  std::vector<std::string> errors;
  std::vector<Ieee> removed;
  int lost = 0;
  std::function<void()> onLost;
  void commandLost(const Ieee &) override {
    lost++;
    if (onLost) onLost();
  }
  int saves = 0;
  uint16_t pairing = 0;
  void sendFrame(const Frame &frame) override { frames.push_back(frame); }
  void sendError(uint8_t, uint8_t, const std::string &reason) override { errors.push_back(reason); }
  void deviceChanged(const Device &) override {}
  void deviceRemoved(const Ieee &ieee) override { removed.push_back(ieee); }
  void pairingChanged(uint16_t seconds) override { pairing = seconds; }
  void save() override { saves++; }
  void trace(const std::string &line) override {
    if (getenv("TRACE") != nullptr) printf("      %s\n", line.c_str());
  }
  void clear() { frames.clear(); errors.clear(); }
};

struct Bench {
  FakeRadio radio;
  FakeHost host;
  Coordinator coordinator{radio, host};
  uint32_t now = 1000;

  Bench() { coordinator.tick(now); }

  void drain() {
    while (!radio.events.empty()) {
      auto event = radio.events.front();
      radio.events.erase(radio.events.begin());
      event(coordinator);
    }
  }
  void run(uint32_t ms) {
    drain();
    for (uint32_t passed = 0; passed < ms; passed += 50) {
      now += 50;
      coordinator.tick(now);
      drain();
      for (Fake *item : radio.devices) live(*item);
    }
  }
  // Quello che un termostato a batteria fa da solo.
  void live(Fake &item) {
    if (item.restarted) {
      item.restarted = false;
      if (item.loops < 40) rejoin(item);
      return;
    }
    if (item.telling.empty() || !item.alive || static_cast<int32_t>(now - item.telling[0].first) < 0) return;
    const std::vector<uint8_t> ids = item.telling[0].second;
    item.telling.erase(item.telling.begin());
    Bytes data = {0x09, 0x71, 0x06, 0x00, 0x01};
    for (uint8_t id : ids) {
      const auto &point = item.points[id];
      const size_t bytes = point.first == tuya::T_VALUE ? 4 : 1;
      data.insert(data.end(), {id, point.first, 0, static_cast<uint8_t>(bytes)});
      for (size_t i = bytes; i-- > 0;) data.push_back(static_cast<uint8_t>(point.second >> (8 * i)));
    }
    coordinator.onMessage(item.shortAddress, 1, tuya::CLUSTER, data.data(), data.size(), 150);
    drain();
  }
  // Rientro in rete: annuncio e poi il racconto, un messaggio ogni secondo e mezzo.
  void rejoin(Fake &item) {
    item.telling.clear();
    if (!item.silentReturn) {
      std::vector<uint8_t> main, rest;
      for (const auto &point : item.points) {
        if (point.first < 60) main.push_back(point.first);
        else if (point.first > 100) rest.push_back(point.first);
      }
      uint32_t at = now + 1500;
      for (const auto &group : {main, rest}) {
        if (group.empty()) continue;
        item.telling.push_back({at, group});
        at += 1500;
      }
      for (const auto &point : item.points) {
        if (point.first < 60 || point.first > 100) continue;
        item.telling.push_back({at, {point.first}});
        at += 1500;
      }
      if (item.lostReports > 0) {
        item.lostReports--;
        item.telling.erase(item.telling.begin());
      }
    }
    coordinator.onAnnounce(item.ieee, item.shortAddress, item.capability);
  }
  void join(Fake &item) {
    radio.devices.push_back(&item);
    if (!item.points.empty() && (item.capability & 0x08) == 0) {
      rejoin(item);
      run(25000);
      return;
    }
    coordinator.onAnnounce(item.ieee, item.shortAddress, item.capability);
    run(200);
  }
  const Device &dev(const Fake &item) { return *coordinator.find(item.ieee); }
  // Comando come lo manda il gateway: ritorna l'ultima risposta con lo stesso comando.
  bool command(uint8_t address, uint8_t code, std::vector<uint8_t> g, uint32_t wait = 0) {
    host.clear();
    if (wait == 0) {
      wait = 200;  // a batteria i comandi partono uno alla volta
      for (const Device &item : coordinator.devices()) if (item.address == address && item.delicate()) wait = 2500;
    }
    coordinator.onFrame(makeFrame(address, code, g));
    run(wait);
    for (const Frame &frame : host.frames) {
      if (frame[1] == address && frame[2] == code) return true;
    }
    return false;
  }
  Frame lastPoll(uint8_t address) {
    Frame out{};
    for (const Frame &frame : host.frames) {
      if (frame[1] == address && frame[2] == 0x40) out = frame;
    }
    return out;
  }
};

static Endpoint ep(uint8_t id, uint16_t deviceId, std::vector<uint16_t> in, std::vector<uint16_t> out = {}) {
  Endpoint item;
  item.id = id;
  item.profile = PROFILE_HA;
  item.deviceId = deviceId;
  item.in = std::move(in);
  item.out = std::move(out);
  return item;
}

static Fake fake(uint8_t n, std::vector<Endpoint> endpoints, bool mains = true) {
  Fake item;
  item.ieee = {n, 0, 0, 0xFE, 0xFF, 0x4B, 0x12, 0x00};
  item.shortAddress = static_cast<uint16_t>(0x1000 + n);
  item.capability = mains ? 0x8E : 0x80;
  item.endpoints = std::move(endpoints);
  return item;
}

static void testLight() {
  printf("Luce a due canali\n");
  Bench bench;
  bench.coordinator.setBusyAddresses({200});  // gia' usato da una scheda vera
  Fake light = fake(1, {ep(1, 0x0100, {CL_BASIC, CL_ONOFF}), ep(2, 0x0100, {CL_BASIC, CL_ONOFF}),
                        ep(242, 0x0061, {}, {0x0021})});
  light.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
  bench.join(light);
  const Device &d = bench.dev(light);
  check("riconosciuta", d.ready && d.kind == Kind::Light && d.channels.size() == 2);
  check("salta l'indirizzo occupato", d.address == 201);
  check("produttore e modello", d.manufacturer == "ACME" && d.model == "Test-1");
  check("nome predefinito", d.name == "Interruttore 0001" || d.name.rfind("Interruttore", 0) == 0);
  check("cluster agganciato", light.bound.size() == 2 && light.bound[0] == CL_ONOFF);
  check("salvata", bench.host.saves > 0);

  check("accensione: risposta uguale al comando", bench.command(201, 0x52, {0x41}));
  Frame poll = bench.lastPoll(201);
  check("stato: solo il canale 2 " + hex(poll), poll[4] == 0x02 && (poll[3] & 0x0F) == 2);
  check("comando ZCL On all'endpoint 2", bench.radio.devices[0]->attributes[{CL_ONOFF, 0}].second == 1);
  check("spegnimento", bench.command(201, 0x52, {0x53}) && bench.lastPoll(201)[4] == 0);
  check("toggle con risposta", bench.command(201, 0x51, {0x55}) && bench.lastPoll(201)[4] == 1);
  check("toggle senza risposta", !bench.command(201, 0x51, {0x54}) && bench.lastPoll(201)[4] == 0);
  check("tutti accesi (0x57)", bench.command(201, 0x57, {0x41}) && bench.lastPoll(201)[4] == 3);
  check("polling", bench.command(201, 0x40, {}));
  check("canale inesistente rifiutato", !bench.command(201, 0x65, {0x41}) && bench.host.errors.size() == 1);
  check("livello rifiutato su un interruttore", !bench.command(201, 0x5B, {0x53, 5}) && bench.host.errors.size() == 1);

  bench.command(201, 0x57, {0x53});
  light.received.clear();
  check("impulso", bench.command(201, 0x51, {0x50}, 100) && bench.lastPoll(201)[4] == 1);
  bench.run(700);
  check("impulso: si spegne da solo", bench.lastPoll(201)[4] == 0 && light.received.size() == 2);

  // Azionata a mano: il dispositivo lo racconta e il gateway riceve il nuovo stato.
  bench.host.clear();
  const uint8_t report[] = {0x18, 0x44, CMD_REPORT, 0x00, 0x00, T_BOOL, 0x01};
  bench.coordinator.onMessage(light.shortAddress, 1, CL_ONOFF, report, sizeof(report), 90);
  check("report spontaneo", bench.lastPoll(201)[4] == 1);

  light.rejects = true;
  check("rifiuto del dispositivo", !bench.command(201, 0x51, {0x53}) && bench.host.errors.size() == 1);
  check("dopo il rifiuto lo stato resta", bench.dev(light).state.outputs == 1);
  light.rejects = false;
  light.acknowledge = false;
  light.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
  check("silenzio: errore entro 3 s", !bench.command(201, 0x51, {0x53}, 3000) && bench.host.errors.size() == 1);
}

// Una presa rientrata in rete con un altro indirizzo, senza che si sia sentito l'annuncio.
static void testMovedDevices() {
  const auto plug = [](uint8_t n) { return fake(n, {ep(1, 0x0051, {CL_BASIC, CL_ONOFF})}); };
  const auto talk = [](Bench &bench, uint16_t from) {
    const Bytes report = {0x18, 0x50, CMD_REPORT, 0x00, 0x00, T_BOOL, 0x01};
    bench.coordinator.onMessage(from, 1, CL_ONOFF, report.data(), report.size(), 120);
    bench.run(500);
  };
  {
    Bench bench;
    Fake device = plug(70);
    bench.join(device);
    const uint8_t address = bench.dev(device).address;
    device.shortAddress = 0x4242;
    talk(bench, 0x4242);
    check("indirizzo cambiato: la si riconosce appena parla", bench.dev(device).shortAddress == 0x4242 && bench.dev(device).state.outputs == 1);
    check("  e si comanda subito", bench.command(address, 0x51, {0x53}) && bench.lastPoll(address)[4] == 0);
  }
  {
    Bench bench;
    Fake device = plug(71);
    bench.join(device);
    bench.run(1000);
    device.shortAddress = 0x4343;
    bench.radio.stackKnows = false;
    bench.run(20UL * 60UL * 1000UL);
    check("indirizzo cambiato e non parla: la si cerca nella rete", bench.radio.searches > 0 && bench.dev(device).online && bench.dev(device).shortAddress == 0x4343);
    const int searches = bench.radio.searches;
    device.alive = false;
    bench.run(30UL * 60UL * 1000UL);
    check("  staccata: la si cerca una volta al minuto, non di piu'", !bench.dev(device).online && bench.radio.searches - searches >= 20 && bench.radio.searches - searches <= 31);
  }
  {
    Bench bench;
    Fake device = plug(72);
    bench.radio.devices.push_back(&device);  // nella rete da prima, ma non in elenco
    talk(bench, device.shortAddress);
    check("sconosciuta fuori dall'abbinamento: si ignora", bench.radio.introductions == 0 && bench.coordinator.devices().empty());
    bench.coordinator.pair(180, {});
    talk(bench, device.shortAddress);
    talk(bench, device.shortAddress);
    bench.run(5000);
    check("  durante l'abbinamento entra in elenco da sola", bench.radio.introductions == 1 && bench.dev(device).ready);
  }
}

static void testPlugs() {
  printf("Prese\n");
  struct Case {
    const char *what;
    uint16_t deviceId;
    bool level;
    const char *model;
    bool plug;
    Kind kind;
  };
  const Case cases[] = {
      {"presa Zigbee 3.0 (0x0051)", 0x0051, false, "SP 120", true, Kind::Light},
      {"presa on/off (0x010A)", 0x010A, false, "Plug-1", true, Kind::Light},
      {"presa che dichiara anche la luminosita' (IKEA)", 0x010A, true, "TRADFRI control outlet", true, Kind::Light},
      {"comando di potenza (0x0009)", 0x0009, false, "SPLZB-131", true, Kind::Light},
      {"presa Tuya che si presenta come luce", 0x0100, true, "TS011F", true, Kind::Light},
      {"presa Aqara", 0x0104, false, "lumi.plug.maeu01", true, Kind::Light},
      {"presa dimmerabile (0x010B)", 0x010B, true, "Dim-Plug", false, Kind::Dimmer},
      {"luce qualunque", 0x0100, false, "Lamp", false, Kind::Light},
  };
  uint8_t n = 40;
  for (const Case &item : cases) {
    Bench bench;
    std::vector<uint16_t> clusters = {CL_BASIC, CL_ONOFF, CL_METERING, CL_ELECTRICAL};
    if (item.level) clusters.push_back(CL_LEVEL);
    Fake device = fake(n++, {ep(1, item.deviceId, clusters)});
    device.model = item.model;
    device.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    if (item.level) device.attributes[{CL_LEVEL, 0}] = {T_U8, 254};
    bench.join(device);
    const Device &d = bench.dev(device);
    check(std::string(item.what) + ": " + d.name, d.ready && d.kind == item.kind && d.plug == item.plug && d.address == 200 &&
                                                       (d.name.rfind("Presa ", 0) == 0) == item.plug);
    if (!item.plug) continue;
    check("  si accende e si spegne al suo indirizzo", bench.command(200, 0x51, {0x41}) && bench.lastPoll(200)[4] == 1 &&
                                                           bench.command(200, 0x51, {0x53}) && bench.lastPoll(200)[4] == 0);
  }
  // La lettura con cui l'hub Tuya saluta i suoi: una sola, anche con piu' prese, e solo a loro.
  for (const char *maker : {"_TZ3210_2putqrmw", "ACME"}) {
    Bench bench;
    Fake device = fake(61, {ep(1, 0x0051, {CL_BASIC, CL_ONOFF}), ep(2, 0x0051, {CL_BASIC, CL_ONOFF})});
    device.manufacturer = maker;
    device.model = "TS011F";
    bench.join(device);
    int greetings = 0;
    for (const auto &m : device.received) greetings += m.first == CL_BASIC && m.second.size() == 15 && m.second[13] == 0xFE && m.second[14] == 0xFF;
    check(std::string("saluto dell'hub Tuya: ") + maker, bench.dev(device).ready && greetings == (maker[0] == '_' ? 1 : 0));
  }
  Bench bench;
  Fake strip = fake(60, {ep(1, 0x0051, {CL_BASIC, CL_ONOFF}), ep(2, 0x0051, {CL_BASIC, CL_ONOFF})});
  bench.join(strip);
  check("multipresa: un canale per presa", bench.dev(strip).plug && bench.dev(strip).channels.size() == 2 && bench.dev(strip).name.rfind("Presa ", 0) == 0);
}

// Quello che il gateway legge col polling dev'essere quello che la presa sta facendo davvero.
static void testTruth() {
  printf("Stato vero dopo i comandi e nel polling\n");
  const std::vector<uint16_t> clusters = {CL_BASIC, CL_ONOFF, CL_METERING, CL_ELECTRICAL};
  {
    Bench bench;
    Fake plug = fake(70, {ep(1, 0x0051, clusters)});
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    plug.mute = true;
    bench.join(plug);
    check("esegue senza confermare: il comando risulta riuscito", bench.command(200, 0x51, {0x41}, 1500) && bench.host.errors.empty());
    check("  e il polling dice acceso", bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == 1);
    check("  anche spegnendo", bench.command(200, 0x51, {0x53}, 1500) && bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == 0);
  }
  {
    Bench bench;
    Fake plug = fake(71, {ep(1, 0x0051, clusters)});
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    plug.mute = plug.reports = true;
    bench.join(plug);
    check("racconta il cambio ma non conferma: riuscito subito", bench.command(200, 0x51, {0x41}, 200) && bench.lastPoll(200)[4] == 1);
  }
  {
    // Il pulsante sulla presa, che non lo racconta; intanto parla del consumo e non sembra mai muta.
    Bench bench;
    Fake plug = fake(72, {ep(1, 0x0051, clusters)});
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    bench.join(plug);
    bench.run(5000);
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
    const uint8_t power[] = {0x18, 0x45, CMD_REPORT, 0x0B, 0x05, T_S16, 0x28, 0x00};
    bench.coordinator.onMessage(plug.shortAddress, 1, CL_ELECTRICAL, power, sizeof(power), 90);
    check("accesa a mano: il polling lo vede", bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == 1);
    int polls = 0;
    for (const Frame &frame : bench.host.frames) polls += frame[2] == 0x40;
    check("  con una risposta sola", polls == 1);

    // Dice di no, o non fa niente: errore, e il polling dopo dice com'e' davvero.
    plug.acknowledge = false;
    check("non esegue: errore", !bench.command(200, 0x51, {0x53}, 3000) && bench.host.errors.size() == 1);
    check("  e il polling dice ancora acceso", bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == 1);
    plug.acknowledge = true;

    // Racconta il cambio quando il gateway aveva gia' rinunciato.
    bench.host.clear();
    const uint8_t late[] = {0x18, 0x46, CMD_REPORT, 0x00, 0x00, T_BOOL, 0x00};
    bench.coordinator.onMessage(plug.shortAddress, 1, CL_ONOFF, late, sizeof(late), 90);
    check("racconto in ritardo: il gateway lo riceve", bench.lastPoll(200)[2] == 0x40 && bench.lastPoll(200)[4] == 0);
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};

    // Staccata dalla presa mentre continua a risultare presente.
    plug.alive = false;
    bench.run(4000);
    bench.host.clear();
    bench.coordinator.onFrame(makeFrame(200, 0x40));
    bench.run(450);
    check("staccata: il polling risponde comunque in tempo", bench.lastPoll(200)[2] == 0x40);
    bench.run(90000);
    check("  e in un minuto e mezzo risulta assente", !bench.dev(plug).online && !bench.command(200, 0x40, {}, 600));
    plug.alive = true;
    bench.run(65000);
    check("  riattaccata torna", bench.dev(plug).online);
  }
  {
    // Chi racconta ma non risponde alle letture non deve risultare assente, ne' rallentare il polling.
    Bench bench;
    Fake plug = fake(73, {ep(1, 0x0051, clusters)});
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    plug.silentReads = plug.reports = true;
    bench.join(plug);
    bench.run(30000);
    const uint8_t power[] = {0x18, 0x45, CMD_REPORT, 0x0B, 0x05, T_S16, 0x28, 0x00};
    bool online = bench.dev(plug).ready;
    for (int i = 0; i < 20; i++) {
      bench.run(60000);
      bench.coordinator.onMessage(plug.shortAddress, 1, CL_ELECTRICAL, power, sizeof(power), 90);
      online = online && bench.dev(plug).online;
    }
    check("senza letture: resta presente", online);
    check("  e risponde subito", bench.command(200, 0x40, {}, 50));
  }
  {
    Bench bench;
    Fake strip = fake(74, {ep(1, 0x0051, {CL_BASIC, CL_ONOFF}), ep(2, 0x0051, {CL_BASIC, CL_ONOFF})});
    strip.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
    strip.mute = true;
    bench.join(strip);
    check("multipresa: spenta tutta senza conferme", bench.command(200, 0x57, {0x53}, 1500) && bench.lastPoll(200)[4] == 0);
  }
  {
    Bench bench;
    Fake lamp = fake(75, {ep(1, 0x0101, {CL_BASIC, CL_ONOFF, CL_LEVEL})});
    lamp.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    lamp.attributes[{CL_LEVEL, 0}] = {T_U8, 254};
    bench.join(lamp);
    lamp.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
    lamp.attributes[{CL_LEVEL, 0}] = {T_U8, levelToRaw(4)};
    bench.run(5000);
    check("dimmer regolato a mano: il polling dice il livello", bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[6] == 4);
  }
  // Il contatore dei millisecondi fa il giro ogni 49 giorni, e a meta' cambia segno.
  for (uint32_t days : {30u, 49u}) {
    Bench bench;
    bench.now = days * 86400000u + (days == 49 ? 61200000u : 0u);
    bench.coordinator.tick(bench.now);
    Fake plug = fake(77, {ep(1, 0x0051, clusters)});
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
    plug.mute = true;
    bench.join(plug);
    bool right = true;
    for (int i = 0; i < 20; i++) {
      plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, i & 1};
      bench.run(30000);
      right = right && bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == (i & 1);
    }
    check("acceso da " + std::to_string(days) + " giorni: polling vero", right && bench.command(200, 0x51, {0x41}, 1500));
  }
  {
    // Il coordinatore riparte: finche' non ha letto non dice "spenta".
    Bench bench;
    Fake plug = fake(76, {ep(1, 0x0051, clusters)});
    plug.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
    bench.join(plug);
    Bench second;
    second.radio.devices = {&plug};
    std::vector<Device> saved = {bench.dev(plug)};
    saved[0].state = State();
    second.coordinator.restore(saved, second.now);
    second.run(3000);
    bool wrong = false;
    for (const Frame &frame : second.host.frames) wrong = wrong || (frame[2] == 0x40 && frame[4] == 0);
    check("riavvio: mai spenta per sbaglio", !wrong && second.lastPoll(200)[4] == 1);
  }
}

static void testDimmer() {
  printf("Dimmer\n");
  Bench bench;
  Fake lamp = fake(2, {ep(11, 0x0101, {CL_BASIC, CL_ONOFF, CL_LEVEL})});
  lamp.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
  lamp.attributes[{CL_LEVEL, 0}] = {T_U8, 127};
  bench.join(lamp);
  const Device &d = bench.dev(lamp);
  check("riconosciuto", d.ready && d.kind == Kind::Dimmer && d.address == 200);
  check("livello letto all'aggancio", pollFrame(d)[6] == 5 && pollFrame(d)[4] == 1);
  check("livello 7", bench.command(200, 0x5B, {0x53, 7}) && bench.lastPoll(200)[6] == 7);
  check("livello 0 = spento", bench.command(200, 0x5B, {0x53, 0}) && bench.lastPoll(200)[6] == 0 && bench.lastPoll(200)[4] == 0);
  check("riaccende al livello di prima", bench.command(200, 0x51, {0x41}) && bench.lastPoll(200)[6] == 7);
  bool same = true;
  for (uint8_t level = 0; level <= 9; level++) same = same && levelFromRaw(levelToRaw(level)) == level;
  check("conversione del livello reversibile", same && levelToRaw(9) == 254);
}

static void testShutter() {
  printf("Tapparella\n");
  Bench bench;
  Fake shutter = fake(3, {ep(1, 0x0202, {CL_BASIC, CL_WINDOW, CL_ONOFF})});
  bench.join(shutter);
  check("riconosciuta", bench.dev(shutter).kind == Kind::Shutter && (pollFrame(bench.dev(shutter))[3] & 0x0F) == 6);
  shutter.received.clear();
  bench.command(200, 0x5C, {1, 0x55});
  bench.command(200, 0x5C, {1, 0x44});
  check("stop", bench.command(200, 0x5C, {1, 0x53}));
  check("su, giu', stop", shutter.received.size() == 3 && shutter.received[0].second[2] == 0 &&
                              shutter.received[1].second[2] == 1 && shutter.received[2].second[2] == 2);
}

static void testThermostat() {
  printf("Termostato\n");
  Bench bench;
  Fake valve = fake(4, {ep(1, 0x0301, {CL_BASIC, CL_THERMOSTAT})});
  valve.attributes[{CL_THERMOSTAT, 0x0000}] = {T_S16, 1970};
  valve.attributes[{CL_THERMOSTAT, 0x0012}] = {T_S16, 2150};
  valve.attributes[{CL_THERMOSTAT, 0x001C}] = {T_ENUM8, 4};
  valve.attributes[{CL_THERMOSTAT, 0x0008}] = {T_U8, 30};
  bench.join(valve);
  Frame poll = pollFrame(bench.dev(valve));
  check("stato " + hex(poll), poll[7] == 19 && poll[8] == 7 && poll[9] == 0x2B && poll[11] == 21 && poll[12] == 5 && poll[4] == 1);
  check("setpoint 22.5", bench.command(200, 0x5A, {22, 5}) && valve.attributes[{CL_THERMOSTAT, 0x0012}].second == 2250);
  check("setpoint 0 = spento", bench.command(200, 0x5A, {0, 0}) && valve.attributes[{CL_THERMOSTAT, 0x001C}].second == 0 && bench.lastPoll(200)[11] == 0);
  check("riacceso dal setpoint", bench.command(200, 0x5A, {20, 0}) && valve.attributes[{CL_THERMOSTAT, 0x001C}].second == 4);
  check("estate", bench.command(200, 0x6B, {1}) && valve.attributes[{CL_THERMOSTAT, 0x001C}].second == 3 && bench.dev(valve).summer);
  check("inverno", bench.command(200, 0x6B, {0}) && !bench.dev(valve).summer);
  check("stagioni: non si sa, si lasciano", !bench.dev(valve).heatingOnly());

  // ControlSequenceOfOperation 2 = solo riscaldamento, 4 = caldo e freddo.
  for (int sequence : {2, 4}) {
    Bench other;
    Fake wall = fake(5, {ep(1, 0x0301, {CL_BASIC, CL_THERMOSTAT})});
    wall.attributes[{CL_THERMOSTAT, 0x0012}] = {T_S16, 2000};
    wall.attributes[{CL_THERMOSTAT, 0x001B}] = {T_ENUM8, sequence};
    wall.attributes[{CL_THERMOSTAT, 0x001C}] = {T_ENUM8, 4};
    other.join(wall);
    const bool only = sequence == 2;
    check("solo riscaldamento " + std::to_string(sequence), other.dev(wall).heatingOnly() == only);
    check("estate " + std::to_string(sequence), other.command(200, 0x6B, {1}) == !only && other.dev(wall).summer == !only);
  }
}

// Termostato da parete Tuya come quello vero: cluster proprietario, nessun Thermostat.
static Fake tuyaWall(uint8_t n, const char *maker, bool mains) {
  Fake item = fake(n, {ep(1, 0x0051, {0x0004, 0x0005, tuya::CLUSTER, CL_BASIC}, {0x0019, 0x000A})}, mains);
  item.manufacturer = maker;
  item.model = "TS0601";
  item.points = {{1, {tuya::T_BOOL, 1}},    {2, {tuya::T_ENUM, 0}},   {16, {tuya::T_VALUE, 205}},
                 {24, {tuya::T_VALUE, 198}}, {36, {tuya::T_ENUM, 1}}, {107, {tuya::T_VALUE, 85}}};
  item.limit = 350;
  if (std::string(maker) == "_TZE204_wc2w9t1s") {
    for (uint8_t day = 65; day <= 71; day++) item.points[day] = {tuya::T_RAW, 0};
  }
  return item;
}

static int sent(const Fake &item, uint8_t command) {
  int count = 0;
  for (const auto &message : item.received) {
    if (message.first == tuya::CLUSTER && message.second[2] == command) count++;
  }
  return count;
}

static int writes(const Fake &item) {
  int count = 0;
  for (const auto &message : item.received) {
    if (message.first == tuya::CLUSTER && message.second[2] == tuya::CMD_DATA_REQUEST) count++;
  }
  return count;
}

// "Sta scaldando": non tutti lo raccontano, e dopo un riavvio va richiesto.
static void testHeating() {
  printf("Sta scaldando\n");
  auto standard = [](uint8_t n, bool mains) {
    Fake valve = fake(n, {ep(1, 0x0301, {CL_BASIC, CL_THERMOSTAT})}, mains);
    valve.attributes[{CL_THERMOSTAT, 0x0000}] = {T_S16, 1970};
    valve.attributes[{CL_THERMOSTAT, 0x0012}] = {T_S16, 2150};
    valve.attributes[{CL_THERMOSTAT, 0x001C}] = {T_ENUM8, 4};
    valve.attributes[{CL_THERMOSTAT, 0x0029}] = {T_MAP16, 0};
    return valve;
  };
  const uint8_t temperature[] = {0x18, 0x47, CMD_REPORT, 0x00, 0x00, T_S16, 0xB2, 0x07};
  {
    Bench bench;
    Fake wall = standard(80, true);
    bench.join(wall);
    bench.run(5000);
    check("fermo", bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == 0);
    wall.attributes[{CL_THERMOSTAT, 0x0029}] = {T_MAP16, 1};
    bench.run(5000);
    bench.coordinator.onMessage(wall.shortAddress, 1, CL_THERMOSTAT, temperature, sizeof(temperature), 90);
    check("alimentato, non lo racconta: lo dice il polling", bench.command(200, 0x40, {}, 600) && bench.lastPoll(200)[4] == 1);
    Bench second;
    second.radio.devices = {&wall};
    std::vector<Device> saved = {bench.dev(wall)};
    saved[0].state = State();
    second.coordinator.restore(saved, second.now);
    second.run(3000);
    check("alimentato: ritrovato dopo il riavvio", second.lastPoll(200)[4] == 1 && second.lastPoll(200)[11] == 21);
  }
  {
    Bench bench;
    Fake valve = standard(81, false);
    bench.join(valve);
    bench.run(5000);
    valve.attributes[{CL_THERMOSTAT, 0x0029}] = {T_MAP16, 1};
    bench.run(11UL * 60 * 1000);
    bench.coordinator.onMessage(valve.shortAddress, 1, CL_THERMOSTAT, temperature, sizeof(temperature), 90);
    bench.run(200);
    check("a batteria: quando parla gli si chiede", bench.dev(valve).state.heating);
    Bench second;
    second.radio.devices = {&valve};
    std::vector<Device> saved = {bench.dev(valve)};
    saved[0].state = State();
    second.coordinator.restore(saved, second.now);
    second.run(3000);
    check("a batteria: ritrovato dopo il riavvio", second.dev(valve).state.heating && second.lastPoll(200)[4] == 1);
    valve.received.clear();
    second.run(9UL * 60 * 1000);
    check("  e poi lo si lascia dormire", valve.received.empty());
  }
  // Tuya a batteria, quello della casa: il riavvio e' solo nostro, lui non se ne accorge.
  auto restored = [](const Fake &wall, bool heating) {
    Device saved;
    saved.ieee = wall.ieee;
    saved.shortAddress = wall.shortAddress;
    saved.capability = wall.capability;
    saved.manufacturer = wall.manufacturer;
    saved.model = wall.model;
    saved.endpoints = wall.endpoints;
    saved.address = 200;
    classify(saved);
    saved.ready = true;
    applyDatapoints(saved, {{1, tuya::T_BOOL, 1, 1}, {16, tuya::T_VALUE, 205, 4}, {24, tuya::T_VALUE, 198, 4},
                            {36, tuya::T_ENUM, heating ? 1 : 0, 1}});
    return saved;
  };
  // Un messaggio suo: acceso, setpoint e temperatura, ma non se sta scaldando.
  const uint8_t usual[] = {0x09, 0x51, 0x02, 0x00, 0x08, 1,  1, 0, 1, 1, 16, 2, 0, 4, 0, 0, 0, 205,
                           24,   2,    0,    4,    0,    0,  0, 198};
  {
    Bench bench;
    Fake wall = tuyaWall(82, "_TZE204_wc2w9t1s", false);
    bench.radio.devices = {&wall};
    bench.coordinator.restore({restored(wall, true)}, bench.now);
    check("Tuya: subito quello che faceva prima", bench.command(200, 0x40, {}, 100) && bench.lastPoll(200)[4] == 1);
    wall.points[36].second = 0;  // intanto ha smesso
    bench.run(65000);
    check("Tuya: poi quello che fa adesso", !bench.dev(wall).state.heating);
  }
  {
    Bench bench;
    Fake wall = tuyaWall(83, "_TZE204_wc2w9t1s", false);
    bench.radio.devices = {&wall};
    bench.coordinator.restore({restored(wall, false)}, bench.now);
    bench.run(5000);
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, usual, sizeof(usual), 90);
    check("Tuya: racconta il resto ma non se scalda", !bench.dev(wall).state.heating);
    const int saves = bench.host.saves;
    bench.run(80000);
    check("Tuya: glielo si chiede lo stesso", bench.dev(wall).state.heating && sent(wall, tuya::CMD_DATA_QUERY) == 1);
    check("Tuya: e lo si tiene da parte", bench.host.saves > saves);
  }
  {
    // Lontano per un po': appena torna a farsi sentire glielo si richiede.
    Bench bench;
    Fake wall = tuyaWall(84, "_TZE204_wc2w9t1s", false);
    bench.radio.devices = {&wall};
    wall.alive = false;
    bench.coordinator.restore({restored(wall, true)}, bench.now);
    bench.run(9UL * 60 * 1000);
    check("Tuya muto: per dieci minuti vale il ricordo", bench.dev(wall).state.heating);
    bench.run(2UL * 60 * 1000);
    check("Tuya muto: poi non lo si afferma piu'", !bench.dev(wall).state.heating && bench.lastPoll(200)[4] == 0);
    wall.alive = true;
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, usual, sizeof(usual), 90);
    bench.run(5000);
    check("Tuya: appena parla glielo si chiede", bench.dev(wall).state.heating);
  }
}

static void testTuya() {
  printf("Termostati Tuya (cluster 0xEF00)\n");
  for (bool mains : {true, false}) {
    const std::string how = mains ? " (alimentato)" : " (a batteria)";
    Bench bench;
    // Stesse grandezze: il primo e' il modello alimentato, il secondo quello a pile.
    Fake wall = tuyaWall(20, mains ? "_TZE200_g9a3awaj" : "_TZE204_wc2w9t1s", mains);
    bench.join(wall);
    const Device &d = bench.dev(wall);
    check("riconosciuto" + how, d.ready && d.kind == Kind::Thermostat && d.address == 200 && d.channels.size() == 1);
    Frame poll = pollFrame(d);
    check("temperatura, setpoint, in funzione " + hex(poll), (poll[3] & 0x0F) == 8 && poll[4] == 1 && poll[7] == 19 && poll[8] == 8 && poll[9] == 0x2B && poll[11] == 20 && poll[12] == 5);
    check("solo riscaldamento" + how, d.heatingOnly() && d.setpoint() == 2050);
    check("batteria" + how, d.state.battery == (mains ? -1 : 85) && d.sleepy() == !mains);
    bool magic = false;
    for (const auto &m : wall.received) magic = magic || (m.first == CL_BASIC && m.second.size() == 15 && m.second[13] == 0xFE && m.second[14] == 0xFF);
    check("lettura iniziale come l'hub Tuya", magic);

    wall.received.clear();
    check("setpoint 22.5" + how, bench.command(200, 0x5A, {22, 5}) && wall.points[16].second == 225);
    check("esce dal programma settimanale", wall.points[2].second == 1 && writes(wall) == 2);
    check("stato aggiornato", bench.lastPoll(200)[11] == 22 && bench.lastPoll(200)[12] == 5);
    wall.received.clear();
    check("gia' in manuale: scrive solo il setpoint", bench.command(200, 0x5A, {23, 0}) && wall.points[16].second == 230 && writes(wall) == 1);
    // Trama come quella di Zigbee2MQTT: 11 seq 00 | seq seq | dp tipo 00 04 | valore
    const Bytes &sent = wall.received[0].second;
    check("formato della scrittura", sent.size() == 13 && sent[0] == 0x11 && sent[2] == 0x00 && sent[5] == 16 && sent[6] == 2 && sent[7] == 0 && sent[8] == 4 && sent[9] == 0 && sent[10] == 0 && sent[11] == 0 && sent[12] == 230);
    check("setpoint 0 = spento", bench.command(200, 0x5A, {0, 0}) && wall.points[1].second == 0 && bench.lastPoll(200)[11] == 0);
    check("da spento il setpoint si ricorda", d.setpoint() == 2300);
    check("riacceso dal setpoint", bench.command(200, 0x5A, {21, 0}) && wall.points[1].second == 1 && wall.points[16].second == 210 && bench.lastPoll(200)[11] == 21);
    check("inverno accettato", bench.command(200, 0x6B, {0}));
    check("estate rifiutata", !bench.command(200, 0x6B, {1}) && bench.host.errors.size() == 1 && !d.summer);

    // Girato a mano: lo racconta da solo, con piu' datapoint nello stesso messaggio.
    bench.host.clear();
    const uint8_t report[] = {0x09, 0x33, 0x02, 0x00, 0x05, 16, 2, 0, 4, 0, 0, 0, 185, 36, 4, 0, 1, 0, 24, 2, 0, 4, 0xFF, 0xFF, 0xFF, 0xF6};
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, report, sizeof(report), 90);
    poll = bench.lastPoll(200);
    check("cambiato a mano " + hex(poll), poll[11] == 18 && poll[12] == 5 && poll[4] == 0 && poll[7] == 1 && poll[8] == 0 && poll[9] == 0x2D);
    // Una trama troncata non fa danni e lascia valido quello che c'era prima.
    const uint8_t broken[] = {0x09, 0x34, 0x02, 0x00, 0x06, 24, 2, 0, 4, 0, 0, 0, 201, 16, 2, 0, 4, 200, 0};
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, broken, sizeof(broken), 90);
    check("trama troncata", d.state.temperature == 2010 && d.state.heatSetpoint == 1850);

    // L'ora: solo se il gateway la sa, base 1970, UTC e locale.
    auto lastTuya = [&wall](uint8_t command) {
      Bytes out;
      for (const auto &m : wall.received) if (m.first == tuya::CLUSTER && m.second[2] == command) out = m.second;
      return out;
    };
    const uint8_t clock[] = {0x09, 0x35, 0x24, 0x00, 0x08};
    wall.received.clear();
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, clock, sizeof(clock), 90);
    check("ora ignota: nessuna risposta", lastTuya(0x24).empty());
    bench.coordinator.setClock(0x65000000u, 3600);
    bench.run(10000);
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, clock, sizeof(clock), 90);
    const Bytes time = lastTuya(0x24);
    check("ora", time.size() == 13 && time[3] == 8 && time[4] == 0 && time[5] == 0x65 && time[8] == 10 && time[9] == 0x65 && time[11] == 0x0E && time[12] == 0x1A);
    const uint8_t status[] = {0x09, 0x36, 0x25, 0x12, 0x34};
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, status, sizeof(status), 90);
    const Bytes linked = lastTuya(0x25);
    check("gateway collegato, con la sua sequenza", linked.size() == 6 && linked[3] == 0x12 && linked[4] == 0x34 && linked[5] == 1);

    // Senza notizie per mezz'ora gli si richiede tutto; a batteria no, consumerebbe le pile.
    bench.run(1000);
    wall.received.clear();
    bench.run(40UL * 60 * 1000);
    check("interrogazione periodica" + how, lastTuya(0x03).empty() == !mains && d.online);
    if (!mains) check("a riposo non gli si parla", wall.received.empty());
  }

  Bench bench;
  Fake wall = tuyaWall(21, "_TZE200_g9a3awaj", true);
  wall.roundTo = 5;
  bench.join(wall);
  check("arrotondato dal termostato", bench.command(200, 0x5A, {21, 3}) && bench.lastPoll(200)[11] == 21 && bench.lastPoll(200)[12] == 0);
  bench.command(200, 0x5A, {40, 0}, 3000);
  check("fuori dai limiti: errore chiaro", bench.host.errors.size() == 1 && bench.host.errors[0].find("accettato") != std::string::npos && bench.dev(wall).state.heatSetpoint == 2100);
  wall.acknowledge = false;
  bench.command(200, 0x5A, {22, 0}, 3000);
  check("nessuna conferma: errore", bench.host.errors.size() == 1 && bench.host.errors[0].find("risposta") != std::string::npos);

  // Modello fuori tabella: non si comanda, ma si vede che cosa racconta.
  Fake other = tuyaWall(22, "_TZE204_sconosciuto", true);
  bench.join(other);
  bench.run(500);
  check("sconosciuto: non riconosciuto", !bench.dev(other).ready && std::string(bench.coordinator.stage(bench.dev(other))) == "failed");
  check("i suoi datapoint " + tuya::describe(bench.dev(other).datapoints), tuya::describe(bench.dev(other).datapoints) == "1=1 2=0 16=205 24=198 36=1 107=85");

  // Aggiornamento del firmware: chi era salvato come sconosciuto si riconosce da solo.
  Bench second;
  Fake late = tuyaWall(23, "_TZE204_wc2w9t1s", false);
  second.radio.devices = {&late};
  Device saved;
  saved.ieee = late.ieee;
  saved.shortAddress = late.shortAddress;
  saved.capability = late.capability;
  saved.manufacturer = late.manufacturer;
  saved.model = late.model;
  saved.endpoints = late.endpoints;
  classify(saved);
  second.coordinator.restore({saved}, second.now);
  second.run(1000);
  check("riconosciuto subito, senza interrogarlo", second.dev(late).ready && sent(late, tuya::CMD_DATA_QUERY) == 0);
  second.run(30000);
  check("riconosciuto dopo l'aggiornamento", second.dev(late).ready && second.dev(late).address == 200 && second.dev(late).state.temperature == 1980);

  // Addormentato durante l'aggancio: al primo messaggio il riconoscimento riprende.
  Bench third;
  Fake sleeper = tuyaWall(24, "_TZE204_wc2w9t1s", false);
  sleeper.alive = false;
  third.join(sleeper);
  third.run(25000);
  check("addormentato: fallito", std::string(third.coordinator.stage(third.dev(sleeper))) == "failed");
  sleeper.alive = true;
  const uint8_t hello[] = {0x09, 0x01, 0x02, 0x00, 0x01, 24, 2, 0, 4, 0, 0, 0, 201};
  third.coordinator.onMessage(sleeper.shortAddress, 1, tuya::CLUSTER, hello, sizeof(hello), 90);
  third.run(1000);
  check("non mentre sta parlando", !third.dev(sleeper).ready);
  third.run(40000);
  check("si riprende da solo", third.dev(sleeper).ready && third.dev(sleeper).state.heatSetpoint == 2050);

  // Un messaggio perso su piu' (visto col termostato vero): si richiede finche' non c'e' tutto.
  for (bool mains : {true, false}) {
    Bench fourth;
    Fake lossy = tuyaWall(28, mains ? "_TZE200_g9a3awaj" : "_TZE204_wc2w9t1s", mains);
    lossy.lostReports = 2;
    fourth.join(lossy);
    check("manca il setpoint", fourth.dev(lossy).ready && fourth.dev(lossy).state.heatSetpoint == 0 && !fourth.dev(lossy).datapoints.empty());
    fourth.run(mains ? 45000 : 3UL * 60 * 1000);
    check("richiesto di nuovo", fourth.dev(lossy).state.heatSetpoint == 2050 && fourth.dev(lossy).state.temperature == 1980);
    lossy.received.clear();
    fourth.run(5UL * 60 * 1000 - 20000);
    int queries = 0;
    for (const auto &m : lossy.received) if (m.first == tuya::CLUSTER && m.second[2] == tuya::CMD_DATA_QUERY) queries++;
    check("poi smette di insistere", queries <= 1);
  }

  // Valvola: "spento" e' uno dei modi. Caldo/freddo: la stagione e' un datapoint.
  Fake valve = tuyaWall(25, "_TZE200_ybsqljjg", false);
  valve.points = {{2, {tuya::T_ENUM, 0}}, {3, {tuya::T_ENUM, 0}}, {4, {tuya::T_VALUE, 180}}, {5, {tuya::T_VALUE, 176}}, {6, {tuya::T_VALUE, 60}}};
  third.join(valve);
  check("valvola", third.dev(valve).ready && third.dev(valve).state.heating && third.dev(valve).state.battery == 60);
  check("valvola: manuale e setpoint", third.command(201, 0x5A, {19, 0}) && valve.points[2].second == 1 && valve.points[4].second == 190);
  check("valvola: spenta", third.command(201, 0x5A, {0, 0}) && valve.points[2].second == 2);
  valve.received.clear();
  check("valvola: riaccesa", third.command(201, 0x5A, {20, 0}) && valve.points[2].second == 1 && writes(valve) == 2);
  Fake both = tuyaWall(26, "_TZE204_q12rv9gj", true);
  both.points = {{1, {tuya::T_BOOL, 1}}, {2, {tuya::T_ENUM, 1}}, {16, {tuya::T_VALUE, 210}}, {24, {tuya::T_VALUE, 220}}};
  third.join(both);
  check("caldo/freddo: inverno", third.dev(both).ready && !third.dev(both).heatingOnly() && !third.dev(both).summer);
  const int saves = third.host.saves;
  check("caldo/freddo: estate", third.command(202, 0x6B, {1}) && both.points[2].second == 0 && third.dev(both).summer && third.host.saves > saves);
  Fake whole = tuyaWall(27, "_TZE200_aoclfnxz", true);
  whole.points = {{1, {tuya::T_BOOL, 1}}, {16, {tuya::T_VALUE, 20}}, {24, {tuya::T_VALUE, 215}}, {36, {tuya::T_ENUM, 0}}};
  third.join(whole);
  check("gradi interi", third.command(203, 0x5A, {21, 5}) && whole.points[16].second == 22 && third.lastPoll(203)[11] == 22 && third.lastPoll(203)[12] == 0);

  bool sane = true;
  std::map<std::string, int> makers;
  for (const tuya::Thermostat &row : tuya::thermostats()) {
    sane = sane && row.power && row.setpoint && row.temperature && row.setpointScale && row.temperatureScale && row.powerOn != row.powerOff;
    std::string name;
    for (const char *c = row.makers;; c++) {
      if (*c != ' ' && *c != 0) { name += *c; continue; }
      makers[name]++;
      sane = sane && tuya::thermostat(name) == &row && tuya::thermostat(name.substr(0, name.size() - 1)) == nullptr;
      name.clear();
      if (*c == 0) break;
    }
  }
  for (const auto &item : makers) sane = sane && item.second == 1;
  check("tabella coerente, nessun doppione (" + std::to_string(makers.size()) + " modelli)", sane && makers.size() > 100);
}

// A batteria: sente i comandi solo quando si sveglia.
static void testSleeping() {
  printf("Termostato che dorme\n");
  Bench bench;
  Fake wall = tuyaWall(40, "_TZE204_wc2w9t1s", false);
  wall.points[2].second = 1;  // gia' in manuale
  bench.join(wall);
  bench.run(1000);
  const Device &d = bench.dev(wall);
  auto speak = [&](uint8_t id, uint8_t value) {
    const uint8_t data[] = {0x09, 0x50, 0x02, 0x00, 0x07, id, 2, 0, 4, 0, 0, 0, value};
    bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, data, sizeof(data), 90);
  };

  wall.alive = false;
  check("il gateway ha subito risposta", bench.command(200, 0x5A, {22, 0}) && bench.lastPoll(200)[11] == 22 && wall.points[16].second == 205);
  bench.run(60000);
  check("dorme: si continua a provare", writes(wall) == 6 && d.state.heatSetpoint == 2200 && d.online);
  bench.host.clear();
  speak(16, 205);
  check("un valore vecchio non torna in vista", d.state.heatSetpoint == 2200 && bench.host.frames.empty());
  wall.alive = true;
  speak(24, 201);
  bench.run(1000);
  check("prima lo si lascia finire", writes(wall) == 6);
  bench.run(1500);
  check("si sveglia: comando consegnato subito", wall.points[16].second == 220 && d.state.temperature == 2010);
  wall.received.clear();
  bench.run(5UL * 60 * 1000);
  check("confermato: non si ripete piu'", wall.received.empty() && d.state.heatSetpoint == 2200);
  speak(16, 185);
  check("girato a mano dopo: vale", d.state.heatSetpoint == 1850);

  // Due comandi mentre dorme: arriva solo l'ultimo.
  wall.alive = false;
  bench.command(200, 0x5A, {23, 0});
  bench.command(200, 0x5A, {19, 5});
  wall.received.clear();
  wall.alive = true;
  bench.run(10000);
  check("solo l'ultimo setpoint", wall.points[16].second == 195 && writes(wall) == 1);
  wall.alive = false;
  bench.command(200, 0x5A, {0, 0});
  bench.command(200, 0x5A, {20, 0});
  wall.alive = true;
  bench.run(10000);
  check("spento e riacceso nel sonno", wall.points[1].second == 1 && wall.points[16].second == 200 && d.state.systemMode == 4);

  // Valore fuori dai suoi limiti: dopo qualche rifiuto si torna a quello vero.
  bench.command(200, 0x5A, {45, 0});
  check("mostrato in attesa", d.state.heatSetpoint == 4500);
  bench.run(60000);
  wall.received.clear();
  bench.run(60000);
  check("rifiutato: si torna al vero e si smette", d.state.heatSetpoint == 2000 && wall.received.empty());
  check("rifiutato non e' perso", bench.host.lost == 0);

  // Pile scariche.
  wall.alive = false;
  bench.command(200, 0x5A, {24, 0});
  bench.run(14UL * 60 * 1000);
  const int tries = writes(wall);
  check("senza esagerare (" + std::to_string(tries) + " tentativi)", tries >= 10 && tries <= 25);
  int shownWhenLost = 0;
  bench.host.onLost = [&]() { shownWhenLost = d.state.heatSetpoint; };
  bench.run(2UL * 60 * 1000);
  bench.host.onLost = nullptr;
  check("mai confermato: valore vero e non raggiungibile", d.state.heatSetpoint == 2000 && !d.online);
  // Il gateway capisce dallo stato ancora in vista se andava acceso o spento.
  check("perso: detto una volta, prima di tornare al vero", bench.host.lost == 1 && shownWhenLost == 2400);
  check("altri comandi rifiutati", !bench.command(200, 0x5A, {21, 0}) && bench.host.errors.size() == 1);
  wall.alive = true;
  speak(24, 190);
  check("pile nuove: torna raggiungibile", d.online && bench.command(200, 0x5A, {21, 0}) && wall.points[16].second == 210);

  std::string error;
  wall.alive = false;
  bench.command(200, 0x5A, {25, 0});
  check("rimosso con un comando in viaggio", (bench.coordinator.remove(wall.ieee), bench.host.removed.size() == 1));
  bench.run(20000);

  // Valvola a batteria con i cluster standard: la conferma e' la risposta alla scrittura.
  Fake valve = fake(41, {ep(1, 0x0301, {CL_BASIC, CL_THERMOSTAT})}, false);
  valve.attributes[{CL_THERMOSTAT, 0x0012}] = {T_S16, 2000};
  valve.attributes[{CL_THERMOSTAT, 0x001C}] = {T_ENUM8, 4};
  bench.join(valve);
  valve.alive = false;
  bench.command(200, 0x5A, {18, 0});
  bench.run(20000);
  valve.alive = true;
  bench.run(10000);
  check("valvola standard: consegnato al risveglio", valve.attributes[{CL_THERMOSTAT, 0x0012}].second == 1800);
  valve.received.clear();
  bench.run(60000);
  check("valvola standard: non si ripete", valve.received.empty());
}

// Messaggi che non sono semplici risposte a lui.
static int disturbed(const Fake &item) {
  int count = 0;
  for (const auto &message : item.received) {
    const bool clusterSpecific = (message.second[0] & 0x03) == 1;
    const uint8_t command = message.second[2];
    if (clusterSpecific ? command != 0x24 && command != 0x25 : command != CMD_DEFAULT_RESPONSE) count++;
  }
  return count;
}

// Quello che ha insegnato chi ha gia' avuto a che fare col BOT-R9V (Z2S_Library, Zigbee2MQTT).
static void testFragile() {
  printf("Termostato che non va disturbato\n");
  Bench bench;
  Fake wall = tuyaWall(50, "_TZE204_wc2w9t1s", false);
  wall.points[2].second = 1;
  bench.join(wall);
  wall.fragile = true;
  const Device &d = bench.dev(wall);
  check("l'abbinamento non lo interroga", sent(wall, tuya::CMD_DATA_QUERY) == 0 && d.state.heatSetpoint == 2050 && d.state.battery == 85);

  // Rientro in rete: racconta da solo, non gli si chiede niente.
  wall.received.clear();
  wall.points[16].second = 180;
  bench.rejoin(wall);
  bench.run(90000);
  check("rientro: nessun riavvio", wall.loops == 0 && disturbed(wall) == 0 && d.state.heatSetpoint == 1800);

  // Un comando dato proprio mentre rientra aspetta la fine, poi arriva subito.
  bench.rejoin(wall);
  bench.run(2000);
  check("comando durante il rientro: risposta immediata", bench.command(200, 0x5A, {21, 0}, 200) && bench.lastPoll(200)[11] == 21);
  bench.run(8000);
  check("ma non ancora inviato", writes(wall) == 0 && d.state.heatSetpoint == 2100);
  bench.run(12000);
  check("consegnato alla fine del racconto", wall.loops == 0 && wall.points[16].second == 210 && writes(wall) == 1 && d.state.heatSetpoint == 2100);

  // Comando in sospeso quando si cambiano le pile: niente ciclo di riavvii.
  wall.alive = false;
  bench.command(200, 0x5A, {23, 0});
  bench.run(5UL * 60 * 1000);
  wall.alive = true;
  bench.rejoin(wall);
  bench.run(30000);
  check("pile cambiate col comando in sospeso", wall.loops == 0 && wall.points[16].second == 230 && d.state.heatSetpoint == 2300);

  // Il suo microcontrollore si riaccende senza annunciarsi.
  const uint8_t version[] = {0x09, 0x41, 0x11, 0x00, 0x02, 0x4A};
  wall.received.clear();
  bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, version, sizeof(version), 90);
  bench.command(200, 0x5A, {20, 0});
  check("versione annunciata: si aspetta", writes(wall) == 0);
  bench.run(70000);
  check("poi il comando parte", wall.points[16].second == 200);
  check("e gli si chiede com'e'", sent(wall, tuya::CMD_DATA_QUERY) == 1);

  // Rientra ma non racconta: glielo si chiede dopo un minuto, non prima.
  bench.run(11UL * 60 * 1000);
  wall.silentReturn = true;
  wall.received.clear();
  wall.points[24].second = 215;
  bench.rejoin(wall);
  bench.run(55000);
  check("silenzioso: si aspetta un minuto", sent(wall, tuya::CMD_DATA_QUERY) == 0);
  bench.run(10000);
  check("silenzioso: poi si chiede", sent(wall, tuya::CMD_DATA_QUERY) == 1 && d.state.temperature == 2150);
  wall.silentReturn = false;

  // Un messaggio del racconto va perso: si chiede solo quello che manca, a racconto finito.
  bench.run(11UL * 60 * 1000);
  wall.received.clear();
  wall.lostReports = 1;
  wall.points[16].second = 170;
  bench.rejoin(wall);
  bench.run(25000);
  check("racconto incompleto: richiesto alla fine", wall.loops == 0 && sent(wall, tuya::CMD_DATA_QUERY) == 1 && d.state.heatSetpoint == 1700);

  // Si riavvia di continuo per conto suo: dopo tre volte lo si lascia in pace.
  bench.run(11UL * 60 * 1000);
  for (int i = 0; i < 4; i++) {
    bench.rejoin(wall);
    bench.run(20000);
  }
  wall.received.clear();
  bench.command(200, 0x5A, {19, 0});
  bench.run(3UL * 60 * 1000);
  check("riavvii continui: silenzio", disturbed(wall) == 0 && d.state.heatSetpoint == 1900);
  bench.run(3UL * 60 * 1000);
  check("riavvii continui: poi si riprende", wall.points[16].second == 190 && wall.loops == 0);

  // Stessa richiesta di stato due volte di fila: una risposta.
  wall.received.clear();
  const uint8_t status[] = {0x19, 0x36, 0x25, 0x12, 0x35};
  for (int i = 0; i < 2; i++) bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, status, sizeof(status), 90);
  check("richiesta doppia, una risposta", sent(wall, 0x25) == 1);
  bench.run(6000);
  bench.coordinator.onMessage(wall.shortAddress, 1, tuya::CLUSTER, status, sizeof(status), 90);
  check("ripetuta piu' tardi: si risponde", sent(wall, 0x25) == 2);

  // Un datapoint che non conferma non blocca quelli dopo.
  bench.run(11UL * 60 * 1000);
  wall.points[1].second = 0;
  wall.points[2].second = 0;
  bench.rejoin(wall);
  bench.run(20000);
  wall.received.clear();
  wall.echoes = false;
  bench.command(200, 0x5A, {22, 0});
  check("uno alla volta", writes(wall) == 1 && wall.points[1].second == 1);
  bench.run(60000);
  check("senza conferme arriva comunque tutto", wall.points[2].second == 1 && wall.points[16].second == 220);
  wall.echoes = true;
  bench.run(60000);
  wall.received.clear();
  bench.run(5UL * 60 * 1000);
  check("poi confermati e basta", wall.received.empty() && d.state.heatSetpoint == 2200 && d.state.systemMode == 4);

  // Spento mentre era in viaggio un setpoint: resta spento.
  wall.alive = false;
  bench.command(200, 0x5A, {24, 0});
  bench.command(200, 0x5A, {0, 0});
  wall.alive = true;
  bench.run(60000);
  check("spento vince sul setpoint in viaggio", wall.points[1].second == 0 && wall.points[16].second == 220 && bench.coordinator.find(wall.ieee)->state.systemMode == 0);

  // Prova di consegna: riscrive quello che c'e' gia'.
  wall.received.clear();
  check("prova di consegna", bench.coordinator.rehearse() == 1);
  bench.run(3000);
  check("prova: non cambia niente", writes(wall) == 1 && wall.points[16].second == 220 && wall.points[1].second == 0);

  // Riavvio del coordinatore dopo un blackout: valori salvati in vista, e nessuna domanda
  // finche' il termostato non e' rientrato e ha finito.
  Bench second;
  Fake back = tuyaWall(51, "_TZE204_wc2w9t1s", false);
  back.fragile = true;
  second.radio.devices = {&back};
  Device saved;
  saved.ieee = back.ieee;
  saved.shortAddress = back.shortAddress;
  saved.capability = back.capability;
  saved.manufacturer = back.manufacturer;
  saved.model = back.model;
  saved.endpoints = back.endpoints;
  saved.address = 200;
  classify(saved);
  saved.ready = true;
  applyDatapoints(saved, {{1, tuya::T_BOOL, 1, 1}, {16, tuya::T_VALUE, 195, 4}, {24, tuya::T_VALUE, 201, 4}});
  second.coordinator.restore({saved}, second.now);
  check("blackout: ultimi valori", second.command(200, 0x40, {}) && second.lastPoll(200)[11] == 19 && second.lastPoll(200)[7] == 20);
  second.run(40000);
  check("blackout: nessuna domanda", disturbed(back) == 0);
  second.rejoin(back);
  second.run(60000);
  check("blackout: racconta da solo", back.loops == 0 && disturbed(back) == 0 && second.dev(back).state.heatSetpoint == 2050);
  Bench calm;
  calm.radio.devices = {&back};
  calm.coordinator.restore({saved}, calm.now);
  calm.run(62000);
  check("solo il coordinatore riavviato: si chiede dopo un minuto", sent(back, tuya::CMD_DATA_QUERY) == 1 && calm.dev(back).state.heatSetpoint == 2050);
}

static void testSensors() {
  printf("Sensori e telecomandi\n");
  Bench bench;
  Fake door = fake(5, {ep(1, 0x0402, {CL_BASIC, CL_POWER, CL_IAS_ZONE})}, false);
  door.attributes[{CL_IAS_ZONE, 0x0002}] = {T_MAP16, 0};
  door.attributes[{CL_POWER, 0x0021}] = {T_U8, 180};
  bench.join(door);
  const Device &d = bench.dev(door);
  check("contatto riconosciuto", d.ready && d.kind == Kind::Input && d.sleepy());
  check("batteria", d.state.battery == 90);
  bool cie = false, enrolled = false;
  for (auto &message : door.received) {
    if (message.first != CL_IAS_ZONE) continue;
    if (message.second[2] == CMD_WRITE && message.second[3] == 0x10 && message.second[5] == T_IEEE && message.second[6] == 1) cie = true;
    if (message.second[0] & 0x01 && message.second[2] == 0x00) enrolled = true;
  }
  check("registrazione IAS", cie && enrolled);
  std::string error;
  check("scenario assegnato", bench.coordinator.configure(door.ieee, nullptr, -1, 12, error));
  bench.host.clear();
  const uint8_t open[] = {0x09, 0x10, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00};
  bench.coordinator.onMessage(door.shortAddress, 1, CL_IAS_ZONE, open, sizeof(open), 90);
  Frame scene{};
  for (const Frame &frame : bench.host.frames) if (frame[2] == 0xAA) scene = frame;
  check("apertura: ingresso attivo (0) e scenario AA12", bench.lastPoll(200)[5] == 0xFE && scene[1] == 0xFF && scene[3] == 12 && scene[4] == 0x41);
  bench.host.clear();
  bench.coordinator.onMessage(door.shortAddress, 1, CL_IAS_ZONE, open, sizeof(open), 90);
  check("ripetizione dello stesso stato: niente", bench.host.frames.empty());

  Fake probe = fake(6, {ep(1, 0x0302, {CL_BASIC, CL_TEMPERATURE, CL_HUMIDITY})}, false);
  probe.attributes[{CL_TEMPERATURE, 0}] = {T_S16, -523};
  probe.attributes[{CL_HUMIDITY, 0}] = {T_U16, 4830};
  bench.join(probe);
  Frame poll = pollFrame(bench.dev(probe));
  check("sonda sotto zero " + hex(poll), bench.dev(probe).kind == Kind::Probe && poll[1] == 201 && poll[7] == 5 && poll[8] == 2 && poll[9] == 0x2D);
  check("sonda: setpoint rifiutato", !bench.command(201, 0x5A, {20, 0}) && bench.host.errors.size() == 1);

  Fake remote = fake(7, {ep(1, 0x0000, {CL_BASIC, CL_POWER}, {CL_ONOFF, CL_LEVEL})}, false);
  bench.join(remote);
  bench.coordinator.configure(remote.ieee, nullptr, -1, 30, error);
  auto pressKey = [&](uint8_t code) {
    bench.host.clear();
    const uint8_t data[] = {0x01, 0x21, code};
    bench.coordinator.onMessage(remote.shortAddress, 1, CL_ONOFF, data, sizeof(data), 90);
    for (const Frame &frame : bench.host.frames) if (frame[2] == 0xAA) return int(frame[3]);
    return -1;
  };
  check("telecomando: Accendi = scenario 30", pressKey(0x01) == 30);
  check("telecomando: Spegni = scenario 31", pressKey(0x00) == 31);
  bench.run(1700);
  check("il tasto torna a riposo", bench.lastPoll(202)[5] == 0xFF);
}

static void testRobustness() {
  printf("Radio disturbata, assenze, rientri\n");
  Bench bench;
  Fake light = fake(8, {ep(1, 0x0100, {CL_BASIC, CL_ONOFF})});
  light.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
  light.answersToSkip = 2;
  bench.join(light);
  check("in riconoscimento", std::string(bench.coordinator.stage(bench.dev(light))) == "interview");
  bench.run(16000);
  check("riconosciuta al terzo tentativo", bench.dev(light).ready);

  Fake mute = fake(9, {ep(1, 0x0100, {CL_BASIC, CL_ONOFF})});
  mute.alive = false;
  bench.join(mute);
  bench.run(25000);
  check("muto: riconoscimento fallito", std::string(bench.coordinator.stage(bench.dev(mute))) == "failed" && bench.dev(mute).address == 0);
  mute.alive = true;
  std::string error;
  check("nuovo tentativo a richiesta", bench.coordinator.interviewAgain(mute.ieee, error));
  bench.run(1000);
  check("riuscito", bench.dev(mute).ready && bench.dev(mute).address == 201);

  bench.run(20UL * 60 * 1000);
  check("chi risponde resta online", bench.dev(light).online);
  light.alive = false;
  bench.run(8UL * 60 * 1000);
  check("staccata la corrente: offline", !bench.dev(light).online);
  check("comando a un dispositivo assente", !bench.command(200, 0x51, {0x41}) && bench.host.errors.size() == 1);
  light.alive = true;
  light.shortAddress = 0x2222;
  light.attributes[{CL_ONOFF, 0}] = {T_BOOL, 0};
  bench.host.clear();
  bench.coordinator.onAnnounce(light.ieee, light.shortAddress, light.capability);
  bench.run(200);
  check("rientro con un altro short address", bench.dev(light).online && bench.dev(light).address == 200 && bench.lastPoll(200)[4] == 0);

  check("indirizzo gia' usato", !bench.coordinator.configure(light.ieee, nullptr, 201, -1, error));
  const std::string name = "Salotto";
  check("nome e indirizzo", bench.coordinator.configure(light.ieee, &name, 50, -1, error) && bench.dev(light).address == 50 && bench.dev(light).name == name);

  // Riavvio del coordinatore: i dispositivi salvati tornano, quelli alimentati si verificano.
  Bench second;
  second.radio.devices = {&light};
  std::vector<Device> saved = {bench.dev(light)};
  saved[0].state = State();
  light.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
  second.coordinator.restore(saved, second.now);
  check("dopo il riavvio e' in attesa", !second.dev(light).online);
  second.run(2000);
  check("ritrovata con il suo stato", second.dev(light).online && second.dev(light).state.outputs == 1 && second.dev(light).name == name);

  check("rimozione", (second.coordinator.remove(light.ieee), light.left) && second.coordinator.devices().empty() && second.host.removed.size() == 1);
  check("indirizzo sconosciuto", !second.command(50, 0x40, {}) && second.host.errors.size() == 1);
}

static void testRemoval() {
  printf("Rimozione\n");
  Bench bench;
  Fake light = fake(12, {ep(1, 0x0100, {CL_BASIC, CL_ONOFF})});
  bench.coordinator.pair(180, {});
  bench.join(light);
  light.asleep = true;
  bench.coordinator.remove(light.ieee);
  check("tolto anche se dorme", bench.coordinator.devices().empty() && !light.left && bench.host.removed.size() == 1);
  check("il pairing si chiude", bench.coordinator.pairingLeft() == 0 && bench.radio.permits.back() == 0);
  bench.run(10000);
  bench.coordinator.onAnnounce(light.ieee, light.shortAddress, light.capability);
  bench.run(5000);
  check("se si ripresenta non rientra in elenco", bench.coordinator.devices().empty() && bench.radio.leaves == 2);

  // Un riavvio del coordinatore non lo dimentica; quando parla e' sveglio, e stavolta esce.
  Bench second;
  second.radio.devices = {&light};
  second.coordinator.restoreDismissed(bench.coordinator.dismissed());
  second.coordinator.restore({}, second.now);
  second.run(5000);
  light.asleep = false;
  const Bytes report = {0x18, 0x01, CMD_REPORT, 0x00, 0x00, T_BOOL, 0x01};
  second.coordinator.onMessage(light.shortAddress, 1, CL_ONOFF, report.data(), report.size(), 100);
  second.coordinator.onMessage(light.shortAddress, 1, CL_ONOFF, report.data(), report.size(), 100);
  check("appena parla gli si ripete di uscire, una volta sola", light.left && second.radio.leaves == 1);
  second.coordinator.onLeave(light.ieee, false);
  check("uscito: non ci si pensa piu'", second.coordinator.dismissed().empty());

  // Togliere e riabbinare: col pairing aperto torna come nuovo.
  light.left = false;
  light.asleep = true;
  second.radio.devices.clear();
  second.coordinator.pair(180, {});
  second.join(light);
  check("riabbinato", second.coordinator.devices().size() == 1 && second.dev(light).ready);
  second.coordinator.remove(light.ieee);
  second.coordinator.pair(180, {});
  second.coordinator.onAnnounce(light.ieee, light.shortAddress, light.capability);
  second.run(5000);
  check("tolto e subito riabbinato", second.coordinator.devices().size() == 1 && second.coordinator.dismissed().empty());

  // L'indirizzo breve di uno tolto passa a un altro: non si manda via quello sbagliato.
  second.coordinator.remove(light.ieee);
  Fake other = fake(13, {ep(1, 0x0100, {CL_BASIC, CL_ONOFF})});
  other.shortAddress = light.shortAddress;
  second.radio.devices.clear();
  const int leaves = second.radio.leaves;
  second.coordinator.pair(180, {});
  second.join(other);
  check("lo stesso indirizzo breve a un altro dispositivo", second.dev(other).ready && !other.left && second.radio.leaves == leaves);

  const size_t removed = second.host.removed.size();
  second.coordinator.remove(light.ieee);
  check("togliere chi non c'e' piu' vale come tolto", second.host.removed.size() == removed + 1);
}

static void testPairing() {
  printf("Finestra di pairing\n");
  Bench bench;
  bench.coordinator.pair(180, {5, 6});
  bench.run(100);
  check("rete aperta", bench.coordinator.pairingLeft() > 170 && bench.radio.permits.back() == 60);
  bench.run(120000);
  check("rinnovata", bench.radio.permits.size() >= 3 && bench.coordinator.pairingLeft() > 50);
  bench.run(61000);
  check("chiusa da sola", bench.coordinator.pairingLeft() == 0 && bench.radio.permits.back() == 0 && bench.host.pairing == 0);
  bench.coordinator.pair(60, {});
  bench.run(100);
  bench.coordinator.pair(0, {});
  check("chiusa a mano", bench.radio.permits.back() == 0 && bench.host.pairing == 0);

  std::vector<Fake> many;
  many.reserve(40);
  for (uint8_t i = 0; i < 34; i++) many.push_back(fake(static_cast<uint8_t>(100 + i), {ep(1, 0x0100, {CL_BASIC, CL_ONOFF})}));
  for (Fake &item : many) bench.join(item);
  check("al massimo 32", bench.coordinator.devices().size() == 32 && many[33].left);
  std::map<uint8_t, int> used;
  for (const Device &item : bench.coordinator.devices()) used[item.address]++;
  check("indirizzi tutti diversi", used.size() == 32 && used.count(0) == 0);
}

class FakeConsole : public Console {
 public:
  std::string out;
  bool external = false, up = true;
  int restarts = 0, resets = 0;
  void print(const std::string &text) override { out += text; }
  std::string version() override { return "1.2.3"; }
  std::string network() override { return "Rete attiva"; }
  bool ready() override { return up; }
  bool externalAntenna() override { return external; }
  void setExternalAntenna(bool value) override { external = value; }
  void restart() override { restarts++; }
  void resetNetwork() override { resets++; }
};

static void testMenu() {
  printf("Menu sulla console USB\n");
  Bench bench;
  Fake light = fake(90, {ep(1, 0x0051, {CL_BASIC, CL_ONOFF})});
  light.attributes[{CL_ONOFF, 0}] = {T_BOOL, 1};
  bench.join(light);
  // Un tasto alla volta, come screen; oppure la riga intera, come la console dell'IDE.
  for (const char *ending : {"", "\r\n", "\n"}) {
    const std::string how = ending[0] == 0 ? " (tasti)" : " (righe)";
    FakeConsole console;
    Menu menu(bench.coordinator, console);
    uint32_t now = 1000;
    auto type = [&](const std::string &text) {
      console.out.clear();
      for (char item : text + ending) menu.key(item, now);
      now += 1000;
    };
    auto shows = [&](const char *text) { return console.out.find(text) != std::string::npos; };
    check("all'inizio messaggi dal vivo" + how, menu.live());
    type("x");
    check("un tasto apre il menu" + how, !menu.live() && shows("1.2.3") && shows("Antenna: interna") && shows("Dispositivi (1)"));
    type("1");
    check("elenco" + how, shows("Presa ") && shows("indirizzo 200") && shows("acceso") && shows("Scelta:"));
    type("3");
    check("antenna: scelta" + how, shows("Esterna"));
    type("2");
    check("antenna esterna" + how, console.external && shows("Antenna: esterna"));
    type("3");
    type("1");
    check("antenna interna" + how, !console.external && shows("Antenna: interna"));
    type("3");
    type("7");
    check("antenna: altro tasto, non cambia" + how, !console.external && !menu.live());
    type("2");
    check("pairing aperto" + how, bench.coordinator.pairingLeft() == 180 && shows("Chiudi il pairing"));
    type("2");
    check("pairing chiuso" + how, bench.coordinator.pairingLeft() == 0);
    light.received.clear();
    type("4");
    check("rilettura" + how, shows("a 1 dispositivi") && !light.received.empty());
    bench.run(200);
    type("6");
    type(ending[0] == 0 ? "9\r" : "9");
    check("numero inesistente" + how, shows("non valido"));
    type("6");
    type(ending[0] == 0 ? "1\r" : "1");
    check("togliere: chiede conferma" + how, shows("SI") && bench.coordinator.devices().size() == 1);
    type(ending[0] == 0 ? "no\r" : "no");
    check("togliere: annullato" + how, shows("Annullato") && bench.coordinator.devices().size() == 1);
    type("9");
    type(ending[0] == 0 ? "si\r" : "si");
    check("rete: senza la parola non si cancella" + how, console.resets == 0 && shows("Annullato"));
    type("9");
    type(ending[0] == 0 ? "CANCELLO\b\x7f" "A\r" : "CANCELLA");
    check("rete: con la parola giusta" + how, console.resets == (ending[0] == 0 ? 0 : 1));
    if (menu.live()) type("x");
    type("8");
    check("riavvio" + how, console.restarts == 1 && menu.live());
    type("x");
    console.up = false;
    type("1");
    check("rete non pronta" + how, shows("non e' ancora pronta"));
    type("7");
    check("messaggi dal vivo" + how, menu.live());
    type("x");
    menu.tick(now + 1000);
    check("resta aperto" + how, !menu.live());
    menu.tick(now + 4UL * 60 * 1000);
    check("si chiude da solo" + how, menu.live());
  }
  FakeConsole console;
  Menu menu(bench.coordinator, console);
  uint32_t now = 1000;
  for (char item : std::string("x6")) menu.key(item, now += 1000);
  for (char item : std::string("1\rsi\r")) menu.key(item, now += 1000);
  check("tolto", bench.coordinator.devices().empty() && console.out.find("Tolto.") != std::string::npos);
  for (int i = 0; i < 20000; i++) menu.key(static_cast<char>((i * 7919 + i / 13) & 0xFF), now += i % 500);
  check("tasti a caso: nessun blocco", true);
}

static void testGarbage() {
  printf("Messaggi malformati\n");
  Bench bench;
  Fake light = fake(10, {ep(1, 0x0100, {CL_BASIC, CL_ONOFF}), ep(2, 0x0402, {CL_IAS_ZONE})});
  bench.join(light);
  uint32_t seed = 7;
  auto next = [&seed]() { seed = seed * 1103515245u + 12345u; return static_cast<uint8_t>(seed >> 16); };
  Fake wall = tuyaWall(11, "_TZE204_wc2w9t1s", true);
  bench.join(wall);
  const uint16_t clusters[] = {CL_BASIC, CL_ONOFF, CL_LEVEL, CL_THERMOSTAT, CL_IAS_ZONE, CL_METERING, CL_ELECTRICAL, tuya::CLUSTER};
  for (int i = 0; i < 60000; i++) {
    uint8_t data[40];
    const size_t length = next() % 41;
    for (size_t j = 0; j < length; j++) data[j] = next();
    if (next() % 2 && length > 2) data[0] = 0x09, data[2] = next() % 8;  // piu' spesso trame quasi valide
    bench.coordinator.onMessage(next() % 2 ? light.shortAddress : wall.shortAddress, next() % 4, clusters[next() % 8], data, length, 1);
    if (i % 50 == 0) bench.run(50);
    Frame frame;
    for (uint8_t &byte : frame) byte = next();
    frame[0] = 0x49;
    frame[13] = 0x46;
    frame[1] = 200 + next() % 2;
    bench.coordinator.onFrame(frame);
    bench.host.clear();
  }
  bench.run(5000);
  check("nessun blocco", bench.coordinator.devices().size() == 2);
}

int main() {
  setvbuf(stdout, nullptr, _IONBF, 0);
  testLight();
  testPlugs();
  testMovedDevices();
  testTruth();
  testDimmer();
  testShutter();
  testThermostat();
  testTuya();
  testHeating();
  testSleeping();
  testFragile();
  testSensors();
  testRobustness();
  testRemoval();
  testPairing();
  testMenu();
  testGarbage();
  printf("\n%d verifiche, %d errori\n", checks, failures);
  return failures == 0 ? 0 : 1;
}
