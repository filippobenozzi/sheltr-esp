#include "remote_config.h"

#include <initializer_list>

#include "json_utils.h"
#include "settings.h"

namespace remote {

namespace {

class HashPrint : public Print {
 public:
  using Print::write;
  size_t write(uint8_t value) override {
    hash_ = (hash_ ^ value) * 16777619UL;  // FNV-1a
    return 1;
  }
  uint32_t value() const { return hash_; }

 private:
  uint32_t hash_ = 2166136261UL;
};

void copy(JsonObject out, JsonObjectConst from, const char *section, std::initializer_list<const char *> keys) {
  JsonObject target = out[section].to<JsonObject>();
  for (const char *key : keys) target[key] = from[section][key];
}

}  // namespace

void configJson(JsonObject out) {
  JsonDocument doc(&SpiRamAllocator::instance());
  JsonObject all = doc.to<JsonObject>();
  cfg::toJson(all, false);
  const cfg::Config &current = cfg::config();

  copy(out, all, "device", {"name"});
  copy(out, all, "ui", {"theme"});
  copy(out, all, "auth", {"enabled", "username"});
  copy(out, all, "network", {"hostname", "wifiSsid", "apSsid", "apFallback", "dhcp", "ip", "gateway", "subnet", "dns1"});
#if SHELTR_HAS_ETHERNET
  out["network"]["ethEnabled"] = current.network.ethEnabled;
#endif
  copy(out, all, "bus", {"timeoutMs", "retries", "pollIntervalSec"});
  copy(out, all, "ntp", {"enabled", "server", "tz"});
  copy(out, all, "mqtt", {"enabled", "host", "port", "username", "baseTopic", "discovery", "discoveryPrefix", "stateIntervalSec"});
  copy(out, all, "email", {"enabled", "host", "port", "security", "username", "from", "fromName", "recipients"});
#if !SHELTR_FIXED_PINS
  for (const char *key : {"tx", "rx", "de", "baud"}) out["bus"][key] = all["bus"][key];
  copy(out, all, "rtc", {"enabled", "sda", "scl", "address"});
#endif
#if SHELTR_HAS_DISPLAY
  copy(out, all, "display", {"showPages", "pages"});
#endif
#if SHELTR_HAS_RELAYS
  copy(out, all, "onboard", {"relay1", "relay2", "probe", "probeOffset", "differential"});
#endif

  JsonArray inputs = out["inputs"].to<JsonArray>();
  for (size_t i = 0; i < current.inputs.size(); i++) {
    const cfg::InputCfg &input = current.inputs[i];
    if (SHELTR_FIXED_PINS && input.gpio < 0) continue;  // sulla scheda non c'e'
    JsonObject entry = inputs.add<JsonObject>();
    entry["index"] = static_cast<uint32_t>(i);
    entry["enabled"] = input.enabled;
    entry["name"] = input.name;
    if (input.sequenceId.length()) entry["sequenceId"] = input.sequenceId;
#if !SHELTR_FIXED_PINS
    entry["gpio"] = input.gpio;
    entry["pullup"] = input.pullup;
    entry["activeLow"] = input.activeLow;
    entry["debounceMs"] = input.debounceMs;
#endif
  }

  JsonArray set = out["set"].to<JsonArray>();
  if (current.network.wifiPassword.length()) set.add("wifi");
  if (current.mqtt.password.length()) set.add("mqtt");
  if (current.email.password.length()) set.add("email");
}

void sanitize(JsonObject patch, bool lineToPortal) {
  for (const char *section : {"cloud", "boards", "sequences", "roomColors", "power", "update", "revision"}) patch.remove(section);
  patch["device"].remove("id");
  if (lineToPortal) {
    for (const char *key : {"tx", "rx", "de", "baud"}) patch["bus"].remove(key);
  }
}

String hashOf(JsonVariantConst part) {
  HashPrint out;
  serializeJson(part, out);
  char text[9];
  snprintf(text, sizeof(text), "%08lx", static_cast<unsigned long>(out.value()));
  return String(text);
}

}  // namespace remote
