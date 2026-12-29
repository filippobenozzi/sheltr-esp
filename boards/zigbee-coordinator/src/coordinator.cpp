#include "coordinator.h"

#include <algorithm>
#include <cstdlib>

namespace zb {

using namespace zcl;

namespace {

constexpr uint32_t DISMISS_RETRY_MS = 3000;  // fra un ordine di uscire e l'altro
constexpr uint32_t STEP_TIMEOUT_MS = 7000;     // le richieste ZDO scadono da sole in 5 s
constexpr uint32_t MESSAGE_TIMEOUT_MS = 4000;
constexpr uint8_t STEP_ATTEMPTS = 3;
constexpr uint32_t COMMAND_TIMEOUT_MS = 2500;
constexpr uint32_t PULSE_OFF_MS = 500;
constexpr int SETPOINT_STEP = 30;  // chi va a mezzi gradi arrotonda al massimo di un quarto
// Non tutti confermano i comandi, e non tutti raccontano quando cambiano: si va a leggere.
constexpr uint32_t CONFIRM_READ_MS = 400;
constexpr uint32_t CONFIRM_REPEAT_MS = 700;
constexpr uint32_t READ_TIMEOUT_MS = 600;
constexpr uint32_t POLL_READ_MS = 400;  // i gateway fino alla 0.9.4 aspettano il polling 600 ms
constexpr uint32_t FRESH_MS = 3000;     // appena confermato: il polling risponde a memoria
constexpr uint32_t SILENCE_MS = 5UL * 60UL * 1000UL;          // poi si chiede "ci sei?"
constexpr uint32_t PROBE_INTERVAL_MS = 15000;
constexpr uint32_t OFFLINE_PROBE_MS = 60000;
constexpr uint32_t STRANGER_MS = 10000;
constexpr uint32_t SLEEPY_SILENCE_MS = 25UL * 3600UL * 1000UL;  // i sensori parlano una volta al giorno
constexpr uint32_t QUERY_INTERVAL_MS = 30UL * 60UL * 1000UL;  // Tuya: quanto silenzio e' normale
// A batteria: i cambiamenti li raccontano da soli, e ogni risposta completa costa carica.
constexpr uint32_t SLEEPY_QUERY_INTERVAL_MS = 12UL * 3600UL * 1000UL;
// Sul BOT-R9V la conferma arriva in 1-2 secondi, ma ogni tanto un invio va perso.
constexpr uint32_t PARCEL_FIRST_MS = 4000;
constexpr uint32_t PARCEL_FAST_MS = 8000;   // quanto la rete trattiene un messaggio per chi dorme
constexpr uint32_t PARCEL_SLOW_MS = 60000;
// Chi e' in rete si sveglia ogni pochi secondi: se in mezzo minuto non sente e' lontano o senza
// pile, e insistere vorrebbe dire fargli trovare un messaggio proprio mentre rientra.
constexpr uint8_t PARCEL_FIRST_ATTEMPTS = 3;
constexpr uint8_t PARCEL_FAST_ATTEMPTS = 6;
constexpr uint8_t PARCEL_ALONE_ATTEMPTS = 2;  // poi non tiene piu' fermi quelli dopo di lui
constexpr uint32_t PARCEL_AWAKE_MS = 3000;    // appena parla e' sveglio: si riprova subito
constexpr uint32_t PARCEL_EXPIRES_MS = 15UL * 60UL * 1000UL;
constexpr uint8_t PARCEL_REFUSALS = 3;
constexpr uint32_t QUERY_RETRY_MS = 20000;
// Termostato standard a batteria: ogni quanto rileggere se sta scaldando, quando si fa vivo.
constexpr uint32_t CLIMATE_READ_MS = 10UL * 60UL * 1000UL;
constexpr uint32_t CLIMATE_RETRY_MS = 60000;
constexpr uint8_t CLIMATE_ATTEMPTS = 5;
constexpr uint32_t ASSUMED_MS = 10UL * 60UL * 1000UL;  // poi un ricordo mai confermato non vale piu'
constexpr uint32_t SLEEPY_QUERY_RETRY_MS = 60000;

// Tuya a batteria: quando si puo' parlare. Dopo un rientro in rete raccontano tutto da soli.
constexpr uint32_t RECOUNT_HOLD_MS = 60000;
constexpr uint32_t RECOUNT_HOLD_PAIRING_MS = 20000;
constexpr uint32_t RECOUNT_HOLD_LOOP_MS = 5UL * 60UL * 1000UL;
constexpr uint32_t RECOUNT_SILENCE_MS = 15000;     // e deve anche aver smesso
constexpr uint32_t RECOUNT_DONE_SILENCE_MS = 3000;  // arrivato l'ultimo datapoint
constexpr uint32_t RECOUNT_MAX_MS = 10UL * 60UL * 1000UL;
constexpr uint32_t PAUSE_REPORT_MS = 2000;
constexpr uint32_t PAUSE_RECOUNT_MS = 5000;  // un messaggio con tanti datapoint: ne seguono altri
constexpr uint32_t PAUSE_ECHO_MS = 300;      // ha appena confermato: il prossimo comando puo' andare
constexpr size_t RECOUNT_ITEMS = 5;
constexpr uint32_t RETURNS_WINDOW_MS = 10UL * 60UL * 1000UL;
constexpr uint8_t RETURNS_MAX = 3;
constexpr uint32_t STATUS_REPEAT_MS = 5000;

constexpr uint8_t TOLD_POWER = 1, TOLD_SETPOINT = 2, TOLD_TEMPERATURE = 4, TOLD_HEATING = 8,
                  TOLD_ALL = 15;
constexpr uint8_t QUERY_ATTEMPTS = 5;
constexpr uint8_t QUERY_ATTEMPTS_AWAKE = 10;  // oltre le prime, solo quando si fa vivo
constexpr uint8_t MAX_REVIVALS = 5;
constexpr uint8_t JOIN_WINDOW_S = 60;
constexpr size_t MAX_PENDING = 24;

const uint16_t BIND_SERVER[] = {CL_ONOFF,     CL_LEVEL,     CL_WINDOW,    CL_THERMOSTAT,
                                CL_TEMPERATURE, CL_HUMIDITY, CL_OCCUPANCY, CL_POWER,
                                CL_METERING,  CL_ELECTRICAL};
const uint16_t BIND_CLIENT[] = {CL_ONOFF, CL_LEVEL, CL_SCENES};

bool reached(uint32_t now, uint32_t when) { return static_cast<int32_t>(now - when) >= 0; }

uint8_t toldBy(const Device &device, const std::vector<tuya::Datapoint> &items) {
  if (items.empty()) return 0;
  if (device.tuyaMap == nullptr) return TOLD_ALL;  // sconosciuto: basta che racconti qualcosa
  uint8_t told = 0;
  for (const tuya::Datapoint &item : items) {
    if (item.id == device.tuyaMap->power) told |= TOLD_POWER;
    if (item.id == device.tuyaMap->setpoint) told |= TOLD_SETPOINT;
    if (item.id == device.tuyaMap->temperature) told |= TOLD_TEMPERATURE;
    if (item.id == device.tuyaMap->heating) told |= TOLD_HEATING;
  }
  return told;
}

// Ha raccontato tutto quello che serve? Anche se sta scaldando, per i modelli che lo dicono.
bool toldEverything(const Device &device, uint8_t told) {
  const uint8_t need =
      device.tuyaMap != nullptr && device.tuyaMap->heating == 0 ? TOLD_ALL & ~TOLD_HEATING : TOLD_ALL;
  return (told & need) == need;
}

bool standardThermostat(const Device &device) {
  return device.kind == Kind::Thermostat && device.tuyaEndpoint() == 0;
}

void appendBigEndian(Bytes &out, uint32_t value) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
}

}  // namespace

// ------------------------------------------------------------------- ricerche

Device *Coordinator::device(const Ieee &ieee) {
  for (Device &item : devices_) {
    if (item.ieee == ieee) return &item;
  }
  return nullptr;
}

const Device *Coordinator::find(const Ieee &ieee) const {
  return const_cast<Coordinator *>(this)->device(ieee);
}

Device *Coordinator::deviceByShort(uint16_t shortAddress) {
  for (Device &item : devices_) {
    if (item.shortAddress == shortAddress) return &item;
  }
  return nullptr;
}

Device *Coordinator::deviceByAddress(uint8_t address) {
  if (address == 0) return nullptr;
  for (Device &item : devices_) {
    if (item.address == address) return &item;
  }
  return nullptr;
}

Coordinator::Interview *Coordinator::interview(const Ieee &ieee) {
  for (Interview &item : interviews_) {
    if (item.ieee == ieee) return &item;
  }
  return nullptr;
}

Coordinator::Presence &Coordinator::presence(const Ieee &ieee) {
  for (Presence &item : presence_) {
    if (item.ieee == ieee) return item;
  }
  Presence item;
  item.ieee = ieee;
  presence_.push_back(item);
  return presence_.back();
}

uint8_t Coordinator::nextSequence() { return ++sequence_; }

bool Coordinator::addressBusy(uint8_t address, const Device *except) const {
  if (std::find(busy_.begin(), busy_.end(), address) != busy_.end()) return true;
  for (const Device &item : devices_) {
    if (&item != except && item.address == address) return true;
  }
  return false;
}

uint8_t Coordinator::freeAddress() const {
  for (int address = FIRST_ADDRESS; address <= LAST_ADDRESS; address++) {
    if (!addressBusy(static_cast<uint8_t>(address), nullptr)) return static_cast<uint8_t>(address);
  }
  for (int address = FIRST_ADDRESS - 1; address >= 1; address--) {
    if (!addressBusy(static_cast<uint8_t>(address), nullptr)) return static_cast<uint8_t>(address);
  }
  return 0;
}

const char *Coordinator::stage(const Device &target) const {
  if (target.ready) return "ready";
  const Interview *current = const_cast<Coordinator *>(this)->interview(target.ieee);
  return current != nullptr && !current->failed ? "interview" : "failed";
}

uint16_t Coordinator::pairingLeft() const {
  if (!pairing_ || reached(now_, pairingUntil_)) return 0;
  return static_cast<uint16_t>((pairingUntil_ - now_ + 999) / 1000);
}

// ---------------------------------------------------------------------- avvio

void Coordinator::restore(std::vector<Device> devices, uint32_t now) {
  now_ = now;
  devices_ = std::move(devices);
  uint32_t delay = 500;
  for (Device &item : devices_) {
    item.lastSeen = now;
    // Un sensore a batteria parlera' quando ha qualcosa da dire; gli altri si chiamano
    // subito, uno alla volta per non intasare la rete.
    item.online = item.sleepy() && item.ready;
    presence(item.ieee).nextProbe = now + delay;
    // Chi e' alimentato viene interrogato gia' dalla verifica di presenza.
    presence(item.ieee).nextQuery =
        now + delay + (item.ready && !item.sleepy() ? QUERY_RETRY_MS : 0);
    // Se la corrente e' mancata anche qui, fra poco rientra in rete.
    if (item.delicate()) startRecount(item, RECOUNT_HOLD_MS);
    if (item.state.heating) {
      presence(item.ieee).assumed = true;
      presence(item.ieee).assumedAt = now;
    }
    delay += 300;
  }
  // Chi prima era sconosciuto e ora e' in tabella (firmware aggiornato) si riconosce da solo.
  for (Device &item : devices_) {
    if (!item.ready && item.kind != Kind::Unknown && item.shortAddress != 0xFFFF) resumeInterview(item);
  }
}

void Coordinator::setClock(uint32_t utc, int32_t offset) {
  clockUtc_ = utc;
  clockOffset_ = offset;
  clockAt_ = now_;
}

// -------------------------------------------------------------------- pairing

void Coordinator::pair(uint16_t seconds, const std::vector<uint8_t> &busyAddresses) {
  if (!busyAddresses.empty()) busy_ = busyAddresses;
  if (seconds == 0) {
    pairing_ = false;
    radio_.permitJoin(0);
  } else {
    pairing_ = true;
    pairingUntil_ = now_ + static_cast<uint32_t>(seconds) * 1000UL;
    pairingRenewAt_ = now_;
    pairingNotifyAt_ = now_ + 5000;
  }
  host_.pairingChanged(pairingLeft());
}

void Coordinator::onAnnounce(const Ieee &ieee, uint16_t shortAddress, uint8_t capability) {
  // Lo short address puo' essere passato da un dispositivo a un altro.
  for (Device &item : devices_) {
    if (item.shortAddress == shortAddress && item.ieee != ieee) item.shortAddress = 0xFFFF;
  }
  for (Dismissed &item : dismissed_) {
    if (item.shortAddress == shortAddress && item.ieee != ieee) item.shortAddress = 0xFFFF;
  }
  if (Dismissed *gone = dismissedBy(ieee)) {
    if (!pairing_) {
      gone->shortAddress = shortAddress;
      dismiss(*gone);
      return;
    }
    dismissed_.erase(dismissed_.begin() + (gone - dismissed_.data()));  // lo si sta riabbinando
  }
  Device *known = device(ieee);
  if (known != nullptr) {
    known->shortAddress = shortAddress;
    known->capability = capability;
    known->lastSeen = now_;
    host_.save();
    if (known->ready) {
      // Era solo andato via la corrente: lo stato pero' puo' essere cambiato.
      setOnline(*known, true);
      if (!known->delicate()) {
        refresh(*known);
        return;
      }
      Presence &watch = presence(ieee);
      if (watch.returns == 0 || now_ - watch.returnsFrom > RETURNS_WINDOW_MS) {
        watch.returns = 0;
        watch.returnsFrom = now_;
      }
      // Lo stesso rientro viene annunciato anche due o tre volte.
      if ((watch.returns == 0 || now_ - watch.returnedAt > 10000) && watch.returns < 255) watch.returns++;
      watch.returnedAt = now_;
      const bool looping = watch.returns > RETURNS_MAX;
      host_.trace(ieeeText(ieee) + (looping ? " si riavvia di continuo: non gli si parla per un po'"
                                            : " rientrato in rete: si aspetta che racconti il suo stato"));
      startRecount(*known, looping ? RECOUNT_HOLD_LOOP_MS : RECOUNT_HOLD_MS);
    } else {
      startInterview(*known);
    }
    return;
  }
  if (devices_.size() >= MAX_DEVICES) {
    radio_.leave(shortAddress, ieee);
    return;
  }
  host_.trace(ieeeText(ieee) + " entrato nella rete: lo si riconosce");
  Device fresh;
  fresh.ieee = ieee;
  fresh.shortAddress = shortAddress;
  fresh.capability = capability;
  fresh.online = true;
  fresh.lastSeen = now_;
  devices_.push_back(fresh);
  startInterview(devices_.back());
}

void Coordinator::startInterview(Device &target) {
  interviews_.erase(std::remove_if(interviews_.begin(), interviews_.end(),
                                   [&target](const Interview &item) { return item.ieee == target.ieee; }),
                    interviews_.end());
  target.ready = false;
  target.endpoints.clear();
  target.datapoints.clear();
  presence(target.ieee).revive = false;
  Interview current;
  current.ieee = target.ieee;
  interviews_.push_back(current);
  runStep(interviews_.back(), target);
  host_.deviceChanged(target);
}

// Endpoint e modello si sanno gia': restano solo gli agganci.
void Coordinator::resumeInterview(Device &target) {
  Interview current;
  current.ieee = target.ieee;
  current.step = Step::Setup;
  planSetup(current, target);
  if (current.actions.empty()) {
    finishInterview(target.ieee);
    return;
  }
  interviews_.push_back(current);
  runStep(interviews_.back(), target);
  host_.deviceChanged(target);
}

void Coordinator::runStep(Interview &current, Device &target) {
  current.deadline = now_ + STEP_TIMEOUT_MS;
  current.attempts++;
  switch (current.step) {
    case Step::Endpoints:
      radio_.requestEndpoints(target.shortAddress);
      break;
    case Step::Descriptors:
      radio_.requestDescriptor(target.shortAddress, current.endpointIds[current.index]);
      break;
    case Step::Identity: {
      uint8_t endpoint = current.endpointIds.empty() ? 1 : current.endpointIds[0];
      for (const Endpoint &item : target.endpoints) {
        if (item.hasIn(CL_BASIC)) {
          endpoint = item.id;
          break;
        }
      }
      current.sequence = nextSequence();
      radio_.send(target.shortAddress, endpoint, CL_BASIC,
                  readAttributes(current.sequence, {0x0004, 0x0005}));
      break;
    }
    case Step::Setup: {
      SetupAction &action = current.actions.front();
      if (action.type == SetupAction::Type::Bind) {
        radio_.bind(target.shortAddress, target.ieee, action.endpoint, action.cluster);
      } else {
        current.sequence = nextSequence();
        action.data[1] = current.sequence;
        current.deadline = now_ + MESSAGE_TIMEOUT_MS;
        radio_.send(target.shortAddress, action.endpoint, action.cluster, action.data);
      }
      break;
    }
  }
}

// Passo concluso (o fallito): ritenta, passa al successivo o chiude.
void Coordinator::advance(Interview &current, Device &target, bool ok) {
  // Un Tuya si riconosce solo dal nome del produttore: senza quello non si va avanti.
  const bool optional = current.step == Step::Setup ||
                        (current.step == Step::Identity && target.tuyaEndpoint() == 0);
  if (!ok) {
    // Binding e report rifiutati non impediscono di usare il dispositivo: un tentativo in
    // piu' e si va avanti. Senza endpoint e descrittori invece non si sa cos'e'.
    const uint8_t limit = optional ? 2 : STEP_ATTEMPTS;
    if (current.attempts < limit) {
      runStep(current, target);
      return;
    }
    if (!optional) {
      current.failed = true;
      host_.deviceChanged(target);
      return;
    }
  }

  current.attempts = 0;
  switch (current.step) {
    case Step::Endpoints:
      current.index = 0;
      current.step = Step::Descriptors;
      break;
    case Step::Descriptors:
      if (++current.index >= current.endpointIds.size()) current.step = Step::Identity;
      break;
    case Step::Identity:
      classify(target);
      planSetup(current, target);
      current.step = Step::Setup;
      break;
    case Step::Setup:
      current.actions.pop_front();
      break;
  }
  if (current.step == Step::Setup && current.actions.empty()) {
    finishInterview(target.ieee);
    return;
  }
  runStep(current, target);
}

void Coordinator::planSetup(Interview &current, const Device &target) {
  current.actions.clear();
  auto add = [&current](SetupAction::Type type, uint8_t endpoint, uint16_t cluster, Bytes data = {}) {
    SetupAction action;
    action.type = type;
    action.endpoint = endpoint;
    action.cluster = cluster;
    action.data = std::move(data);
    current.actions.push_back(std::move(action));
  };

  // Lettura che fa l'hub Tuya all'aggancio: molti modelli senza non raccontano niente, e alcune
  // prese (TS011F) restano a meta' della configurazione. Una volta sola per dispositivo.
  bool greeted = false;
  const bool tuyaMade = target.manufacturer.compare(0, 3, "_TZ") == 0;
  for (const Endpoint &item : target.endpoints) {
    if (item.id == 242) continue;
    if (item.hasIn(tuya::CLUSTER) || (tuyaMade && !greeted && item.hasIn(CL_BASIC))) {
      greeted = true;
      add(SetupAction::Type::Message, item.id, CL_BASIC,
          readAttributes(0, {0x0004, 0x0000, 0x0001, 0x0005, 0x0007, 0xFFFE}));
    }
    if (item.hasIn(CL_IAS_ZONE)) {
      // Il sensore deve sapere a chi mandare gli allarmi, poi si aspetta la conferma.
      const Ieee local = radio_.localAddress();
      uint64_t address = 0;
      for (size_t i = 0; i < 8; i++) address |= static_cast<uint64_t>(local[i]) << (8 * i);
      add(SetupAction::Type::Message, item.id, CL_IAS_ZONE,
          writeAttributes(0, {{0x0010, T_IEEE, address}}));
      add(SetupAction::Type::Message, item.id, CL_IAS_ZONE, clusterCommand(0, 0x00, {0x00, 0x00}));
    }
    for (uint16_t cluster : BIND_SERVER) {
      if (!item.hasIn(cluster)) continue;
      add(SetupAction::Type::Bind, item.id, cluster);
      const std::vector<Reporting> reports = reportsFor(cluster);
      if (!reports.empty()) {
        add(SetupAction::Type::Message, item.id, cluster, configureReporting(0, reports));
      }
      const std::vector<Reporting> extra = extraReportsFor(cluster);
      if (!extra.empty()) {
        add(SetupAction::Type::Message, item.id, cluster, configureReporting(0, extra));
      }
    }
    for (uint16_t cluster : BIND_CLIENT) {
      if (item.hasOut(cluster)) add(SetupAction::Type::Bind, item.id, cluster);
    }
  }
}

void Coordinator::finishInterview(const Ieee &ieee) {
  interviews_.erase(std::remove_if(interviews_.begin(), interviews_.end(),
                                   [&ieee](const Interview &item) { return item.ieee == ieee; }),
                    interviews_.end());
  Device *target = device(ieee);
  if (target == nullptr) return;
  target->ready = target->kind != Kind::Unknown;
  if (target->ready) {
    if (target->address == 0) target->address = freeAddress();
    if (target->name.empty()) target->name = defaultName(*target);
    target->online = true;
    presence(ieee).revivals = 0;
  }
  host_.trace(ieeeText(ieee) + " " + target->manufacturer + " " + target->model + ": " +
              kindName(target->kind) +
              (target->ready ? ", indirizzo " + std::to_string(target->address) : "") +
              (target->sleepy() ? ", dorme" : ", sempre in ascolto"));
  host_.save();
  host_.deviceChanged(*target);
  if (target->ready) {
    // Quello che ha raccontato mentre lo si riconosceva vale gia'.
    const std::vector<tuya::Datapoint> heard = target->datapoints;
    applyDatapoints(*target, heard);
    host_.sendFrame(pollFrame(*target));
    if (target->delicate()) {
      startRecount(*target, RECOUNT_HOLD_PAIRING_MS);
      presence(ieee).told = toldBy(*target, heard);
    } else {
      refresh(*target);
    }
  } else if (target->delicate()) {
    startRecount(*target, RECOUNT_HOLD_PAIRING_MS);
  } else if (target->tuyaEndpoint() != 0) {
    queryDatapoints(*target);  // almeno si vede che cosa racconta
  }
}

void Coordinator::onEndpoints(uint16_t shortAddress, bool ok, const std::vector<uint8_t> &endpoints) {
  Device *target = deviceByShort(shortAddress);
  if (target == nullptr) return;
  Interview *current = interview(target->ieee);
  if (current == nullptr || current->failed || current->step != Step::Endpoints) return;
  if (ok) current->endpointIds = endpoints;
  advance(*current, *target, ok && !endpoints.empty());
}

void Coordinator::onDescriptor(uint16_t shortAddress, bool ok, const Endpoint &endpoint) {
  Device *target = deviceByShort(shortAddress);
  if (target == nullptr) return;
  Interview *current = interview(target->ieee);
  if (current == nullptr || current->failed || current->step != Step::Descriptors) return;
  if (ok) {
    if (endpoint.id != current->endpointIds[current->index]) return;  // risposta in ritardo
    target->endpoints.push_back(endpoint);
  }
  advance(*current, *target, ok);
}

void Coordinator::onBound(uint16_t shortAddress, bool ok) {
  Device *target = deviceByShort(shortAddress);
  if (target == nullptr) return;
  Interview *current = interview(target->ieee);
  if (current == nullptr || current->step != Step::Setup || current->actions.empty()) return;
  if (current->actions.front().type != SetupAction::Type::Bind) return;
  advance(*current, *target, ok);
}

void Coordinator::onLeave(const Ieee &ieee, bool rejoin) {
  if (Dismissed *gone = rejoin ? nullptr : dismissedBy(ieee)) {
    dismissed_.erase(dismissed_.begin() + (gone - dismissed_.data()));
    host_.save();
  }
  Device *target = device(ieee);
  if (target == nullptr || rejoin) return;
  host_.trace(ieeeText(ieee) + " ha lasciato la rete");
  // Se n'e' andato da solo (reset sul dispositivo): lo si tiene in elenco, spento, cosi'
  // rifacendo il pairing ritrova nome, indirizzo e stanza.
  target->shortAddress = 0xFFFF;
  setOnline(*target, false);
  host_.save();
}

// Un dispositivo che rientra in rete puo' cambiare indirizzo, e lo annuncia una volta sola: se
// quell'annuncio si perde lo si chiamerebbe per sempre a quello vecchio, scartando cio' che dice.
void Coordinator::relocate(Device &target, uint16_t shortAddress) {
  for (Device &item : devices_) {
    if (item.shortAddress == shortAddress) item.shortAddress = 0xFFFF;
  }
  target.shortAddress = shortAddress;
  presence(target.ieee).nextProbe = now_;
  host_.trace(ieeeText(target.ieee) + " ha cambiato indirizzo di rete: ritrovato");
  host_.save();
}

void Coordinator::onLocated(const Ieee &ieee, uint16_t shortAddress) {
  Device *target = device(ieee);
  if (target == nullptr || shortAddress >= 0xFFF8) return;
  if (target->shortAddress != shortAddress) relocate(*target, shortAddress);
  else if (!target->online) host_.trace(ieeeText(ieee) + " e' nella rete ma non risponde alle letture");
}

Device *Coordinator::recognize(uint16_t shortAddress) {
  Ieee ieee;
  if (shortAddress >= 0xFFF8 || !radio_.ownerOf(shortAddress, ieee)) return nullptr;
  if (Device *known = device(ieee)) {
    relocate(*known, shortAddress);
    return known;
  }
  if (Dismissed *gone = dismissedBy(ieee)) {
    gone->shortAddress = shortAddress;
    dismiss(*gone);
  } else if (pairing_ && (strangerAt_ == 0 || now_ - strangerAt_ >= STRANGER_MS)) {
    strangerAt_ = now_ | 1;
    host_.trace(ieeeText(ieee) + " e' gia' nella rete ma non in elenco: gli si chiede chi e'");
    radio_.introduce(shortAddress);
  }
  return nullptr;
}

// -------------------------------------------------------- messaggi in arrivo

void Coordinator::onMessage(uint16_t shortAddress, uint8_t endpoint, uint16_t cluster,
                            const uint8_t *data, size_t length, uint8_t lqi) {
  Device *target = deviceByShort(shortAddress);
  if (target == nullptr) {
    // Uno tolto che parla ancora: adesso e' sveglio e l'ordine di uscire lo sente.
    for (Dismissed &item : dismissed_) {
      if (item.shortAddress != shortAddress || shortAddress == 0xFFFF) continue;
      dismiss(item);
      return;
    }
    target = recognize(shortAddress);
    if (target == nullptr) return;
  }
  Header header;
  if (!parseHeader(data, length, header)) return;
  const uint8_t *payload = data + header.length;
  const size_t size = length - header.length;

  target->lastSeen = now_;
  target->lqi = lqi;
  presence(target->ieee).missed = 0;
  if (!target->online && target->ready) setOnline(*target, true);

  // Se c'e' un comando che non ha ancora sentito, adesso e' sveglio.
  if (target->delicate()) pause(target->ieee, PAUSE_ECHO_MS);
  for (Parcel &item : parcels_) {
    if (item.ieee == target->ieee && item.attempts > 0 && now_ - item.sentAt >= PARCEL_AWAKE_MS) {
      item.nextAt = now_ + 200;
    }
  }

  // Il riconoscimento era fallito perche' dormiva: ora e' sveglio, si riprende da capo.
  const Interview *stuck = interview(target->ieee);
  if (stuck != nullptr && stuck->failed && presence(target->ieee).revivals < MAX_REVIVALS) {
    if (cluster == tuya::CLUSTER) {
      presence(target->ieee).revive = true;  // appena ha finito di raccontare
    } else {
      presence(target->ieee).revivals++;
      startInterview(*target);
    }
  }

  const bool isResponse = !header.clusterSpecific &&
                          (header.command == CMD_READ_RESPONSE || header.command == CMD_WRITE_RESPONSE ||
                           header.command == CMD_CONFIGURE_REPORTING_RESPONSE ||
                           header.command == CMD_DEFAULT_RESPONSE);
  if (!isResponse && !header.disableDefaultResponse) {
    radio_.send(shortAddress, endpoint, cluster, defaultResponse(header, 0x00));
  }

  // Registrazione dei sensori IAS: la chiedono loro, qualunque sia la fase.
  if (header.clusterSpecific && header.fromServer && cluster == CL_IAS_ZONE && header.command == 0x01) {
    radio_.send(shortAddress, endpoint, cluster, clusterCommand(nextSequence(), 0x00, {0x00, 0x00}));
    return;
  }

  const Ieee ieee = target->ieee;
  if (header.clusterSpecific && cluster == tuya::CLUSTER) {
    onTuya(*target, endpoint, header, payload, size);
    return;
  }
  if (header.clusterSpecific) {
    if (target->ready) {
      apply(*target, applyCommand(*target, endpoint, cluster, header, payload, size, now_));
    }
    return;
  }

  switch (header.command) {
    case CMD_REPORT:
    case CMD_READ_RESPONSE: {
      const std::vector<Attribute> attributes = header.command == CMD_REPORT
                                                    ? parseReport(payload, size)
                                                    : parseReadResponse(payload, size);
      const bool heating = target->state.heating;
      const Change change = applyAttributes(*target, endpoint, cluster, attributes);
      if (header.command == CMD_READ_RESPONSE) {
        presence(ieee).reads = true;
        if (cluster == CL_ONOFF || cluster == CL_LEVEL || cluster == CL_THERMOSTAT) {
          presence(ieee).known = true;
          presence(ieee).knownAt = now_;
        }
      }
      if (cluster == CL_THERMOSTAT && std::any_of(attributes.begin(), attributes.end(), [](const Attribute &item) {
            return item.numeric && (item.id == 0x0008 || item.id == 0x0029);
          })) {
        heardClimate(*target, heating);
      }
      Interview *current = interview(ieee);
      const bool reading = current != nullptr && !current->failed &&
                           (current->step == Step::Identity ||
                            (current->step == Step::Setup && !current->actions.empty() &&
                             current->actions.front().type == SetupAction::Type::Message));
      if (reading && cluster == CL_BASIC && header.sequence == current->sequence) {
        advance(*current, *target, true);
        return;
      }
      if (target->ready) apply(*target, change);
      confirmByState(ieee, endpoint, cluster);
      if (header.command == CMD_READ_RESPONSE) onReadAnswered(ieee, header.sequence);
      // Standard a batteria: adesso e' sveglio, e se sta scaldando non tutti lo raccontano.
      Presence &watch = presence(ieee);
      if (target->ready && target->sleepy() && standardThermostat(*target) &&
          header.command == CMD_REPORT && (!watch.known || now_ - watch.knownAt >= CLIMATE_READ_MS) &&
          (watch.askedAt == 0 || now_ - watch.askedAt >= CLIMATE_RETRY_MS) && !waitingFor(ieee)) {
        watch.askedAt = now_;
        readState(*target, false);
      }
      break;
    }
    case CMD_DEFAULT_RESPONSE:
      if (size >= 2) onSequenceResult(ieee, header.sequence, payload[1]);
      break;
    case CMD_WRITE_RESPONSE:
    case CMD_CONFIGURE_REPORTING_RESPONSE:
      onSequenceResult(ieee, header.sequence, size >= 1 ? payload[0] : 0);
      break;
    default:
      break;
  }
}

void Coordinator::onSequenceResult(const Ieee &ieee, uint8_t sequence, uint8_t status) {
  Interview *current = interview(ieee);
  if (current != nullptr && !current->failed && current->sequence == sequence &&
      (current->step == Step::Identity ||
       (current->step == Step::Setup && !current->actions.empty() &&
        current->actions.front().type == SetupAction::Type::Message))) {
    Device *target = device(ieee);
    if (target != nullptr) {
      // Una risposta c'e' stata: se e' un rifiuto ripetere non serve.
      current->attempts = STEP_ATTEMPTS;
      advance(*current, *target, status == 0);
    }
    return;
  }
  for (size_t i = 0; i < pending_.size(); i++) {
    Pending &item = pending_[i];
    if (item.ieee != ieee) continue;
    auto found = std::find_if(item.waits.begin(), item.waits.end(), [sequence](const Wait &wait) {
      return wait.datapoint.id == 0 && wait.sequence == sequence;
    });
    if (found == item.waits.end()) continue;
    if (status != 0) {
      settle(i, false, "il dispositivo ha rifiutato il comando");
      return;
    }
    item.waits.erase(found);
    if (item.waits.empty()) settle(i, true, "");
    return;
  }
  for (size_t i = 0; i < parcels_.size(); i++) {
    const Parcel &item = parcels_[i];
    if (item.ieee != ieee || item.attempts == 0 || item.wait.datapoint.id != 0 ||
        item.wait.sequence != sequence) {
      continue;
    }
    if (status == 0) parcels_.erase(parcels_.begin() + static_cast<long>(i));
    else giveUp(i, "ha rifiutato il comando");
    return;
  }
  onReadAnswered(ieee, sequence);  // una lettura rifiutata e' comunque una risposta
}

// ------------------------------------------------------------ lo stato vero

bool Coordinator::readState(const Device &target, bool reply, const std::vector<uint8_t> *endpoints) {
  if (target.shortAddress == 0xFFFF) return false;
  Reading item;
  item.ieee = target.ieee;
  item.reply = reply;
  item.deadline = now_ + (reply ? POLL_READ_MS : READ_TIMEOUT_MS);
  for (const uint8_t id : endpoints != nullptr ? *endpoints : target.channels) {
    const Endpoint *endpoint = target.endpoint(id);
    if (endpoint == nullptr) continue;
    for (uint16_t cluster : {CL_ONOFF, CL_LEVEL, CL_WINDOW, CL_THERMOSTAT}) {
      if (!endpoint->hasIn(cluster)) continue;
      // Il livello di una presa o di una luce che si accende soltanto non interessa.
      if (cluster == CL_LEVEL && target.kind != Kind::Dimmer) continue;
      if (cluster == CL_WINDOW ? target.kind != Kind::Shutter
                               : (cluster == CL_THERMOSTAT) != (target.kind == Kind::Thermostat)) {
        continue;
      }
      const uint8_t sequence = nextSequence();
      item.waits.push_back(sequence);
      radio_.send(target.shortAddress, id, cluster, readAttributes(sequence, stateAttributes(cluster)));
    }
  }
  if (item.waits.empty()) return false;
  readings_.push_back(item);
  return true;
}

// Al polling si va a chiedere a chi e' sempre in ascolto e finora ha risposto. I Tuya raccontano
// da soli ogni cambiamento; della tapparella nel polling non c'e' niente da leggere.
bool Coordinator::mayRead(const Device &target) {
  if (!target.ready || target.sleepy()) return false;
  if (target.kind != Kind::Light && target.kind != Kind::Dimmer && !standardThermostat(target)) return false;
  const Presence &watch = presence(target.ieee);
  return watch.reads && watch.missed == 0;
}

// Ha ancora un comando da sentire: letto adesso racconterebbe il valore di prima.
bool Coordinator::waitingFor(const Ieee &ieee) const {
  return std::any_of(parcels_.begin(), parcels_.end(), [&ieee](const Parcel &item) { return item.ieee == ieee; });
}

bool Coordinator::answering(const Ieee &ieee) const {
  return std::any_of(readings_.begin(), readings_.end(),
                     [&ieee](const Reading &item) { return item.reply && item.ieee == ieee; });
}

void Coordinator::onReadAnswered(const Ieee &ieee, uint8_t sequence) {
  for (size_t i = 0; i < readings_.size(); i++) {
    Reading &item = readings_[i];
    if (item.ieee != ieee) continue;
    auto found = std::find(item.waits.begin(), item.waits.end(), sequence);
    if (found == item.waits.end()) continue;
    item.waits.erase(found);
    if (item.waits.empty()) finishReading(i, true);
    return;
  }
}

void Coordinator::finishReading(size_t index, bool ok) {
  const Reading item = readings_[index];
  readings_.erase(readings_.begin() + static_cast<long>(index));
  Device *target = device(item.ieee);
  if (target == nullptr) return;
  Presence &watch = presence(item.ieee);
  if (ok) {
    watch.fresh = true;
    watch.freshAt = now_;
  } else if (item.reply) {
    watch.doubt = true;  // si risponde a memoria, ma si va subito a vedere se c'e' ancora
    watch.nextProbe = now_;
  }
  if (item.reply) host_.sendFrame(pollFrame(*target));
}

// Il dispositivo ha detto com'e' adesso: se e' quello che si era chiesto il comando e' eseguito,
// con o senza la sua conferma.
void Coordinator::confirmByState(const Ieee &ieee, uint8_t endpoint, uint16_t cluster) {
  const Device *target = device(ieee);
  if (target == nullptr) return;
  const State &state = target->state;
  for (size_t i = 0; i < pending_.size();) {
    Pending &item = pending_[i];
    const bool about = item.ieee == ieee &&
                       std::find(item.endpoints.begin(), item.endpoints.end(), endpoint) != item.endpoints.end() &&
                       ((item.outputs != 0 && (cluster == CL_ONOFF || cluster == CL_LEVEL)) ||
                        (item.climate && cluster == CL_THERMOSTAT) || (item.shutter && cluster == CL_WINDOW));
    if (!about) {
      i++;
      continue;
    }
    bool done = ((state.outputs ^ item.after.outputs) & item.outputs) == 0;
    if (item.level) done = done && levelFromRaw(state.rawLevel) == levelFromRaw(item.after.rawLevel);
    if (item.climate) {
      done = state.systemMode == item.after.systemMode &&
             (state.systemMode == 0 || (std::abs(state.heatSetpoint - item.after.heatSetpoint) < SETPOINT_STEP &&
                                        std::abs(state.coolSetpoint - item.after.coolSetpoint) < SETPOINT_STEP));
    }
    // Una tapparella si sta muovendo se non e' piu' dov'era.
    if (item.shutter) done = state.position >= 0 && item.position >= 0 && state.position != item.position;
    if (!done) {
      item.different = item.different || !item.shutter;
      i++;
      continue;
    }
    item.echoed = true;
    settle(i, true, "");
  }
}

// Ha detto se sta scaldando: non e' piu' un ricordo, e da qui in poi lo si tiene da parte.
void Coordinator::heardClimate(Device &target, bool before) {
  presence(target.ieee).assumed = false;
  if (target.ready && target.sleepy() && target.state.heating != before) host_.save();
}

Coordinator::Wait Coordinator::waitFor(const Device &target, const ZclMessage &message,
                                       uint8_t sequence) const {
  Wait wait;
  wait.sequence = sequence;
  wait.datapoint = message.datapoint;
  // Un termostato puo' arrotondare il setpoint al suo passo: fino a mezzo grado va bene.
  if (message.datapoint.type == tuya::T_VALUE && target.tuyaMap != nullptr) {
    wait.tolerance = target.tuyaMap->setpointScale / 2;
  }
  return wait;
}

void Coordinator::dropParcels(const Device &target) {
  const uint8_t season = target.tuyaMap != nullptr ? target.tuyaMap->season : 0;
  parcels_.erase(std::remove_if(parcels_.begin(), parcels_.end(),
                                [&](const Parcel &item) {
                                  return item.ieee == target.ieee &&
                                         (season == 0 || item.message.datapoint.id != season);
                                }),
                 parcels_.end());
}

// ------------------------------------------------- quando parlare a chi e' delicato

void Coordinator::startRecount(Device &target, uint32_t hold) {
  Presence &watch = presence(target.ieee);
  watch.recounting = true;
  watch.recountDone = false;
  watch.recountFrom = now_;
  watch.recountHold = hold;
  watch.told = 0;
  watch.queries = 0;
  watch.nextQuery = now_;  // alla fine, se manca qualcosa
  for (Parcel &item : parcels_) {
    if (item.ieee != target.ieee) continue;
    item.attempts = item.refusals = item.refusedAt = 0;
    item.nextAt = now_;
  }
}

void Coordinator::pause(const Ieee &ieee, uint32_t ms) {
  Presence &watch = presence(ieee);
  const uint32_t passed = now_ - watch.pauseFrom;
  const uint32_t left = passed < watch.pauseFor ? watch.pauseFor - passed : 0;
  watch.pauseFrom = now_;
  watch.pauseFor = std::max(left, ms);
}

bool Coordinator::mayDisturb(const Device &target) {
  if (!target.delicate()) return true;
  Presence &watch = presence(target.ieee);
  if (watch.recounting) {
    const uint32_t silence = now_ - target.lastSeen;
    const uint32_t passed = now_ - watch.recountFrom;
    const bool done = watch.recountDone && watch.recountHold < RECOUNT_HOLD_LOOP_MS;
    if (!(done && silence >= RECOUNT_DONE_SILENCE_MS) &&
        !(passed >= watch.recountHold && silence >= RECOUNT_SILENCE_MS) && passed < RECOUNT_MAX_MS) {
      return false;
    }
    watch.recounting = false;
  }
  return now_ - watch.pauseFrom >= watch.pauseFor;
}

void Coordinator::keepSending(const Device &target, const ZclMessage &message) {
  // Un comando nuovo sostituisce quello vecchio sulla stessa grandezza.
  auto subject = [](const ZclMessage &item) {
    return item.write && !item.values.empty() ? item.values[0].id : uint16_t{0};
  };
  parcels_.erase(std::remove_if(parcels_.begin(), parcels_.end(),
                                [&](const Parcel &item) {
                                  return item.ieee == target.ieee && item.message.cluster == message.cluster &&
                                         item.message.datapoint.id == message.datapoint.id &&
                                         subject(item.message) == subject(message);
                                }),
                 parcels_.end());
  Parcel item;
  item.ieee = target.ieee;
  item.message = message;
  item.wait = waitFor(target, message, 0);
  item.createdAt = item.nextAt = now_;
  parcels_.push_back(item);
}

std::vector<tuya::Datapoint> Coordinator::receiveParcels(Device &target,
                                                         const std::vector<tuya::Datapoint> &items) {
  std::vector<tuya::Datapoint> believed;
  for (const tuya::Datapoint &answer : items) {
    bool stale = false;
    for (size_t i = 0; i < parcels_.size(); i++) {
      Parcel &item = parcels_[i];
      if (item.ieee != target.ieee || item.wait.datapoint.id != answer.id || answer.id == 0) continue;
      if (std::abs(answer.value - item.wait.datapoint.value) <= item.wait.tolerance) {
        host_.trace(ieeeText(target.ieee) + " ha confermato " + std::to_string(answer.id) + " dopo " +
                    std::to_string(now_ - item.createdAt) + " ms, invii " + std::to_string(item.attempts));
        parcels_.erase(parcels_.begin() + static_cast<long>(i));
      } else {
        rememberDatapoint(target, answer);
        // Una volta per invio: puo' essere un valore vecchio, partito prima del comando.
        if (item.attempts > item.refusedAt) {
          item.refusedAt = item.attempts;
          item.refusals++;
        }
        stale = item.refusals < PARCEL_REFUSALS;
        if (!stale) giveUp(i, "non ha accettato il valore");
      }
      break;
    }
    if (!stale) believed.push_back(answer);
  }
  return believed;
}

void Coordinator::giveUp(size_t index, const char *reason) {
  const Parcel item = parcels_[index];
  parcels_.erase(parcels_.begin() + static_cast<long>(index));
  Device *target = device(item.ieee);
  if (target == nullptr) return;
  host_.trace(ieeeText(item.ieee) + " " + reason);
  // Il gateway aveva gia' mostrato il valore chiesto: si torna a quello vero.
  if (item.message.datapoint.id == 0) {
    refresh(*target);
    return;
  }
  const std::vector<tuya::Datapoint> last = target->datapoints;
  apply(*target, applyDatapoints(*target, last));
}

void Coordinator::deliverParcels() {
  for (size_t i = 0; i < parcels_.size();) {
    Parcel &item = parcels_[i];
    Device *target = device(item.ieee);
    if (target == nullptr || now_ - item.createdAt >= PARCEL_EXPIRES_MS) {
      // Se da allora non ha mai parlato non c'e' piu': pile scariche o fuori portata.
      const bool silent = target != nullptr && !reached(target->lastSeen, item.createdAt + 1);
      if (target != nullptr) host_.commandLost(target->ieee);
      giveUp(i, "non ha confermato il comando");
      if (silent) setOnline(*target, false);
      continue;
    }
    // Uno alla volta e in ordine: prima acceso, poi il modo, poi il setpoint.
    bool wait = !reached(now_, item.nextAt);
    for (size_t j = 0; j < parcels_.size() && !wait; j++) {
      const Parcel &other = parcels_[j];
      if (j == i || other.ieee != item.ieee) continue;
      wait = (j < i && other.attempts < PARCEL_ALONE_ATTEMPTS) ||
             (other.attempts > 0 && now_ - other.sentAt < PARCEL_AWAKE_MS);
    }
    if (wait || !mayDisturb(*target)) {
      i++;
      continue;
    }
    item.wait.sequence = sendMessage(*target, item.message);
    item.sentAt = now_;
    if (item.attempts < 255) item.attempts++;
    item.nextAt = now_ + (item.attempts <= PARCEL_FIRST_ATTEMPTS  ? PARCEL_FIRST_MS
                          : item.attempts < PARCEL_FAST_ATTEMPTS ? PARCEL_FAST_MS
                                                                 : PARCEL_SLOW_MS);
    i++;
  }
}

void Coordinator::onTuya(Device &target, uint8_t endpoint, const Header &header, const uint8_t *payload,
                         size_t length) {
  if (!header.fromServer || length < 2) return;
  if (tuya::isReport(header.command)) {
    const std::vector<tuya::Datapoint> items = tuya::parse(payload, length);
    if (items.empty()) return;
    host_.trace(ieeeText(target.ieee) + " " + target.manufacturer + ": " + tuya::describe(items));
    const bool summer = target.summer;
    const bool heating = target.state.heating;
    Presence &watch = presence(target.ieee);
    if (target.delicate()) {
      const bool answer = std::any_of(parcels_.begin(), parcels_.end(), [&](const Parcel &item) {
        return item.ieee == target.ieee && item.attempts > 0 && item.wait.datapoint.id == items[0].id;
      });
      pause(target.ieee, items.size() >= RECOUNT_ITEMS ? PAUSE_RECOUNT_MS
                         : answer                      ? PAUSE_ECHO_MS
                                                       : PAUSE_REPORT_MS);
      for (const tuya::Datapoint &item : items) {
        if (target.tuyaMap != nullptr && item.id == target.tuyaMap->recountEnd) watch.recountDone = true;
      }
    }
    const Change change = applyDatapoints(target, receiveParcels(target, items));
    // La risposta arriva in piu' messaggi: se se ne perde uno importante si richiede tutto.
    const uint8_t told = toldBy(target, items);
    watch.told |= told;
    if (target.tuyaMap != nullptr && (told & TOLD_HEATING) != 0) heardClimate(target, heating);
    if (toldEverything(target, watch.told)) {
      watch.queries = 0;
      watch.nextQuery = now_ + (target.sleepy() ? SLEEPY_QUERY_INTERVAL_MS : QUERY_INTERVAL_MS);
    } else if (target.ready && watch.queries >= QUERY_ATTEMPTS && watch.queries < QUERY_ATTEMPTS_AWAKE &&
               now_ - watch.queriedAt >= SLEEPY_QUERY_RETRY_MS) {
      watch.nextQuery = now_;  // non aveva risposto, ma adesso e' sveglio
    }
    if (target.summer != summer) host_.save();
    else if (target.ready && change.state) host_.saveLater();
    if (target.ready) apply(target, change);
    else if (change.info) host_.deviceChanged(target);
    confirmDatapoints(target.ieee, items);
    return;
  }
  if (header.command == tuya::CMD_SYNC_TIME) {
    if (clockUtc_ == 0) return;  // meglio nessuna ora che una sbagliata
    const uint32_t utc = clockUtc_ + (now_ - clockAt_) / 1000;
    Bytes answer = {0x08, 0x00};  // otto byte di dati
    appendBigEndian(answer, utc);
    appendBigEndian(answer, utc + static_cast<uint32_t>(clockOffset_));
    radio_.send(target.shortAddress, endpoint, tuya::CLUSTER,
                clusterCommand(nextSequence(), tuya::CMD_SYNC_TIME, answer));
    return;
  }
  // Il suo microcontrollore si e' appena acceso: c'e' chi non lo annuncia in altro modo.
  if (header.command == tuya::CMD_MCU_VERSION) {
    if (target.delicate() && target.ready && !presence(target.ieee).recounting) {
      startRecount(target, RECOUNT_HOLD_MS);
    }
    return;
  }
  if (header.command == tuya::CMD_GATEWAY_STATUS) {
    // La stessa richiesta arriva spesso due volte: una risposta basta.
    Presence &watch = presence(target.ieee);
    const uint16_t sequence = static_cast<uint16_t>(payload[0] << 8 | payload[1]);
    if (watch.statusAnswered && watch.statusSequence == sequence && now_ - watch.statusAt < STATUS_REPEAT_MS) {
      return;
    }
    watch.statusAnswered = true;
    watch.statusSequence = sequence;
    watch.statusAt = now_;
    // Va ripetuta la sua sequenza, altrimenti continua a chiedere. 1 = collegato.
    radio_.send(target.shortAddress, endpoint, tuya::CLUSTER,
                clusterCommand(nextSequence(), tuya::CMD_GATEWAY_STATUS, {payload[0], payload[1], 0x01}, true));
  }
}

void Coordinator::confirmDatapoints(const Ieee &ieee, const std::vector<tuya::Datapoint> &items) {
  for (size_t i = 0; i < pending_.size();) {
    Pending &item = pending_[i];
    bool finished = false;
    if (item.ieee == ieee) {
      for (const tuya::Datapoint &answer : items) {
        for (size_t j = 0; j < item.waits.size(); j++) {
          const Wait &wait = item.waits[j];
          if (wait.datapoint.id == 0 || wait.datapoint.id != answer.id) continue;
          if (std::abs(answer.value - wait.datapoint.value) > wait.tolerance) {
            item.different = true;
            continue;
          }
          item.waits.erase(item.waits.begin() + static_cast<long>(j));
          item.echoed = true;
          finished = item.waits.empty();
          break;
        }
      }
    }
    if (finished) settle(i, true, "");
    else i++;
  }
}

void Coordinator::apply(Device &target, const Change &change) {
  // Se il gateway sta aspettando il polling lo stato gli arriva intero, a lettura finita.
  if (change.state && !answering(target.ieee)) host_.sendFrame(pollFrame(target));
  if (change.state || change.info) host_.deviceChanged(target);
  if (change.pressed != 0 && target.scenario > 0) {
    // Come l'ingresso di una scheda configurato per attivare uno scenario: frame
    // "broadcast" 0xAA con il numero della lista e l'azione Attiva.
    for (uint8_t i = 0; i < 8; i++) {
      if ((change.pressed & (1 << i)) == 0 || target.scenario + i > 255) continue;
      host_.sendFrame(makeFrame(0xFF, 0xAA, {static_cast<uint8_t>(target.scenario + i), 0x41}));
    }
  }
}

void Coordinator::setOnline(Device &target, bool online) {
  if (target.online == online) return;
  target.online = online;
  if (online) presence(target.ieee).missed = 0;
  host_.deviceChanged(target);
  if (!online || !target.ready) return;
  // Appena ripartiti lo stato in memoria e' vuoto: "spento" sarebbe un'invenzione.
  if (!target.sleepy() && !presence(target.ieee).known &&
      (target.kind == Kind::Light || target.kind == Kind::Dimmer || standardThermostat(target)) &&
      (answering(target.ieee) || readState(target, true))) {
    return;
  }
  host_.sendFrame(pollFrame(target));
}

// ------------------------------------------------------------ comandi da U1

uint8_t Coordinator::sendMessage(const Device &target, const ZclMessage &message) {
  const uint8_t sequence = nextSequence();
  if (message.datapoint.id != 0) {
    host_.trace(ieeeText(target.ieee) + " <- " + std::to_string(message.datapoint.id) + "=" +
                std::to_string(message.datapoint.value));
    radio_.send(target.shortAddress, message.endpoint, message.cluster,
                clusterCommand(sequence, tuya::CMD_DATA_REQUEST,
                               tuya::encode(++tuyaSequence_, message.datapoint), true));
    return sequence;
  }
  radio_.send(target.shortAddress, message.endpoint, message.cluster,
              message.write ? writeAttributes(sequence, message.values)
                            : clusterCommand(sequence, message.command, message.payload));
  return sequence;
}

void Coordinator::onFrame(const Frame &frame) {
  if (frame[0] != 0x49 || frame[FRAME_LEN - 1] != 0x46) return;
  const uint8_t address = frame[1];
  const uint8_t command = frame[2];
  Device *target = deviceByAddress(address);
  if (target == nullptr) {
    host_.sendError(address, command, "nessun dispositivo Zigbee a questo indirizzo");
    return;
  }
  if (!target->online) {
    host_.sendError(address, command, "dispositivo Zigbee non raggiungibile");
    // Magari e' appena tornato: si riprova a sentirlo senza aspettare il giro normale.
    if (!target->sleepy()) presence(target->ieee).nextProbe = now_;
    return;
  }
  if (command == 0x40) {
    if (answering(target->ieee)) return;  // la lettura in corso rispondera' anche a questo
    const bool busy = std::any_of(pending_.begin(), pending_.end(),
                                  [&](const Pending &item) { return item.ieee == target->ieee; });
    const Presence &watch = presence(target->ieee);
    const bool fresh = !busy && watch.fresh && now_ - watch.freshAt < FRESH_MS;
    if (!fresh && mayRead(*target) && readState(*target, true)) return;
    host_.sendFrame(pollFrame(*target));
    return;
  }

  const Plan plan = planCommand(*target, frame);
  if (!plan.ok) {
    host_.sendError(address, command, plan.error);
    return;
  }

  if (pending_.size() >= MAX_PENDING) {
    host_.sendError(address, command, "coordinatore Zigbee occupato");
    return;
  }

  Pending item;
  item.ieee = target->ieee;
  item.frame = frame;
  item.after = plan.after;
  item.summer = plan.summer;
  item.reply = plan.reply;
  item.deadline = now_ + COMMAND_TIMEOUT_MS;
  // Solo i termostati: una tapparella che si muove dieci minuti dopo sarebbe un guaio.
  const bool parcels = target->sleepy() && target->kind == Kind::Thermostat;
  // Spento cancella quello che era ancora in viaggio, altrimenti lo riaccenderebbe.
  if (parcels && command == 0x5A && frame[3] == 0 && frame[4] == 0) dropParcels(*target);
  for (const ZclMessage &message : plan.messages) {
    if (parcels) keepSending(*target, message);
    else item.waits.push_back(waitFor(*target, message, sendMessage(*target, message)));
    if (message.datapoint.id != 0) continue;
    item.endpoints.push_back(message.endpoint);
    if (message.cluster == CL_ONOFF || message.cluster == CL_LEVEL) {
      const uint8_t channel = target->channelOf(message.endpoint);
      if (channel > 0) item.outputs |= static_cast<uint8_t>(1 << (channel - 1));
    }
    item.level = item.level || message.cluster == CL_LEVEL;
    item.climate = item.climate || message.cluster == CL_THERMOSTAT;
    item.shutter = item.shutter || message.cluster == CL_WINDOW;
  }
  item.position = target->state.position;
  item.readAt = now_ + CONFIRM_READ_MS;
  for (const ZclMessage &message : plan.later) {
    delayed_.push_back({target->ieee, message, now_ + PULSE_OFF_MS});
  }
  pending_.push_back(item);
  // Chi dorme risponde quando si sveglia, anche dopo minuti: al gateway si conferma subito
  // e la consegna prosegue per conto suo. Senza messaggi non c'e' da aspettare.
  if (target->sleepy() || item.waits.empty()) settle(pending_.size() - 1, true, "");
}

int Coordinator::rehearse() {
  int count = 0;
  for (const Device &item : devices_) {
    if (!item.ready || !item.delicate() || item.tuyaMap == nullptr) continue;
    for (const tuya::Datapoint &point : item.datapoints) {
      if (point.id != item.tuyaMap->setpoint) continue;
      const bool waiting = std::any_of(parcels_.begin(), parcels_.end(), [&](const Parcel &parcel) {
        return parcel.ieee == item.ieee;
      });
      if (waiting) break;  // c'e' gia' un comando vero in viaggio
      ZclMessage message;
      message.endpoint = item.tuyaEndpoint();
      message.cluster = tuya::CLUSTER;
      message.datapoint = point;
      keepSending(item, message);
      count++;
      break;
    }
  }
  return count;
}

int Coordinator::refreshAll() {
  int count = 0;
  for (const Device &item : devices_) {
    if (!item.ready || item.shortAddress == 0xFFFF) continue;
    if (item.delicate()) presence(item.ieee).nextQuery = now_;  // appena si puo'
    else refresh(item);
    count++;
  }
  return count;
}

void Coordinator::settle(size_t index, bool ok, const std::string &reason) {
  const Pending item = pending_[index];
  pending_.erase(pending_.begin() + static_cast<long>(index));
  Device *target = device(item.ieee);
  if (target == nullptr) return;
  if (!ok) {
    if (item.reply) host_.sendError(item.frame[1], item.frame[2], reason);
    return;
  }
  const Frame before = pollFrame(*target);
  // Inverti: il coordinatore ha mandato l'opposto di quello che ricordava, il prossimo polling guarda.
  Presence &watch = presence(item.ieee);
  watch.fresh = !(item.outputs != 0 && (item.frame[3] == 0x54 || item.frame[3] == 0x55));
  watch.freshAt = now_;
  // Solo cio' che il comando decide: temperatura, potenza e ingressi restano quelli letti.
  // Se il dispositivo ha gia' raccontato com'e' adesso, vale quello che ha detto lui.
  if (!item.echoed) {
    target->state.outputs = item.after.outputs;
    target->state.rawLevel = item.after.rawLevel;
    target->state.systemMode = item.after.systemMode;
    target->state.heatSetpoint = item.after.heatSetpoint;
    target->state.coolSetpoint = item.after.coolSetpoint;
  }
  const bool seasonChanged = target->summer != item.summer;
  target->summer = item.summer;
  if (item.reply) host_.sendFrame(item.frame);  // le schede rispondono ripetendo il comando
  if (seasonChanged) host_.save();
  const Frame after = pollFrame(*target);
  if (after != before) {
    host_.sendFrame(after);
    host_.deviceChanged(*target);
  }
}

bool Coordinator::configure(const Ieee &ieee, const std::string *name, int address, int scenario,
                            std::string &error) {
  Device *target = device(ieee);
  if (target == nullptr) {
    error = "dispositivo non trovato";
    return false;
  }
  if (address >= 0) {
    if (address < 1 || address > 254) {
      error = "indirizzo non valido (1-254)";
      return false;
    }
    if (address != target->address && addressBusy(static_cast<uint8_t>(address), target)) {
      error = "indirizzo gia' usato";
      return false;
    }
    target->address = static_cast<uint8_t>(address);
  }
  if (scenario >= 0) target->scenario = static_cast<uint8_t>(std::min(scenario, 255));
  if (name != nullptr && !name->empty()) target->name = name->substr(0, 48);
  host_.save();
  host_.deviceChanged(*target);
  if (target->ready && target->online) host_.sendFrame(pollFrame(*target));
  return true;
}

Coordinator::Dismissed *Coordinator::dismissedBy(const Ieee &ieee) {
  for (Dismissed &item : dismissed_) {
    if (item.ieee == ieee) return &item;
  }
  return nullptr;
}

void Coordinator::dismiss(Dismissed &item) {
  if (now_ - item.askedAt < DISMISS_RETRY_MS) return;
  item.askedAt = now_;
  host_.trace(ieeeText(item.ieee) + " tolto ma ancora in rete: gli si ripete di uscire");
  radio_.leave(item.shortAddress, item.ieee);
}

void Coordinator::remove(const Ieee &ieee) {
  const Device *target = device(ieee);
  if (target == nullptr) {
    host_.deviceRemoved(ieee);
    return;
  }
  if (pairing_) pair(0, {});
  if (Dismissed *known = dismissedBy(ieee)) dismissed_.erase(dismissed_.begin() + (known - dismissed_.data()));
  if (dismissed_.size() >= MAX_DISMISSED) dismissed_.erase(dismissed_.begin());
  dismissed_.push_back({ieee, target->shortAddress, now_});
  if (target->shortAddress != 0xFFFF) radio_.leave(target->shortAddress, ieee);
  auto same = [&ieee](const auto &item) { return item.ieee == ieee; };
  interviews_.erase(std::remove_if(interviews_.begin(), interviews_.end(), same), interviews_.end());
  pending_.erase(std::remove_if(pending_.begin(), pending_.end(), same), pending_.end());
  delayed_.erase(std::remove_if(delayed_.begin(), delayed_.end(), same), delayed_.end());
  parcels_.erase(std::remove_if(parcels_.begin(), parcels_.end(), same), parcels_.end());
  presence_.erase(std::remove_if(presence_.begin(), presence_.end(), same), presence_.end());
  devices_.erase(std::remove_if(devices_.begin(), devices_.end(), same), devices_.end());
  host_.save();
  host_.deviceRemoved(ieee);
}

bool Coordinator::interviewAgain(const Ieee &ieee, std::string &error) {
  Device *target = device(ieee);
  if (target == nullptr) {
    error = "dispositivo non trovato";
    return false;
  }
  if (target->shortAddress == 0xFFFF) {
    error = "il dispositivo ha lasciato la rete: rifai il pairing";
    return false;
  }
  startInterview(*target);
  return true;
}

// ------------------------------------------------------------------ periodico

void Coordinator::queryDatapoints(const Device &target) {
  Presence &watch = presence(target.ieee);
  if (watch.queries < 255) watch.queries++;
  watch.queriedAt = now_;
  const bool insist = !toldEverything(target, watch.told) && watch.queries < QUERY_ATTEMPTS;
  if (target.sleepy()) watch.nextQuery = now_ + (insist ? SLEEPY_QUERY_RETRY_MS : SLEEPY_QUERY_INTERVAL_MS);
  else watch.nextQuery = now_ + (insist ? QUERY_RETRY_MS : QUERY_INTERVAL_MS);
  if (target.shortAddress == 0xFFFF) return;
  radio_.send(target.shortAddress, target.tuyaEndpoint(), tuya::CLUSTER,
              clusterCommand(nextSequence(), tuya::CMD_DATA_QUERY));
}

void Coordinator::refresh(const Device &target) {
  if (target.tuyaEndpoint() != 0) {
    queryDatapoints(target);
    // Alla richiesta dei datapoint qualche modello non risponde; a questa rispondono tutti.
    if (!target.sleepy()) {
      radio_.send(target.shortAddress, target.tuyaEndpoint(), CL_BASIC,
                  readAttributes(nextSequence(), {0x0001}));
    }
  }
  for (const Endpoint &item : target.endpoints) {
    if (item.id == 242) continue;
    for (uint16_t cluster : item.in) {
      const std::vector<uint16_t> attributes = stateAttributes(cluster);
      if (attributes.empty()) continue;
      radio_.send(target.shortAddress, item.id, cluster, readAttributes(nextSequence(), attributes));
    }
  }
  Presence &watch = presence(target.ieee);
  watch.nextProbe = now_ + PROBE_INTERVAL_MS;
  watch.refreshedAt = now_;
  watch.doubt = false;
}

void Coordinator::tick(uint32_t now) {
  now_ = now;

  if (pairing_) {
    if (reached(now, pairingUntil_)) {
      pairing_ = false;
      radio_.permitJoin(0);
      host_.pairingChanged(0);
    } else {
      // La rete si apre a finestre brevi rinnovate: se il gateway si spegne resta chiusa.
      if (reached(now, pairingRenewAt_)) {
        pairingRenewAt_ = now + (JOIN_WINDOW_S - 10) * 1000UL;
        const uint32_t left = (pairingUntil_ - now + 999) / 1000;
        radio_.permitJoin(static_cast<uint8_t>(std::min<uint32_t>(left, JOIN_WINDOW_S)));
      }
      if (reached(now, pairingNotifyAt_)) {
        pairingNotifyAt_ = now + 5000;
        host_.pairingChanged(pairingLeft());
      }
    }
  }

  for (size_t i = 0; i < interviews_.size(); i++) {
    if (interviews_[i].failed || !reached(now, interviews_[i].deadline)) continue;
    Device *target = device(interviews_[i].ieee);
    const size_t before = interviews_.size();
    if (target != nullptr) advance(interviews_[i], *target, false);
    if (interviews_.size() < before) i--;  // riconoscimento concluso
  }

  for (size_t i = 0; i < readings_.size();) {
    if (reached(now, readings_[i].deadline)) finishReading(i, false);
    else i++;
  }

  for (size_t i = 0; i < pending_.size();) {
    Pending &item = pending_[i];
    if (!reached(now, item.deadline)) {
      if (!item.endpoints.empty() && reached(now, item.readAt)) {
        item.readAt = now + CONFIRM_REPEAT_MS;
        if (const Device *target = device(item.ieee)) readState(*target, false, &item.endpoints);
      }
      i++;
      continue;
    }
    presence(item.ieee).doubt = true;  // verifica subito se c'e' ancora
    presence(item.ieee).nextProbe = now;
    settle(i, false, !item.different     ? "nessuna risposta dal dispositivo Zigbee"
                     : item.outputs != 0 ? "il dispositivo non ha eseguito il comando"
                                         : "il dispositivo non ha accettato il valore");
  }

  deliverParcels();

  for (size_t i = 0; i < delayed_.size();) {
    if (!reached(now, delayed_[i].at)) {
      i++;
      continue;
    }
    const Delayed item = delayed_[i];
    delayed_.erase(delayed_.begin() + static_cast<long>(i));
    Device *target = device(item.ieee);
    if (target == nullptr) continue;
    sendMessage(*target, item.message);
    // L'impulso e' finito: il canale torna spento (se l'esito e' diverso lo dira' il report).
    const uint8_t channel = target->channelOf(item.message.endpoint);
    if (channel > 0) target->state.outputs &= static_cast<uint8_t>(~(1 << (channel - 1)));
    host_.sendFrame(pollFrame(*target));
    host_.deviceChanged(*target);
  }

  for (Device &item : devices_) {
    const Change released = releasePulse(item, now);
    if (released.state) apply(item, released);
    if (presence(item.ieee).revive && now - item.lastSeen >= RECOUNT_DONE_SILENCE_MS) {
      presence(item.ieee).revivals++;
      startInterview(item);
    }
    if (item.tuyaEndpoint() != 0 && interview(item.ieee) == nullptr &&
        reached(now, presence(item.ieee).nextQuery) && mayDisturb(item)) {
      queryDatapoints(item);
    }
    if (!item.ready) continue;

    Presence &watch = presence(item.ieee);
    // Prima del riavvio scaldava, ma da allora non l'ha piu' detto: non lo si puo' piu' affermare.
    if (watch.assumed && now - watch.assumedAt >= ASSUMED_MS) {
      watch.assumed = false;
      item.state.heating = false;
      Change change;
      change.state = true;
      apply(item, change);
    }

    if (item.sleepy()) {
      // Standard a batteria: appena ripartiti gli si chiede com'e', senza aspettare che parli.
      if (standardThermostat(item) && !watch.known && watch.asks < CLIMATE_ATTEMPTS &&
          reached(now, watch.nextProbe) && !waitingFor(item.ieee)) {
        watch.asks++;
        watch.askedAt = now;
        watch.nextProbe = now + CLIMATE_RETRY_MS;
        readState(item, false);
      }
      if (item.online && now - item.lastSeen > SLEEPY_SILENCE_MS) setOnline(item, false);
      continue;
    }
    if (item.shortAddress == 0xFFFF || !reached(now, watch.nextProbe)) continue;
    // Anche chi parla di continuo (una presa col suo consumo) ogni tanto si rilegge tutto: non e'
    // detto che racconti il resto. I Tuya hanno la loro richiesta periodica.
    const uint32_t quietFrom = watch.reads && item.tuyaEndpoint() == 0 ? watch.refreshedAt : item.lastSeen;
    if (item.online && watch.missed == 0 && !watch.doubt && now - quietFrom < SILENCE_MS) {
      watch.nextProbe = quietFrom + SILENCE_MS;
      continue;
    }
    const uint8_t missed = static_cast<uint8_t>(std::min(watch.missed + 1, 200));
    refresh(item);
    Presence &updated = presence(item.ieee);
    updated.missed = missed;
    if (missed > 3) {
      updated.nextProbe = now + OFFLINE_PROBE_MS;
      radio_.locate(item.ieee);  // magari e' rientrato con un altro indirizzo
      setOnline(item, false);
    }
  }
}

}  // namespace zb
