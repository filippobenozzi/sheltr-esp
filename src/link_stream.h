#pragma once

// Separa cio' che arriva da una linea RS485 su cui convivono le schede e un DR154.
//
// Sul Cerebro Remote il DR154 si collega allo stesso bus delle schede: dalla seriale
// arrivano mescolati i messaggi del portale (`!S1|...#\n`, vedi link_codec) e i byte delle
// schede (trame binarie, comandi `AAnn`). Vanno divisi prima di leggerli, altrimenti un
// pezzo di base64 potrebbe avviare uno scenario e una risposta potrebbe perdersi.
//
// Non dipende da Arduino: si prova sull'host (test/link_codec_host_test.cpp).

#include <stddef.h>
#include <stdint.h>

#include <string>

namespace linkcodec {

class StreamSplitter {
 public:
  void feed(uint8_t byte, uint32_t nowMs);

  // Byte delle schede, da togliere con erase() man mano che si leggono.
  std::string &bus() { return bus_; }
  // Trame del portale, complete o in arrivo: vanno al Decoder cosi' come sono.
  std::string &link() { return link_; }

  // Un messaggio del portale sta arrivando: la linea non e' libera.
  bool receiving(uint32_t nowMs) const { return inFrame_ && nowMs - lastAt_ < STALE_MS; }

 private:
  // Una trama interrotta (scontro sulla linea) non deve inghiottire quello che segue.
  static constexpr uint32_t STALE_MS = 200;

  void release();

  std::string bus_;
  std::string link_;
  size_t matched_ = 0;  // caratteri del marcatore d'inizio gia' visti
  size_t length_ = 0;
  bool inFrame_ = false;
  bool closed_ = false;  // appena finita una trama: puo' seguire il fine riga
  uint32_t lastAt_ = 0;
};

}  // namespace linkcodec
