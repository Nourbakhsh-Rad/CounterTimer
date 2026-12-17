/*
 * CounterTimerPlatform.cpp
 */

#include "CounterTimerPlatform.h"
#include "CounterTimerBackend.h"

#if defined(ARDUINO_ARCH_ESP32)
  #include <Arduino.h>
  #include "esp_timer.h"
  #include "freertos/FreeRTOS.h"
  #include "freertos/portmacro.h"
#elif defined(ARDUINO)
  #include <Arduino.h>
#else
  #include <chrono>
#endif

// ---------------------------------------------------------------- clock ---

uint64_t counterTimerPlatformNowUs() {
#if defined(ARDUINO_ARCH_ESP32)
    // Native 64-bit microsecond counter, never wraps in practice.
    return (uint64_t)esp_timer_get_time();
#elif defined(ARDUINO)
    // Extend the 32-bit micros() value to 64 bits by detecting wrap-arounds.
    static uint32_t lastMicros = 0;
    static uint32_t highWord = 0;
    uint32_t now = (uint32_t)micros();
    if (now < lastMicros) {
        highWord++;
    }
    lastMicros = now;
    return ((uint64_t)highWord << 32) | (uint64_t)now;
#else
    // Host builds (unit tests, desktop experiments).
    return (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch()).count();
#endif
}

// ------------------------------------------------------- critical section ---

#if defined(ARDUINO_ARCH_ESP32)

static portMUX_TYPE s_counterTimerMux = portMUX_INITIALIZER_UNLOCKED;

void counterTimerLockEnter() { portENTER_CRITICAL(&s_counterTimerMux); }
void counterTimerLockExit()  { portEXIT_CRITICAL(&s_counterTimerMux); }

#else

void counterTimerLockEnter() {}
void counterTimerLockExit()  {}

#endif

// ------------------------------------------------------- default backend ---

namespace {

class PolledBackend : public CounterTimerBackend {
public:
    uint64_t nowUs() { return counterTimerPlatformNowUs(); }
};

} // namespace

CounterTimerBackend& counterTimerDefaultBackend() {
    static PolledBackend backend;
    return backend;
}
