/*
  LapTiming

  A stopwatch that records a lap every 1.5 seconds (driven by an every()
  event that receives the timer through its user pointer), stops after six
  laps and prints the lap table.

  Works on any Arduino compatible board (polled backend).
*/

#include <CounterTimer.h>

CounterTimer stopwatch(CounterTimer::Mode::CountUp, CounterTimer::Precision::Hundredths);

static bool g_done = false;

static void recordLap(void* user) {
  CounterTimer* timer = static_cast<CounterTimer*>(user);
  timer->lap();

  char text[72];
  timer->formatLap(timer->lapCount() - 1, text, sizeof(text));
  Serial.println(text);

  if (timer->lapsRecorded() >= 6) {
    timer->stop();
    g_done = true;
  }
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("LapTiming");

  stopwatch.every(1500, recordLap, &stopwatch);
  stopwatch.start();
}

void loop() {
  stopwatch.update();

  if (g_done) {
    g_done = false;
    Serial.println("--- Lap table ---");
    for (uint8_t i = 0; i < stopwatch.lapCount(); i++) {
      char text[72];
      stopwatch.formatLap(i, text, sizeof(text));
      Serial.println(text);
    }
  }
}
