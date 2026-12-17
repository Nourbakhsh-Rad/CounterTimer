/*
  BasicStopwatch

  A stopwatch that is paused, resumed and stopped by a small script so you can
  see how the state machine behaves. Works on any Arduino compatible board:
  the library uses the default "polled" backend, so update() must be called
  from loop().

  Expected output (Serial Monitor, 115200 baud):
    00:00:00.5
    00:00:01.0
    ...
    Paused at 00:00:05.0
    Resumed
    ...
    Stopped at 00:00:09.0
*/

#include <CounterTimer.h>

CounterTimer stopwatch(CounterTimer::Mode::CountUp, CounterTimer::Precision::Tenths);

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("BasicStopwatch");
  stopwatch.start();
}

void loop() {
  stopwatch.update();   // required in polled mode

  static uint32_t lastPrint = 0;
  if (millis() - lastPrint >= 500) {
    lastPrint = millis();
    char text[24];
    stopwatch.formatTime(text, sizeof(text));
    Serial.println(text);
  }

  // Scripted demo: pause after 5 s, resume after 8 s, stop after 12 s.
  static uint8_t step = 0;
  static const uint32_t t0 = millis();
  const uint32_t now = millis() - t0;
  char text[24];

  if (step == 0 && now >= 5000) {
    stopwatch.pause();
    stopwatch.formatTime(text, sizeof(text));
    Serial.print("Paused at ");
    Serial.println(text);
    step++;
  } else if (step == 1 && now >= 8000) {
    stopwatch.resume();
    Serial.println("Resumed");
    step++;
  } else if (step == 2 && now >= 12000) {
    stopwatch.stop();
    stopwatch.formatTime(text, sizeof(text));
    Serial.print("Stopped at ");
    Serial.println(text);
    step++;
  }
}
