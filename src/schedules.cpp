#include "schedules.h"

#include <time.h>

#include <map>

#include "devices.h"
#include "sequences.h"
#include "settings.h"
#include "zigbee_link.h"

namespace schedules {

namespace {

constexpr uint32_t INTERVAL_MS = 20000;
constexpr const char *OUTSIDE = "fuori fascia";

uint32_t g_nextRunAt = 15000;
uint32_t g_lastRunAt = 0;
uint32_t g_applied = 0;
std::map<String, uint32_t> g_lastSwitchRun;  // chiave profilo -> minuto assoluto già eseguito
std::map<String, String> g_bands;            // termostato -> fascia già applicata

int minuteOfDay(const String &value) {
  const int colon = value.indexOf(':');
  if (colon <= 0) return 0;
  return value.substring(0, colon).toInt() * 60 + value.substring(colon + 1).toInt();
}

bool dayEnabled(uint8_t mask, int weekday) {  // weekday 1 = lunedì
  if (weekday < 1 || weekday > 7) return false;
  return (mask & (1 << (weekday - 1))) != 0;
}

void applySwitchProfiles(int nowMinute, int weekday, uint32_t minuteStamp) {
  for (const cfg::Board &board : cfg::config().boards) {
    if (board.kind != "light" && board.kind != "shutter") continue;
    for (const cfg::Channel &channel : board.channels) {
      if (!channel.profile.enabled) continue;
      const String id = cfg::entityId(board.id, channel.channel);
      for (size_t index = 0; index < channel.profile.entries.size(); index++) {
        const cfg::ProfileEntry &entry = channel.profile.entries[index];
        if (!dayEnabled(entry.days, weekday)) continue;
        if (minuteOfDay(entry.time) != nowMinute) continue;
        const String key = id + "#" + String(index);
        auto found = g_lastSwitchRun.find(key);
        if (found != g_lastSwitchRun.end() && found->second == minuteStamp) continue;

        devices::CommandResult result;
        if (board.kind == "light") {
          result = devices::commandLight(id, entry.action == "on" ? "on" : "off");
        } else {
          result = devices::commandShutter(id, entry.action == "up" ? "up" : "down");
        }
        g_lastSwitchRun[key] = minuteStamp;
        if (result.ok) {
          g_applied++;
        } else {
          log_w("Profilo %s %s fallito: %s", board.kind.c_str(), id.c_str(), result.error.c_str());
        }
      }
    }
  }
}

// Restituisce il nome della fascia in corso: cambia quando ne inizia un'altra, anche se la
// temperatura è la stessa (il giorno distingue la fascia di oggi da quella di ieri).
String thermostatTarget(const cfg::Profile &profile, int nowMinute, int weekday, float &setpoint,
                        String &mode) {
  setpoint = 5.0f;
  mode = "winter";
  const int previousWeekday = weekday <= 1 ? 7 : weekday - 1;
  for (const cfg::ProfileEntry &entry : profile.entries) {
    const int start = minuteOfDay(entry.from);
    const int end = minuteOfDay(entry.to);
    bool match = false;
    int startedOn = weekday;
    if (start == end) {
      match = dayEnabled(entry.days, weekday);
    } else if (start < end) {
      match = dayEnabled(entry.days, weekday) && nowMinute >= start && nowMinute < end;
    } else if (nowMinute >= start) {
      match = dayEnabled(entry.days, weekday);
    } else {
      match = dayEnabled(entry.days, previousWeekday);
      startedOn = previousWeekday;
    }
    if (!match) continue;
    setpoint = constrain(roundf(entry.setpoint * 2.0f) / 2.0f, 5.0f, 30.0f);
    mode = entry.mode == "summer" ? "summer" : "winter";
    return entry.from + "-" + entry.to + "/" + String(setpoint, 1) + "/" + mode + "/" +
           String(startedOn);
  }
  return OUTSIDE;
}

// Orari di avvio delle sequenze: ognuna parte per conto suo, anche se più
// sequenze scattano nello stesso minuto.
void applySequenceSchedules(int nowMinute, int weekday, uint32_t minuteStamp) {
  for (const cfg::Sequence &sequence : cfg::config().sequences) {
    if (!sequence.schedule.enabled) continue;
    for (size_t index = 0; index < sequence.schedule.entries.size(); index++) {
      const cfg::ProfileEntry &entry = sequence.schedule.entries[index];
      if (!dayEnabled(entry.days, weekday)) continue;
      if (minuteOfDay(entry.time) != nowMinute) continue;
      const String key = String("seq:") + sequence.id + "#" + index;
      auto found = g_lastSwitchRun.find(key);
      if (found != g_lastSwitchRun.end() && found->second == minuteStamp) continue;
      g_lastSwitchRun[key] = minuteStamp;

      String error;
      if (sequences::start(sequence.id, F("orario"), error)) {
        g_applied++;
      } else {
        log_w("Sequenza %s da orario non avviata: %s", sequence.name.c_str(), error.c_str());
      }
    }
  }
}

void applyThermostatProfiles(int nowMinute, int weekday) {
  for (const cfg::Board &board : cfg::config().boards) {
    if (board.kind != "thermostat") continue;
    for (const cfg::Channel &channel : board.channels) {
      const String id = cfg::entityId(board.id, channel.channel);
      if (!channel.profile.enabled) {
        g_bands.erase(id);
        continue;
      }
      float target = 21.0f;
      String mode = "winter";
      const String band = thermostatTarget(channel.profile, nowMinute, weekday, target, mode);
      if (board.fixedMode.length()) mode = board.fixedMode;
      if (zigbee::isHeatingOnly(board.zigbee)) mode = "winter";  // "estate" la rifiuterebbe
      if (band != OUTSIDE) {
        if (board.fixedSetpoint > 0.0f) target = board.fixedSetpoint;
      } else if (mode == "summer") {
        target = 30.0f;  // l'antigelo (5 gradi) d'estate vorrebbe dire raffrescare senza sosta
      }

      const devices::ThermostatState *state = devices::thermostatState(id);
      // La fascia che inizia riaccende; chi viene spento dopo resta spento fino alla prossima.
      auto applied = g_bands.find(id);
      const bool starting = applied == g_bands.end() || applied->second != band;
      if (!starting && state != nullptr && state->isOn == 0) continue;
      const bool needPower = starting && (state == nullptr || state->isOn != 1);
      const bool needSetpoint = state == nullptr || fabsf(state->setpoint - target) > 0.24f;
      const bool needMode = state == nullptr || state->mode != mode;
      if (!needPower && !needSetpoint && !needMode) {
        g_bands[id] = band;
        continue;
      }

      const devices::CommandResult result = devices::commandThermostat(id, true, target, mode, 1, true);
      if (result.ok) {
        g_bands[id] = band;  // se non risponde si riprova al prossimo giro
        g_applied++;
      } else {
        log_w("Profilo termostato %s fallito: %s", id.c_str(), result.error.c_str());
      }
    }
  }
}

}  // namespace

void loop() {
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_nextRunAt) < 0) return;
  g_nextRunAt = now + INTERVAL_MS;
  if (!devices::timeSynced()) return;

  time_t rawTime = time(nullptr);
  struct tm timeinfo;
  localtime_r(&rawTime, &timeinfo);
  const int nowMinute = timeinfo.tm_hour * 60 + timeinfo.tm_min;
  const int weekday = timeinfo.tm_wday == 0 ? 7 : timeinfo.tm_wday;  // 1 = lunedì
  const uint32_t minuteStamp = static_cast<uint32_t>(rawTime / 60);

  applySwitchProfiles(nowMinute, weekday, minuteStamp);
  applySequenceSchedules(nowMinute, weekday, minuteStamp);
  applyThermostatProfiles(nowMinute, weekday);
  g_lastRunAt = now;
}

void commandLost(uint8_t address) {
  for (const cfg::Board &board : cfg::config().boards) {
    if (board.kind != "thermostat" || board.address != address) continue;
    for (const cfg::Channel &channel : board.channels) {
      const String id = cfg::entityId(board.id, channel.channel);
      const devices::ThermostatState *state = devices::thermostatState(id);
      // Acceso solo sulla carta: la fascia si riapplica. Se invece era uno spegnimento, no.
      if (state != nullptr && state->isOn == 1) g_bands.erase(id);
    }
  }
}

uint32_t lastRunAt() { return g_lastRunAt; }
uint32_t appliedCount() { return g_applied; }

}  // namespace schedules
