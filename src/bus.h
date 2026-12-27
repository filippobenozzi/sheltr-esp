#pragma once

#include <Arduino.h>
#include <HardwareSerial.h>

#include <functional>

#include "board_pins.h"
#include "link_stream.h"
#include "protocol.h"

// Trasporto seriale del protocollo 1.6.
//
// Il bus è half-duplex e condiviso da interfaccia web, MQTT e profili orari:
// ogni transazione (invio + attesa risposta) è protetta da un mutex, esattamente
// come fa il gateway Python su /dev/ttyS0.
class SheltrBus {
 public:
  struct Result {
    bool ok = false;
    bool hasFrame = false;
    // false = l'esito e' definitivo (es. un dispositivo Zigbee ha rifiutato): inutile ripetere.
    bool retryable = true;
    protocol::Frame frame;
    String error;
    String requestHex;
    String responseHex;
  };

  using Validator = std::function<bool(const protocol::Frame &)>;
  // Comando di scenario ricevuto spontaneamente dal bus (0xAA + numero, es. AA01).
  using TriggerHandler = std::function<void(uint16_t)>;
  // Frame ricevuto a bus fermo, cioe' mandato da qualcun altro.
  using FrameHandler = std::function<void(const protocol::Frame &)>;

  void begin(int8_t rxPin, int8_t txPin, int8_t dePin, uint32_t baud, uint32_t timeoutMs);
  void reconfigure(int8_t rxPin, int8_t txPin, int8_t dePin, uint32_t baud, uint32_t timeoutMs);

  // Invia un frame costruito da indirizzo/comando/G-bytes.
  Result send(uint8_t address, uint8_t command, const uint8_t *g, size_t gLen,
              bool waitResponse = true, Validator validator = nullptr);

  // Invia un frame già pronto (usato dal bridge Smart Domo Cerebro, che inoltra i byte verbatim).
  Result sendRaw(const uint8_t *raw, bool waitResponse = true, Validator validator = nullptr);

  // Polling 0x40 di una scheda.
  Result poll(uint8_t address);

  // Ascolta il bus quando è a riposo: riconosce i comandi di scenario `AAnn`
  // inviati spontaneamente dalle pulsantiere (frame protocollo con comando 0xAA
  // oppure testo ASCII "AA01").
  void listen();
  void onTrigger(TriggerHandler handler) { trigger_ = handler; }
  // Scenario attivato da un'altra sorgente (dispositivi Zigbee): stesso percorso.
  void fireTrigger(uint16_t scenario);

  // Frame di altri master: serve a rispondere per conto dei dispositivi Zigbee, che
  // cosi' sul bus si vedono come normali schede.
  void onFrame(FrameHandler handler) { frameHandler_ = handler; }
  void reply(const uint8_t *raw);

  // Collegamento al portale con un DR154 sullo stesso RS485 delle schede (Cerebro Remote):
  // i messaggi del portale si dividono dalle trame delle schede e vanno a `handler`.
  // nullptr = sulla linea ci sono solo le schede. Si puo' chiamare da qualunque task.
  using LinkHandler = void (*)(const uint8_t *data, size_t length);
  void onLink(LinkHandler handler);
  // Manda un messaggio del portale quando la linea e' libera. false = si e' scontrato con
  // un'altra trasmissione e va ripetuto.
  bool sendLink(const char *frame, size_t length);

  uint32_t triggerCount() const { return triggers_; }
  uint16_t lastTrigger() const { return lastTrigger_; }

  uint32_t sentCount() const { return sent_; }
  uint32_t okCount() const { return ok_; }
  uint32_t errorCount() const { return errors_; }
  uint32_t baud() const { return baud_; }
  int8_t rxPin() const { return rxPin_; }
  int8_t txPin() const { return txPin_; }
  int8_t dePin() const { return dePin_; }
  uint32_t timeoutMs() const { return timeoutMs_; }
  const String &lastError() const { return lastError_; }
  // Linea ferma a 0: a riposo sta a 1. Mancano i 12 V al transceiver, o A e B sono scambiati.
  bool stuckLow() const { return stuckLow_; }

 private:
  Result transact(const uint8_t *raw, bool waitResponse, Validator validator);
  // Trasmette e toglie l'eco. false = l'eco e' diversa da quello che si e' mandato.
  bool write(const uint8_t *data, size_t length);
  // Sposta i byte arrivati dalla seriale a chi spettano.
  void pump();
  // Prossimo byte delle schede, -1 se non ce ne sono.
  int read();
  void keepForListen();
  void watchIdleLevel();

  HardwareSerial *serial_ = nullptr;
  volatile LinkHandler link_ = nullptr;
  linkcodec::StreamSplitter splitter_;
  SemaphoreHandle_t mutex_ = nullptr;
  int8_t rxPin_ = -1;
  int8_t txPin_ = -1;
  int8_t dePin_ = -1;
  uint32_t baud_ = 9600;
  uint32_t timeoutMs_ = 1200;
  uint32_t sent_ = 0;
  uint32_t ok_ = 0;
  uint32_t errors_ = 0;
  String lastError_;

  TriggerHandler trigger_ = nullptr;
  FrameHandler frameHandler_ = nullptr;
  uint8_t listenBuffer_[64] = {0};
  size_t listenUsed_ = 0;
  uint32_t listenLastByteAt_ = 0;
  uint32_t lastRxAt_ = 0;
  bool idleLevel_ = true;
  uint32_t idleSince_ = 0;
  volatile bool stuckLow_ = false;
  uint32_t triggers_ = 0;
  uint16_t lastTrigger_ = 0;
};

extern SheltrBus Bus;
