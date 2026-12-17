/*
 * CounterTimerPlatform.h
 *
 * Small platform abstraction: a 64-bit microsecond clock and a very short
 * critical section. Implemented in CounterTimerPlatform.cpp.
 *
 * On ESP32 the critical section is a FreeRTOS spinlock. On every other
 * platform it is a no-op, so the library must be used from a single
 * execution context there (typically loop()).
 */

#ifndef COUNTER_TIMER_PLATFORM_H
#define COUNTER_TIMER_PLATFORM_H

#include <stdint.h>

// Monotonic 64-bit microsecond clock of the current platform.
// On 32-bit micros() platforms it must be called at least once every
// ~70 minutes so that counter wrap-arounds are not missed.
uint64_t counterTimerPlatformNowUs();

void counterTimerLockEnter();
void counterTimerLockExit();

// RAII helper. Critical sections must be short and must never call user
// callbacks, the backend, or allocate memory.
class CounterTimerLockGuard {
public:
    CounterTimerLockGuard() { counterTimerLockEnter(); }
    ~CounterTimerLockGuard() { counterTimerLockExit(); }
private:
    CounterTimerLockGuard(const CounterTimerLockGuard&);
    CounterTimerLockGuard& operator=(const CounterTimerLockGuard&);
};

#endif // COUNTER_TIMER_PLATFORM_H
