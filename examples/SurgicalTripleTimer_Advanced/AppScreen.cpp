#if defined(ARDUINO_ARCH_ESP32)
#include <Wire.h>
#include "AppScreen.h"
#include "AppLook.h"
#include "AppBus.h"
#include "DimLeadingZeros.h"

#if USE_OLED
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
static Adafruit_SSD1306 oled(128, 64, &Wire, -1);
#endif
#if USE_TFT
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ILI9341.h>
static SPIClass tftSpi(HSPI);
static Adafruit_ILI9341 tft(&tftSpi, PIN_TFT_DC, PIN_TFT_CS, PIN_TFT_RST);
static bool s_tftClear = true;           // full redraw needed
#endif

static bool s_oled = false;

bool screenHasOled() { return s_oled; }

bool screenOledAnswers() {
  I2cLock lock;
  Wire.beginTransmission(OLED_ADDRESS);
  return Wire.endTransmission() == 0;
}

void screenBegin() {
#if USE_OLED
  I2cLock lock;
  s_oled = screenOledAnswers() && oled.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS);
  if (!s_oled) Serial.println("OLED not found, continuing without it");
#endif
#if USE_TFT
  if (PIN_TFT_BL >= 0) {
    pinMode(PIN_TFT_BL, OUTPUT);
    digitalWrite(PIN_TFT_BL, HIGH);
  }
  tftSpi.begin(PIN_TFT_SCK, -1, PIN_TFT_MOSI, -1);
  tft.begin();
  tft.setRotation(TFT_ROTATION);
  tft.setTextWrap(false);
  tft.fillScreen(ILI9341_BLACK);
#endif
}

void screenMessage(const char* title, const char* line1, const char* line2, const char* line3) {
  const char* lines[3] = {line1, line2, line3};
#if USE_OLED
  if (s_oled) {
    I2cLock lock;
    oled.clearDisplay();
    oled.setTextColor(SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setTextWrap(false);
    oled.setCursor(0, 0);
    oled.print(title);
    oled.drawFastHLine(0, 10, 128, SSD1306_WHITE);
    for (uint8_t i = 0; i < 3; i++) {
      oled.setCursor(0, 16 + i * 12);
      oled.print(lines[i]);
    }
    oled.display();
  }
#endif
#if USE_TFT
  tft.fillScreen(ILI9341_BLACK);
  tft.setTextColor(ILI9341_WHITE);
  tft.setTextSize(3);
  tft.setCursor(10, 20);
  tft.print(title);
  tft.setTextSize(2);
  for (uint8_t i = 0; i < 3; i++) {
    tft.setCursor(10, 80 + i * 30);
    tft.print(lines[i]);
  }
  s_tftClear = true;
#endif
}

#if USE_OLED
static void drawOled(const ScreenModel& m) {
  I2cLock lock;
  oled.clearDisplay();
  oled.setTextColor(SSD1306_WHITE);
  oled.setTextSize(1);
  oled.setCursor(0, 0);
  oled.print(m.date);
  oled.setCursor(80, 0);
  oled.print(m.time);
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    const ScreenRow& r = m.row[i];
    const int16_t y = 11 + i * 18;
    oled.setTextSize(2);
    oled.setCursor(0, y);
    oled.print(r.label);
#if OLED_HIDE_ZEROS
    const size_t zeros = dimFindStart(r.value);      // each character is 12 pixels wide at size 2
    oled.setCursor(15 + zeros * 12, y);
    oled.print(r.value + zeros);
#else
    oled.setCursor(15, y);
    oled.print(r.value);
#endif
    const int16_t x = 117, iy = y + 3;
    if (r.state == ROW_RUN) oled.fillTriangle(x, iy, x, iy + 9, x + 8, iy + 4, SSD1306_WHITE);
    else if (r.state == ROW_PAUSE) {
      oled.fillRect(x, iy, 3, 9, SSD1306_WHITE);
      oled.fillRect(x + 5, iy, 3, 9, SSD1306_WHITE);
    } else if (r.state == ROW_STOP) oled.fillRect(x, iy, 8, 9, SSD1306_WHITE);
    else oled.drawRect(x, iy, 8, 9, SSD1306_WHITE);
    if (r.alert && (millis() / 250) % 2 == 0) oled.drawRect(0, y - 1, 128, 18, SSD1306_WHITE);
  }
  if (m.toast[0]) {
    const int16_t w = (int16_t)(strlen(m.toast) * 6 + 12);
    const int16_t x = (128 - w) / 2;
    oled.fillRect(x, 24, w, 16, SSD1306_BLACK);
    oled.drawRect(x, 24, w, 16, SSD1306_WHITE);
    oled.setTextSize(1);
    oled.setCursor(x + 6, 28);
    oled.print(m.toast);
  }
  oled.display();
}
#endif

#if USE_TFT
static uint16_t rgb565(uint32_t c) {
  return tft.color565((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF);
}

// Draws a text field only when it has changed (no flicker). The text is padded
// to `width` characters so it overwrites what was there before.
struct Field {
  char     text[24] = "";
  uint16_t color = 0;
  uint16_t color2 = 0;

  // Timer value: leading zeros in the dim colour, the rest in the normal colour.
  // Both parts have an opaque background, so each pixel is written once.
  void drawDim(int16_t x, int16_t y, uint8_t size, uint8_t width, const char* s, uint16_t normal, uint16_t dim) {
    if (!s_tftClear && normal == color && dim == color2 && strcmp(s, text) == 0) return;
    strlcpy(text, s, sizeof(text));
    color = normal;
    color2 = dim;
    const size_t k = min((size_t)dimFindStart(s), (size_t)width);
    tft.setTextSize(size);
    tft.setCursor(x, y);
    if (k) {
      tft.setTextColor(dim, ILI9341_BLACK);
      tft.printf("%.*s", (int)k, s);
    }
    tft.setTextColor(normal, ILI9341_BLACK);
    tft.printf("%-*.*s", (int)(width - k), (int)(width - k), s + k);
  }

  void draw(int16_t x, int16_t y, uint8_t size, uint8_t width, const char* s, uint16_t c) {
    if (!s_tftClear && c == color && strcmp(s, text) == 0) return;
    strlcpy(text, s, sizeof(text));
    color = c;
    tft.setTextSize(size);
    tft.setTextColor(c, ILI9341_BLACK);
    tft.setCursor(x, y);
    tft.printf("%-*.*s", width, width, s);
  }
};

static void drawTft(const ScreenModel& m) {
  static Field date, clock, toast, name[TIMER_COUNT], value[TIMER_COUNT], state[TIMER_COUNT];
  static bool wasAlert[TIMER_COUNT];
  static const char* const STATE_TEXT[] = {"READY", "RUN", "PAUSE", "STOP"};
  static const uint16_t STATE_COLOR[] = {0, ILI9341_GREEN, ILI9341_ORANGE, 0x5C9F};   // idle: the timer's inactive colour

  if (s_tftClear) {
    tft.fillScreen(ILI9341_BLACK);
    tft.drawFastHLine(0, 28, 320, 0x4208);
  }
  date.draw(6, 6, 2, 10, m.date, rgb565(g_look.date));
  clock.draw(218, 6, 2, 8, m.time, rgb565(g_look.time));

  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    const ScreenRow& r = m.row[i];
    const int16_t y = 34 + i * 62;
    const uint16_t dim = rgb565(g_dim[i]);
    const bool frame = r.alert && (millis() / 250) % 2 == 0;
    if (s_tftClear || frame != wasAlert[i]) {
      tft.drawRect(0, y - 2, 320, 60, frame ? rgb565(g_look.title[i]) : ILI9341_BLACK);
      wasAlert[i] = frame;
    }
    name[i].draw(8, y + 2, 2, 20, r.name, rgb565(g_look.title[i]));
    value[i].drawDim(8, y + 24, 4, 10, r.value, rgb565(g_look.value[i]), dim);
    state[i].draw(254, y + 32, 2, 5, STATE_TEXT[r.state], r.state == ROW_IDLE ? dim : STATE_COLOR[r.state]);
  }
  toast.draw(8, 222, 2, 23, m.toast, ILI9341_WHITE);
  s_tftClear = false;
}
#endif

void screenDraw(const ScreenModel& m) {
  static ScreenModel shown;            // the message screen is redrawn only when it changes
  static bool wasInfo = false;
  if (m.info) {
    if (!wasInfo || strcmp(m.infoTitle, shown.infoTitle) != 0 || memcmp(m.infoLine, shown.infoLine, sizeof(m.infoLine)) != 0) {
      screenMessage(m.infoTitle, m.infoLine[0], m.infoLine[1], m.infoLine[2]);
      memcpy(shown.infoLine, m.infoLine, sizeof(m.infoLine));
      strlcpy(shown.infoTitle, m.infoTitle, sizeof(shown.infoTitle));
    }
    wasInfo = true;
    return;
  }
  wasInfo = false;
#if USE_OLED
  if (s_oled) {                        // one I2C transfer is ~25 ms: only when the picture changes
    static ScreenModel last;
    static uint8_t lastPhase = 255;
    static bool haveLast = false;
    bool alert = false;
    for (uint8_t i = 0; i < TIMER_COUNT; i++) alert = alert || m.row[i].alert;
    const uint8_t phase = alert ? (uint8_t)((millis() / 250) % 2) : 0;
    if (!haveLast || phase != lastPhase || memcmp(&m, &last, sizeof(ScreenModel)) != 0) {
      drawOled(m);
      memcpy(&last, &m, sizeof(ScreenModel));
      lastPhase = phase;
      haveLast = true;
    }
  }
#endif
#if USE_TFT
  drawTft(m);
#endif
}
#endif
