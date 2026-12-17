/*
 * CounterTimerPcnt.h
 *
 * Optional hardware pulse counter for ESP32 targets that have a PCNT
 * peripheral (ESP32, ESP32-S2, ESP32-S3, ESP32-C6, ESP32-H2), built on the
 * pulse_cnt driver of ESP-IDF 5.x / Arduino-ESP32 core 3.x.
 *
 * It counts edges on one GPIO completely in hardware. The 16-bit hardware
 * counter is extended to 32 bits by the driver (accumulate-on-overflow), and
 * the count can be read at any time. Combine it with CounterTimer::every() to
 * build a frequency meter or a rate counter.
 *
 * This header is not included by CounterTimer.h. Include it explicitly:
 *   #include <CounterTimerPcnt.h>
 * and check COUNTERTIMER_HAS_PCNT if the sketch must also build elsewhere.
 */

#ifndef COUNTER_TIMER_PCNT_H
#define COUNTER_TIMER_PCNT_H

#include <stdint.h>

#if defined(ARDUINO_ARCH_ESP32) && defined(__has_include)
#  if __has_include("soc/soc_caps.h") && __has_include("driver/pulse_cnt.h")
#    include "soc/soc_caps.h"
#    if defined(SOC_PCNT_SUPPORTED) && SOC_PCNT_SUPPORTED
#      define COUNTERTIMER_HAS_PCNT 1
#    endif
#  endif
#endif

#ifndef COUNTERTIMER_HAS_PCNT
#  define COUNTERTIMER_HAS_PCNT 0
#endif

#if COUNTERTIMER_HAS_PCNT

#include "driver/pulse_cnt.h"

class CounterTimerPcnt {
public:
    CounterTimerPcnt();
    ~CounterTimerPcnt();

    CounterTimerPcnt(const CounterTimerPcnt&) = delete;
    CounterTimerPcnt& operator=(const CounterTimerPcnt&) = delete;

    // Configure the counter on `gpio`.
    //   countRising / countFalling: which edges are counted
    //   glitchFilterNs: pulses shorter than this are ignored (0 = filter off)
    //   pullup: enable the internal pull-up of the pin
    // The counter is created stopped and cleared; call start().
    bool begin(int gpio,
               bool countRising = true,
               bool countFalling = false,
               uint32_t glitchFilterNs = 0,
               bool pullup = false);

    void end();

    bool start();
    bool stop();
    bool clear();

    // Current accumulated count (0 if not initialised).
    int32_t count() const;

    bool isStarted() const { return m_running; }
    bool isValid() const { return m_unit != nullptr; }

private:
    pcnt_unit_handle_t m_unit;
    pcnt_channel_handle_t m_channel;
    bool m_running;
};

#endif // COUNTERTIMER_HAS_PCNT
#endif // COUNTER_TIMER_PCNT_H
