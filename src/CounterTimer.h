/*
 * CounterTimer.h
 *
 * Portable stopwatch / countdown / lap timer library.
 *
 *  - Count-up (stopwatch) and count-down modes
 *  - 64-bit microsecond time base, no 49-day overflow
 *  - Absolute-time events: at(elapsed), at(remaining), every(interval)
 *  - Tick, finish and event callbacks (plain function pointers)
 *  - Lap ring buffer, no heap allocation
 *  - Pluggable backends: polled (any Arduino core) or interrupt/task driven
 *    (ESP32, see CounterTimerEsp32.h)
 *
 * Callbacks are never executed inside an interrupt handler. They run from
 * CounterTimer::update(), either called by the sketch (polled mode) or by a
 * backend's dispatcher task.
 *
 * License: MIT
 */

#ifndef COUNTER_TIMER_H
#define COUNTER_TIMER_H

#include <stddef.h>
#include <stdint.h>

#if defined(ARDUINO)
#include <Arduino.h>
#endif

#include "CounterTimerConfig.h"
#include "CounterTimerBackend.h"

// Broken-down display time.
struct CounterTimerParts {
    uint32_t hours;
    uint8_t  minutes;
    uint8_t  seconds;
    uint16_t millis;   // 0..999, quantized to the selected precision
};

// One recorded lap.
struct CounterTimerLap {
    uint32_t number;   // 1-based lap number, keeps counting when the ring wraps
    uint64_t totalUs;  // elapsed time at the moment of the lap
    uint64_t lapUs;    // time since the previous lap (or since start)
};

class CounterTimer {
public:
    enum class Mode : uint8_t {
        CountUp,       // stopwatch: 0 -> optional target
        CountDown      // countdown: target -> 0
    };

    enum class State : uint8_t {
        Stopped,       // not running; value is frozen (or zero after reset)
        Running,
        Paused
    };

    // Display resolution. It also defines the interval of onTick().
    enum class Precision : uint8_t {
        Seconds,       // 1 s
        Tenths,        // 100 ms
        Hundredths,    // 10 ms
        Milliseconds   // 1 ms
    };

    // Callback types. Non-capturing lambdas convert to SimpleCallback.
    typedef void (*Callback)(void* user);
    typedef void (*SimpleCallback)();

    // Returned by event registration functions on failure.
    enum { InvalidEvent = -1 };

    explicit CounterTimer(Mode mode = Mode::CountUp,
                          Precision precision = Precision::Tenths);
    ~CounterTimer();

    // Timers own state that is referenced by backends, so they are not copyable.
    CounterTimer(const CounterTimer&) = delete;
    CounterTimer& operator=(const CounterTimer&) = delete;

    // ------------------------------------------------------------ setup ---

    // Select the backend (clock + optional wake-up alarm). Only allowed while
    // the timer is Stopped. Passing nullptr restores the default polled
    // backend. The backend object must outlive the timer.
    bool setBackend(CounterTimerBackend* backend);

    // Only allowed while Stopped.
    bool setMode(Mode mode);

    // Allowed at any time (affects formatting and the onTick() interval).
    void setPrecision(Precision precision);

    // Target / limit in milliseconds (max ~49.7 days).
    //  - CountDown: required, start() fails when it is 0
    //  - CountUp:   optional; 0 = no limit, otherwise the timer finishes
    // Only allowed while Stopped.
    bool setTargetMs(uint32_t milliseconds);
    bool setTarget(uint16_t hours, uint8_t minutes, uint8_t seconds);

    // ---------------------------------------------------------- control ---

    bool start();    // Stopped -> Running, always from zero (clears laps)
    bool pause();    // Running -> Paused
    bool resume();   // Paused  -> Running
    bool stop();     // Running/Paused -> Stopped, value is kept
    void reset();    // back to the initial value, clears laps, keeps callbacks
    bool lap();      // record a lap (Running or Paused)

    // Put a Stopped timer into `state` with `elapsedUs` already on the clock,
    // for example after a restart. Running continues from that value, events
    // that are already behind it do not fire, laps are cleared. Fails unless
    // the timer is Stopped.
    bool restore(State state, uint64_t elapsedUs);

    // Must be called regularly in polled mode; backends with a dispatcher
    // task call it for you. Runs all callbacks that became due and returns
    // how many were executed. Safe to call at any time.
    uint8_t update();

    // -------------------------------------------------------- callbacks ---
    // All callback registrations return an event id (or InvalidEvent when the
    // event table is full or the arguments are invalid).

    // Fire once when the elapsed time reaches `milliseconds`.
    int8_t atElapsed(uint32_t milliseconds, Callback cb, void* user = nullptr);
    int8_t atElapsed(uint32_t milliseconds, SimpleCallback cb);

    // Fire once when the remaining time drops to `milliseconds`
    // (CountDown mode only; set the mode before registering).
    int8_t atRemaining(uint32_t milliseconds, Callback cb, void* user = nullptr);
    int8_t atRemaining(uint32_t milliseconds, SimpleCallback cb);

    // Fire every `intervalMs` of elapsed time. If update() is late by more
    // than one interval the missed occurrences are skipped, not replayed.
    int8_t every(uint32_t intervalMs, Callback cb, void* user = nullptr);
    int8_t every(uint32_t intervalMs, SimpleCallback cb);

    bool removeEvent(int8_t id);
    void clearEvents();

    // Called once per precision step while running (for display refresh).
    void onTick(Callback cb, void* user = nullptr);
    void onTick(SimpleCallback cb);
    void clearTick();

    // Called once when the target is reached.
    void onFinish(Callback cb, void* user = nullptr);
    void onFinish(SimpleCallback cb);
    void clearFinish();

    // ------------------------------------------------------------ query ---

    State     state() const     { return m_state; }
    Mode      mode() const      { return m_mode; }
    Precision precision() const { return m_precision; }
    bool isRunning() const { return m_state == State::Running; }
    bool isPaused() const  { return m_state == State::Paused; }
    bool isStopped() const { return m_state == State::Stopped; }

    // True once the target was reached (also true between the deadline and
    // the next update() call).
    bool hasFinished() const;

    uint32_t targetMs() const { return m_targetMs; }

    uint64_t elapsedUs() const;     // full 64-bit range
    uint32_t elapsedMs() const;     // wraps like millis() after ~49.7 days
    uint32_t remainingMs() const;   // 0 when no target is set

    // Time shown to the user: remaining time in CountDown mode (rounded up
    // to the precision so that 00:00:00 is only shown when finished), elapsed
    // time in CountUp mode (rounded down).
    CounterTimerParts timeParts() const;

    // ------------------------------------------------------- formatting ---
    // All formatters write a NUL terminated string and return its length.
    // A 24 byte buffer is always large enough for a single time value.

    // "HH:MM:SS", "HH:MM:SS.f", "HH:MM:SS.ff" or "HH:MM:SS.fff"
    size_t formatTime(char* buffer, size_t size) const;

    // Total seconds, zero padded: "000123", "000123.4", ...
    size_t formatSeconds(char* buffer, size_t size) const;

    // "Lap 3: 00:00:12.3 (total 00:00:41.8)"; index 0 is the oldest lap.
    size_t formatLap(uint8_t index, char* buffer, size_t size) const;

    // Format an arbitrary duration (rounded down to the precision).
    static size_t formatDuration(uint64_t microseconds, Precision precision,
                                 char* buffer, size_t size);

    // ---- custom formats -------------------------------------------------
    //
    // A pattern is a string with '%' tokens (not printf!):
    //
    //   %H %M %S   hours, minutes (0-59) and seconds (0-59), 2 digits
    //   %h %m %s   TOTAL hours, minutes and seconds, no padding
    //   %F         fraction digits (as many as the precision defines)
    //   %.F        same, but with a leading '.'; prints nothing when the
    //              fraction has no digits (Precision::Seconds)
    //   %1F %2F %3F  exactly 1, 2 or 3 fraction digits (%.2F adds the '.')
    //   %%         a literal percent sign
    //
    // A number between '%' and the letter sets the minimum width (zero
    // padded): "%2m:%S" -> "75:03", "%6s" -> "003723", "%1M" -> "2".
    // Any other text is copied unchanged; unknown tokens are copied as they
    // are. The pattern also defines the display resolution: without a
    // fraction token a count-down is rounded up to whole seconds.
    //
    //   "%H:%M:%S%.F"   01:02:03.4
    //   "%2m:%S"        62:03
    //   "%6s.%1F"       003723.4
    //   "%h h %M min"   1 h 02 min

    // Default pattern used by formatTime() and timeString(). The pointer is
    // stored, not copied: pass a string literal or a global array.
    // nullptr restores the built-in format.
    void setFormat(const char* pattern);

    // Format the displayed value (remaining time in count-down mode,
    // elapsed time in count-up mode) with an ad-hoc pattern.
    size_t format(const char* pattern, char* buffer, size_t size) const;

    // Format any duration, for example a lap. `roundUp` selects count-down
    // style rounding; `precision` only defines what a plain %F means.
    static size_t formatPattern(uint64_t microseconds, const char* pattern,
                                Precision precision, bool roundUp,
                                char* buffer, size_t size);

#if defined(ARDUINO)
    String timeString() const;
    String timeString(const char* pattern) const;
    String secondsString() const;
    String lapString(uint8_t index) const;
#endif

    // ------------------------------------------------------------- laps ---

    uint8_t  lapCount() const;                          // stored laps
    uint32_t lapsRecorded() const;                      // laps since start()
    bool     getLap(uint8_t index, CounterTimerLap& out) const; // 0 = oldest
    bool     getLastLap(CounterTimerLap& out) const;
    void     clearLaps();

    static const char* version() { return COUNTERTIMER_VERSION; }

private:
    struct Event {
        Callback       cb;
        SimpleCallback scb;
        void*          user;
        uint32_t       valueMs;   // time (one shot) or interval (periodic)
        uint64_t       nextUs;    // next fire time on the elapsed axis
        uint8_t        kind;      // see EventKind in the .cpp
        bool           armed;
    };

    struct Pending {
        uint64_t       atUs;
        Callback       cb;
        SimpleCallback scb;
        void*          user;
    };

    // Internal helpers. Methods ending in "Locked" require the critical
    // section to be held by the caller.
    int8_t   addEvent(uint8_t kind, uint32_t ms, Callback cb,
                      SimpleCallback scb, void* user);
    uint64_t rawElapsedLocked(uint64_t nowUs) const;
    uint64_t elapsedLocked(uint64_t nowUs) const;
    uint64_t finishUsLocked() const;
    void     armEventLocked(Event& e, uint64_t elapsedUs) const;
    void     armAllLocked(uint64_t elapsedUs);
    bool     nextDeadlineLocked(uint64_t& absoluteUs) const;
    uint64_t tickIntervalUs() const;
    void     snapshot(uint64_t& elapsedUs, uint64_t& finishUs) const;
    void     clearLapsLocked();
    void     scheduleNext();
    static uint8_t addPending(Pending* list, uint8_t count, const Pending& p);

    CounterTimerBackend* m_backend;
    Mode      m_mode;
    Precision m_precision;
    const char* m_format;     // custom pattern or nullptr
    volatile State m_state;
    bool      m_finished;
    bool      m_inUpdate;
    uint32_t  m_version;      // bumped on every change that moves deadlines
    uint32_t  m_targetMs;
    uint64_t  m_baseUs;       // elapsed time accumulated before the current run
    uint64_t  m_stampUs;      // backend time at which the current run began

    Event     m_events[CT_MAX_EVENTS];

    Callback       m_tickCb;
    SimpleCallback m_tickScb;
    void*          m_tickUser;
    uint64_t       m_tickNextUs;

    Callback       m_finishCb;
    SimpleCallback m_finishScb;
    void*          m_finishUser;

    CounterTimerLap m_laps[CT_MAX_LAPS];
    uint8_t   m_lapHead;      // index of the oldest lap
    uint8_t   m_lapCount;
    uint32_t  m_lapTotal;
    uint64_t  m_lastLapUs;
};

#endif // COUNTER_TIMER_H
