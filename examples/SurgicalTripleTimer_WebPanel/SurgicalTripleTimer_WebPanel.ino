/*
  SurgicalTripleTimer_WebPanel   (ESP32 only)

  SurgicalTripleTimer with a web panel (SHN_WebPanel): the same three timers,
  keypad, OLED, LEDs and buzzer, plus
    - a live "Timers" page: clocks, state, start / stop / pause / resume /
      reset per timer and for all timers, and an event log
    - a "Setup" page: timer names, alert intervals and beeps, sound, LED
      brightness, keypad hold times and permission for remote control
    - the library's own pages: dashboard, Wi-Fi, security, system, ...
    - dashboard cards for the three timers and the system health

  Everything the keypad can do can also be done from the web panel (unless
  remote control is switched off), and every start / stop / pause / reset is
  written to the event log together with its source (keypad or web).

  Built on the ESP32 background dispatch (see Esp32BackgroundDispatch): every
  timer has its own CounterTimerEsp32Backend and posts its alerts to a
  FreeRTOS queue. The web panel callbacks (apply, status, actions) run in
  loop(), like all other application code, so no extra locking is needed.

  Libraries: Adafruit GFX, Adafruit SSD1306, LEDSignal (needs Adafruit
  NeoPixel), SmartKey, SHN_WebPanel (needs ArduinoJson 7), CounterTimer.
  Arduino-ESP32 core 3.x.

  ---------------------------------------------------------------------------
  FIRST USE
    1. Upload the "data" folder of this sketch to LittleFS (LittleFS uploader
       plugin), then upload the sketch.
    2. Join the Wi-Fi network "surgical-timer" (password "change-me-123") and
       open http://192.168.4.1 . The OLED shows the address after boot.
    3. Change the access point password on the Device page and set a panel
       password on the Security page. Enter your Wi-Fi on the Network page.
    4. Hold the BOOT button (GPIO 0) for 10 s to restore factory settings.

  WIRING AND KEYS
    Same as SurgicalTripleTimer: SSD1306 on GPIO 21/22, WS2812B x4 on GPIO 4,
    4-bit binary keypad on GPIO 16..19, active buzzer on GPIO 25.
      Timer A  keys 1 / 2     Timer B  keys 3 / 4     Timer C  keys 5 / 6
      All      keys 7 / 8     Sound    key 9
    First key of a pair: click = start, hold = stop.
    Second key of a pair: click = pause / resume, hold = reset.
    (Key 9 toggles the sound until the next reboot; the permanent default is
    on the Setup page.)

  LEDS
    0, 1, 2  timers A, B, C: green = running, orange blink = paused,
             blue = stopped with a value, off = zero, cyan blink = alert
    3        health: green heartbeat = OK, orange = warning, red SOS = error
  ---------------------------------------------------------------------------
*/

#if defined(ARDUINO_ARCH_ESP32)

#include <stdarg.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <Wire.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <LEDSignal.h>
#include <SmartKey.h>
#include <SHNWebPanel.h>
#include <CounterTimer.h>
#include <CounterTimerEsp32.h>

namespace SK = SmartKey;

// ----------------------------------------------------------------- pins ---

static const uint8_t PIN_OLED_SDA = 21;
static const uint8_t PIN_OLED_SCL = 22;
static const uint8_t OLED_ADDRESS = 0x3C;
static const uint8_t PIN_LEDS     = 4;
static const uint8_t PIN_BUZZER   = 25;
static const uint8_t PIN_FACTORY  = 0;        // BOOT button
static const uint8_t KEY_PINS[4]  = {16, 17, 18, 19};

static const uint8_t KEY_FIRST_TIMER = 1;     // keys 1..6
static const uint8_t KEY_ALL_START   = 7;
static const uint8_t KEY_ALL_PAUSE   = 8;
static const uint8_t KEY_SOUND       = 9;

// ---------------------------------------------------------- configuration ---

static const uint8_t TIMER_COUNT = 3;
static const char    LABELS[TIMER_COUNT] = {'A', 'B', 'C'};
static const char* const SECTION[TIMER_COUNT] = {"timerA", "timerB", "timerC"};
static const uint32_t LOW_HEAP_BYTES = 25000;

// Defaults of every web panel setting (also defines the value types).
static const char DEFAULTS[] = R"json({
  "device": { "name": "surgical-timer", "apPassword": "change-me-123" },
  "timerA": { "name": "Surgery",    "alertMin": 60, "beeps": 1 },
  "timerB": { "name": "Ischemia",   "alertMin": 10, "beeps": 2 },
  "timerC": { "name": "Anesthesia", "alertMin": 30, "beeps": 3 },
  "ui": { "sound": true, "remote": true, "brightness": 80, "alertLedSec": 5,
          "stopHoldMs": 500, "resetHoldMs": 1500 }
})json";

// Settings that can change at run time (see applySettings()).
struct TimerSettings {
  String  name;
  uint16_t alertMin = 0;          // 0 = no periodic alert
  uint8_t  beeps = 1;
  int8_t   alertId = -1;          // CounterTimer event id of the alert
};

static TimerSettings g_cfg[TIMER_COUNT];
static bool     g_sound = true;
static bool     g_remote = true;
static uint32_t g_alertLedMs = 5000;

// -------------------------------------------------------------- objects ---

Adafruit_SSD1306 display(128, 64, &Wire, -1);
LEDSignal leds(4, PIN_LEDS);
SK::BinaryCodeScanner scanner(KEY_PINS, 4);
SK::Manager keys;
SHNWebPanel panel;

CounterTimer timers[TIMER_COUNT];
CounterTimerEsp32Backend backends[TIMER_COUNT];     // one dispatcher task per timer

// ---------------------------------------------------------------- state ---

static uint32_t g_alertUntil[TIMER_COUNT] = {0, 0, 0};
static char     g_toast[24] = "";
static uint32_t g_toastUntil = 0;

enum Health : uint8_t { HEALTH_OK, HEALTH_WARNING, HEALTH_ERROR };
static Health      g_health = HEALTH_OK;
static const char* g_healthReason = "All systems normal";

enum Source : uint8_t { SRC_KEYPAD, SRC_WEB };
static const char* const SRC_NAME[] = {"keypad", "web"};

// ------------------------------------------------------------ event log ---

struct LogEntry {
  uint32_t sec;                   // uptime in seconds
  char     text[48];
};

static const uint8_t LOG_MAX = 30;
static LogEntry g_log[LOG_MAX];
static uint8_t  g_logHead = 0;    // next slot to write
static uint8_t  g_logCount = 0;

static void logEvent(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// Only called from loop() context (keys, web actions, queue handler).
static void logEvent(const char* fmt, ...) {
  char text[48];
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, sizeof(text), fmt, args);
  va_end(args);

  Serial.println(text);
  LogEntry& entry = g_log[g_logHead];
  entry.sec = millis() / 1000;
  strncpy(entry.text, text, sizeof(entry.text) - 1);
  entry.text[sizeof(entry.text) - 1] = '\0';
  g_logHead = (uint8_t)((g_logHead + 1) % LOG_MAX);
  if (g_logCount < LOG_MAX) g_logCount++;
}

// ------------------------------------------------- events from the timer ---

static QueueHandle_t g_events = nullptr;

// Runs in a CounterTimer dispatcher task: only post the timer index.
static void postAlert(void* arg) {
  const uint8_t index = (uint8_t)(uintptr_t)arg;
  xQueueSend(g_events, &index, 0);
}

// Replace the periodic alert of a timer after its interval was changed.
static void rescheduleAlert(uint8_t i) {
  if (g_cfg[i].alertId >= 0) {
    timers[i].removeEvent(g_cfg[i].alertId);
    g_cfg[i].alertId = -1;
  }
  if (g_cfg[i].alertMin > 0) {
    g_cfg[i].alertId = timers[i].every((uint32_t)g_cfg[i].alertMin * 60000UL,
                                       postAlert, (void*)(uintptr_t)i);
  }
}

// ---------------------------------------------------------------- buzzer ---

static uint16_t g_beepOn = 0;
static uint16_t g_beepGap = 0;
static uint8_t  g_beepLeft = 0;
static bool     g_beepActive = false;
static uint32_t g_beepStamp = 0;

static void beep(uint16_t onMs, uint8_t count = 1, uint16_t gapMs = 100) {
  if (!g_sound) return;
  g_beepOn = onMs;
  g_beepGap = gapMs;
  g_beepLeft = count;
  g_beepActive = false;
  g_beepStamp = millis() - gapMs;
}

static void updateBuzzer() {
  const uint32_t now = millis();
  if (g_beepActive) {
    if (now - g_beepStamp >= g_beepOn) {
      digitalWrite(PIN_BUZZER, LOW);
      g_beepActive = false;
      g_beepStamp = now;
    }
  } else if (g_beepLeft > 0 && now - g_beepStamp >= g_beepGap) {
    digitalWrite(PIN_BUZZER, HIGH);
    g_beepActive = true;
    g_beepStamp = now;
    g_beepLeft--;
  }
}

static void toast(const char* text) {
  strncpy(g_toast, text, sizeof(g_toast) - 1);
  g_toast[sizeof(g_toast) - 1] = '\0';
  g_toastUntil = millis() + 1500;
}

// ---------------------------------------------------------- timer commands ---
// One implementation for the keypad and for the web panel; `src` only decides
// what is written to the event log.

static void describe(uint8_t i, const char* what, Source src) {
  char text[16];
  timers[i].formatTime(text, sizeof(text));
  logEvent("%c %s %s (%s)", LABELS[i], what, text, SRC_NAME[src]);
}

static bool cmdStart(uint8_t i, Source src) {
  if (!timers[i].isStopped() || !timers[i].start()) return false;
  g_alertUntil[i] = 0;
  describe(i, "START", src);
  return true;
}

static bool cmdStop(uint8_t i, Source src) {
  if (!timers[i].stop()) return false;
  describe(i, "STOP", src);
  return true;
}

static bool cmdPause(uint8_t i, Source src) {
  if (!timers[i].pause()) return false;
  describe(i, "PAUSE", src);
  return true;
}

static bool cmdResume(uint8_t i, Source src) {
  if (!timers[i].resume()) return false;
  describe(i, "RESUME", src);
  return true;
}

static void cmdReset(uint8_t i, Source src) {
  describe(i, "RESET", src);              // logs the value that is cleared
  timers[i].stop();
  timers[i].reset();
  g_alertUntil[i] = 0;
}

static void allStart(Source src) {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (timers[i].isStopped()) cmdStart(i, src);
  }
}

static void allStop(Source src) {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (!timers[i].isStopped()) cmdStop(i, src);
  }
}

// Pauses every running timer; when none is running, resumes the paused ones.
// Returns true when it paused.
static bool allPauseResume(Source src) {
  bool anyRunning = false;
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (timers[i].isRunning()) anyRunning = true;
  }
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (anyRunning) {
      if (timers[i].isRunning()) cmdPause(i, src);
    } else if (timers[i].isPaused()) {
      cmdResume(i, src);
    }
  }
  return anyRunning;
}

static void allReset(Source src) {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) cmdReset(i, src);
}

// ------------------------------------------------------------- keypad ---

static void startStopKey(uint8_t i, SK::Event event) {
  if (event == SK::Event::Click) {
    if (timers[i].isStopped()) {
      cmdStart(i, SRC_KEYPAD);
      beep(50);
    } else {
      beep(30, 2, 60);                    // "hold to stop"
    }
  } else if (event == SK::Event::HoldMid && !timers[i].isStopped()) {
    cmdStop(i, SRC_KEYPAD);
    beep(120);
  }
}

static void pauseResetKey(uint8_t i, SK::Event event) {
  if (event == SK::Event::Click) {
    if (timers[i].isRunning()) {
      cmdPause(i, SRC_KEYPAD);
      beep(30);
    } else if (timers[i].isPaused()) {
      cmdResume(i, SRC_KEYPAD);
      beep(50);
    } else {
      beep(30, 2, 60);                    // nothing to pause; "hold to reset"
    }
  } else if (event == SK::Event::HoldLong) {
    cmdReset(i, SRC_KEYPAD);
    beep(200);
  }
}

static void onKey(uint8_t key, SK::Event event) {
  if (key >= KEY_FIRST_TIMER && key < KEY_FIRST_TIMER + 2 * TIMER_COUNT) {
    const uint8_t index = (uint8_t)((key - KEY_FIRST_TIMER) / 2);
    if (((key - KEY_FIRST_TIMER) % 2) == 1) pauseResetKey(index, event);
    else                                    startStopKey(index, event);
  } else if (key == KEY_ALL_START) {
    if (event == SK::Event::Click) {
      allStart(SRC_KEYPAD);
      toast("START ALL");
      beep(50);
    } else if (event == SK::Event::HoldMid) {
      allStop(SRC_KEYPAD);
      toast("STOP ALL");
      beep(120);
    }
  } else if (key == KEY_ALL_PAUSE) {
    if (event == SK::Event::Click) {
      toast(allPauseResume(SRC_KEYPAD) ? "PAUSE ALL" : "RESUME ALL");
      beep(40);
    } else if (event == SK::Event::HoldLong) {
      allReset(SRC_KEYPAD);
      toast("RESET ALL");
      beep(200);
    }
  } else if (key == KEY_SOUND && event == SK::Event::Click) {
    g_sound = !g_sound;
    toast(g_sound ? "SOUND ON" : "SOUND OFF");
    beep(60, 2, 60);
    logEvent("Sound %s (keypad)", g_sound ? "ON" : "OFF");
  }
}

// --------------------------------------------------------------- events ---

static void handleEvents() {
  uint8_t index;
  while (xQueueReceive(g_events, &index, 0) == pdTRUE) {
    if (index >= TIMER_COUNT) continue;
    char text[16];
    timers[index].formatTime(text, sizeof(text));
    logEvent("%c ALERT %s", LABELS[index], text);
    g_alertUntil[index] = millis() + g_alertLedMs;
    beep(100, g_cfg[index].beeps, 150);
  }
}

// --------------------------------------------------------------- health ---

static Health checkHealth() {
  Wire.beginTransmission(OLED_ADDRESS);
  if (Wire.endTransmission() != 0) {
    g_healthReason = "Display not answering";
    return HEALTH_ERROR;
  }
  if (scanner.getError() != nullptr) {
    g_healthReason = "Keypad error";
    return HEALTH_ERROR;
  }
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (!backends[i].isStarted()) {
      g_healthReason = "Timer task not running";
      return HEALTH_ERROR;
    }
  }
  if (!g_sound) {
    g_healthReason = "Sound is muted";
    return HEALTH_WARNING;
  }
  if (ESP.getFreeHeap() < LOW_HEAP_BYTES) {
    g_healthReason = "Low memory";
    return HEALTH_WARNING;
  }
  g_healthReason = "All systems normal";
  return HEALTH_OK;
}

// ----------------------------------------------------------------- LEDs ---

static void updateLeds() {
  const uint32_t now = millis();
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    CounterTimer& t = timers[i];
    if ((int32_t)(g_alertUntil[i] - now) > 0) leds.blink(i, LEDColors::Cyan, 120, 120);
    else if (t.isRunning())                   leds.solid(i, LEDColors::Green);
    else if (t.isPaused())                    leds.blink(i, LEDColors::Orange, 500, 500);
    else if (t.elapsedUs() > 0)               leds.solid(i, LEDColors::Blue);
    else                                      leds.off(i);
  }
  switch (g_health) {
    case HEALTH_OK:      leds.play(3, PATTERN_ALIVE, LEDColors::Green); break;
    case HEALTH_WARNING: leds.setStatus(3, STATUS_WARNING);             break;
    case HEALTH_ERROR:   leds.setStatus(3, STATUS_CRITICAL);            break;
  }
}

// -------------------------------------------------------------- drawing ---

static void drawStateIcon(uint8_t i, int16_t x, int16_t y) {
  CounterTimer& t = timers[i];
  if (t.isRunning()) {
    display.fillTriangle(x, y, x, y + 9, x + 8, y + 4, SSD1306_WHITE);
  } else if (t.isPaused()) {
    display.fillRect(x, y, 3, 9, SSD1306_WHITE);
    display.fillRect(x + 5, y, 3, 9, SSD1306_WHITE);
  } else if (t.elapsedUs() > 0) {
    display.fillRect(x, y, 8, 9, SSD1306_WHITE);
  } else {
    display.drawRect(x, y, 8, 9, SSD1306_WHITE);
  }
}

static void drawRow(uint8_t i) {
  const int16_t y = i * 21 + 2;
  const bool alert = (int32_t)(g_alertUntil[i] - millis()) > 0;

  display.setTextSize(2);
  display.setCursor(0, y);
  display.print(LABELS[i]);

  char text[16];
  timers[i].formatTime(text, sizeof(text));
  display.setCursor(15, y);
  display.print(text);

  drawStateIcon(i, 116, y + 4);
  if (alert && ((millis() / 250) % 2 == 0)) {
    display.drawRect(0, y - 2, 128, 20, SSD1306_WHITE);
  }
}

static void drawToast() {
  if ((int32_t)(g_toastUntil - millis()) <= 0 || g_toast[0] == '\0') return;
  const int16_t w = (int16_t)(strlen(g_toast) * 6 + 12);
  const int16_t x = (128 - w) / 2;
  display.fillRect(x, 24, w, 16, SSD1306_BLACK);
  display.drawRect(x, 24, w, 16, SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(x + 6, 28);
  display.print(g_toast);
}

static void drawScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  for (uint8_t i = 0; i < TIMER_COUNT; i++) drawRow(i);
  drawToast();
  display.display();
}

static void showWelcome() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(10, 8);
  display.print("SURGICAL");
  display.setCursor(10, 28);
  display.print("TIMER x3");
  display.setTextSize(1);
  display.setCursor(30, 52);
  display.print("Starting...");
  display.display();
}

static void showWebInfo(const String& host) {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("WEB PANEL");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);
  display.setCursor(0, 16);
  display.print("Wi-Fi: ");
  display.print(host.c_str());
  display.setCursor(0, 28);
  display.print("http://");
  display.print(WiFi.softAPIP().toString().c_str());
  display.setCursor(0, 40);
  display.print("http://");
  display.print(host.c_str());
  display.print(".local");
  display.display();
}

// -------------------------------------------------------- web panel glue ---

// Runs in the web server task: check values only, never touch hardware.
static bool validateConfig(const JsonDocument& c, String& error) {
  const String name = c["device"]["name"].as<String>();
  if (name.length() < 1 || name.length() > 31) { error = "Host name must be 1-31 characters."; return false; }
  for (size_t k = 0; k < name.length(); k++) {
    const char ch = name[k];
    if (!isalnum((unsigned char)ch) && ch != '-') { error = "Host name: letters, digits and '-' only."; return false; }
  }
  const size_t pass = c["device"]["apPassword"].as<String>().length();
  if (pass < 8 || pass > 63) { error = "Access point password must be 8-63 characters."; return false; }

  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    JsonVariantConst s = c[SECTION[i]];
    const size_t len = s["name"].as<String>().length();
    if (len < 1 || len > 20) { error = "Timer names must be 1-20 characters."; return false; }
    const int minutes = s["alertMin"];
    if (minutes < 0 || minutes > 720) { error = "Alert interval must be 0-720 minutes (0 = off)."; return false; }
    const int beeps = s["beeps"];
    if (beeps < 1 || beeps > 5) { error = "Alert beeps must be 1-5."; return false; }
  }

  JsonVariantConst ui = c["ui"];
  const int brightness = ui["brightness"];
  const int ledSec = ui["alertLedSec"];
  const int stopHold = ui["stopHoldMs"];
  const int resetHold = ui["resetHoldMs"];
  if (brightness < 10 || brightness > 255) { error = "LED brightness must be 10-255."; return false; }
  if (ledSec < 1 || ledSec > 60) { error = "Alert LED time must be 1-60 s."; return false; }
  if (stopHold < 300 || stopHold > 3000) { error = "Stop hold time must be 300-3000 ms."; return false; }
  if (resetHold < 800 || resetHold > 4000 || resetHold < stopHold + 300) {
    error = "Reset hold time must be 800-4000 ms and at least 300 ms longer than the stop hold time.";
    return false;
  }
  return true;
}

// Called by the panel in loop() after a successful save, and by setup().
static void applySettings(const JsonDocument& cfg) {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    JsonVariantConst s = cfg[SECTION[i]];
    g_cfg[i].name = (const char*)(s["name"] | "Timer");
    g_cfg[i].alertMin = (uint16_t)(s["alertMin"] | 0);
    g_cfg[i].beeps = (uint8_t)(s["beeps"] | 1);
    rescheduleAlert(i);
  }

  JsonVariantConst ui = cfg["ui"];
  g_sound = ui["sound"] | true;
  g_remote = ui["remote"] | true;
  g_alertLedMs = (uint32_t)(ui["alertLedSec"] | 5) * 1000UL;
  leds.setBrightness((uint8_t)(ui["brightness"] | 80));

  // Hold times of the keypad: stop (mid hold) and reset (long hold).
  SK::Config kc = keys.getConfig();
  kc.midPressTime = (uint32_t)(ui["stopHoldMs"] | 500);
  kc.longPressTime = (uint32_t)(ui["resetHoldMs"] | 1500);
  kc.veryLongPressTime = kc.longPressTime + 2000;
  keys.setConfig(kc);

  Serial.println("Settings applied");
}

static const char* stateName(uint8_t i) {
  if (timers[i].isRunning()) return "run";
  if (timers[i].isPaused()) return "pause";
  return timers[i].elapsedUs() > 0 ? "stop" : "idle";
}

// Called by the panel in loop(). Fills the live data of the "Timers" page and
// the dashboard cards.
static void fillStatus(JsonObject status) {
  JsonObject sg = status["surgical"].to<JsonObject>();
  sg["remote"] = g_remote;
  sg["sound"] = g_sound;
  sg["health"] = (g_health == HEALTH_OK) ? "ok" : (g_health == HEALTH_WARNING) ? "warn" : "error";
  sg["healthText"] = g_healthReason;

  JsonArray timerList = sg["timers"].to<JsonArray>();
  JsonArray cards = status["cards"].to<JsonArray>();

  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    char text[16];
    timers[i].formatTime(text, sizeof(text));
    const char* state = stateName(i);

    JsonObject t = timerList.add<JsonObject>();
    t["label"] = String(LABELS[i]);
    t["name"] = g_cfg[i].name;
    t["state"] = state;
    t["ms"] = timers[i].elapsedMs();
    t["text"] = String(text);
    t["alertMin"] = g_cfg[i].alertMin;

    JsonObject c = cards.add<JsonObject>();
    c["label"] = String(LABELS[i]) + " - " + g_cfg[i].name;
    c["value"] = String(text);
    String sub = timers[i].isRunning() ? "Running" : timers[i].isPaused() ? "Paused"
               : timers[i].elapsedUs() > 0 ? "Stopped" : "Ready";
    if (g_cfg[i].alertMin > 0) sub += " - alert every " + String(g_cfg[i].alertMin) + " min";
    c["sub"] = sub;
    c["kind"] = timers[i].isRunning() ? "ok" : timers[i].isPaused() ? "warn" : "off";
  }

  JsonObject h = cards.add<JsonObject>();
  h["label"] = "System";
  h["value"] = (g_health == HEALTH_OK) ? "OK" : (g_health == HEALTH_WARNING) ? "Warning" : "Error";
  h["sub"] = g_healthReason;
  h["kind"] = (g_health == HEALTH_OK) ? "ok" : "warn";

  JsonArray events = sg["events"].to<JsonArray>();
  for (uint8_t k = 0; k < g_logCount; k++) {          // newest first
    const LogEntry& e = g_log[(g_logHead + LOG_MAX - 1 - k) % LOG_MAX];
    JsonArray row = events.add<JsonArray>();
    row.add(e.sec);
    row.add((const char*)e.text);
  }

  JsonArray info = status["info"].to<JsonArray>();
  JsonArray row = info.add<JsonArray>();
  row.add("Remote control");
  row.add(g_remote ? "Allowed" : "Disabled");
  row = info.add<JsonArray>();
  row.add("Sound");
  row.add(g_sound ? "On" : "Muted");
  row = info.add<JsonArray>();
  row.add("Free heap");
  row.add(String(ESP.getFreeHeap() / 1024) + " KB");
  row = info.add<JsonArray>();
  row.add("CounterTimer");
  row.add(COUNTERTIMER_VERSION);
}

// POST /api/action/timer   {"id": 0..2 or -1 for all, "cmd": "start|stop|pause|resume|reset"}
static void onTimerAction(JsonVariantConst d) {
  if (!g_remote) {
    logEvent("Web command refused (remote control off)");
    beep(40, 2, 60);
    return;
  }
  const char* cmd = d["cmd"] | "";
  const int id = d["id"] | -2;
  if (id < -1 || id >= (int)TIMER_COUNT) return;

  if (id == -1) {
    if (strcmp(cmd, "start") == 0)        allStart(SRC_WEB);
    else if (strcmp(cmd, "stop") == 0)    allStop(SRC_WEB);
    else if (strcmp(cmd, "pause") == 0)   allPauseResume(SRC_WEB);
    else if (strcmp(cmd, "reset") == 0)   allReset(SRC_WEB);
    else return;
  } else {
    const uint8_t i = (uint8_t)id;
    if (strcmp(cmd, "start") == 0)        cmdStart(i, SRC_WEB);
    else if (strcmp(cmd, "stop") == 0)    cmdStop(i, SRC_WEB);
    else if (strcmp(cmd, "pause") == 0)   cmdPause(i, SRC_WEB);
    else if (strcmp(cmd, "resume") == 0)  cmdResume(i, SRC_WEB);
    else if (strcmp(cmd, "reset") == 0)   cmdReset(i, SRC_WEB);
    else return;
  }
  toast("WEB COMMAND");                   // the room can see that it came from the web
  beep(20);
}

static void onClearLog(JsonVariantConst) {
  g_logCount = 0;
  g_logHead = 0;
  logEvent("Log cleared");
}

static void startWifi(const JsonDocument& cfg, const String& host) {
  JsonVariantConst n = cfg["network"];
  WiFi.mode(WIFI_AP_STA);
  WiFi.setHostname(host.c_str());

  if (!n["wifiDhcp"].as<bool>()) {
    IPAddress ip, mask, gateway, dns;
    if (ip.fromString(n["wifiIp"] | "") && mask.fromString(n["wifiMask"] | "")) {
      gateway.fromString(n["wifiGw"] | "");
      dns.fromString(n["wifiDns"] | "");
      WiFi.config(ip, gateway, mask, dns);
    }
  }
  String ssid = n["wifiSsid"] | "";
  if (ssid.length()) WiFi.begin(ssid.c_str(), n["wifiPass"] | "");
  WiFi.softAP(host.c_str(), cfg["device"]["apPassword"] | "change-me-123");   // 192.168.4.1
}

static void checkFactoryButton() {
  static uint32_t pressedAt = 0;
  if (digitalRead(PIN_FACTORY) != LOW) { pressedAt = 0; return; }
  if (!pressedAt) pressedAt = millis();
  else if (millis() - pressedAt > 10000) panel.factoryReset();
}

// ------------------------------------------------------ serial commands ---

static void printHelp() {
  Serial.println("Serial commands: h = help, s = sound on/off, l = log, r = reset all");
}

static void logStatus() {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    char text[24];
    timers[i].formatTime(text, sizeof(text));
    Serial.printf("Timer %c (%s) [%s] %s\n", LABELS[i], g_cfg[i].name.c_str(), stateName(i), text);
  }
}

static void handleSerial() {
  while (Serial.available() > 0) {
    switch (Serial.read()) {
      case 'h': printHelp(); break;
      case 's': g_sound = !g_sound; Serial.println(g_sound ? "Sound ON" : "Sound OFF"); break;
      case 'l': logStatus(); break;
      case 'r': allReset(SRC_KEYPAD); break;
      default: break;
    }
  }
}

// ----------------------------------------------------------- setup/loop ---

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("SurgicalTripleTimer_WebPanel");

  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_FACTORY, INPUT_PULLUP);

  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  Wire.setClock(400000);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS)) {
    Serial.println("SSD1306 initialisation failed");
    while (true) delay(1000);
  }
  showWelcome();

  leds.begin(true);
  leds.setBrightness(80);

  scanner.begin();
  SK::Config kc;
  kc.debounceTime = 30;
  kc.enableDoubleClick = false;
  kc.midPressTime = 500;                 // replaced by the web setting below
  kc.longPressTime = 1500;
  kc.veryLongPressTime = 3500;
  keys.setConfig(kc);
  keys.setEventCallback(onKey);

  // 1. Register everything before panel.begin().
  panel.addDefaults(DEFAULTS);
  panel.addSecret("device.apPassword");
  panel.requireReboot("device");
  panel.onValidate(validateConfig);
  panel.onApply(applySettings);
  panel.onStatus(fillStatus);
  panel.onAction("timer", onTimerAction);
  panel.onAction("clear_log", onClearLog);
  panel.onBeforeRestart([]() { Serial.println("Restarting..."); });
  panel.onFactoryReset([]() { Serial.println("Restoring factory settings..."); });

  // 2. Load the settings.
  PanelInfo info;
  info.deviceId = "STT";
  info.deviceName = "Surgical Triple Timer";
  info.deviceDesc = "Three independent surgical timers";
  info.vendor = "SHN";
  info.about = "Three independent timers with keypad, OLED, LED status and web panel.";
  panel.begin(info);

  JsonDocument cfg;
  panel.getConfig(cfg);

  // 3. Timers with background dispatch; then apply the settings to them.
  g_events = xQueueCreate(16, sizeof(uint8_t));
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    timers[i].setMode(CounterTimer::Mode::CountUp);
    timers[i].setPrecision(CounterTimer::Precision::Seconds);
    timers[i].setFormat("%h:%M:%S");
    timers[i].setBackend(&backends[i]);
    if (!backends[i].begin(3072, 2)) {
      Serial.printf("Could not start the dispatcher task of timer %c\n", LABELS[i]);
      while (true) delay(1000);
    }
  }
  applySettings(cfg);                    // onApply is not called at boot

  // 4. Network and web server.
  const String host = cfg["device"]["name"].as<String>();
  startWifi(cfg, host);
  MDNS.begin(host.c_str());
  panel.startServer(host);

  g_health = checkHealth();
  showWebInfo(host);
  beep(50, 2, 100);
  printHelp();
  delay(2500);
  logEvent("System ready");
}

void loop() {
  panel.loop();                          // web server, apply, status, actions
  keys.update(scanner.scan(), millis());
  handleEvents();
  updateBuzzer();
  handleSerial();
  checkFactoryButton();

  static uint32_t lastHealth = 0;
  if (millis() - lastHealth >= 1000) {
    lastHealth = millis();
    g_health = checkHealth();
  }

  static uint32_t lastDraw = 0;
  if (millis() - lastDraw >= 100) {
    lastDraw = millis();
    updateLeds();
    drawScreen();
  }
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 board.");
  delay(5000);
}

#endif
