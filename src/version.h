#pragma once

// Confronto fra versioni del firmware ("0.8.0", "0.8.0+abc1234", "v0.8.0-build.3"): contano i
// tre numeri. Non dipende da Arduino: si prova sull'host (test/version_host_test.cpp).

#include <stdlib.h>

namespace version {

inline void parse(const char *text, long (&out)[3]) {
  out[0] = out[1] = out[2] = 0;
  while (*text != '\0' && (*text < '0' || *text > '9')) text++;
  for (long &part : out) {
    char *end = nullptr;
    part = strtol(text, &end, 10);
    if (end == text || *end != '.') return;
    text = end + 1;
  }
}

// true se `candidate` e' piu' nuova di `installed`. Un testo che non e' una versione non lo e' mai.
inline bool newer(const char *candidate, const char *installed) {
  long a[3];
  long b[3];
  parse(candidate, a);
  parse(installed, b);
  for (int i = 0; i < 3; i++) {
    if (a[i] != b[i]) return a[i] > b[i];
  }
  return false;
}

}  // namespace version
