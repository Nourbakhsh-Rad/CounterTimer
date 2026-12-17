/*
  Esp32PulseCounter   (ESP32 targets with PCNT only)

  Frequency meter: the PCNT peripheral counts rising edges on a pin in
  hardware, and a CounterTimer event running on the ESP32 backend reads the
  counter exactly once per second. The difference between two readings is the
  frequency in Hz.

  Wiring: connect the signal source (3.3 V logic!) to kInputPin and share GND.
  Requires Arduino-ESP32 core 3.x (ESP-IDF 5.x pulse_cnt driver).
*/

#include <CounterTimer.h>

#if defined(ARDUINO_ARCH_ESP32)
#include <CounterTimerEsp32.h>
#include <CounterTimerPcnt.h>
#endif

#if defined(ARDUINO_ARCH_ESP32) && COUNTERTIMER_HAS_PCNT

static const int kInputPin = 4;

CounterTimerPcnt pulses;
CounterTimerEsp32Backend backend;
CounterTimer gate(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);

static int32_t g_lastCount = 0;

static void reportFrequency() {
  const int32_t current = pulses.count();
  Serial.print("Frequency: ");
  Serial.print(current - g_lastCount);
  Serial.println(" Hz");
  g_lastCount = current;
}

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("Esp32PulseCounter");

  // Count rising edges, ignore pulses shorter than 1000 ns.
  if (!pulses.begin(kInputPin, true, false, 1000)) {
    Serial.println("PCNT initialisation failed");
    while (true) delay(1000);
  }
  pulses.start();

  gate.setBackend(&backend);
  backend.begin();
  gate.every(1000, reportFrequency);
  gate.start();
}

void loop() {
  delay(1000);   // measurement runs in the backend task
}

#else

void setup() { Serial.begin(115200); }
void loop() {
  Serial.println("This example requires an ESP32 with a PCNT peripheral.");
  delay(5000);
}

#endif
