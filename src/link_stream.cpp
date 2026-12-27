#include "link_stream.h"

#include <string.h>

#include "link_codec.h"

namespace linkcodec {

void StreamSplitter::release() {
  bus_.append(FRAME_PREFIX, matched_);
  matched_ = 0;
}

void StreamSplitter::feed(uint8_t byte, uint32_t nowMs) {
  if (nowMs - lastAt_ >= STALE_MS) {
    release();
    inFrame_ = false;
    closed_ = false;
  }
  lastAt_ = nowMs;
  const char symbol = static_cast<char>(byte);

  if (closed_) {
    closed_ = false;
    if (symbol == '\n' || symbol == '\r') return;
  }

  if (inFrame_) {
    if (byte >= 0x20 && byte < 0x7F && ++length_ <= MAX_FRAME_CHARS) {
      link_ += symbol;
      if (symbol == FRAME_SUFFIX) {
        inFrame_ = false;
        closed_ = true;
      }
      return;
    }
    // Un byte che nel testo non puo' esserci: la trama si e' interrotta ed e' gia'
    // cominciata quella di una scheda, la cui 'I' iniziale sembrava ancora testo.
    inFrame_ = false;
    if (!link_.empty() && link_.back() == BOARD_FRAME_FIRST_BYTE) {
      link_.pop_back();
      bus_ += BOARD_FRAME_FIRST_BYTE;
    }
    bus_ += symbol;
    return;
  }

  if (symbol == FRAME_PREFIX[matched_]) {
    if (++matched_ < strlen(FRAME_PREFIX)) return;
    link_ += FRAME_PREFIX;
    length_ = matched_;
    matched_ = 0;
    inFrame_ = true;
    return;
  }
  if (matched_ > 0) {
    release();
    if (symbol == FRAME_PREFIX[0]) {
      matched_ = 1;
      return;
    }
  }
  bus_ += symbol;
}

}  // namespace linkcodec
