#pragma once

#include <Arduino.h>

#include <vector>

namespace cfg {

struct ProfileEntry {
  String time = "00:00";
  String from = "00:00";
  String to = "23:59";
  String action = "off";
  float setpoint = 21.0f;
  String mode = "winter";
  uint8_t days = 0x7F;
};
struct Profile {
  bool enabled = false;
  std::vector<ProfileEntry> entries;
};
struct Channel {
  uint8_t channel = 1;
  Profile profile;
};
struct Board {
  String id;
  String kind;
  String zigbee;
  String onboard;
  String fixedMode;
  float fixedSetpoint = 0.0f;
  uint8_t address = 0;
  std::vector<Channel> channels;
};
struct Sequence {
  String id;
  String name;
  Profile schedule;
};
struct Config {
  std::vector<Board> boards;
  std::vector<Sequence> sequences;
};
Config &config();
inline String entityId(const String &board, uint8_t channel) {
  return String(board + "-c" + std::to_string(channel));
}

}  // namespace cfg
