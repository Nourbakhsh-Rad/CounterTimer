/*
 * CounterTimerBackend.h
 *
 * Abstract time source / wake-up alarm used by CounterTimer.
 *
 * A backend provides:
 *   - nowUs():  a monotonic 64-bit microsecond clock (required)
 *   - arm():    request that CounterTimer::update() is called at a given
 *               absolute time (optional, used for interrupt/task driven
 *               dispatch)
 *   - disarm(): cancel a previously requested wake-up (optional)
 *
 * The default backend is "polled": it only supplies a clock and the sketch
 * is expected to call CounterTimer::update() regularly from loop().
 */

#ifndef COUNTER_TIMER_BACKEND_H
#define COUNTER_TIMER_BACKEND_H

#include <stdint.h>

class CounterTimer;

class CounterTimerBackend {
public:
    virtual ~CounterTimerBackend() {}

    // Monotonic microsecond clock. Must never go backwards.
    virtual uint64_t nowUs() = 0;

    // Request a call to owner->update() at (or shortly after) the given
    // absolute backend time. A deadline in the past means "as soon as
    // possible". Called from any context that mutates the timer, so it must
    // be cheap and must not call back into CounterTimer.
    virtual void arm(uint64_t deadlineUs) { (void)deadlineUs; }

    // Cancel the pending wake-up, if any.
    virtual void disarm() {}

    // Called when the backend is attached to (or detached from, owner ==
    // nullptr) a CounterTimer.
    virtual void attached(CounterTimer* owner) { (void)owner; }
};

// Shared polled backend based on the platform clock (micros()/esp_timer).
CounterTimerBackend& counterTimerDefaultBackend();

#endif // COUNTER_TIMER_BACKEND_H
