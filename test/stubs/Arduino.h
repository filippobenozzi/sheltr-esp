// Quel poco di Arduino che serve a provare schedules.cpp sul computer.
#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <time.h>

class String : public std::string {
 public:
  String() = default;
  String(const char *text) : std::string(text) {}
  String(const std::string &text) : std::string(text) {}
  explicit String(int value) : std::string(std::to_string(value)) {}
  explicit String(size_t value) : std::string(std::to_string(value)) {}
  String(float value, int decimals) {
    char text[24];
    snprintf(text, sizeof(text), "%.*f", decimals, static_cast<double>(value));
    assign(text);
  }
  int indexOf(char wanted) const {
    const size_t at = find(wanted);
    return at == npos ? -1 : static_cast<int>(at);
  }
  String substring(size_t from, size_t to = npos) const {
    return String(substr(from, to == npos ? npos : to - from));
  }
  int toInt() const { return atoi(c_str()); }
};

inline String operator+(const std::string &text, size_t value) { return String(text + std::to_string(value)); }

template <typename T>
T constrain(T value, T low, T high) {
  return value < low ? low : value > high ? high : value;
}

#define F(text) text
#define log_w(...) do { if (false) printf(__VA_ARGS__); } while (0)

uint32_t millis();
time_t fakeTime(time_t *out);
#define time fakeTime  // l'ora la decide la prova
