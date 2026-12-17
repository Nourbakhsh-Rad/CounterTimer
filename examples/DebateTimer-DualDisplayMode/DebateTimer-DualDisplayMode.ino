/*
  DebateTimer-DualDisplayMode   (ESP32 only)

  Timer for debates, talks and presentations: presets, four display modes,
  alert levels with sound and light signals, overtime counting and a settings
  menu. Controlled by a 4-bit binary keypad; the four WS2812B LEDs act as a
  signal light that is visible from the stage.

  Built on the ESP32 background dispatch (see Esp32BackgroundDispatch): the
  "half time", "1 minute", "10 seconds" and "time up" events come from the
  CounterTimer backend task and are handed to loop() through a FreeRTOS queue.
  Overtime is a second, count-up CounterTimer that starts when the main
  countdown finishes.

  Libraries: Adafruit GFX, Adafruit SSD1306, LEDSignal (needs Adafruit
  NeoPixel), SmartKey, CounterTimer. Arduino-ESP32 core 3.x.

  ---------------------------------------------------------------------------
  WIRING
    SSD1306 128x64 (I2C, 0x3C)   SDA = GPIO 21, SCL = GPIO 22
    4x WS2812B (chained)         DIN = GPIO 4
    Binary keypad, 4 bits        bit0..bit3 = GPIO 16, 17, 18, 19 (internal
                                 pull-ups, active low, code 0 = no key,
                                 keys send codes 1..10)
    Active buzzer                GPIO 25 (HIGH = sound)

  KEYS (change the KEY_* codes below to match your keypad)
    1  click  Start / Pause / Resume       (in the menu: back)
       hold 1 s  Stop and reset
    2  click  Mark a round (running)  /  next display mode (stopped)
       hold 0.5 s  Open / close the settings menu
    3  click  Previous preset (stopped)  /  menu: previous item
    4  click  Next preset (stopped)      /  menu: next item
    5  click  Mute / unmute              /  menu: change the selected item
    6  click  Custom preset: +10 s (stopped, holding repeats)
    7  click  Custom preset: -10 s

  DISPLAY MODES   Dual (elapsed + remaining), Elapsed, Remaining, Progress bar

  ALERT LEVELS and signal light (all four LEDs)
    Normal    green          more than half of the time left
    Warning   yellow         less than half left               (beep)
    Critical  orange         last minute                       (2 beeps)
    Final     red blink      last 10 seconds                   (3 beeps)
    Overtime  fast red blink time is up, overtime counts up    (long alarm)
    Paused    blue blink     Stopped: blue breathing
  ---------------------------------------------------------------------------
*/

#if defined(ARDUINO_ARCH_ESP32)

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <LEDSignal.h>
#include <SmartKey.h>
#include <CounterTimer.h>
#include <CounterTimerEsp32.h>

namespace SK = SmartKey;

// ----------------------------------------------------------------- pins ---

static const uint8_t PIN_OLED_SDA = 21;
static const uint8_t PIN_OLED_SCL = 22;
static const uint8_t OLED_ADDRESS = 0x3C;
static const uint8_t PIN_LEDS     = 4;
static const uint8_t PIN_BUZZER   = 25;
static const uint8_t KEY_PINS[4]  = {16, 17, 18, 19};

enum KeyCode : uint8_t {
  KEY_START  = 1,
  KEY_ROUND  = 2,
  KEY_UP     = 3,
  KEY_DOWN   = 4,
  KEY_SELECT = 5,
  KEY_PLUS   = 6,
  KEY_MINUS  = 7
};

// -------------------------------------------------------------- presets ---

struct Preset {
  const char* name;
  uint16_t seconds;
};

static Preset PRESETS[] = {
  {"Opening 3m", 180},
  {"Main 5m", 300},
  {"Rebuttal 2m", 120},
  {"Cross-Ex 3m", 180},
  {"Closing 2m", 120},
  {"Custom", 60}              // adjustable with keys 6 and 7
};
static const uint8_t PRESET_COUNT = sizeof(PRESETS) / sizeof(PRESETS[0]);
static const uint8_t CUSTOM_PRESET = PRESET_COUNT - 1;

enum class DisplayMode : uint8_t { Dual, Elapsed, Remaining, Progress };
static const char* const MODE_NAMES[] = {"Dual", "Elapsed", "Remain", "Progress"};

enum class Alert : uint8_t { Normal, Warning, Critical, Final, Overtime };

// -------------------------------------------------------------- objects ---

Adafruit_SSD1306 display(128, 64, &Wire, -1);
LEDSignal leds(4, PIN_LEDS);
SK::BinaryCodeScanner scanner(KEY_PINS, 4);
SK::Manager keys;

// Main countdown (background dispatch) and the overtime stopwatch.
CounterTimer timer(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
CounterTimerEsp32Backend backend;
CounterTimer overtime(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);

// ---------------------------------------------------------------- state ---

static uint8_t     g_preset = 0;
static DisplayMode g_displayMode = DisplayMode::Dual;
static bool        g_allowOvertime = true;
static bool        g_sound = true;
static bool        g_menu = false;
static uint8_t     g_menuItem = 0;
static bool        g_blink = false;
static char        g_toast[24] = "";
static uint32_t    g_toastUntil = 0;

static const char* const MENU_LABELS[] = {"Preset:", "Display:", "Overtime:", "Alerts:"};
static const uint8_t MENU_ITEMS = 4;

// ------------------------------------------------- events from the timer ---

enum UiEvent : uint8_t { EVT_HALF = 1, EVT_ONE_MINUTE, EVT_TEN_SECONDS, EVT_TIME_UP };

static QueueHandle_t g_events = nullptr;

// Runs in the CounterTimer dispatcher task: only post a message.
static void postEvent(void* arg) {
  const uint8_t evt = (uint8_t)(uintptr_t)arg;
  xQueueSend(g_events, &evt, 0);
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
  g_toastUntil = millis() + 2000;
}

// --------------------------------------------------------------- presets ---

// Load a preset and register the warning events that fit its length.
static void loadPreset(uint8_t index) {
  g_preset = index;
  const uint32_t target = (uint32_t)PRESETS[index].seconds * 1000UL;

  timer.reset();
  overtime.reset();
  timer.setTargetMs(target);

  timer.clearEvents();
  const uint32_t half = target / 2;
  if (half > 5000 && half != 60000 && half != 10000) {
    timer.atRemaining(half, postEvent, (void*)(uintptr_t)EVT_HALF);
  }
  if (target > 60000) {
    timer.atRemaining(60000, postEvent, (void*)(uintptr_t)EVT_ONE_MINUTE);
  }
  if (target > 10000) {
    timer.atRemaining(10000, postEvent, (void*)(uintptr_t)EVT_TEN_SECONDS);
  }
  timer.onFinish(postEvent, (void*)(uintptr_t)EVT_TIME_UP);

  Serial.printf("Preset: %s (%u s)\n", PRESETS[index].name, PRESETS[index].seconds);
}

// ------------------------------------------------------------- alert level ---

static Alert currentAlert() {
  if (timer.hasFinished()) return Alert::Overtime;
  if (timer.isStopped()) return Alert::Normal;        // idle, nothing running
  const uint32_t remaining = timer.remainingMs();
  const uint32_t total = timer.targetMs();
  if (remaining <= 10000) return Alert::Final;
  if (remaining <= 60000) return Alert::Critical;
  if (remaining < total / 2) return Alert::Warning;
  return Alert::Normal;
}

// -------------------------------------------------------------- actions ---

static void actStartPause() {
  if (g_menu) {
    g_menu = false;
    return;
  }
  beep(30);
  if (timer.isStopped()) {
    overtime.reset();
    timer.start();
    Serial.println("START");
  } else if (timer.isRunning()) {
    timer.pause();
    Serial.println("PAUSE");
  } else {
    timer.resume();
    Serial.println("RESUME");
  }
}

static void actStopReset() {
  beep(100);
  timer.stop();
  timer.reset();
  overtime.reset();
  Serial.println("STOP and RESET");
}

static void actRoundOrMode() {
  beep(30);
  if (g_menu) return;
  if (timer.isStopped()) {
    g_displayMode = (DisplayMode)(((uint8_t)g_displayMode + 1) % 4);
    toast(MODE_NAMES[(uint8_t)g_displayMode]);
  } else if (timer.lap()) {
    CounterTimerLap lap;
    timer.getLastLap(lap);
    char when[16];
    char text[24];
    CounterTimer::formatPattern(lap.totalUs, "%2m:%S", CounterTimer::Precision::Seconds,
                                false, when, sizeof(when));
    snprintf(text, sizeof(text), "Round %lu @ %s", (unsigned long)lap.number, when);
    toast(text);
    Serial.println(text);
  }
}

static void changeMenuValue() {
  switch (g_menuItem) {
    case 0:
      if (timer.isStopped()) loadPreset((uint8_t)((g_preset + 1) % PRESET_COUNT));
      else beep(80, 2);
      break;
    case 1:
      g_displayMode = (DisplayMode)(((uint8_t)g_displayMode + 1) % 4);
      break;
    case 2:
      g_allowOvertime = !g_allowOvertime;
      break;
    case 3:
      g_sound = !g_sound;
      break;
  }
}

static void actUp() {
  beep(15);
  if (g_menu) g_menuItem = (uint8_t)((g_menuItem + MENU_ITEMS - 1) % MENU_ITEMS);
  else if (timer.isStopped()) loadPreset((uint8_t)((g_preset + PRESET_COUNT - 1) % PRESET_COUNT));
}

static void actDown() {
  beep(15);
  if (g_menu) g_menuItem = (uint8_t)((g_menuItem + 1) % MENU_ITEMS);
  else if (timer.isStopped()) loadPreset((uint8_t)((g_preset + 1) % PRESET_COUNT));
}

static void actSelect() {
  if (g_menu) {
    beep(15);
    changeMenuValue();
  } else {
    g_sound = !g_sound;
    toast(g_sound ? "Alerts ON" : "Alerts MUTED");
    beep(60, 2, 60);
  }
}

static void actAdjustCustom(int16_t deltaSeconds) {
  if (g_preset != CUSTOM_PRESET || !timer.isStopped()) return;
  int32_t seconds = (int32_t)PRESETS[CUSTOM_PRESET].seconds + deltaSeconds;
  if (seconds < 10) seconds = 10;
  if (seconds > 5999) seconds = 5999;
  PRESETS[CUSTOM_PRESET].seconds = (uint16_t)seconds;
  loadPreset(CUSTOM_PRESET);
  beep(10);
}

static void onKey(uint8_t key, SK::Event event) {
  const bool click = (event == SK::Event::Click);
  const bool repeat = click || (event == SK::Event::HoldRepeat);
  switch (key) {
    case KEY_START:
      if (click) actStartPause();
      else if (event == SK::Event::HoldLong) actStopReset();
      break;
    case KEY_ROUND:
      if (click) actRoundOrMode();
      else if (event == SK::Event::HoldMid) {
        g_menu = !g_menu;
        g_menuItem = 0;
        beep(50, 2, 60);
      }
      break;
    case KEY_UP:     if (click) actUp(); break;
    case KEY_DOWN:   if (click) actDown(); break;
    case KEY_SELECT: if (click) actSelect(); break;
    case KEY_PLUS:   if (repeat) actAdjustCustom(+10); break;
    case KEY_MINUS:  if (repeat) actAdjustCustom(-10); break;
    default: break;
  }
}

// --------------------------------------------------------------- events ---

static void handleEvents() {
  uint8_t evt;
  while (xQueueReceive(g_events, &evt, 0) == pdTRUE) {
    switch (evt) {
      case EVT_HALF:
        Serial.println("Half time");
        toast("HALF TIME");
        beep(200);
        break;
      case EVT_ONE_MINUTE:
        Serial.println("1 minute left");
        toast("1 MINUTE LEFT");
        beep(300, 2, 100);
        break;
      case EVT_TEN_SECONDS:
        Serial.println("10 seconds left");
        toast("10 SECONDS");
        beep(150, 3, 100);
        break;
      case EVT_TIME_UP:
        Serial.println("Time is up");
        beep(500, 3, 200);
        if (g_allowOvertime) {
          overtime.start();
          Serial.println("Overtime started");
        }
        break;
    }
  }
}

// ----------------------------------------------------------------- LEDs ---

// Called every cycle; the helpers are idempotent.
static void updateLeds() {
  if (timer.isPaused()) {
    leds.blinkAll(LEDColors::Blue, 500, 500);
    return;
  }
  if (timer.isStopped() && !timer.hasFinished()) {
    leds.breatheAll(LEDColors::Blue, 3000);
    return;
  }
  switch (currentAlert()) {
    case Alert::Normal:   leds.solidAll(LEDColors::Green);               break;
    case Alert::Warning:  leds.solidAll(LEDColors::Yellow);              break;
    case Alert::Critical: leds.solidAll(LEDColors::Orange);              break;
    case Alert::Final:    leds.blinkAll(LEDColors::Red, 150, 150);       break;
    case Alert::Overtime: leds.blinkAll(LEDColors::Red, 80, 80);         break;
  }
}

// -------------------------------------------------------------- drawing ---

static void drawCentered(const char* text, int16_t y, uint8_t size) {
  int16_t x1, y1;
  uint16_t w, h;
  display.setTextSize(size);
  display.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  display.setCursor((128 - (int16_t)w) / 2, y);
  display.print(text);
}

// Text for the elapsed time of the countdown.
static void elapsedText(char* out, size_t size) {
  CounterTimer::formatPattern(timer.elapsedUs(), "%2m:%S", CounterTimer::Precision::Seconds,
                              false, out, size);
}

// Remaining time, or "+MM:SS" of overtime once the countdown is over.
static void remainingText(char* out, size_t size) {
  if (timer.hasFinished() && g_allowOvertime) {
    overtime.format("+%2m:%S", out, size);
  } else {
    timer.format("%2m:%S", out, size);          // count-down: rounded up
  }
}

static void drawDual(Alert alert) {
  char text[24];

  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print("ELAPSED");
  elapsedText(text, sizeof(text));
  drawCentered(text, 9, 2);
  display.drawFastHLine(0, 27, 128, SSD1306_WHITE);

  display.setTextSize(1);
  display.setCursor(0, 30);
  display.print("REMAINING");

  remainingText(text, sizeof(text));
  int16_t x1, y1;
  uint16_t w, h;
  display.setTextSize(2);
  display.getTextBounds(text, 0, 0, &x1, &y1, &w, &h);
  const int16_t x = (128 - (int16_t)w) / 2;

  if (alert == Alert::Final && !g_blink) return;      // blink in the last 10 s
  if (alert == Alert::Critical || alert == Alert::Final) {
    display.fillRect(x - 2, 38, w + 4, 17, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK);
    display.setCursor(x, 39);
    display.print(text);
    display.setTextColor(SSD1306_WHITE);
  } else {
    display.setCursor(x, 39);
    display.print(text);
  }
}

static void drawSingle(const char* label, bool remaining) {
  char text[24];
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(label);
  if (remaining) remainingText(text, sizeof(text));
  else elapsedText(text, sizeof(text));
  drawCentered(text, 20, 3);
}

static void drawProgress() {
  char text[24];
  remainingText(text, sizeof(text));
  drawCentered(text, 12, 3);

  const uint32_t total = timer.targetMs();
  if (total == 0) return;
  uint32_t percent = (uint32_t)(((uint64_t)timer.elapsedMs() * 100ULL) / total);
  if (percent > 100) percent = 100;

  display.drawRect(10, 42, 108, 10, SSD1306_WHITE);
  display.fillRect(11, 43, (int16_t)(percent * 106 / 100), 8, SSD1306_WHITE);
  snprintf(text, sizeof(text), "%lu%%", (unsigned long)percent);
  display.setTextSize(1);
  display.setTextColor(SSD1306_INVERSE);
  display.setCursor(55, 43);
  display.print(text);
  display.setTextColor(SSD1306_WHITE);
}

static void drawStatusBar(Alert alert) {
  display.setTextSize(1);
  display.setCursor(0, 56);
  display.print(PRESETS[g_preset].name);

  display.setCursor(78, 56);
  if (timer.isRunning()) display.print("RUN");
  else if (timer.isPaused()) display.print("PAUSE");
  else display.print("STOP");

  display.setCursor(110, 56);
  switch (alert) {
    case Alert::Warning:  display.print("!");   break;
    case Alert::Critical: display.print("!!");  break;
    case Alert::Final:    display.print("!!!"); break;
    default: break;
  }
}

static void drawMenu() {
  display.setTextSize(1);
  display.setCursor(30, 0);
  display.print("SETTINGS");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  const char* values[MENU_ITEMS] = {
    PRESETS[g_preset].name,
    MODE_NAMES[(uint8_t)g_displayMode],
    g_allowOvertime ? "ON" : "OFF",
    g_sound ? "ON" : "MUTE"
  };
  for (uint8_t i = 0; i < MENU_ITEMS; i++) {
    const int16_t y = 15 + i * 12;
    display.setCursor(0, y);
    display.print(i == g_menuItem ? '>' : ' ');
    display.setCursor(8, y);
    display.print(MENU_LABELS[i]);
    display.setCursor(66, y);
    display.print(values[i]);
  }
}

static void drawToast() {
  if ((int32_t)(g_toastUntil - millis()) <= 0 || g_toast[0] == '\0') return;
  const int16_t w = (int16_t)(strlen(g_toast) * 6 + 12);
  const int16_t x = (128 - w) / 2;
  display.fillRect(x, 24, w, 16, SSD1306_BLACK);
  display.drawRect(x, 24, w, 16, SSD1306_WHITE);
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);
  display.setCursor(x + 6, 28);
  display.print(g_toast);
}

static void drawScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);

  if (g_menu) {
    drawMenu();
  } else {
    const Alert alert = currentAlert();
    switch (g_displayMode) {
      case DisplayMode::Dual:      drawDual(alert);                  break;
      case DisplayMode::Elapsed:   drawSingle("ELAPSED", false);     break;
      case DisplayMode::Remaining: drawSingle("REMAINING", true);    break;
      case DisplayMode::Progress:  drawProgress();                   break;
    }
    drawStatusBar(alert);
    if (alert == Alert::Overtime && g_blink) {
      display.setTextSize(1);
      display.setCursor(40, 0);
      display.print("OVERTIME");
    }
    drawToast();
  }
  display.display();
}

static void showWelcome() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  drawCentered("DEBATE", 6, 2);
  drawCentered("TIMER", 26, 2);
  drawCentered("Ready...", 50, 1);
  display.display();
}

// ----------------------------------------------------------- setup/loop ---

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("DebateTimer-DualDisplayMode");

  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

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
  SK::Config cfg;
  cfg.debounceTime = 30;
  cfg.enableDoubleClick = false;
  cfg.enableHoldRepeat = true;
  cfg.holdRepeatInterval = 120;
  cfg.midPressTime = 500;
  cfg.longPressTime = 1000;
  cfg.veryLongPressTime = 3000;
  keys.setConfig(cfg);
  keys.setEventCallback(onKey);

  g_events = xQueueCreate(16, sizeof(uint8_t));
  timer.setBackend(&backend);
  if (!backend.begin(3072, 2)) {
    Serial.println("Could not start the dispatcher task");
    while (true) delay(1000);
  }
  timer.setFormat("%2m:%S");
  overtime.setFormat("+%2m:%S");
  loadPreset(0);

  beep(50, 2, 100);
  delay(1500);
  Serial.println("Ready for the debate");
}

void loop() {
  keys.update(scanner.scan(), millis());
  handleEvents();
  updateBuzzer();

  static uint32_t lastBlink = 0;
  if (millis() - lastBlink >= 500) {
    lastBlink = millis();
    g_blink = !g_blink;
  }

  static uint32_t lastDraw = 0;
  if (millis() - lastDraw >= 100) {
    lastDraw = millis();
    updateLeds();
    drawScreen();
  }

  static uint32_t lastLog = 0;
  if (timer.isRunning() && millis() - lastLog >= 2000) {
    lastLog = millis();
    char remaining[16];
    char elapsed[16];
    timer.formatTime(remaining, sizeof(remaining));
    elapsedText(elapsed, sizeof(elapsed));
    Serial.printf("E %s | R %s | %s\n", elapsed, remaining, PRESETS[g_preset].name);
  }
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 board.");
  delay(5000);
}

#endif
