#pragma once

// Logica del coordinatore: chi entra nella rete, che cosa sa fare, a quale indirizzo
// AlgoDomo corrisponde, e il passaggio dei comandi in un senso e nell'altro.
//
// Parla con la radio e col gateway (U1) attraverso due interfacce: cosi' sull'host si
// prova l'intero percorso con dispositivi simulati. Va usata da un solo thread.

#include <deque>
#include <string>
#include <vector>

#include "device.h"

namespace zb {

constexpr size_t MAX_DEVICES = 32;     // quante schede accetta il gateway
constexpr size_t MAX_DISMISSED = 32;   // tolti di cui ci si ricorda
constexpr uint8_t FIRST_ADDRESS = 200;  // le schede vere di solito stanno in basso
constexpr uint8_t LAST_ADDRESS = 254;

class Radio {
 public:
  virtual ~Radio() = default;
  virtual void permitJoin(uint8_t seconds) = 0;
  virtual void requestEndpoints(uint16_t shortAddress) = 0;
  virtual void requestDescriptor(uint16_t shortAddress, uint8_t endpoint) = 0;
  virtual void bind(uint16_t shortAddress, const Ieee &device, uint8_t endpoint,
                    uint16_t cluster) = 0;
  virtual void leave(uint16_t shortAddress, const Ieee &device) = 0;
  virtual void send(uint16_t shortAddress, uint8_t endpoint, uint16_t cluster,
                    const zcl::Bytes &data) = 0;
  virtual Ieee localAddress() = 0;
  // Di chi e' un indirizzo di rete, per quello che ne sa lo stack.
  virtual bool ownerOf(uint16_t, Ieee &) { return false; }
  // Chiede alla rete che indirizzo ha adesso un dispositivo: la risposta arriva a onLocated().
  virtual void locate(const Ieee &) {}
  // E' nella rete ma non lo si conosce: gli si chiede com'e' fatto, poi arriva a onAnnounce().
  virtual void introduce(uint16_t) {}
};

class Host {
 public:
  virtual ~Host() = default;
  virtual void sendFrame(const Frame &frame) = 0;
  virtual void sendError(uint8_t address, uint8_t command, const std::string &reason) = 0;
  virtual void deviceChanged(const Device &device) = 0;
  virtual void deviceRemoved(const Ieee &ieee) = 0;
  virtual void pairingChanged(uint16_t secondsLeft) = 0;
  virtual void save() = 0;
  // Sono cambiate le ultime letture di un dispositivo a batteria: si salvano con comodo.
  virtual void saveLater() {}
  // Comando mai confermato: chiamato prima di tornare allo stato vero.
  virtual void commandLost(const Ieee &) {}
  // Una riga per la console: serve a capire dal vivo cosa dicono i dispositivi.
  virtual void trace(const std::string &) {}
};

class Coordinator {
 public:
  Coordinator(Radio &radio, Host &host) : radio_(radio), host_(host) {}

  // Dispositivi salvati, da chiamare quando la rete e' pronta.
  void restore(std::vector<Device> devices, uint32_t now);
  void tick(uint32_t now);

  // --- dalla radio
  void onAnnounce(const Ieee &ieee, uint16_t shortAddress, uint8_t capability);
  void onEndpoints(uint16_t shortAddress, bool ok, const std::vector<uint8_t> &endpoints);
  void onDescriptor(uint16_t shortAddress, bool ok, const Endpoint &endpoint);
  void onBound(uint16_t shortAddress, bool ok);
  void onLeave(const Ieee &ieee, bool rejoin);
  void onLocated(const Ieee &ieee, uint16_t shortAddress);
  void onRefused(const Ieee &ieee) { host_.trace(ieeeText(ieee) + " non ha completato l'ingresso nella rete (chiave)"); }
  void onMessage(uint16_t shortAddress, uint8_t endpoint, uint16_t cluster, const uint8_t *data,
                 size_t length, uint8_t lqi);

  // --- dal gateway
  void onFrame(const Frame &frame);
  // Prova di consegna: riscrive a ogni termostato Tuya a batteria il setpoint che ha gia'.
  // Non cambia niente, ma la conferma dice se e in quanto tempo il comando arriva.
  int rehearse();
  // Richiede lo stato a tutti. Ritorna a quanti: a chi non va disturbato lo si chiede dopo.
  int refreshAll();
  void pair(uint16_t seconds, const std::vector<uint8_t> &busyAddresses);
  void setBusyAddresses(const std::vector<uint8_t> &addresses) { busy_ = addresses; }
  // Ora del gateway: secondi UTC dal 1970 e differenza dell'ora locale.
  void setClock(uint32_t utc, int32_t offset);
  // I campi vuoti/negativi non si toccano.
  bool configure(const Ieee &ieee, const std::string *name, int address, int scenario,
                 std::string &error);
  // Toglie un dispositivo e chiude il pairing, se era aperto: appena mandato via molti si
  // rimettono da soli in cerca di una rete. Uno che non c'e' piu' vale come tolto.
  void remove(const Ieee &ieee);
  bool interviewAgain(const Ieee &ieee, std::string &error);

  // Chi e' stato tolto ma forse non l'ha sentito, perche' dormiva o era spento: appena si fa
  // vivo lo si manda via di nuovo. Rientra solo col pairing aperto.
  struct Dismissed {
    Ieee ieee{};
    uint16_t shortAddress = 0xFFFF;
    uint32_t askedAt = 0;
  };
  const std::vector<Dismissed> &dismissed() const { return dismissed_; }
  void restoreDismissed(std::vector<Dismissed> dismissed) { dismissed_ = std::move(dismissed); }

  const std::vector<Device> &devices() const { return devices_; }
  const Device *find(const Ieee &ieee) const;
  uint16_t pairingLeft() const;
  // Fase del riconoscimento, per l'interfaccia: "ready", "interview", "failed".
  const char *stage(const Device &device) const;

 private:
  enum class Step : uint8_t { Endpoints, Descriptors, Identity, Setup };

  struct SetupAction {
    enum class Type : uint8_t { Bind, Message } type = Type::Bind;
    uint8_t endpoint = 0;
    uint16_t cluster = 0;
    zcl::Bytes data;  // con il numero di sequenza gia' dentro (byte 1)
  };

  struct Interview {
    Ieee ieee{};
    Step step = Step::Endpoints;
    std::vector<uint8_t> endpointIds;
    size_t index = 0;
    uint8_t attempts = 0;
    uint32_t deadline = 0;
    uint8_t sequence = 0;
    std::deque<SetupAction> actions;
    bool failed = false;
  };

  // Conferma attesa: la risposta ZCL a una sequenza oppure, per i Tuya (che alla
  // scrittura non rispondono), il datapoint ripetuto col valore scritto.
  struct Wait {
    uint8_t sequence = 0;
    tuya::Datapoint datapoint;
    int32_t tolerance = 0;
  };

  struct Pending {
    Ieee ieee{};
    Frame frame{};
    std::vector<Wait> waits;
    bool echoed = false;    // il dispositivo ha gia' raccontato il nuovo stato
    bool different = false;  // ha risposto con un valore diverso da quello chiesto
    State after;
    bool summer = false;
    bool reply = true;
    uint32_t deadline = 0;
    // Che cosa deve risultare dal dispositivo perche' il comando valga come eseguito, anche se
    // non manda la conferma: lo dice un suo report o la rilettura.
    uint8_t outputs = 0;     // canali comandati (bit)
    bool level = false;
    bool climate = false;
    bool shutter = false;
    int16_t position = -1;   // tapparella: dov'era
    std::vector<uint8_t> endpoints;
    uint32_t readAt = 0;     // prossima rilettura
  };

  // Lettura in corso dello stato vero. Con `reply` il gateway sta aspettando il polling.
  struct Reading {
    Ieee ieee{};
    std::vector<uint8_t> waits;  // sequenze senza ancora risposta
    uint32_t deadline = 0;
    bool reply = false;
  };

  // Comando per un termostato a batteria: si ripete finche' non lo conferma, perche' chi
  // dorme sente solo quello che arriva nei pochi secondi in cui e' sveglio.
  struct Parcel {
    Ieee ieee{};
    ZclMessage message;
    Wait wait;
    uint32_t createdAt = 0;
    uint32_t sentAt = 0;
    uint32_t nextAt = 0;
    uint8_t attempts = 0;
    uint8_t refusals = 0;   // invii a cui ha risposto con un valore diverso
    uint8_t refusedAt = 0;  // l'ultimo di questi invii
  };

  struct Delayed {
    Ieee ieee{};
    ZclMessage message;
    uint32_t at = 0;
  };

  // Chi non risponde per un po' viene interrogato; dopo tre silenzi e' offline.
  struct Presence {
    Ieee ieee{};
    uint32_t nextProbe = 0;
    uint8_t missed = 0;
    bool doubt = false;      // un comando o una lettura senza risposta: si verifica comunque
    bool reads = false;      // alle letture risponde: il polling puo' chiedere a lui
    bool known = false;      // da quando siamo accesi ha detto lui com'e' il suo stato
    uint32_t knownAt = 0;
    bool fresh = false;        // lo stato in memoria e' stato confermato in freshAt
    uint32_t freshAt = 0;
    uint32_t refreshedAt = 0;  // ultima lettura completa
    uint32_t askedAt = 0;      // termostato standard a batteria: ultima lettura chiesta
    uint8_t asks = 0;
    bool assumed = false;      // "in funzione" e' un ricordo di prima del riavvio
    uint32_t assumedAt = 0;
    uint32_t nextQuery = 0;  // Tuya: prossima richiesta di tutti i datapoint
    uint32_t queriedAt = 0;
    uint8_t queries = 0;     // richieste senza risposta
    uint8_t revivals = 0;    // riconoscimenti ripresi da soli
    bool revive = false;     // da riprendere appena tace

    // Solo per i Tuya a batteria (Device::delicate).
    uint8_t told = 0;            // che cosa ha raccontato dall'ultimo rientro (TOLD_*)
    bool recounting = false;     // appena rientrato: racconta tutto e non va disturbato
    bool recountDone = false;    // e' arrivato l'ultimo datapoint
    uint32_t recountFrom = 0;
    uint32_t recountHold = 0;
    uint32_t pauseFrom = 0;      // dopo ogni suo messaggio si aspetta che abbia finito
    uint32_t pauseFor = 0;
    uint8_t returns = 0;         // rientri ravvicinati: si sta riavviando di continuo
    uint32_t returnsFrom = 0;
    uint32_t returnedAt = 0;
    bool statusAnswered = false;  // ultima richiesta 0x25 a cui si e' risposto
    uint16_t statusSequence = 0;
    uint32_t statusAt = 0;
  };

  Dismissed *dismissedBy(const Ieee &ieee);
  void dismiss(Dismissed &item);
  Device *device(const Ieee &ieee);
  Device *deviceByShort(uint16_t shortAddress);
  Device *recognize(uint16_t shortAddress);
  void relocate(Device &target, uint16_t shortAddress);
  Device *deviceByAddress(uint8_t address);
  Interview *interview(const Ieee &ieee);
  Presence &presence(const Ieee &ieee);
  uint8_t nextSequence();
  uint8_t freeAddress() const;
  bool addressBusy(uint8_t address, const Device *except) const;

  void startInterview(Device &target);
  void runStep(Interview &current, Device &target);
  void advance(Interview &current, Device &target, bool ok);
  void resumeInterview(Device &target);
  void finishInterview(const Ieee &ieee);
  void planSetup(Interview &current, const Device &target);
  void refresh(const Device &target);
  // Legge accensione, livello e termostato. false se non c'e' niente da leggere.
  bool readState(const Device &target, bool reply, const std::vector<uint8_t> *endpoints = nullptr);
  bool mayRead(const Device &target);
  bool answering(const Ieee &ieee) const;
  bool waitingFor(const Ieee &ieee) const;
  void onReadAnswered(const Ieee &ieee, uint8_t sequence);
  void finishReading(size_t index, bool ok);
  void confirmByState(const Ieee &ieee, uint8_t endpoint, uint16_t cluster);
  void heardClimate(Device &target, bool heating);
  void queryDatapoints(const Device &target);
  void onTuya(Device &target, uint8_t endpoint, const zcl::Header &header, const uint8_t *payload,
              size_t length);
  void confirmDatapoints(const Ieee &ieee, const std::vector<tuya::Datapoint> &items);
  Wait waitFor(const Device &target, const ZclMessage &message, uint8_t sequence) const;
  void keepSending(const Device &target, const ZclMessage &message);
  void dropParcels(const Device &target);
  void startRecount(Device &target, uint32_t hold);
  void pause(const Ieee &ieee, uint32_t ms);
  bool mayDisturb(const Device &target);
  // Consegne concluse con questi datapoint; ritorna quelli che si possono credere: un valore
  // vecchio raccontato mentre il comando e' ancora in viaggio non deve tornare in vista.
  std::vector<tuya::Datapoint> receiveParcels(Device &target, const std::vector<tuya::Datapoint> &items);
  void deliverParcels();
  void giveUp(size_t index, const char *reason);
  uint8_t sendMessage(const Device &target, const ZclMessage &message);
  void apply(Device &target, const Change &change);
  void settle(size_t index, bool ok, const std::string &reason);
  void onSequenceResult(const Ieee &ieee, uint8_t sequence, uint8_t status);
  void setOnline(Device &target, bool online);

  Radio &radio_;
  Host &host_;
  std::vector<Device> devices_;
  std::vector<Interview> interviews_;
  std::vector<Pending> pending_;
  std::vector<Reading> readings_;
  std::vector<Delayed> delayed_;
  std::vector<Parcel> parcels_;
  std::vector<Presence> presence_;
  std::vector<Dismissed> dismissed_;
  std::vector<uint8_t> busy_;
  uint32_t now_ = 0;
  uint8_t sequence_ = 0;
  uint16_t tuyaSequence_ = 0;
  uint32_t clockUtc_ = 0;  // 0 = il gateway non sa che ora e'
  int32_t clockOffset_ = 0;
  uint32_t clockAt_ = 0;
  bool pairing_ = false;
  uint32_t pairingUntil_ = 0;
  uint32_t pairingRenewAt_ = 0;
  uint32_t pairingNotifyAt_ = 0;
  uint32_t strangerAt_ = 0;  // ultimo sconosciuto a cui si e' chiesto chi e'
};

}  // namespace zb
