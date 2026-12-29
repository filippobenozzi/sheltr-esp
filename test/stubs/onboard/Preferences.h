#pragma once
// La memoria permanente: resta fra uno spegnimento e l'altro della prova.
#include <map>
#include <string>
#include <string.h>

struct Flash {
  std::map<std::string, std::string> values;
  int writes = 0;
};
extern Flash g_flash;

class Preferences {
 public:
  bool begin(const char *, bool) { return true; }
  void end() {}
  size_t getBytesLength(const char *key) { return g_flash.values.count(key) ? g_flash.values[key].size() : 0; }
  size_t getBytes(const char *key, void *out, size_t size) {
    if (getBytesLength(key) != size) return 0;
    memcpy(out, g_flash.values[key].data(), size);
    return size;
  }
  size_t putBytes(const char *key, const void *data, size_t size) {
    g_flash.values[key] = std::string(static_cast<const char *>(data), size);
    g_flash.writes++;
    return size;
  }
};
