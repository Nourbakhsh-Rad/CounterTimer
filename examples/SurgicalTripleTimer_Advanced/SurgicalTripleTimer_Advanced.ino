/*
  SurgicalTripleTimer_Advanced   (ESP32-WROOM and ESP32-S3)

  SurgicalTripleTimer_WebPanel plus
    - optional DS3231 real-time clock, NTP and clock setting from the browser
    - Gregorian or Jalali date (ZamanKit), POSIX time zone
    - optional SSD1306 OLED and optional ILI9341 colour TFT
    - title and value colour of every timer, date and time colour
    - keypad, buzzer, LEDs and displays run in their own task, so a slow web
      client cannot delay them
    - timers survive a restart or a power loss (AppPersist.h)
    - the access point is temporary and the router connection is retried
      slowly (AppNet.h)

  Features and pins: Config.h. Wiring, libraries and usage: README.md.
  This is an example application, not a certified medical device.
*/

#if defined(ARDUINO_ARCH_ESP32)

#include <stdarg.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <Wire.h>
#include <WiFi.h>
#include <ESPmDNS.h>
#include <LEDSignal.h>
#include <SmartKey.h>
#include <SHNWebPanel.h>
#include <CounterTimer.h>
#include <CounterTimerEsp32.h>
#include <ZamanKit.h>          // lets the Arduino IDE find the library

#include "Config.h"
#include "AppLook.h"
#include "AppClock.h"
#include "AppScreen.h"
#include "AppPersist.h"
#include "AppNet.h"

namespace SK = SmartKey;

// ----------------------------------------------------------------- keys ---

static const uint8_t KEY_FIRST_TIMER = 1;     // keys 1..6
static const uint8_t KEY_ALL_START   = 7;
static const uint8_t KEY_ALL_PAUSE   = 8;
static const uint8_t KEY_SOUND       = 9;
static const uint8_t KEY_SYSTEM      = 10;    // click: show IPs, hold: access point on

// ---------------------------------------------------------- configuration ---

static const char    LABELS[TIMER_COUNT] = {'A', 'B', 'C'};
static const char* const SECTION[TIMER_COUNT] = {"timerA", "timerB", "timerC"};
static const uint32_t LOW_HEAP_BYTES = 25000;

// Defaults of every web panel setting (also defines the value types).
static const char DEFAULTS[] = R"json({
  "device": { "name": "surgical-timer", "apPassword": "change-me-123", "apMinutes": 3 },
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

// ----------------------------------------------------------------- lock ---
// The control task (keys, buzzer, LEDs, display) and the web callbacks that
// run in loop() share the data below. Everything that touches it holds this lock.

static SemaphoreHandle_t g_mx = nullptr;

struct Lock {
  Lock()  { xSemaphoreTakeRecursive(g_mx, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(g_mx); }
};

static uint32_t g_infoUntil = 0;    // IP screen; hidden while a timer runs, unless asked for
static bool g_infoForced = false;   // the person asked for it (key 10, BOOT)

// ------------------------------------------------------------ event log ---

struct LogEntry {
  char     when[16];              // "MM/DD HH:MM:SS" or "up H:MM:SS"
  char     text[48];
};

static const uint8_t LOG_MAX = 30;
static LogEntry g_log[LOG_MAX];
static uint8_t  g_logHead = 0;    // next slot to write
static uint8_t  g_logCount = 0;

static void logEvent(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

// The caller holds the lock.
static void logEvent(const char* fmt, ...) {
  char text[48];
  va_list args;
  va_start(args, fmt);
  vsnprintf(text, sizeof(text), fmt, args);
  va_end(args);

  Serial.println(text);
  LogEntry& entry = g_log[g_logHead];
  if (clockValid()) {
    char date[12], now[10];
    clockDateText(date, sizeof(date));
    clockTimeText(now, sizeof(now));
    snprintf(entry.when, sizeof(entry.when), "%s %s", date + 5, now);
  } else {
    const uint32_t up = millis() / 1000;
    snprintf(entry.when, sizeof(entry.when), "up %lu:%02lu:%02lu", (unsigned long)(up / 3600),
             (unsigned long)(up / 60 % 60), (unsigned long)(up % 60));
  }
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

static void showInfo() {
  g_infoForced = true;
  g_infoUntil = millis() + INFO_SCREEN_MS;
}

// Key 10 (hold) and the BOOT button (short press). The caller holds the lock.
static void requestAp(const char* source) {
  netApRequest();
  showInfo();
  toast("ACCESS POINT ON");
  beep(50, 2, 60);
  logEvent("Access point on (%s)", source);
}

static void onKey(uint8_t key, SK::Event event) {
  g_infoUntil = 0;
  g_infoForced = false;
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
  } else if (key == KEY_SYSTEM) {
    if (event == SK::Event::Click) {
      showInfo();
      beep(30);
    } else if (event == SK::Event::HoldMid) {
      requestAp("keypad");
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
  if (screenHasOled() && !screenOledAnswers()) {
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

// ------------------------------------------------------ display and task ---

static uint32_t stateCode(uint8_t i) {
  if (timers[i].isRunning()) return SNAP_RUN;
  if (timers[i].isPaused()) return SNAP_PAUSE;
  return timers[i].elapsedUs() > 0 ? SNAP_STOP : SNAP_IDLE;
}

static bool anyTimerActive() {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (stateCode(i) == SNAP_RUN || stateCode(i) == SNAP_PAUSE) return true;
  }
  return false;
}

// Web panel address, shown at start and when the Wi-Fi situation changes.
static void buildInfo(ScreenModel& m) {
  NetInfo n;
  netInfo(n);
  m.info = true;
  strlcpy(m.infoTitle, "WEB PANEL", sizeof(m.infoTitle));
  if (n.apOn) {
    snprintf(m.infoLine[0], sizeof(m.infoLine[0]), "AP: %s", n.apSsid);
    if (n.apLimited) {
      snprintf(m.infoLine[1], sizeof(m.infoLine[1]), "%s (%lu min)", n.apIp, (unsigned long)((n.apLeftSec + 59) / 60));
    } else {
      strlcpy(m.infoLine[1], n.apIp, sizeof(m.infoLine[1]));
    }
  } else {
    strlcpy(m.infoLine[0], "AP off", sizeof(m.infoLine[0]));
    strlcpy(m.infoLine[1], "Hold key 10 for AP", sizeof(m.infoLine[1]));
  }
  if (!n.staConfigured)  strlcpy(m.infoLine[2], "LAN: not set", sizeof(m.infoLine[2]));
  else if (n.staUp)      snprintf(m.infoLine[2], sizeof(m.infoLine[2]), "LAN: %s", n.staIp);
  else                   strlcpy(m.infoLine[2], "LAN: connecting...", sizeof(m.infoLine[2]));
}

// The caller holds the lock.
static void buildModel(ScreenModel& m) {
  m = {};
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    ScreenRow& r = m.row[i];
    CounterTimer& t = timers[i];
    r.label = LABELS[i];
    snprintf(r.name, sizeof(r.name), "%s", g_cfg[i].name.c_str());
    t.formatTime(r.value, sizeof(r.value));
    const uint32_t code = stateCode(i);
    r.state = code == SNAP_RUN ? ROW_RUN : code == SNAP_PAUSE ? ROW_PAUSE : code == SNAP_STOP ? ROW_STOP : ROW_IDLE;
    r.alert = (int32_t)(g_alertUntil[i] - millis()) > 0;
  }
  clockDateText(m.date, sizeof(m.date));
  clockTimeText(m.time, sizeof(m.time));
  if ((int32_t)(g_toastUntil - millis()) > 0) snprintf(m.toast, sizeof(m.toast), "%s", g_toast);

  static uint32_t seen = 0;
  const uint32_t changes = netChanges();
  if (anyTimerActive() && !g_infoForced) {
    g_infoUntil = 0;                    // do not cover a running timer on our own
  } else if (changes != seen) {
    g_infoUntil = millis() + INFO_SCREEN_MS;
  }
  seen = changes;
  if (g_infoUntil && (int32_t)(g_infoUntil - millis()) > 0) buildInfo(m);
  else g_infoForced = false;
}

// Remember the timers for a restart. The caller holds the lock.
static void persistTick() {
  TimerSnap snap[TIMER_COUNT];
  const uint32_t utc = clockValid() ? (uint32_t)time(nullptr) : 0;
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    snap[i].state = stateCode(i);
    snap[i].elapsedMs = timers[i].elapsedMs();
    snap[i].utc = utc;
  }
  persistUpdate(snap);
}

// Keypad, buzzer, LEDs and display. Runs on the other core than loop(), which
// serves the web panel, and with a higher priority.
static void controlTask(void*) {
  static ScreenModel model;
  uint32_t lastDraw = 0;
  for (;;) {
    bool draw = false;
    {
      Lock lock;
      keys.update(scanner.scan(), millis());
      handleEvents();
      updateBuzzer();
      persistTick();
      if (millis() - lastDraw >= 100) {
        lastDraw = millis();
        updateLeds();
        buildModel(model);
        draw = true;
      }
    }
    if (draw) screenDraw(model);        // slow bus transfers: without the lock
    vTaskDelay(pdMS_TO_TICKS(5));
  }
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
  const int apMinutes = c["device"]["apMinutes"];
  if (apMinutes < 0 || apMinutes > 60) { error = "Access point time must be 0-60 minutes (0 = always on)."; return false; }
  const size_t pass = c["device"]["apPassword"].as<String>().length();
  if (pass < 8 || pass > 63) { error = "Access point password must be 8-63 characters."; return false; }

  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    JsonVariantConst s = c[SECTION[i]];
    const String title = s["name"].as<String>();
    if (title.length() < 1 || title.length() > 20) { error = "Timer names must be 1-20 characters."; return false; }
    for (size_t k = 0; k < title.length(); k++) {
      if (title[k] < 32 || title[k] > 126) { error = "Timer names: English characters only."; return false; }
    }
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
  Lock lock;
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

static String hexColor(uint32_t c) {
  char s[8];
  snprintf(s, sizeof(s), "#%06lX", (unsigned long)(c & 0xFFFFFF));
  return String(s);
}

// Keeps `color` if the value is not "#RRGGBB".
static void readColor(JsonVariantConst v, uint32_t& color) {
  const char* s = v | "";
  if (strlen(s) != 7 || s[0] != '#') return;
  char* end;
  const uint32_t c = strtoul(s + 1, &end, 16);
  if (*end == '\0') color = c;
}

static bool validHost(const char* s) {
  if (strlen(s) >= sizeof(g_ntp.server1)) return false;
  for (; *s; s++) {
    if (!isalnum((unsigned char)*s) && *s != '.' && *s != '-') return false;
  }
  return true;
}

// "ntp": {enabled, server1, server2, minutes}. Invalid values are ignored.
static void readNtp(JsonVariantConst n) {
  if (n.isNull()) return;
  const char* s1 = n["server1"] | "";
  const char* s2 = n["server2"] | "";
  const int minutes = n["minutes"] | (int)g_ntp.minutes;
  const bool enabled = n["enabled"] | g_ntp.enabled;
  if (!validHost(s1) || !validHost(s2) || minutes < 1 || minutes > 1440) return;
  if (!s1[0]) { s1 = s2; s2 = ""; }
  if (enabled && !s1[0]) return;
  g_ntp.enabled = enabled;
  g_ntp.minutes = (uint16_t)minutes;
  strlcpy(g_ntp.server1, s1, sizeof(g_ntp.server1));
  strlcpy(g_ntp.server2, s2, sizeof(g_ntp.server2));
}

// POST /api/action/look   colours, calendar, time zone and NTP
static void onLookAction(JsonVariantConst d) {
  Lock lock;
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    readColor(d["title"][i], g_look.title[i]);
    readColor(d["value"][i], g_look.value[i]);
  }
  readColor(d["date"], g_look.date);
  for (uint8_t i = 0; i < TIMER_COUNT; i++) readColor(d["dim"][i], g_dim[i]);
  readColor(d["time"], g_look.time);
  g_look.jalali = (d["jalali"] | (int)g_look.jalali) ? 1 : 0;
  const char* tz = d["tz"] | "";
  zamankit::TzRule rule;
  if (strlen(tz) < sizeof(g_look.tz) && rule.parse(tz)) strlcpy(g_look.tz, tz, sizeof(g_look.tz));
  readNtp(d["ntp"]);
  lookSave();
  clockApplyTimezone();
  clockStartNtp();
}

// POST /api/action/clock   {"epoch": UTC seconds} or {"y","mo","d","h","mi"} local
static void onClockAction(JsonVariantConst d) {
  Lock lock;
  if (d["syncNow"] | false) {
    clockStartNtp();
    logEvent("NTP sync requested (web)");
    return;
  }
  const uint32_t epoch = d["epoch"] | 0UL;
  const bool ok = epoch ? clockSetUtc((time_t)epoch)
                        : clockSetLocal(d["y"] | 0, d["mo"] | 0, d["d"] | 0, d["h"] | -1, d["mi"] | -1);
  logEvent(ok ? "Clock set (web)" : "Clock value rejected");
}

// Called by the panel in loop(). Fills the live data of the "Timers" page and
// the dashboard cards.
static void fillStatus(JsonObject status) {
  Lock lock;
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
    row.add((const char*)e.when);
    row.add((const char*)e.text);
  }

  char text[12];
  JsonObject ck = sg["clock"].to<JsonObject>();
  clockDateText(text, sizeof(text));
  ck["date"] = String(text);
  clockTimeText(text, sizeof(text));
  ck["time"] = String(text);
  ck["source"] = clockSource();
  ck["rtc"] = clockHasRtc();
  ck["ntpAgo"] = clockNtpAgoSec();

  JsonObject look = sg["look"].to<JsonObject>();
  look["jalali"] = g_look.jalali;
  look["tz"] = (const char*)g_look.tz;
  JsonArray titles = look["title"].to<JsonArray>();
  JsonArray values = look["value"].to<JsonArray>();
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    titles.add(hexColor(g_look.title[i]));
    values.add(hexColor(g_look.value[i]));
  }
  JsonObject ntp = look["ntp"].to<JsonObject>();
  ntp["enabled"] = g_ntp.enabled;
  ntp["server1"] = (const char*)g_ntp.server1;
  ntp["server2"] = (const char*)g_ntp.server2;
  ntp["minutes"] = g_ntp.minutes;
  JsonArray dims = look["dim"].to<JsonArray>();
  for (uint8_t i = 0; i < TIMER_COUNT; i++) dims.add(hexColor(g_dim[i]));
  look["date"] = hexColor(g_look.date);
  look["time"] = hexColor(g_look.time);

  JsonArray info = status["info"].to<JsonArray>();
  JsonArray row = info.add<JsonArray>();
  row.add("Remote control");
  row.add(g_remote ? "Allowed" : "Disabled");
  row = info.add<JsonArray>();
  row.add("Sound");
  row.add(g_sound ? "On" : "Muted");
  NetInfo net;
  netInfo(net);
  row = info.add<JsonArray>();
  row.add("Access point");
  if (!net.apOn) row.add("Off (hold key 10 to enable)");
  else if (net.apLimited) row.add("On, off in " + String(net.apLeftSec / 60) + ":" + (net.apLeftSec % 60 < 10 ? "0" : "") + String(net.apLeftSec % 60));
  else row.add("On");
  row = info.add<JsonArray>();
  row.add("Free heap");
  row.add(String(ESP.getFreeHeap() / 1024) + " KB");
  row = info.add<JsonArray>();
  row.add("CounterTimer");
  row.add(COUNTERTIMER_VERSION);
}

// POST /api/action/timer   {"id": 0..2 or -1 for all, "cmd": "start|stop|pause|resume|reset"}
static void onTimerAction(JsonVariantConst d) {
  Lock lock;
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
  Lock lock;
  g_logCount = 0;
  g_logHead = 0;
  logEvent("Log cleared");
}

static NetSettings netSettings(const JsonDocument& cfg, const String& host) {
  JsonVariantConst n = cfg["network"];
  NetSettings s;
  s.host = host;
  s.apPass = (const char*)(cfg["device"]["apPassword"] | "change-me-123");
  s.apMinutes = (uint16_t)(cfg["device"]["apMinutes"] | 3);
  s.ssid = (const char*)(n["wifiSsid"] | "");
  s.pass = (const char*)(n["wifiPass"] | "");
  s.dhcp = n["wifiDhcp"].as<bool>();
  s.ip = (const char*)(n["wifiIp"] | "");
  s.mask = (const char*)(n["wifiMask"] | "");
  s.gw = (const char*)(n["wifiGw"] | "");
  s.dns = (const char*)(n["wifiDns"] | "");
  return s;
}

// BOOT button (inside the case): a short press switches the access point on again,
// 10 seconds restore the factory settings.
static void checkBootButton() {
  static uint32_t pressedAt = 0;
  if (digitalRead(PIN_FACTORY) == LOW) {
    if (!pressedAt) pressedAt = millis();
    else if (millis() - pressedAt > 10000) panel.factoryReset();
    return;
  }
  if (!pressedAt) return;
  const uint32_t held = millis() - pressedAt;
  pressedAt = 0;
  if (held >= 100 && held < 5000) {
    Lock lock;
    requestAp("BOOT button");
  }
}

// ------------------------------------------------------ serial commands ---

static void printHelp() {
  Serial.println("Serial commands: h = help, s = sound on/off, l = log, r = reset all, i = network and clock info");
}

static void logStatus() {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    char text[24];
    timers[i].formatTime(text, sizeof(text));
    Serial.printf("Timer %c (%s) [%s] %s\n", LABELS[i], g_cfg[i].name.c_str(), stateName(i), text);
  }
}

static void printNetInfo() {
  NetInfo n;
  netInfo(n);
  Serial.printf("[net] access point: %s", n.apOn ? "on" : "off");
  if (n.apOn) Serial.printf(", \"%s\", IP %s%s", n.apSsid, n.apIp, n.apLimited ? "" : ", always on");
  if (n.apLimited) Serial.printf(", %lu s left", (unsigned long)n.apLeftSec);
  Serial.println();
  if (!n.staConfigured) Serial.println("[net] router: not set");
  else if (n.staUp) Serial.printf("[net] router: connected, IP %s\n", n.staIp);
  else Serial.println("[net] router: not connected");
  char date[12], now[10];
  clockDateText(date, sizeof(date));
  clockTimeText(now, sizeof(now));
  Serial.printf("[clock] %s %s, source %s, DS3231 %s\n", date, now, clockSource(), clockHasRtc() ? "found" : "not found");
}

static void handleSerial() {
  while (Serial.available() > 0) {
    switch (Serial.read()) {
      case 'h': printHelp(); break;
      case 's': g_sound = !g_sound; Serial.println(g_sound ? "Sound ON" : "Sound OFF"); break;
      case 'l': logStatus(); break;
      case 'i': printNetInfo(); break;
      case 'r': allReset(SRC_KEYPAD); break;
      default: break;
    }
  }
}

// ----------------------------------------------------------- setup/loop ---

void setup() {
  Serial.begin(115200);
  g_mx = xSemaphoreCreateRecursiveMutex();
  delay(300);
  Serial.println("SurgicalTripleTimer_Advanced");

  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);
  pinMode(PIN_FACTORY, INPUT_PULLUP);

  Wire.begin(PIN_SDA, PIN_SCL);
  Wire.setClock(400000);
  lookLoad();
  clockBegin();
  Serial.printf("[boot] clock: DS3231 %s, time %s\n", clockHasRtc() ? "found" : "not found", clockValid() ? "valid" : "not set");
  screenBegin();
  Serial.printf("[boot] display: OLED %s, TFT %s\n", screenHasOled() ? "found" : "off", USE_TFT ? "on" : "off");
  screenMessage("SURGICAL", "TIMER x3", "", "Starting...");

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
  panel.onAction("look", onLookAction);
  panel.onAction("clock", onClockAction);
  panel.onBeforeRestart([]() { Serial.println("Restarting..."); });
  panel.onFactoryReset([]() { Serial.println("Restoring factory settings..."); lookErase(); persistErase(); });

  // 2. Load the settings.
  PanelInfo info;
  info.deviceId = "STT";
  info.deviceName = "Surgical Triple Timer";
  info.deviceDesc = "Three independent surgical timers";
  info.vendor = "SHN";
  info.about = "Three independent timers with keypad, OLED, LED status and web panel.";
  info.designer = "Sh. Nourbakhsh Rad";
  info.designerContact = "Sh.Nourbakhsh@gmail.com";
  // Not set yet: info.website (link on the logos) and info.contact (support e-mail on About).
  panel.setDefaultPassword("12345678");   // first sign-in must replace it
  Serial.println("[boot] web panel: loading settings");
  panel.begin(info);
  Serial.printf("[boot] web panel: settings loaded%s\n", panel.passwordChangePending() ? " (default password, change required at first sign-in)" : "");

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

  // 4. Timers that were running before a restart.
  persistBegin();
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    uint32_t state;
    uint64_t elapsedMs;
    char note[16];
    if (!persistRestore(i, state, elapsedMs, note, sizeof(note))) continue;
    const CounterTimer::State target = state == SNAP_RUN ? CounterTimer::State::Running
                                     : state == SNAP_PAUSE ? CounterTimer::State::Paused
                                     : CounterTimer::State::Stopped;
    timers[i].restore(target, elapsedMs * 1000ULL);
    char text[16];
    timers[i].formatTime(text, sizeof(text));
    logEvent("%c RESTORED %s %s %s", LABELS[i], stateName(i), text, note);
  }

  // 5. Network, web server and the control task.
  const String host = cfg["device"]["name"].as<String>();
  netOnStaConnected(clockStartNtp);      // NTP needs the router, not the access point
  Serial.println("[boot] network: starting");
  netBegin(netSettings(cfg, host));
  MDNS.begin(host.c_str());
  panel.startServer(host);
  Serial.printf("[boot] web server started: http://%s.local\n", host.c_str());

  g_health = checkHealth();
  beep(50, 2, 100);
  printHelp();
  logEvent("System ready");
  Serial.println("[boot] ready");
  // The web server runs in loop() on this core; keys and display go to the other one.
  const BaseType_t core = ESP.getChipCores() > 1 ? (xPortGetCoreID() == 0 ? 1 : 0) : 0;
  xTaskCreatePinnedToCore(controlTask, "control", 8192, nullptr, 3, nullptr, core);
}

void loop() {
  panel.loop();                          // web server, apply, status, actions
  netLoop();
  clockLoop();
  persistFlush();                        // flash write after a timer changed state
  checkBootButton();
  {
    Lock lock;
    handleSerial();
  }

  static uint32_t lastHealth = 0;
  if (millis() - lastHealth >= 1000) {
    lastHealth = millis();
    const Health health = checkHealth();
    Lock lock;
    g_health = health;
  }
  delay(1);
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 board.");
  delay(5000);
}

#endif
