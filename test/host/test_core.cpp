/*
 * Host-side unit tests for the CounterTimer core.
 *
 * Build and run:
 *   g++ -std=c++11 -Wall -Wextra -pedantic -I src \
 *       test/host/test_core.cpp src/CounterTimer.cpp src/CounterTimerPlatform.cpp \
 *       -o /tmp/ct_test && /tmp/ct_test
 */

#include <stdio.h>
#include <string.h>
#include "CounterTimer.h"

// ------------------------------------------------------------ harness ---

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        g_checks++;                                                            \
        if (!(cond)) {                                                         \
            g_failures++;                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                      \
    } while (0)

#define CHECK_EQ(a, b) CHECK((a) == (b))
#define CHECK_STR(a, b) CHECK(strcmp((a), (b)) == 0)

#define RUN(fn)                                                                \
    do {                                                                       \
        int before = g_failures;                                               \
        fn();                                                                  \
        printf("%-44s %s\n", #fn, (g_failures == before) ? "ok" : "FAILED");   \
    } while (0)

// A manually driven backend with a recording alarm.
class FakeBackend : public CounterTimerBackend {
public:
    FakeBackend() : now(0), alarm(0), alarmSet(false), armCount(0) {}
    uint64_t nowUs() { return now; }
    void arm(uint64_t d) { alarm = d; alarmSet = true; armCount++; }
    void disarm() { alarmSet = false; }
    void advanceMs(uint64_t ms) { now += ms * 1000ULL; }

    uint64_t now;
    uint64_t alarm;
    bool alarmSet;
    int armCount;
};

static int g_hits[8];
static void hit0() { g_hits[0]++; }
static void hit1() { g_hits[1]++; }
static void hit2() { g_hits[2]++; }
static void hitUser(void* u) { (*(int*)u)++; }
static void resetHits() { memset(g_hits, 0, sizeof(g_hits)); }

// -------------------------------------------------------------- tests ---

static void test_restore() {
    FakeBackend be;
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    resetHits();
    t.every(2000, hit0);

    CHECK(t.restore(CounterTimer::State::Running, 5000ULL * 1000ULL));
    CHECK(t.isRunning());
    CHECK_EQ(t.elapsedMs(), 5000u);
    be.advanceMs(900);
    CHECK_EQ(t.update(), 0);          // the 4 s event is behind the restored value
    be.advanceMs(100);                // 6 s
    CHECK_EQ(t.update(), 1);
    CHECK_EQ(g_hits[0], 1);
    CHECK(!t.restore(CounterTimer::State::Paused, 1000));   // only while stopped

    t.stop();
    t.reset();
    CHECK(t.restore(CounterTimer::State::Paused, 3000ULL * 1000ULL));
    be.advanceMs(10000);
    CHECK(t.isPaused());
    CHECK_EQ(t.elapsedMs(), 3000u);
}

static void test_stopwatch_pause_resume() {
    FakeBackend be;
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Tenths);
    t.setBackend(&be);

    CHECK(t.isStopped());
    CHECK(!t.pause());
    CHECK(t.start());
    CHECK(!t.start());               // already running
    be.advanceMs(1500);
    CHECK_EQ(t.elapsedMs(), 1500u);

    CHECK(t.pause());
    be.advanceMs(10000);             // paused time must not count
    CHECK_EQ(t.elapsedMs(), 1500u);
    CHECK(t.isPaused());

    CHECK(t.resume());
    be.advanceMs(500);
    CHECK_EQ(t.elapsedMs(), 2000u);

    CHECK(t.stop());                 // value is kept after stop
    be.advanceMs(5000);
    CHECK_EQ(t.elapsedMs(), 2000u);
    CHECK(!t.stop());

    t.reset();
    CHECK_EQ(t.elapsedMs(), 0u);
    CHECK(t.start());                // restart begins from zero
    be.advanceMs(100);
    CHECK_EQ(t.elapsedMs(), 100u);
}

static void test_countdown_finish() {
    FakeBackend be;
    resetHits();
    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
    t.setBackend(&be);

    CHECK(!t.start());               // no target yet
    CHECK(t.setTarget(0, 0, 10));
    t.onFinish(hit0);
    CHECK(t.start());
    CHECK(!t.setTargetMs(5000));     // not while running

    be.advanceMs(4000);
    CHECK_EQ(t.update(), 0);
    CHECK_EQ(t.remainingMs(), 6000u);

    be.advanceMs(6000);
    CHECK(t.hasFinished());          // true even before update()
    CHECK_EQ(t.remainingMs(), 0u);
    CHECK_EQ(t.update(), 1);
    CHECK_EQ(g_hits[0], 1);
    CHECK(t.isStopped());
    CHECK(t.hasFinished());

    be.advanceMs(5000);              // value stays frozen at the end
    CHECK_EQ(t.remainingMs(), 0u);
    CHECK_EQ(t.elapsedMs(), 10000u);
    CHECK_EQ(t.update(), 0);
    CHECK_EQ(g_hits[0], 1);          // finish fires exactly once

    CHECK(t.start());                // can run again
    CHECK(!t.hasFinished());
    CHECK_EQ(t.remainingMs(), 10000u);
}

static void test_countup_limit() {
    FakeBackend be;
    resetHits();
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Tenths);
    t.setBackend(&be);
    t.setTargetMs(3000);
    t.onFinish(hit0);
    t.start();
    be.advanceMs(10000);
    CHECK_EQ(t.update(), 1);
    CHECK_EQ(t.elapsedMs(), 3000u);
    CHECK(t.hasFinished());
}

static void test_events_elapsed_and_remaining() {
    FakeBackend be;
    resetHits();
    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.setTargetMs(60000);

    CHECK(t.atRemaining(10000, hit0) >= 0);   // at 50 s elapsed
    CHECK(t.atElapsed(5000, hit1) >= 0);
    CHECK(t.atRemaining(0, hit2) >= 0);       // together with the finish
    t.onFinish(hit2);

    t.start();
    be.advanceMs(4999);
    t.update();
    CHECK_EQ(g_hits[1], 0);
    be.advanceMs(1);
    t.update();
    CHECK_EQ(g_hits[1], 1);

    be.advanceMs(44999);
    t.update();
    CHECK_EQ(g_hits[0], 0);
    be.advanceMs(1);
    t.update();
    CHECK_EQ(g_hits[0], 1);

    be.advanceMs(9999);
    t.update();
    CHECK_EQ(g_hits[2], 0);
    be.advanceMs(1);
    CHECK_EQ(t.update(), 2);                  // atRemaining(0) + onFinish
    CHECK_EQ(g_hits[2], 2);

    // One-shot events fire again after a restart.
    t.start();
    be.advanceMs(5000);
    t.update();
    CHECK_EQ(g_hits[1], 2);
}

static void test_event_validation() {
    FakeBackend be;
    CounterTimer up(CounterTimer::Mode::CountUp);
    up.setBackend(&be);
    CHECK_EQ(up.atRemaining(1000, hit0), CounterTimer::InvalidEvent);
    CHECK_EQ(up.every(0, hit0), CounterTimer::InvalidEvent);
    CHECK_EQ(up.atElapsed(10, (CounterTimer::SimpleCallback)nullptr),
             CounterTimer::InvalidEvent);

    int ids[CT_MAX_EVENTS];
    for (int i = 0; i < CT_MAX_EVENTS; i++) {
        ids[i] = up.atElapsed(1000 + i, hit0);
        CHECK(ids[i] >= 0);
    }
    CHECK_EQ(up.atElapsed(5, hit0), CounterTimer::InvalidEvent);   // table full
    CHECK(up.removeEvent((int8_t)ids[3]));
    CHECK(!up.removeEvent((int8_t)ids[3]));
    CHECK(up.atElapsed(5, hit0) >= 0);                             // slot reused
    up.clearEvents();
    CHECK(up.atElapsed(5, hit0) >= 0);
}

static void test_every_and_skipped_intervals() {
    FakeBackend be;
    resetHits();
    int userCount = 0;
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.every(1000, hit0);
    t.every(2500, hitUser, &userCount);
    t.start();

    for (int i = 0; i < 10; i++) {
        be.advanceMs(1000);
        t.update();
    }
    CHECK_EQ(g_hits[0], 10);
    CHECK_EQ(userCount, 4);          // at 2.5, 5.0, 7.5, 10.0 s

    // A very late update() produces a single occurrence, not a burst.
    be.advanceMs(20500);
    t.update();
    CHECK_EQ(g_hits[0], 11);
    be.advanceMs(500);               // next grid point is 31 s
    t.update();
    CHECK_EQ(g_hits[0], 12);
}

static void test_tick_follows_precision() {
    FakeBackend be;
    resetHits();
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Tenths);
    t.setBackend(&be);
    t.onTick(hit0);
    t.start();
    for (int i = 0; i < 10; i++) { be.advanceMs(100); t.update(); }
    CHECK_EQ(g_hits[0], 10);

    t.setPrecision(CounterTimer::Precision::Seconds);
    resetHits();
    for (int i = 0; i < 20; i++) { be.advanceMs(100); t.update(); }
    CHECK_EQ(g_hits[0], 2);

    t.clearTick();
    resetHits();
    be.advanceMs(5000);
    t.update();
    CHECK_EQ(g_hits[0], 0);
}

static void test_ordering_of_due_callbacks() {
    FakeBackend be;
    static char order[16];
    static int pos;
    pos = 0;
    memset(order, 0, sizeof(order));

    struct Rec {
        static void a() { order[pos++] = 'a'; }
        static void b() { order[pos++] = 'b'; }
        static void c() { order[pos++] = 'c'; }
        static void f() { order[pos++] = 'f'; }
    };

    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.setTargetMs(3000);
    t.atElapsed(2000, Rec::c);
    t.atElapsed(500, Rec::a);
    t.atElapsed(1000, Rec::b);
    t.onFinish(Rec::f);
    t.start();
    be.advanceMs(60000);             // everything due at once
    t.update();
    CHECK_STR(order, "abcf");        // chronological, finish last
}

static void test_alarm_deadlines() {
    FakeBackend be;
    be.now = 1000000;                // start at 1 s of backend time
    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.setTargetMs(10000);
    t.atRemaining(4000, hit0);       // at 6 s elapsed
    t.start();

    CHECK(be.alarmSet);
    CHECK_EQ(be.alarm, 1000000u + 6000000u);

    be.advanceMs(2000);
    t.pause();
    CHECK(!be.alarmSet);             // nothing to wake up for while paused
    be.advanceMs(5000);
    t.resume();
    CHECK(be.alarmSet);
    CHECK_EQ(be.alarm, be.now + 4000000u);   // 4 s of elapsed time to go

    be.advanceMs(4000);
    resetHits();
    t.update();
    CHECK_EQ(g_hits[0], 1);
    CHECK(be.alarmSet);
    CHECK_EQ(be.alarm, be.now + 4000000u);   // now the finish at 10 s

    be.advanceMs(4000);
    t.update();
    CHECK(!be.alarmSet);             // finished: alarm released
}

static void test_callback_reentrancy() {
    FakeBackend be;
    static CounterTimer* tp;
    static int finishes;
    finishes = 0;

    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.setTargetMs(1000);
    tp = &t;

    struct Rec {
        static void restart() {
            finishes++;
            tp->update();            // nested update() must be harmless
            if (finishes < 3) tp->start();
        }
    };
    t.onFinish(Rec::restart);
    t.start();

    for (int i = 0; i < 5; i++) {
        be.advanceMs(1000);
        t.update();
    }
    CHECK_EQ(finishes, 3);
    CHECK(t.isStopped());
}

static void test_laps_ring_buffer() {
    FakeBackend be;
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Tenths);
    t.setBackend(&be);

    CounterTimerLap lap;
    CHECK(!t.lap());                 // not running
    t.start();
    be.advanceMs(1000);
    CHECK(t.lap());
    be.advanceMs(2500);
    CHECK(t.lap());
    CHECK_EQ(t.lapCount(), 2);
    CHECK(t.getLap(0, lap));
    CHECK_EQ(lap.number, 1u);
    CHECK_EQ(lap.lapUs, 1000000u);
    CHECK_EQ(lap.totalUs, 1000000u);
    CHECK(t.getLastLap(lap));
    CHECK_EQ(lap.number, 2u);
    CHECK_EQ(lap.lapUs, 2500000u);
    CHECK_EQ(lap.totalUs, 3500000u);

    char text[64];
    CHECK(t.formatLap(1, text, sizeof(text)) > 0);
    CHECK_STR(text, "Lap 2: 00:00:02.5 (total 00:00:03.5)");

    // Overflow the ring buffer: oldest laps are dropped, numbers keep growing.
    for (int i = 0; i < CT_MAX_LAPS + 5; i++) {
        be.advanceMs(10);
        t.lap();
    }
    CHECK_EQ(t.lapCount(), CT_MAX_LAPS);
    CHECK_EQ(t.lapsRecorded(), (uint32_t)(CT_MAX_LAPS + 7));
    CHECK(t.getLap(0, lap));
    CHECK_EQ(lap.number, 8u);
    CHECK(t.getLastLap(lap));
    CHECK_EQ(lap.number, (uint32_t)(CT_MAX_LAPS + 7));
    CHECK(!t.getLap(CT_MAX_LAPS, lap));

    t.clearLaps();
    CHECK_EQ(t.lapCount(), 0);
    CHECK(!t.getLastLap(lap));
}

static void test_formatting_countup() {
    FakeBackend be;
    char b[32];
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Milliseconds);
    t.setBackend(&be);
    t.start();
    be.advanceMs(3600ULL * 1000 * 2 + 61 * 1000 + 789);   // 2:01:01.789

    t.formatTime(b, sizeof(b));       CHECK_STR(b, "02:01:01.789");
    t.setPrecision(CounterTimer::Precision::Hundredths);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "02:01:01.78");
    t.setPrecision(CounterTimer::Precision::Tenths);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "02:01:01.7");
    t.formatSeconds(b, sizeof(b));    CHECK_STR(b, "007261.7");
    t.setPrecision(CounterTimer::Precision::Seconds);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "02:01:01");
    t.formatSeconds(b, sizeof(b));    CHECK_STR(b, "007261");

    CounterTimerParts p = t.timeParts();
    CHECK_EQ(p.hours, 2u);
    CHECK_EQ(p.minutes, 1);
    CHECK_EQ(p.seconds, 1);
    CHECK_EQ(p.millis, 0);

    // Truncation is safe and always NUL terminated.
    char tiny[6];
    CHECK_EQ(t.formatTime(tiny, sizeof(tiny)), 5u);
    CHECK_STR(tiny, "02:01");
    CHECK_EQ(t.formatTime(tiny, 0), 0u);
    CHECK_EQ(t.formatTime(NULL, 10), 0u);
}

static void test_formatting_countdown_rounds_up() {
    FakeBackend be;
    char b[32];
    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.setTargetMs(10000);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "00:00:10");   // before start
    t.start();
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "00:00:10");
    be.advanceMs(1);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "00:00:10");   // 9.999 s left
    be.advanceMs(999);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "00:00:09");
    be.advanceMs(8999);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "00:00:01");   // 0.001 s left
    be.advanceMs(1);
    t.formatTime(b, sizeof(b));       CHECK_STR(b, "00:00:00");
}

static void test_long_running_64bit() {
    FakeBackend be;
    be.now = 5;
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);
    t.setBackend(&be);
    t.start();

    // 60 days of microseconds exceeds 32 bits by a wide margin.
    const uint64_t sixtyDaysMs = 60ULL * 24 * 3600 * 1000;
    be.advanceMs(sixtyDaysMs);
    CHECK_EQ(t.elapsedUs(), sixtyDaysMs * 1000ULL);
    CHECK_EQ(t.elapsedMs(), (uint32_t)(sixtyDaysMs & 0xFFFFFFFFULL));

    char b[32];
    t.formatTime(b, sizeof(b));
    CHECK_STR(b, "1440:00:00");

    // Largest supported target is ~49.7 days.
    CounterTimer cd(CounterTimer::Mode::CountDown, CounterTimer::Precision::Seconds);
    cd.setBackend(&be);
    CHECK(cd.setTargetMs(0xFFFFFFFFu));
    CHECK(cd.start());
    be.advanceMs(1000);
    CHECK_EQ(cd.remainingMs(), 0xFFFFFFFFu - 1000u);
    CHECK(!cd.setTarget(65535, 59, 59));   // exceeds the 32-bit millisecond range
}


static void test_custom_patterns() {
    FakeBackend be;
    char b[64];
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Milliseconds);
    t.setBackend(&be);
    t.start();
    be.advanceMs(3600000ULL + 2 * 60000ULL + 3456);          // 1:02:03.456

    t.format("%H:%M:%S", b, sizeof(b));          CHECK_STR(b, "01:02:03");
    t.format("%H:%M:%S%.F", b, sizeof(b));       CHECK_STR(b, "01:02:03.456");
    t.format("%H:%M:%S.%F", b, sizeof(b));       CHECK_STR(b, "01:02:03.456");
    t.format("%2m:%S", b, sizeof(b));            CHECK_STR(b, "62:03");
    t.format("%m min", b, sizeof(b));            CHECK_STR(b, "62 min");
    t.format("%6s", b, sizeof(b));               CHECK_STR(b, "003723");
    t.format("%s s", b, sizeof(b));              CHECK_STR(b, "3723 s");
    t.format("%6s.%1F", b, sizeof(b));           CHECK_STR(b, "003723.4");
    t.format("%h h %M min", b, sizeof(b));       CHECK_STR(b, "1 h 02 min");
    t.format("%1M|%1S|%1H", b, sizeof(b));       CHECK_STR(b, "2|3|1");
    t.format("%S.%2F", b, sizeof(b));            CHECK_STR(b, "03.45");
    t.format("%S%.3F", b, sizeof(b));            CHECK_STR(b, "03.456");

    // The precision only defines what a plain %F means.
    t.setPrecision(CounterTimer::Precision::Tenths);
    t.format("%S%.F", b, sizeof(b));             CHECK_STR(b, "03.4");
    t.setPrecision(CounterTimer::Precision::Seconds);
    t.format("%S%.F", b, sizeof(b));             CHECK_STR(b, "03");     // no digits, no dot
    t.format("%S.%F", b, sizeof(b));             CHECK_STR(b, "03.");

    // Literals, escapes and malformed tokens are copied safely.
    t.format("100%% at %S s", b, sizeof(b));     CHECK_STR(b, "100% at 03 s");
    t.format("%q %.S %5", b, sizeof(b));         CHECK_STR(b, "%q %.S %5");
    t.format("end%", b, sizeof(b));              CHECK_STR(b, "end%");
    t.format("", b, sizeof(b));                  CHECK_STR(b, "");
    CHECK_EQ(t.format(NULL, b, sizeof(b)), 0u);

    // Truncation is always NUL terminated.
    char tiny[6];
    CHECK_EQ(t.format("%H:%M:%S", tiny, sizeof(tiny)), 5u);
    CHECK_STR(tiny, "01:02");
    CHECK_EQ(t.format("%H", tiny, 0), 0u);

    // Default pattern drives formatTime(); nullptr restores the built-in one.
    t.setPrecision(CounterTimer::Precision::Tenths);
    t.setFormat("%2m:%S%.F");
    t.formatTime(b, sizeof(b));                  CHECK_STR(b, "62:03.4");
    t.setFormat(NULL);
    t.formatTime(b, sizeof(b));                  CHECK_STR(b, "01:02:03.4");

    // Static form for arbitrary values such as laps.
    CounterTimer::formatPattern(75ULL * 1000000ULL + 250000ULL, "%2m:%S%.2F",
                                CounterTimer::Precision::Tenths, false, b, sizeof(b));
    CHECK_STR(b, "01:15.25");
}

static void test_custom_pattern_countdown_rounding() {
    FakeBackend be;
    char b[32];
    CounterTimer t(CounterTimer::Mode::CountDown, CounterTimer::Precision::Milliseconds);
    t.setBackend(&be);
    t.setTargetMs(10000);
    t.start();

    // The pattern decides the resolution, the value is rounded up to it.
    be.advanceMs(1);                              // 9.999 s left
    t.format("%S", b, sizeof(b));                 CHECK_STR(b, "10");
    t.format("%S%.1F", b, sizeof(b));             CHECK_STR(b, "10.0");
    t.format("%S%.3F", b, sizeof(b));             CHECK_STR(b, "09.999");

    be.advanceMs(99);                             // 9.900 s left
    t.format("%S%.1F", b, sizeof(b));             CHECK_STR(b, "09.9");
    be.advanceMs(1);                              // 9.899 s left
    t.format("%S%.1F", b, sizeof(b));             CHECK_STR(b, "09.9");

    be.advanceMs(9899);                           // 0 s left
    t.format("%S%.1F", b, sizeof(b));             CHECK_STR(b, "00.0");
    be.advanceMs(0);
    t.update();
    t.format("%m:%S", b, sizeof(b));              CHECK_STR(b, "0:00");

    // Count-up values are rounded down.
    CounterTimer u(CounterTimer::Mode::CountUp, CounterTimer::Precision::Seconds);
    u.setBackend(&be);
    u.start();
    be.advanceMs(1999);
    u.format("%S", b, sizeof(b));                 CHECK_STR(b, "01");
}

static void test_set_backend_rules() {
    FakeBackend a, b;
    CounterTimer t;
    CHECK(t.setBackend(&a));
    t.start();
    CHECK(!t.setBackend(&b));        // not while running
    CHECK(!t.setMode(CounterTimer::Mode::CountDown));
    t.stop();
    CHECK(t.setBackend(&b));
    CHECK(t.setBackend(nullptr));    // back to the default polled backend
    CHECK(t.setMode(CounterTimer::Mode::CountDown));
}

static void test_polled_default_backend() {
    // Uses the real platform clock: only coarse behaviour is checked.
    CounterTimer t(CounterTimer::Mode::CountUp, CounterTimer::Precision::Milliseconds);
    t.start();
    uint64_t a = t.elapsedUs();
    uint64_t b = t.elapsedUs();
    CHECK(b >= a);
    t.stop();
    CHECK(t.isStopped());
}

// --------------------------------------------------------------- main ---

int main() {
    printf("CounterTimer %s host tests\n", CounterTimer::version());
    RUN(test_stopwatch_pause_resume);
    RUN(test_restore);
    RUN(test_countdown_finish);
    RUN(test_countup_limit);
    RUN(test_events_elapsed_and_remaining);
    RUN(test_event_validation);
    RUN(test_every_and_skipped_intervals);
    RUN(test_tick_follows_precision);
    RUN(test_ordering_of_due_callbacks);
    RUN(test_alarm_deadlines);
    RUN(test_callback_reentrancy);
    RUN(test_laps_ring_buffer);
    RUN(test_formatting_countup);
    RUN(test_formatting_countdown_rounds_up);
    RUN(test_long_running_64bit);
    RUN(test_custom_patterns);
    RUN(test_custom_pattern_countdown_rounding);
    RUN(test_set_backend_rules);
    RUN(test_polled_default_backend);
    printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
