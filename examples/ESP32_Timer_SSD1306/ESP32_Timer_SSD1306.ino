/*
  ESP32_Timer_SSD1306   (ESP32 only)

  Stopwatch and countdown with lap list on a 128x64 OLED, controlled by a
  4-bit binary keypad, with four WS2812B status LEDs and a buzzer.

  Built on the ESP32 background dispatch (see Esp32BackgroundDispatch):
  CounterTimer events run in the backend task and only post small messages
  to a FreeRTOS queue. All drawing, LED and buzzer work happens in loop(), so
  the I2C display is never touched from two tasks.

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
    1  click  Start / Pause / Resume
       hold 1 s  Stop and reset
    2  click  Lap (stopwatch, running)  /  switch mode (stopped)
       hold 0.5 s  Toggle precision 0.1 s <-> 1 s (stopped)
    3  click  Show / hide the lap list
    4  click  Scroll laps up    /  countdown target +10 s (stopped)
    5  click  Scroll laps down  /  countdown target -10 s (stopped)
       (holding 4 or 5 repeats)
    6  click  Next display format (custom CounterTimer patterns)
    7  click  Sound on / off

  LEDS
    0  state: green = running, orange blink = paused, blue breathing = stopped,
       red blink = countdown finished
    1  mode: cyan = stopwatch, purple = countdown
    2  event flash: white = every 10 s, yellow = every 60 s, cyan = lap
    3  heartbeat (system alive)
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

static const uint8_t  PIN_OLED_SDA = 21;
static const uint8_t  PIN_OLED_SCL = 22;
static const uint8_t  OLED_ADDRESS = 0x3C;
static const uint8_t  PIN_LEDS     = 4;
static const uint8_t  PIN_BUZZER   = 25;
static const uint8_t  KEY_PINS[4]  = {16, 17, 18, 19};

// Key codes sent by the keypad.
enum KeyCode : uint8_t {
  KEY_START  = 1,
  KEY_LAP    = 2,
  KEY_LIST   = 3,
  KEY_UP     = 4,
  KEY_DOWN   = 5,
  KEY_FORMAT = 6,
  KEY_SOUND  = 7
};

// -------------------------------------------------------------- objects ---

Adafruit_SSD1306 display(128, 64, &Wire, -1);
LEDSignal leds(4, PIN_LEDS);
SK::BinaryCodeScanner scanner(KEY_PINS, 4);
SK::Manager keys;

CounterTimer timer(CounterTimer::Mode::CountUp, CounterTimer::Precision::Tenths);
CounterTimerEsp32Backend backend;

// ---------------------------------------------------------------- state ---

enum class AppMode : uint8_t { Stopwatch, Countdown };

static AppMode  g_mode = AppMode::Stopwatch;
static uint32_t g_countdownMs = 60000;
static bool     g_showLaps = false;
static uint8_t  g_lapScroll = 0;
static bool     g_sound = true;
static uint8_t  g_style = 0;
static uint32_t g_overlayUntil = 0;       // "TIME'S UP" screen
static uint32_t g_finishLedUntil = 0;     // red blink on LED 0

// Display formats: CounterTimer custom patterns. The fraction token follows
// the selected precision (0.1 s or 1 s).
struct FormatStyle {
  const char* name;
  const char* pattern;
};

static const FormatStyle STYLES[] = {
  {"MM:SS",      "%2m:%S%.F"},
  {"H:MM:SS",    "%h:%M:%S%.F"},
  {"Seconds",    "%6s%.F"},
  {"1h 02m 03s", "%hh %Mm %Ss"}
};
static const uint8_t STYLE_COUNT = sizeof(STYLES) / sizeof(STYLES[0]);

// ------------------------------------------------- events from the timer ---

enum UiEvent : uint8_t { EVT_EVERY_10S = 1, EVT_EVERY_60S, EVT_FINISHED };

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

// Non-blocking: queue `count` beeps of `onMs`, separated by `gapMs`.
static void beep(uint16_t onMs, uint8_t count = 1, uint16_t gapMs = 100) {
  if (!g_sound) return;
  g_beepOn = onMs;
  g_beepGap = gapMs;
  g_beepLeft = count;
  g_beepActive = false;
  g_beepStamp = millis() - gapMs;       // start immediately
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

// -------------------------------------------------------------- actions ---

static void applyMode(AppMode mode) {
  g_mode = mode;
  if (mode == AppMode::Countdown) {
    timer.setMode(CounterTimer::Mode::CountDown);
    timer.setTargetMs(g_countdownMs);
  } else {
    timer.setMode(CounterTimer::Mode::CountUp);
    timer.setTargetMs(0);                       // no limit
  }
  timer.reset();
}

static void actStartPause() {
  if (timer.isStopped()) {
    if (timer.start()) {
      g_showLaps = false;
      g_lapScroll = 0;
      g_overlayUntil = 0;
      g_finishLedUntil = 0;
      beep(30);
      Serial.println("START");
    } else {
      beep(80, 2);
    }
  } else if (timer.isRunning()) {
    timer.pause();
    beep(30);
    Serial.println("PAUSE");
  } else {
    timer.resume();
    beep(30);
    Serial.println("RESUME");
  }
}

static void actStopReset() {
  timer.stop();
  timer.reset();
  g_showLaps = false;
  g_lapScroll = 0;
  g_overlayUntil = 0;
  g_finishLedUntil = 0;
  beep(100);
  Serial.println("STOP and RESET");
}

static void actLapOrMode() {
  beep(30);
  if (timer.isStopped()) {
    applyMode(g_mode == AppMode::Stopwatch ? AppMode::Countdown : AppMode::Stopwatch);
    Serial.println(g_mode == AppMode::Stopwatch ? "Mode: STOPWATCH" : "Mode: COUNTDOWN");
  } else if (g_mode == AppMode::Stopwatch && timer.lap()) {
    char text[72];
    timer.formatLap(timer.lapCount() - 1, text, sizeof(text));
    Serial.println(text);
    leds.flash(2, LEDColors::Cyan, 200);
  }
}

static void actTogglePrecision() {
  if (!timer.isStopped()) {
    beep(80, 2);
    return;
  }
  const bool fine = (timer.precision() == CounterTimer::Precision::Tenths);
  timer.setPrecision(fine ? CounterTimer::Precision::Seconds
                          : CounterTimer::Precision::Tenths);
  beep(30, 2, 60);
}

static void actUpDown(int8_t direction) {
  if (g_showLaps) {
    if (direction < 0 && g_lapScroll > 0) g_lapScroll--;
    if (direction > 0 && g_lapScroll + 5 < timer.lapCount()) g_lapScroll++;
    return;
  }
  if (g_mode == AppMode::Countdown && timer.isStopped()) {
    // "Up" adds time, "down" removes it.
    const int32_t step = (direction < 0) ? 10000 : -10000;
    int32_t target = (int32_t)g_countdownMs + step;
    if (target < 10000) target = 10000;
    if (target > 5999000) target = 5999000;     // 99:59
    g_countdownMs = (uint32_t)target;
    timer.setTargetMs(g_countdownMs);
    timer.reset();
    beep(15);
  }
}

static void actNextFormat() {
  g_style = (uint8_t)((g_style + 1) % STYLE_COUNT);
  timer.setFormat(STYLES[g_style].pattern);
  beep(20);
}

static void actSound() {
  g_sound = !g_sound;
  if (g_sound) beep(60, 2, 60);
  Serial.println(g_sound ? "Sound ON" : "Sound OFF");
}

// ------------------------------------------------------------- keypad ---

// Called by SmartKey from keys.update() in loop().
static void onKey(uint8_t key, SK::Event event) {
  const bool click = (event == SK::Event::Click);
  switch (key) {
    case KEY_START:
      if (click) actStartPause();
      else if (event == SK::Event::HoldLong) actStopReset();
      break;
    case KEY_LAP:
      if (click) actLapOrMode();
      else if (event == SK::Event::HoldMid) actTogglePrecision();
      break;
    case KEY_LIST:
      if (click) {
        g_showLaps = !g_showLaps && timer.lapCount() > 0;
        g_lapScroll = 0;
      }
      break;
    case KEY_UP:
      if (click || event == SK::Event::HoldRepeat) actUpDown(-1);
      break;
    case KEY_DOWN:
      if (click || event == SK::Event::HoldRepeat) actUpDown(+1);
      break;
    case KEY_FORMAT:
      if (click) actNextFormat();
      break;
    case KEY_SOUND:
      if (click) actSound();
      break;
    default:
      break;
  }
}

// --------------------------------------------------------------- events ---

static void handleEvents() {
  uint8_t evt;
  while (xQueueReceive(g_events, &evt, 0) == pdTRUE) {
    switch (evt) {
      case EVT_EVERY_10S:
        beep(50);
        leds.flash(2, LEDColors::White, 80);
        break;
      case EVT_EVERY_60S:
        beep(100, 2);
        leds.flash(2, LEDColors::Yellow, 300);
        break;
      case EVT_FINISHED:
        Serial.println("Countdown finished");
        beep(200, 3, 200);
        g_overlayUntil = millis() + 2000;
        g_finishLedUntil = millis() + 5000;
        break;
    }
  }
}

// ----------------------------------------------------------------- LEDs ---

// Called every cycle. The helpers are idempotent: repeating the same call
// does not restart an animation.
static void updateLeds() {
  const uint32_t now = millis();

  if ((int32_t)(g_finishLedUntil - now) > 0)  leds.blink(0, LEDColors::Red, 150, 150);
  else if (timer.isRunning())                 leds.solid(0, LEDColors::Green);
  else if (timer.isPaused())                  leds.blink(0, LEDColors::Orange, 500, 500);
  else                                        leds.breathe(0, LEDColors::Blue, 3000);

  leds.solid(1, g_mode == AppMode::Stopwatch ? LEDColors::Cyan : LEDColors::Purple);
  leds.play(3, PATTERN_ALIVE, LEDColors::Green);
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

static void drawStateIcon(int16_t x, int16_t y) {
  if (timer.isRunning()) {
    display.fillTriangle(x, y, x, y + 8, x + 7, y + 4, SSD1306_WHITE);
  } else if (timer.isPaused()) {
    display.fillRect(x, y, 3, 8, SSD1306_WHITE);
    display.fillRect(x + 5, y, 3, 8, SSD1306_WHITE);
  } else {
    display.fillRect(x, y, 8, 8, SSD1306_WHITE);
  }
}

static void drawMainScreen() {
  display.setTextSize(1);
  display.setCursor(0, 0);
  display.print(g_mode == AppMode::Stopwatch ? "STOPWATCH" : "COUNTDOWN");
  if (!g_sound) {
    display.setCursor(84, 0);
    display.print("MUTE");
  }
  drawStateIcon(118, 0);
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  char text[24];
  timer.formatTime(text, sizeof(text));           // uses the selected pattern
  drawCentered(text, 20, 2);

  display.setTextSize(1);
  display.setCursor(0, 42);
  display.print(timer.precision() == CounterTimer::Precision::Tenths ? "0.1s  " : "1s  ");
  display.print(STYLES[g_style].name);

  display.setCursor(0, 54);
  if (g_mode == AppMode::Stopwatch) {
    CounterTimerLap lap;
    if (timer.getLastLap(lap)) {
      char lapText[20];
      CounterTimer::formatPattern(lap.lapUs, "%2m:%S%.1F", timer.precision(),
                                  false, lapText, sizeof(lapText));
      display.print("Laps ");
      display.print(timer.lapsRecorded());
      display.print("  last ");
      display.print(lapText);
    }
  } else {
    char targetText[20];
    CounterTimer::formatPattern((uint64_t)g_countdownMs * 1000ULL, "%2m:%S",
                                timer.precision(), false, targetText, sizeof(targetText));
    display.print("Target ");
    display.print(targetText);
  }
}

static void drawLapScreen() {
  display.setTextSize(1);
  display.setCursor(35, 0);
  display.print("LAP TIMES");
  display.drawFastHLine(0, 10, 128, SSD1306_WHITE);

  const uint8_t total = timer.lapCount();
  const uint8_t last = (g_lapScroll + 5 < total) ? (uint8_t)(g_lapScroll + 5) : total;
  for (uint8_t i = g_lapScroll; i < last; i++) {
    CounterTimerLap lap;
    if (!timer.getLap(i, lap)) continue;
    char lapText[20];
    char totalText[20];
    CounterTimer::formatPattern(lap.lapUs, "%2m:%S%.1F", timer.precision(), false,
                                lapText, sizeof(lapText));
    CounterTimer::formatPattern(lap.totalUs, "%h:%M:%S", timer.precision(), false,
                                totalText, sizeof(totalText));
    const int16_t y = 14 + (i - g_lapScroll) * 10;
    display.setCursor(0, y);
    display.print('#');
    display.print(lap.number);
    display.setCursor(30, y);
    display.print(lapText);
    display.setCursor(84, y);
    display.print(totalText);
  }
  if (g_lapScroll > 0) {
    display.setCursor(122, 14);
    display.print('^');
  }
  if (last < total) {
    display.setCursor(122, 54);
    display.print('v');
  }
}

static void drawScreen() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  if ((int32_t)(g_overlayUntil - millis()) > 0) {
    drawCentered("TIME'S", 10, 2);
    drawCentered("UP!", 34, 2);
  } else if (g_showLaps && timer.lapCount() > 0) {
    drawLapScreen();
  } else {
    drawMainScreen();
  }
  display.display();
}

static void showWelcome() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  drawCentered("ESP32", 8, 2);
  drawCentered("TIMER", 28, 2);
  drawCentered("CounterTimer " COUNTERTIMER_VERSION, 52, 1);
  display.display();
}

// ----------------------------------------------------------- setup/loop ---

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("ESP32_Timer_SSD1306");

  pinMode(PIN_BUZZER, OUTPUT);
  digitalWrite(PIN_BUZZER, LOW);

  Wire.begin(PIN_OLED_SDA, PIN_OLED_SCL);
  Wire.setClock(400000);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDRESS)) {
    Serial.println("SSD1306 initialisation failed");
    while (true) delay(1000);
  }
  showWelcome();

  leds.begin(true);                      // LEDSignal runs in its own task
  leds.setBrightness(80);

  // Keypad -> SmartKey. Debounce hides the skew between the four lines.
  scanner.begin();
  SK::Config cfg;
  cfg.debounceTime = 30;
  cfg.enableDoubleClick = false;         // report clicks immediately
  cfg.enableHoldRepeat = true;           // auto-repeat for the up/down keys
  cfg.holdRepeatInterval = 120;
  cfg.midPressTime = 500;
  cfg.longPressTime = 1000;
  cfg.veryLongPressTime = 3000;
  keys.setConfig(cfg);
  keys.setEventCallback(onKey);

  // Timer with background dispatch.
  g_events = xQueueCreate(16, sizeof(uint8_t));
  timer.setBackend(&backend);
  if (!backend.begin(3072, 2)) {
    Serial.println("Could not start the dispatcher task");
    while (true) delay(1000);
  }
  timer.setFormat(STYLES[g_style].pattern);
  timer.every(10000, postEvent, (void*)(uintptr_t)EVT_EVERY_10S);
  timer.every(60000, postEvent, (void*)(uintptr_t)EVT_EVERY_60S);
  timer.onFinish(postEvent, (void*)(uintptr_t)EVT_FINISHED);

  beep(50, 2, 100);
  delay(1500);
  Serial.println("Ready");
}

void loop() {
  keys.update(scanner.scan(), millis());   // keypad events -> onKey()
  handleEvents();                          // messages from the timer task
  updateBuzzer();

  static uint32_t lastDraw = 0;
  if (millis() - lastDraw >= 100) {
    lastDraw = millis();
    updateLeds();
    drawScreen();
  }

  static uint32_t lastLog = 0;
  if (timer.isRunning() && millis() - lastLog >= 1000) {
    lastLog = millis();
    char text[24];
    timer.formatTime(text, sizeof(text));
    Serial.println(text);
  }
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 board.");
  delay(5000);
}

#endif
