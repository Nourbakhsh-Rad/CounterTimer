/*
  SurgicalTripleTimer   (ESP32 only)

  Three independent timers for an operating room, for example
    A  main surgery time      (alert every 60 min)
    B  ischemia (tourniquet)  (alert every 10 min)
    C  anaesthesia / drug     (alert every 30 min)
  Every timer has its own two keys, and two more keys control all three timers
  at once. Four WS2812B LEDs show the state of the three timers and the health
  of the system.

  Built on the ESP32 background dispatch (see Esp32BackgroundDispatch): every
  timer has its own CounterTimerEsp32Backend, so the periodic alerts are
  exact even while loop() is busy drawing. The alert events are posted to a
  FreeRTOS queue and handled in loop(), the only place that touches the
  display, the LEDs and the buzzer.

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
    Timer A   1 = start / stop        2 = pause / reset
    Timer B   3 = start / stop        4 = pause / reset
    Timer C   5 = start / stop        6 = pause / reset
    All       7 = start / stop        8 = pause / reset
    Sound     9 = on / off

    Protection against accidental presses (a stopped or reset timer cannot be
    restored, so those actions need a deliberate hold):
      start / stop key   click = START a stopped timer
                         hold 0.5 s = STOP a running or paused timer
      pause / reset key  click = PAUSE a running timer, RESUME a paused one
                         hold 1.5 s = RESET (clears the value)
    Start always begins from zero. A stopped timer keeps showing its final
    value until it is started or reset.
    The "All" keys act on every timer: start starts all stopped timers; hold
    stop stops all; click pause pauses all running timers (or resumes all
    paused ones when none is running); hold reset clears all.

  LEDS
    0, 1, 2  timers A, B, C: green = running, orange blink = paused,
             blue = stopped with a value, off = zero, cyan fast blink = the
             periodic alert of that timer (5 s)
    3        system health: green heartbeat = OK, orange = warning (sound
             muted or low memory), red SOS = error (display not answering,
             keypad fault or a timer task not running)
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

// Key codes: timer i uses KEY_FIRST_TIMER + 2*i (start/stop) and +1 (pause/reset).
static const uint8_t KEY_FIRST_TIMER = 1;     // keys 1..6
static const uint8_t KEY_ALL_START   = 7;
static const uint8_t KEY_ALL_PAUSE   = 8;
static const uint8_t KEY_SOUND       = 9;

// --------------------------------------------------------- configuration ---

static const uint8_t  TIMER_COUNT = 3;
static const char     LABELS[TIMER_COUNT] = {'A', 'B', 'C'};
static const uint32_t ALERT_EVERY_MS[TIMER_COUNT] = {3600000UL, 600000UL, 1800000UL};
static const uint8_t  ALERT_BEEPS[TIMER_COUNT] = {1, 2, 3};
static const uint32_t ALERT_LED_MS = 5000;

// -------------------------------------------------------------- objects ---

Adafruit_SSD1306 display(128, 64, &Wire, -1);
LEDSignal leds(4, PIN_LEDS);
SK::BinaryCodeScanner scanner(KEY_PINS, 4);
SK::Manager keys;

CounterTimer timers[TIMER_COUNT];
CounterTimerEsp32Backend backends[TIMER_COUNT];     // one dispatcher task per timer

// ---------------------------------------------------------------- state ---

static bool     g_sound = true;
static uint32_t g_alertUntil[TIMER_COUNT] = {0, 0, 0};
static char     g_toast[24] = "";
static uint32_t g_toastUntil = 0;

enum Health : uint8_t { HEALTH_OK, HEALTH_WARNING, HEALTH_ERROR };
static Health g_health = HEALTH_OK;

// ------------------------------------------------- events from the timer ---

static QueueHandle_t g_events = nullptr;

// Runs in a CounterTimer dispatcher task: only post the timer index.
static void postAlert(void* arg) {
  const uint8_t index = (uint8_t)(uintptr_t)arg;
  xQueueSend(g_events, &index, 0);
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

// ---------------------------------------------------------- timer actions ---

static void startTimer(uint8_t i) {
  if (timers[i].start()) {
    g_alertUntil[i] = 0;
    Serial.printf("Timer %c: START\n", LABELS[i]);
  }
}

static void stopTimer(uint8_t i) {
  if (timers[i].stop()) Serial.printf("Timer %c: STOP\n", LABELS[i]);
}

static void pauseTimer(uint8_t i) {
  if (timers[i].pause()) Serial.printf("Timer %c: PAUSE\n", LABELS[i]);
}

static void resumeTimer(uint8_t i) {
  if (timers[i].resume()) Serial.printf("Timer %c: RESUME\n", LABELS[i]);
}

static void resetTimer(uint8_t i) {
  timers[i].stop();
  timers[i].reset();
  g_alertUntil[i] = 0;
  Serial.printf("Timer %c: RESET\n", LABELS[i]);
}

// Start / stop key of one timer.
static void startStopKey(uint8_t i, SK::Event event) {
  if (event == SK::Event::Click) {
    if (timers[i].isStopped()) {
      startTimer(i);
      beep(50);
    } else {
      beep(30, 2, 60);                    // "hold to stop"
    }
  } else if (event == SK::Event::HoldMid && !timers[i].isStopped()) {
    stopTimer(i);
    beep(120);
  }
}

// Pause / reset key of one timer.
static void pauseResetKey(uint8_t i, SK::Event event) {
  if (event == SK::Event::Click) {
    if (timers[i].isRunning()) {
      pauseTimer(i);
      beep(30);
    } else if (timers[i].isPaused()) {
      resumeTimer(i);
      beep(50);
    } else {
      beep(30, 2, 60);                    // nothing to pause; "hold to reset"
    }
  } else if (event == SK::Event::HoldLong) {
    resetTimer(i);
    beep(200);
  }
}

// Start / stop key for all timers.
static void allStartStopKey(SK::Event event) {
  if (event == SK::Event::Click) {
    for (uint8_t i = 0; i < TIMER_COUNT; i++) {
      if (timers[i].isStopped()) startTimer(i);
    }
    toast("START ALL");
    beep(50);
  } else if (event == SK::Event::HoldMid) {
    for (uint8_t i = 0; i < TIMER_COUNT; i++) {
      if (!timers[i].isStopped()) stopTimer(i);
    }
    toast("STOP ALL");
    beep(120);
  }
}

// Pause / reset key for all timers.
static void allPauseResetKey(SK::Event event) {
  if (event == SK::Event::Click) {
    bool anyRunning = false;
    for (uint8_t i = 0; i < TIMER_COUNT; i++) {
      if (timers[i].isRunning()) anyRunning = true;
    }
    for (uint8_t i = 0; i < TIMER_COUNT; i++) {
      if (anyRunning) {
        if (timers[i].isRunning()) pauseTimer(i);
      } else if (timers[i].isPaused()) {
        resumeTimer(i);
      }
    }
    toast(anyRunning ? "PAUSE ALL" : "RESUME ALL");
    beep(40);
  } else if (event == SK::Event::HoldLong) {
    for (uint8_t i = 0; i < TIMER_COUNT; i++) resetTimer(i);
    toast("RESET ALL");
    beep(200);
  }
}

// Called by SmartKey from keys.update() in loop().
static void onKey(uint8_t key, SK::Event event) {
  if (key >= KEY_FIRST_TIMER && key < KEY_FIRST_TIMER + 2 * TIMER_COUNT) {
    const uint8_t index = (uint8_t)((key - KEY_FIRST_TIMER) / 2);
    const bool pauseKey = ((key - KEY_FIRST_TIMER) % 2) == 1;
    if (pauseKey) pauseResetKey(index, event);
    else          startStopKey(index, event);
  } else if (key == KEY_ALL_START) {
    allStartStopKey(event);
  } else if (key == KEY_ALL_PAUSE) {
    allPauseResetKey(event);
  } else if (key == KEY_SOUND && event == SK::Event::Click) {
    g_sound = !g_sound;
    toast(g_sound ? "SOUND ON" : "SOUND OFF");
    beep(60, 2, 60);
    Serial.println(g_sound ? "Sound ON" : "Sound OFF");
  }
}

// --------------------------------------------------------------- events ---

static void handleEvents() {
  uint8_t index;
  while (xQueueReceive(g_events, &index, 0) == pdTRUE) {
    if (index >= TIMER_COUNT) continue;
    char text[24];
    timers[index].formatTime(text, sizeof(text));
    Serial.printf("Timer %c alert at %s\n", LABELS[index], text);
    g_alertUntil[index] = millis() + ALERT_LED_MS;
    beep(100, ALERT_BEEPS[index], 150);
  }
}

// --------------------------------------------------------------- health ---

static Health checkHealth() {
  // Error: the display does not answer, the keypad scanner failed or a
  // dispatcher task is not running.
  Wire.beginTransmission(OLED_ADDRESS);
  if (Wire.endTransmission() != 0) return HEALTH_ERROR;
  if (scanner.getError() != nullptr) return HEALTH_ERROR;
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    if (!backends[i].isStarted()) return HEALTH_ERROR;
  }
  // Warning: alerts cannot be heard, or memory is running low.
  if (!g_sound || ESP.getFreeHeap() < 30000) return HEALTH_WARNING;
  return HEALTH_OK;
}

// ----------------------------------------------------------------- LEDs ---

// Called every cycle; the helpers are idempotent.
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
    display.fillRect(x, y, 8, 9, SSD1306_WHITE);          // stopped with a value
  } else {
    display.drawRect(x, y, 8, 9, SSD1306_WHITE);          // zero
  }
}

static void drawRow(uint8_t i) {
  const int16_t y = i * 21 + 2;
  const bool alert = (int32_t)(g_alertUntil[i] - millis()) > 0;

  display.setTextSize(2);
  display.setCursor(0, y);
  display.print(LABELS[i]);

  char text[16];
  timers[i].formatTime(text, sizeof(text));              // "H:MM:SS" pattern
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
  display.print("Ready...");
  display.display();
}

// ------------------------------------------------------ serial commands ---

static void printHelp() {
  Serial.println("Serial commands: h = help, s = sound on/off, l = log, r = reset all");
}

static void logStatus() {
  for (uint8_t i = 0; i < TIMER_COUNT; i++) {
    char text[24];
    timers[i].formatTime(text, sizeof(text));
    const char* state = timers[i].isRunning() ? "RUN" : timers[i].isPaused() ? "PAUSE" : "STOP";
    Serial.printf("Timer %c [%s] %s\n", LABELS[i], state, text);
  }
}

static void handleSerial() {
  while (Serial.available() > 0) {
    switch (Serial.read()) {
      case 'h': printHelp(); break;
      case 's': g_sound = !g_sound; Serial.println(g_sound ? "Sound ON" : "Sound OFF"); break;
      case 'l': logStatus(); break;
      case 'r': for (uint8_t i = 0; i < TIMER_COUNT; i++) resetTimer(i); break;
      default: break;
    }
  }
}

// ----------------------------------------------------------- setup/loop ---

void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("SurgicalTripleTimer");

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
  cfg.enableDoubleClick = false;         // immediate clicks
  cfg.midPressTime = 500;                // hold = stop
  cfg.longPressTime = 1500;              // hold = reset
  cfg.veryLongPressTime = 3000;
  keys.setConfig(cfg);
  keys.setEventCallback(onKey);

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
    timers[i].every(ALERT_EVERY_MS[i], postAlert, (void*)(uintptr_t)i);
  }

  g_health = checkHealth();
  beep(50, 2, 100);
  printHelp();
  delay(1500);
  Serial.println("System ready");
}

void loop() {
  keys.update(scanner.scan(), millis());
  handleEvents();
  updateBuzzer();
  handleSerial();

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

  static uint32_t lastLog = 0;
  if (millis() - lastLog >= 5000) {
    lastLog = millis();
    bool any = false;
    for (uint8_t i = 0; i < TIMER_COUNT; i++) any = any || !timers[i].isStopped();
    if (any) logStatus();
  }
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 board.");
  delay(5000);
}

#endif
