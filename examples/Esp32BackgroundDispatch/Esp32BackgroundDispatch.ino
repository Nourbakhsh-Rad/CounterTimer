/*
  Esp32BackgroundDispatch   (ESP32 only)

  Event driven dispatch without polling. The ESP32 backend arms an esp_timer
  alarm for the next deadline and a dedicated FreeRTOS task runs the
  callbacks, so loop() does not need to call update() and stays free for
  other work. Callbacks execute in the dispatcher task (never in an ISR).

  Requires Arduino-ESP32 core 2.x or 3.x.
*/

#if defined(ARDUINO_ARCH_ESP32)

#include <CounterTimer.h>
#include <CounterTimerEsp32.h>

CounterTimer countdown(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
CounterTimerEsp32Backend backend;     // one backend per timer

static volatile uint32_t g_ticks = 0;

static void onTick() {
  g_ticks = g_ticks + 1;
  char text[24];
  countdown.formatTime(text, sizeof(text));
  Serial.print("[task] ");
  Serial.println(text);
}

static void onFinish() {
  Serial.println("[task] finished, restarting in the next loop() pass");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("Esp32BackgroundDispatch");

  countdown.setBackend(&backend);
  if (!backend.begin(4096 /* stack bytes */, 2 /* priority */)) {
    Serial.println("Could not start the dispatcher task");
    while (true) delay(1000);
  }

  countdown.setTarget(0, 0, 10);
  countdown.onTick(onTick);
  countdown.onFinish(onFinish);
  countdown.start();
}

void loop() {
  // No update() call here: callbacks run in the backend task.
  delay(1000);

  if (countdown.isStopped() && countdown.hasFinished()) {
    countdown.start();   // run again
  }
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 board.");
  delay(5000);
}

#endif
