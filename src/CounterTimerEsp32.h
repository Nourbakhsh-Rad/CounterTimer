/*
 * CounterTimerEsp32.h
 *
 * ESP32 backend: event-driven dispatch without polling.
 *
 * Design:
 *   - The clock is esp_timer_get_time() (64-bit, microseconds).
 *   - One esp_timer one-shot alarm is armed for the next deadline of the
 *     timer (next event, tick or finish). esp_timer is multiplexed on a single
 *     hardware timer, so any number of CounterTimer instances can be used
 *     without exhausting the 2..4 hardware general purpose timers.
 *   - When the alarm fires, a dedicated FreeRTOS task is notified and calls
 *     CounterTimer::update(). User callbacks therefore run in that task with
 *     a stack size you choose, never in an ISR and never in the esp_timer
 *     task.
 *
 * Works with Arduino-ESP32 core 2.x and 3.x (esp_timer API is unchanged).
 *
 * Usage:
 *   CounterTimer timer;
 *   CounterTimerEsp32Backend backend;   // one backend per timer
 *
 *   timer.setBackend(&backend);
 *   backend.begin();                    // starts the dispatcher task
 *   timer.every(1000, onSecond);
 *   timer.start();
 *
 * Callbacks run in another task: protect shared data accordingly.
 */

#ifndef COUNTER_TIMER_ESP32_H
#define COUNTER_TIMER_ESP32_H

#if defined(ARDUINO_ARCH_ESP32)

#include <Arduino.h>
#include "CounterTimerBackend.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

class CounterTimerEsp32Backend : public CounterTimerBackend {
public:
    CounterTimerEsp32Backend();
    ~CounterTimerEsp32Backend();

    // Create the alarm and the dispatcher task.
    //   stackBytes: stack of the task that runs your callbacks
    //   priority:   FreeRTOS priority (the Arduino loop() task uses 1)
    //   core:       core id, or tskNO_AFFINITY
    // Returns false if already started or if resources could not be created.
    bool begin(uint32_t stackBytes = 4096,
               UBaseType_t priority = 2,
               BaseType_t core = tskNO_AFFINITY);

    // Stop the task and release the alarm. Must not be called from a
    // callback executed by this backend.
    void end();

    bool isStarted() const { return m_task != nullptr; }

    // CounterTimerBackend interface
    uint64_t nowUs();
    void arm(uint64_t deadlineUs);
    void disarm();
    void attached(CounterTimer* owner);

private:
    static void taskEntry(void* arg);
    static void alarmCallback(void* arg);

    CounterTimer* volatile m_owner;
    esp_timer_handle_t m_alarm;
    volatile TaskHandle_t m_task;
    volatile bool m_exit;
};

#endif // ARDUINO_ARCH_ESP32
#endif // COUNTER_TIMER_ESP32_H
