#pragma once

// Piedinatura e dotazione delle schede supportate. La scheda la sceglie l'ambiente
// PlatformIO: senza altre indicazioni e' la LilyGO T-ETH-Lite ESP32S3.

#include <sdkconfig.h>  // CONFIG_IDF_TARGET_*

#if defined(CEREBRO_REMOTE)

// ------------------------------------------ Cerebro Remote (PCB "USR_Backup")
//
// Modulo "Zero" di Waveshare (U1) + XIAO ESP32-C6 coordinatore Zigbee (U6), display
// SH1106 e DS3231 in I2C, RS485 MAX13487 (direzione automatica), sonda Dallas,
// due rele', due ingressi optoisolati, tre tasti, presenza rete.
//
// Il nome della net nello schema (GPx) e' quello della S3-Zero: su un altro modulo
// montato sulla stessa impronta conta la posizione del pad, non il nome.
#define SHELTR_HAS_ETHERNET 0
// Il DR154 si collega al connettore bianco J6 sotto la USB di U1 (B, A, GND, +12V): e' lo
// stesso RS485 delle schede (U3 e' l'unico transceiver), quindi niente pin ne' velocita' da
// scegliere, e la linea si condivide.
#define SHELTR_USR_ON_BUS 1
#define SHELTR_HAS_ZIGBEE 1
#define SHELTR_HAS_DISPLAY 1
#define SHELTR_HAS_POWER_SENSE 1  // presenza rete (U5) e batteria di riserva
#define SHELTR_HAS_RELAYS 1       // K1, K2 e la sonda Dallas
#define SHELTR_FIXED_PINS 1       // collegamenti sullo stampato: non si configurano

// Il MAX13487 riporta in ricezione anche quello che trasmette.
#define SHELTR_BUS_ECHO 1

#if CONFIG_IDF_TARGET_ESP32C6  // ESP32-C6-Zero (collaudata)
#define PIN_MAINS 0            // pad 4   0 = rete presente, 1 = batteria
#define PIN_IN2 1              // pad 5
#define PIN_IN1 2              // pad 6
#define PIN_SW1 3              // pad 7
#define PIN_U6_TX 4            // pad 8   verso RX di U6
#define PIN_U6_RX 5            // pad 9   da TX di U6
#define PIN_SW2 22             // pad 10
#define PIN_SW3 21             // pad 11
#define PIN_DALLAS 20          // pad 12
#define PIN_RELAY1 19          // pad 13
#define PIN_RELAY2 18          // pad 14
#define PIN_SDA 15             // pad 15
#define PIN_SCL 14             // pad 16
#define PIN_RS485_TX 17        // pad 17  sul PCB TX e RX sono scambiati: qui e' gia' corretto
#define PIN_RS485_RX 16        // pad 18
#elif CONFIG_IDF_TARGET_ESP32S3  // ESP32-S3-Zero
#define PIN_MAINS 1
#define PIN_IN2 2
#define PIN_IN1 3
#define PIN_SW1 4
#define PIN_U6_TX 5
#define PIN_U6_RX 6
#define PIN_SW2 7
#define PIN_SW3 8
#define PIN_DALLAS 9
#define PIN_RELAY1 10
#define PIN_RELAY2 11
#define PIN_SDA 12
#define PIN_SCL 13
#define PIN_RS485_TX 44
#define PIN_RS485_RX 43
#else
// La C3-Zero ha la stessa impronta ma non puo' funzionare qui: K1 cadrebbe su GPIO9
// (BOOT, tenuto basso dal DTC143E: il chip resterebbe in download a ogni accensione)
// e l'I2C sui pin USB 18/19.
#error "Cerebro Remote: modulo non supportato (servono ESP32-C6-Zero o ESP32-S3-Zero)"
#endif

#define SHELTR_BUS_TX_DEFAULT PIN_RS485_TX
#define SHELTR_BUS_RX_DEFAULT PIN_RS485_RX
#define SHELTR_BUS_DE_DEFAULT -1

#define SHELTR_RTC_ENABLED_DEFAULT true
#define SHELTR_RTC_SDA_DEFAULT PIN_SDA
#define SHELTR_RTC_SCL_DEFAULT PIN_SCL

#define SHELTR_INPUT_PINS_DEFAULT {PIN_IN1, PIN_IN2, PIN_SW1, PIN_SW2, PIN_SW3, -1, -1, -1}
#define SHELTR_INPUT_NAMES_DEFAULT \
  {"Ingresso 1", "Ingresso 2", "Tasto 1", "Tasto 2", "Tasto 3", "Ingresso 6", "Ingresso 7", \
   "Ingresso 8"}

#define SHELTR_PRODUCT_NAME "Cerebro Remote"
#ifndef SHELTR_BOARD_NAME
#define SHELTR_BOARD_NAME "Cerebro Remote"
#endif

#else

// ------------------------------------------------------ LilyGO T-ETH-Lite S3
#define SHELTR_HAS_ETHERNET 1
#define SHELTR_USR_ON_BUS 0  // il DR154 ha una seriale sua, con i pin da indicare
#define SHELTR_HAS_ZIGBEE 0
#define SHELTR_HAS_DISPLAY 0
#define SHELTR_HAS_POWER_SENSE 0
#define SHELTR_HAS_RELAYS 0
#define SHELTR_FIXED_PINS 0
#define SHELTR_BUS_ECHO 0

// Pin map LilyGO T-ETH-Lite ESP32S3 (ESP32-S3-WROOM-1 N16R8 + W5500).
// Valori presi da LilyGO-T-ETH-Series/examples/*/utilities.h

#define ETH_MISO_PIN 11
#define ETH_MOSI_PIN 12
#define ETH_SCLK_PIN 10
#define ETH_CS_PIN 9
#define ETH_INT_PIN 13
#define ETH_RST_PIN 14
#define ETH_PHY_ADDR 1

#define SD_MISO_PIN 5
#define SD_MOSI_PIN 6
#define SD_SCLK_PIN 7
#define SD_CS_PIN 42

// Bus AlgoDomo (protocollo 1.6): default sui pin liberi del connettore P2.
// Sono riconfigurabili dall'interfaccia web (Configurazione -> Bus).
#define SHELTR_BUS_TX_DEFAULT 17
#define SHELTR_BUS_RX_DEFAULT 18
#define SHELTR_BUS_DE_DEFAULT -1  // -1 = TTL / RS232, altrimenti pin DE/RE per RS485

#define SHELTR_RTC_ENABLED_DEFAULT false
#define SHELTR_RTC_SDA_DEFAULT 15
#define SHELTR_RTC_SCL_DEFAULT 16

#define SHELTR_INPUT_PINS_DEFAULT {1, 2, 21, 38, 39, 40, 41, 47}
#define SHELTR_INPUT_NAMES_DEFAULT \
  {"Ingresso 1", "Ingresso 2", "Ingresso 3", "Ingresso 4", "Ingresso 5", "Ingresso 6", \
   "Ingresso 7", "Ingresso 8"}

#define SHELTR_PRODUCT_NAME "Cerebro ETH S3"
#ifndef SHELTR_BOARD_NAME
#define SHELTR_BOARD_NAME "T-ETH-Lite-ESP32S3"
#endif

#endif

#ifndef SHELTR_FW_VERSION
#define SHELTR_FW_VERSION "0.0.0-dev"
#endif

// Firmware che questa scheda chiede al portale per aggiornarsi: ogni scheda ha il
// suo, cosi' nessuna puo' installare il firmware di un'altra.
#ifndef SHELTR_FW_ASSET
#define SHELTR_FW_ASSET "sheltr-esp-firmware.bin"
#endif
