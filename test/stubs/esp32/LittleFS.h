// Un file solo, in memoria: basta a salvare e rileggere la configurazione.
#pragma once

#include <Arduino.h>

class File {
 public:
  File() = default;
  File(std::string *data, bool write) : data_(data) {
    if (write) data->clear();
  }
  explicit operator bool() const { return data_ != nullptr; }
  size_t write(uint8_t byte) { data_->push_back(static_cast<char>(byte)); return 1; }
  size_t write(const uint8_t *bytes, size_t size) { data_->append(reinterpret_cast<const char *>(bytes), size); return size; }
  int read() { return at_ < data_->size() ? static_cast<unsigned char>((*data_)[at_++]) : -1; }
  size_t readBytes(char *out, size_t size) {
    const size_t count = data_->copy(out, size, at_);
    at_ += count;
    return count;
  }
  size_t size() const { return data_->size(); }
  void flush() {}
  void close() {}

 private:
  std::string *data_ = nullptr;
  size_t at_ = 0;
};

struct FakeFs {
  std::string data;
  bool begin(bool, const char *, int, const char *) { return true; }
  bool exists(const char *) const { return !data.empty(); }
  File open(const char *, const char *mode) { return File(&data, mode[0] == 'w'); }
};
inline FakeFs LittleFS;
