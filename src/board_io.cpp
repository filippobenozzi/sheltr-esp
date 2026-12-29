#include "board_io.h"

#include "board_pins.h"

#if defined(CEREBRO_REMOTE)

#include <Arduino.h>
#include <driver/gpio.h>
#include <esp_rom_sys.h>
#include <limits.h>

#include "settings.h"

namespace board_io {

namespace {

constexpr uint32_t MAINS_FILTER_MS = 100;

bool g_battery = false;
uint32_t g_mainsChangedAt = 0;

// ------------------------------------------------ sonda Dallas (DS18B20, DS18S20)
//
// Il filo e' open drain e i tempi sono di pochi microsecondi: le parti critiche girano a
// interrupt spenti, mai per piu' di 70 us di fila. La lettura sta in un task suo perche'
// una conversione dura quasi un secondo.

constexpr gpio_num_t PIN = static_cast<gpio_num_t>(PIN_DALLAS);
constexpr uint8_t FAMILY_DS18S20 = 0x10;
constexpr int MAX_ERRORS = 3;

portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
volatile int g_tenths = INT_MIN;

bool busReset() {
  gpio_set_level(PIN, 0);
  esp_rom_delay_us(500);
  portENTER_CRITICAL(&g_mux);
  gpio_set_level(PIN, 1);
  esp_rom_delay_us(70);
  const bool present = gpio_get_level(PIN) == 0;
  portEXIT_CRITICAL(&g_mux);
  esp_rom_delay_us(430);
  return present && gpio_get_level(PIN) == 1;  // sempre basso = corto, non sonda
}

void writeByte(uint8_t value) {
  for (int i = 0; i < 8; i++, value >>= 1) {
    const int low = (value & 1) ? 6 : 60;
    portENTER_CRITICAL(&g_mux);
    gpio_set_level(PIN, 0);
    esp_rom_delay_us(low);
    gpio_set_level(PIN, 1);
    portEXIT_CRITICAL(&g_mux);
    esp_rom_delay_us(70 - low);
  }
}

uint8_t readByte() {
  uint8_t value = 0;
  for (int i = 0; i < 8; i++) {
    portENTER_CRITICAL(&g_mux);
    gpio_set_level(PIN, 0);
    esp_rom_delay_us(3);
    gpio_set_level(PIN, 1);
    esp_rom_delay_us(9);
    if (gpio_get_level(PIN)) value |= static_cast<uint8_t>(1 << i);
    portEXIT_CRITICAL(&g_mux);
    esp_rom_delay_us(55);
  }
  return value;
}

bool readChecked(uint8_t *data, int length) {
  uint8_t any = 0;
  for (int i = 0; i < length; i++) any |= data[i] = readByte();
  uint8_t crc = 0;
  for (int i = 0; i < length - 1; i++) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; bit++) crc = (crc & 1) ? (crc >> 1) ^ 0x8C : crc >> 1;
  }
  return any && crc == data[length - 1];
}

bool readFamily(uint8_t &family) {
  uint8_t rom[8];
  if (!busReset()) return false;
  writeByte(0x33);  // Read ROM
  if (!readChecked(rom, sizeof(rom))) return false;
  family = rom[0];
  return true;
}

bool measure(uint8_t family, int &tenths) {
  uint8_t pad[9];
  if (!busReset()) return false;
  writeByte(0xCC);  // Skip ROM
  writeByte(0x44);  // Convert T
  vTaskDelay(pdMS_TO_TICKS(800));
  if (!busReset()) return false;
  writeByte(0xCC);
  writeByte(0xBE);  // Read Scratchpad
  if (!readChecked(pad, sizeof(pad))) return false;
  const int raw = static_cast<int16_t>(pad[1] << 8 | pad[0]);
  const int divisor = family == FAMILY_DS18S20 ? 2 : 16;
  const int scaled = raw * 10;
  tenths = (scaled + (scaled < 0 ? -divisor / 2 : divisor / 2)) / divisor;
  return true;
}

void probeTask(void *) {
  uint8_t family = 0;
  bool found = false;
  int errors = 0;
  for (;;) {
    int tenths = 0;
    if (!found) {
      found = readFamily(family);
    } else if (measure(family, tenths)) {
      errors = 0;
      g_tenths = tenths;
    } else if (++errors >= MAX_ERRORS) {
      errors = 0;
      found = false;
      g_tenths = INT_MIN;
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
  }
}

}  // namespace

void begin() {
  // Spenti e senza scatti all'accensione: chi li usa (onboard) li muove dopo.
  for (int pin : {PIN_RELAY1, PIN_RELAY2}) {
    gpio_set_level(static_cast<gpio_num_t>(pin), 0);  // il livello prima della direzione
    pinMode(pin, OUTPUT);
    digitalWrite(pin, LOW);
  }

  // L'optoisolatore chiude verso GND quando ci sono i 12 V dell'alimentatore.
  pinMode(PIN_MAINS, INPUT_PULLUP);
  delay(2);
  g_battery = digitalRead(PIN_MAINS) == HIGH;

  gpio_set_level(PIN, 1);
  gpio_config_t config = {};
  config.pin_bit_mask = 1ULL << PIN_DALLAS;
  config.mode = GPIO_MODE_INPUT_OUTPUT_OD;
  config.pull_up_en = GPIO_PULLUP_ENABLE;
  gpio_config(&config);
  xTaskCreate(probeTask, "sonda", 3072, nullptr, 4, nullptr);
}

void loop() {
  const bool battery = digitalRead(PIN_MAINS) == HIGH;
  const uint32_t now = millis();
  if (battery == g_battery) {
    g_mainsChangedAt = now;
  } else if (now - g_mainsChangedAt >= MAINS_FILTER_MS) {
    g_battery = battery;
    g_mainsChangedAt = now;
    log_i("Alimentazione: %s", battery ? "batteria" : "rete");
  }
}

bool onBattery() { return g_battery; }

bool temperature(float &celsius) {
  const int tenths = g_tenths;
  if (tenths == INT_MIN) return false;
  celsius = tenths / 10.0f + cfg::config().onboard.probeOffset;
  return true;
}

void setRelay(int index, bool closed) {
  if (index != 0 && index != 1) return;
  digitalWrite(index == 0 ? PIN_RELAY1 : PIN_RELAY2, closed ? HIGH : LOW);
}

void statusJson(JsonObject out) {
  out["power"] = g_battery ? "battery" : "mains";
  float celsius = 0;
  if (temperature(celsius)) out["temperature"] = roundf(celsius * 10.0f) / 10.0f;
  else out["temperature"] = nullptr;
}

}  // namespace board_io

#else

namespace board_io {
void begin() {}
void loop() {}
bool onBattery() { return false; }
bool temperature(float &) { return false; }
void setRelay(int, bool) {}
void statusJson(JsonObject) {}
}  // namespace board_io

#endif
