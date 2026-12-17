/*
 * Tests the generic-Arduino code path (32-bit micros() extended to 64 bits)
 * using the mock Arduino.h.
 *
 * Build and run:
 *   g++ -std=c++11 -Wall -Wextra -pedantic -DARDUINO=10819 -I test/host/mock -I src \
 *       test/host/test_arduino_clock.cpp src/CounterTimer.cpp \
 *       src/CounterTimerPlatform.cpp -o /tmp/ct_test_arduino && /tmp/ct_test_arduino
 */

#include <stdio.h>
#include <string.h>
#include "CounterTimer.h"
#include "CounterTimerPlatform.h"

uint32_t g_mockMicros = 0;

static int g_failures = 0;
#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            g_failures++;                                                      \
            printf("  FAIL line %d: %s\n", __LINE__, #cond);                   \
        }                                                                      \
    } while (0)

static int g_finished = 0;
static void onFinish() { g_finished++; }

int main() {
    // Start close to the 32-bit wrap point (about 0.5 s before it).
    g_mockMicros = 0xFFF80000u;
    (void)counterTimerPlatformNowUs();

    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Tenths);
    t.setTargetMs(2000);
    t.onFinish(onFinish);
    CHECK(t.start());

    // Advance 1 s in 100 ms steps, crossing the wrap-around.
    for (int i = 0; i < 10; i++) {
        g_mockMicros += 100000u;
        t.update();
    }
    CHECK(g_mockMicros < 1000000u);                     // the counter really wrapped
    CHECK(t.elapsedMs() == 1000u);
    CHECK(t.remainingMs() == 1000u);
    CHECK(g_finished == 0);

    for (int i = 0; i < 10; i++) {
        g_mockMicros += 100000u;
        t.update();
    }
    CHECK(g_finished == 1);
    CHECK(t.isStopped());

    // String helpers exist on Arduino builds.
    CounterTimer s(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);
    CHECK(strcmp(s.timeString().c_str(), "00:00:00") == 0);
    CHECK(strcmp(s.secondsString().c_str(), "000000") == 0);

    printf("arduino clock tests: %s\n", g_failures ? "FAILED" : "ok");
    return g_failures ? 1 : 0;
}
