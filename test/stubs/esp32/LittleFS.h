// I file stanno in memoria: basta a salvare, mettere da parte e rileggere la configurazione.
#pragma once

#include <Arduino.h>

#include <map>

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
  std::map<std::string, std::string> files;
  bool begin(bool, const char *, int, const char *) { return true; }
  bool exists(const char *path) const { return files.count(path) != 0; }
  File open(const char *path, const char *mode) {
    if (mode[0] == 'w') return File(&files[path], true);
    const auto found = files.find(path);
    return found == files.end() ? File() : File(&found->second, false);
  }
  bool remove(const char *path) { return files.erase(path) != 0; }
  bool rename(const char *from, const char *to) {
    if (!exists(from)) return false;
    files[to] = files[from];
    return remove(from);
  }
};
inline FakeFs LittleFS;
