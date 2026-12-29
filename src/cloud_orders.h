#pragma once

// Le trame che il portale manda in un messaggio (`cmd`): di solito un comando e il polling che
// ne legge l'esito. Si eseguono nell'ordine in cui arrivano e si racconta com'e' andata: le
// risposte, tutte insieme, e per chi non ha eseguito il motivo. Vale allo stesso modo per le
// schede sul bus, i rele' a bordo e i dispositivi Zigbee.
//
// Non dipende da Arduino: si prova sul computer (test/cloud_orders_host_test.cpp).

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace orders {

constexpr size_t FRAME_LEN = 14;
// Quante in un messaggio: di piu' vuol dire che non sono trame nostre.
constexpr size_t MAX_FRAMES = 32;
using Frame = std::array<uint8_t, FRAME_LEN>;

// Le trame dentro un messaggio, binarie oppure in esadecimale (con o senza spazi e a capo).
std::vector<Frame> extract(const uint8_t *data, size_t length);

struct Reply {
  bool ok = false;
  bool answered = false;  // `frame` e' la risposta
  Frame frame{};
  std::string error;
};

// Manda una trama. `again`: se nessuno risponde si puo' riprovare.
using Send = std::function<Reply(const Frame &frame, bool again)>;

struct Refusal {
  uint8_t address;
  uint8_t command;
  bool reachable;  // ha comunque risposto a qualcosa: c'e', ma il comando non e' andato
  std::string error;
};

struct Outcome {
  std::vector<Frame> replies;
  std::vector<Refusal> refusals;  // al massimo uno per indirizzo
};

Outcome run(const std::vector<Frame> &frames, const Send &send);

}  // namespace orders
