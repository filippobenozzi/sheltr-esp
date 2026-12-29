// Quel poco di Arduino e dell'ESP32 che serve a provare settings.cpp sul computer.
#pragma once

#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

class String {
 public:
  String() = default;
  String(const char *text) : text_(text ? text : "") {}
  String(const std::string &text) : text_(text) {}
  explicit String(char value) : text_(1, value) {}
  explicit String(int value) : text_(std::to_string(value)) {}
  explicit String(unsigned value) : text_(std::to_string(value)) {}
  explicit String(long value) : text_(std::to_string(value)) {}
  explicit String(unsigned long value) : text_(std::to_string(value)) {}
  explicit String(float value, int decimals = 2) {
    char buffer[32];
    snprintf(buffer, sizeof(buffer), "%.*f", decimals, static_cast<double>(value));
    text_ = buffer;
  }

  const char *c_str() const { return text_.c_str(); }
  size_t length() const { return text_.size(); }
  bool reserve(size_t size) { text_.reserve(size); return true; }
  bool concat(const char *other) { text_ += other; return true; }
  bool concat(const char *other, size_t size) { text_.append(other, size); return true; }
  char operator[](size_t at) const { return text_[at]; }
  char charAt(size_t at) const { return at < text_.size() ? text_[at] : 0; }

  String &operator+=(const String &other) { text_ += other.text_; return *this; }
  String &operator+=(const char *other) { text_ += other; return *this; }
  String &operator+=(char other) { text_ += other; return *this; }
  String &operator+=(int other) { text_ += std::to_string(other); return *this; }
  bool operator==(const String &other) const { return text_ == other.text_; }
  bool operator==(const char *other) const { return text_ == other; }
  bool operator!=(const String &other) const { return !(*this == other); }
  bool operator!=(const char *other) const { return !(*this == other); }
  bool operator<(const String &other) const { return text_ < other.text_; }

  int indexOf(char wanted) const { return position(text_.find(wanted)); }
  int indexOf(const char *wanted) const { return position(text_.find(wanted)); }
  int lastIndexOf(char wanted) const { return position(text_.rfind(wanted)); }
  bool startsWith(const char *start) const { return text_.rfind(start, 0) == 0; }
  bool endsWith(const char *end) const {
    const size_t size = strlen(end);
    return text_.size() >= size && text_.compare(text_.size() - size, size, end) == 0;
  }
  String substring(size_t from) const { return from < text_.size() ? String(text_.substr(from)) : String(); }
  String substring(size_t from, size_t to) const { return from < text_.size() && from < to ? String(text_.substr(from, to - from)) : String(); }
  void remove(size_t from) { if (from < text_.size()) text_.erase(from); }
  void remove(size_t from, size_t count) { if (from < text_.size()) text_.erase(from, count); }
  void replace(char from, char to) { for (char &c : text_) if (c == from) c = to; }
  void toLowerCase() { for (char &c : text_) c = static_cast<char>(tolower(c)); }
  void toUpperCase() { for (char &c : text_) c = static_cast<char>(toupper(c)); }
  void trim() {
    while (!text_.empty() && isspace(static_cast<unsigned char>(text_.back()))) text_.pop_back();
    size_t start = 0;
    while (start < text_.size() && isspace(static_cast<unsigned char>(text_[start]))) start++;
    text_.erase(0, start);
  }
  long toInt() const { return atol(text_.c_str()); }
  float toFloat() const { return static_cast<float>(atof(text_.c_str())); }

 private:
  static int position(size_t at) { return at == std::string::npos ? -1 : static_cast<int>(at); }
  std::string text_;
};

class StringSumHelper : public String {
 public:
  using String::String;
};

template <typename T>
String operator+(const String &left, const T &right) { return String(std::string(left.c_str()) + String(right).c_str()); }
inline String operator+(const char *left, const String &right) { return String(left) + right; }

template <typename T, typename L, typename H>
T constrain(T value, L low, H high) {
  return value < static_cast<T>(low) ? static_cast<T>(low) : value > static_cast<T>(high) ? static_cast<T>(high) : value;
}
using std::max;
using std::min;

#define F(text) text
#define PROGMEM
#define log_e(...) do { if (false) printf(__VA_ARGS__); } while (0)
#define log_w(...) do { if (false) printf(__VA_ARGS__); } while (0)
#define log_i(...) do { if (false) printf(__VA_ARGS__); } while (0)

inline uint32_t esp_random() { return static_cast<uint32_t>(rand()) * 2654435761u; }
class Print {
 public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t value) = 0;
  virtual size_t write(const uint8_t *data, size_t size) {
    for (size_t i = 0; i < size; i++) write(data[i]);
    return size;
  }
};

struct FakeEsp {
  static inline int restarts = 0;
  void restart() const { restarts++; }
  uint32_t getFreeHeap() const { return 123456; }
  // Come lo da' il C6: 8 byte, A0:B1:C2 FF:FE D3:E4:F5.
  uint64_t getEfuseMac() const { return 0xF5E4D3FEFFC2B1A0ULL; }
};
static const FakeEsp ESP;
