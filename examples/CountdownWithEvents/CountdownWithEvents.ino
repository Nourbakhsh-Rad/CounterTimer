/*
  CountdownWithEvents

  A 30 second countdown that demonstrates:
    - atRemaining(): one-shot event relative to the end of the countdown
    - every():       periodic event, with a user pointer passed to the callback
    - onTick():      called once per display step (here: once per second)
    - onFinish():    called when the countdown reaches zero

  Works on any Arduino compatible board (polled backend).
*/

#include <CounterTimer.h>

CounterTimer countdown(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);

static void printTime() {
  char text[24];
  countdown.formatTime(text, sizeof(text));
  Serial.println(text);
}

static void tenSecondsLeft() {
  Serial.println("--- 10 seconds left ---");
}

static void reminder(void* user) {
  Serial.print(static_cast<const char*>(user));
  Serial.println(": another 5 seconds passed");
}

static void announceFinish() {
  Serial.println("*** Time is up ***");
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("CountdownWithEvents");

  countdown.setTarget(0, 0, 30);                       // hours, minutes, seconds
  countdown.atRemaining(10000, tenSecondsLeft);
  countdown.every(5000, reminder, (void*)"Reminder");
  countdown.onTick(printTime);
  countdown.onFinish(announceFinish);

  countdown.start();
}

void loop() {
  countdown.update();   // runs every callback that became due
}
