// Build options and pin maps of SurgicalTripleTimer_Advanced.
#pragma once
#include <Arduino.h>

// ---- features (1 = built in, 0 = left out; each one is independent) --------
#ifndef USE_OLED
#define USE_OLED 1   // SSD1306 128x64 I2C. Skipped at run time if not found.
#endif
#ifndef USE_TFT
#define USE_TFT  1   // ILI9341 320x240 SPI. Write only, so it cannot be detected.
#endif
#ifndef USE_RTC
#define USE_RTC  1   // DS3231 on the I2C bus. Skipped at run time if not found.
#endif

// ---- pins ------------------------------------------------------------------
#if defined(CONFIG_IDF_TARGET_ESP32S3)
// ESP32-S3 (avoids USB, flash/PSRAM and strapping pins)
static const uint8_t PIN_SDA = 8,  PIN_SCL = 9;
static const uint8_t PIN_LEDS = 4, PIN_BUZZER = 7, PIN_FACTORY = 0;
static const uint8_t KEY_PINS[4] = {15, 16, 17, 18};
static const int8_t  PIN_TFT_SCK = 12, PIN_TFT_MOSI = 11, PIN_TFT_CS = 10;
static const int8_t  PIN_TFT_DC = 13,  PIN_TFT_RST = 14,  PIN_TFT_BL = 6;
#else
// ESP32-WROOM (TFT on HSPI, because the keypad uses GPIO 18 and 19)
static const uint8_t PIN_SDA = 21, PIN_SCL = 22;
static const uint8_t PIN_LEDS = 4, PIN_BUZZER = 25, PIN_FACTORY = 0;
static const uint8_t KEY_PINS[4] = {16, 17, 18, 19};
static const int8_t  PIN_TFT_SCK = 14, PIN_TFT_MOSI = 13, PIN_TFT_CS = 33;
static const int8_t  PIN_TFT_DC = 27,  PIN_TFT_RST = 26,  PIN_TFT_BL = 32;
#endif

static const uint8_t OLED_ADDRESS = 0x3C;
static const uint8_t RTC_ADDRESS  = 0x68;
static const uint8_t TFT_ROTATION = 1;          // landscape
static const uint8_t TIMER_COUNT  = 3;

#ifndef OLED_HIDE_ZEROS
#define OLED_HIDE_ZEROS 1   // OLED is monochrome: 1 = leading zeros are not drawn, 0 = drawn as before
#endif

// ---- behaviour -------------------------------------------------------------
static const uint32_t RESTORE_MAX_GAP_SEC = 12UL * 3600UL;  // longer power-off: restore paused
static const uint32_t INFO_SCREEN_MS      = 6000;           // IP screen when all timers are idle
