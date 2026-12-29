#include "cloud_orders.h"

#include <algorithm>

namespace orders {

namespace {

constexpr uint8_t START = 0x49;
constexpr uint8_t END = 0x46;
constexpr uint8_t POLL = 0x40;

int hexValue(uint8_t c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

std::vector<Frame> scan(const uint8_t *data, size_t length) {
  std::vector<Frame> frames;
  for (size_t i = 0; i + FRAME_LEN <= length && frames.size() < MAX_FRAMES; i++) {
    if (data[i] != START || data[i + FRAME_LEN - 1] != END) continue;
    Frame frame;
    std::copy(data + i, data + i + FRAME_LEN, frame.begin());
    frames.push_back(frame);
    i += FRAME_LEN - 1;
  }
  return frames;
}

}  // namespace

std::vector<Frame> extract(const uint8_t *data, size_t length) {
  std::vector<Frame> frames = scan(data, length);
  if (!frames.empty()) return frames;
  std::vector<uint8_t> bytes;
  int high = -1;
  for (size_t i = 0; i < length && bytes.size() < MAX_FRAMES * FRAME_LEN; i++) {
    const int digit = hexValue(data[i]);
    if (digit < 0) continue;
    if (high < 0) {
      high = digit;
    } else {
      bytes.push_back(static_cast<uint8_t>(high << 4 | digit));
      high = -1;
    }
  }
  return scan(bytes.data(), bytes.size());
}

Outcome run(const std::vector<Frame> &frames, const Send &send) {
  Outcome outcome;
  const auto refusalOf = [&outcome](uint8_t address) {
    return std::find_if(outcome.refusals.begin(), outcome.refusals.end(),
                        [address](const Refusal &item) { return item.address == address; });
  };
  for (const Frame &frame : frames) {
    const uint8_t address = frame[1];
    const uint8_t command = frame[2];
    // Chi non ha risposto al comando si interroga una volta sola: magari si era persa la risposta.
    const bool again = refusalOf(address) == outcome.refusals.end();
    const Reply reply = send(frame, again);
    if (reply.ok) {
      if (reply.answered) outcome.replies.push_back(reply.frame);
      continue;
    }
    const auto known = refusalOf(address);
    if (known == outcome.refusals.end()) {
      outcome.refusals.push_back({address, command, false, reply.error});
    } else if (known->command == POLL && command != POLL) {
      known->command = command;  // conta il comando, non la lettura
      known->error = reply.error;
    }
  }
  for (Refusal &item : outcome.refusals) {
    item.reachable = std::any_of(outcome.replies.begin(), outcome.replies.end(),
                                 [&item](const Frame &reply) { return reply[1] == item.address; });
  }
  return outcome;
}

}  // namespace orders
