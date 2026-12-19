/*
 * CounterTimer.cpp
 */

#include "CounterTimer.h"
#include "CounterTimerPlatform.h"

#include <stdio.h>

namespace {

enum EventKind {
    KindFree = 0,
    KindElapsed,
    KindRemaining,
    KindEvery
};

typedef CounterTimerLockGuard Guard;

const uint64_t kUsPerMs = 1000ULL;

uint64_t unitUs(CounterTimer::Precision p) {
    switch (p) {
        case CounterTimer::Precision::Seconds:      return 1000000ULL;
        case CounterTimer::Precision::Tenths:       return 100000ULL;
        case CounterTimer::Precision::Hundredths:   return 10000ULL;
        default:                                    return 1000ULL;
    }
}

uint32_t unitsPerSecond(CounterTimer::Precision p) {
    return (uint32_t)(1000000ULL / unitUs(p));
}

// Split a duration into display parts, rounding down to the precision.
CounterTimerParts partsFromUs(uint64_t us, CounterTimer::Precision p) {
    const uint32_t ups = unitsPerSecond(p);
    const uint64_t units = us / unitUs(p);
    const uint64_t secs = units / ups;
    const uint32_t frac = (uint32_t)(units % ups);

    CounterTimerParts parts;
    parts.hours   = (uint32_t)(secs / 3600ULL);
    parts.minutes = (uint8_t)((secs / 60ULL) % 60ULL);
    parts.seconds = (uint8_t)(secs % 60ULL);
    parts.millis  = (uint16_t)(frac * (1000UL / ups));
    return parts;
}

// Value that is shown to the user, in microseconds. Count-down values are
// rounded up to the precision so the display reaches zero only at the end.
uint64_t displayUs(CounterTimer::Mode mode, CounterTimer::Precision p,
                   uint64_t elapsed, uint64_t finish) {
    if (mode == CounterTimer::Mode::CountDown) {
        const uint64_t remaining = (finish > elapsed) ? (finish - elapsed) : 0;
        const uint64_t unit = unitUs(p);
        return ((remaining + unit - 1) / unit) * unit;
    }
    return elapsed;
}

size_t clampLength(int written, size_t size) {
    if (written < 0) return 0;
    if ((size_t)written >= size) return size - 1;
    return (size_t)written;
}

// ---- pattern formatting helpers -------------------------------------------

struct Out {
    char*  buf;
    size_t size;
    size_t len;     // characters produced so far (may exceed size)
};

void putChar(Out& o, char c) {
    if (o.len + 1 < o.size) o.buf[o.len] = c;
    o.len++;
}

void putNumber(Out& o, uint64_t value, uint8_t width) {
    char tmp[21];
    uint8_t n = 0;
    do {
        tmp[n++] = (char)('0' + (uint8_t)(value % 10ULL));
        value /= 10ULL;
    } while (value != 0);
    for (uint8_t i = n; i < width; i++) putChar(o, '0');
    while (n > 0) putChar(o, tmp[--n]);
}

struct Token {
    bool    dot;
    bool    hasWidth;
    uint8_t width;
    char    kind;
    bool    valid;
};

// `p` points just after a '%'. Consumes the token (up to and including the
// kind character) when it is valid; on an invalid token `p` is left on the
// offending character so the caller can emit the text literally.
Token parseToken(const char*& p) {
    Token t;
    t.dot = false;
    t.hasWidth = false;
    t.width = 0;
    t.kind = 0;
    t.valid = false;

    const char* q = p;
    if (*q == '.') { t.dot = true; q++; }
    while (*q >= '0' && *q <= '9') {
        t.hasWidth = true;
        if (t.width < 20) t.width = (uint8_t)(t.width * 10 + (*q - '0'));
        q++;
    }
    const char k = *q;
    switch (k) {
        case 'H': case 'M': case 'S':
        case 'h': case 'm': case 's':
            t.valid = !t.dot;
            break;
        case 'F':
            t.valid = true;
            break;
        case '%':
            t.valid = !t.dot && !t.hasWidth;
            break;
        default:
            break;
    }
    t.kind = k;
    if (t.valid) {
        p = q + 1;
    } else {
        p = q;
    }
    return t;
}

uint8_t precisionDigits(CounterTimer::Precision p) {
    switch (p) {
        case CounterTimer::Precision::Seconds:    return 0;
        case CounterTimer::Precision::Tenths:     return 1;
        case CounterTimer::Precision::Hundredths: return 2;
        default:                                  return 3;
    }
}

uint8_t fractionDigits(const Token& t, CounterTimer::Precision precision) {
    if (!t.hasWidth) return precisionDigits(precision);
    if (t.width < 1) return 1;
    return (t.width > 3) ? 3 : t.width;
}

uint64_t quantumForDigits(uint8_t digits) {
    switch (digits) {
        case 0:  return 1000000ULL;
        case 1:  return 100000ULL;
        case 2:  return 10000ULL;
        default: return 1000ULL;
    }
}

} // namespace

// ------------------------------------------------------ construction ---

CounterTimer::CounterTimer(Mode mode, Precision precision)
    : m_backend(&counterTimerDefaultBackend())
    , m_mode(mode)
    , m_precision(precision)
    , m_format(nullptr)
    , m_state(State::Stopped)
    , m_finished(false)
    , m_inUpdate(false)
    , m_version(0)
    , m_targetMs(0)
    , m_baseUs(0)
    , m_stampUs(0)
    , m_tickCb(nullptr)
    , m_tickScb(nullptr)
    , m_tickUser(nullptr)
    , m_tickNextUs(0)
    , m_finishCb(nullptr)
    , m_finishScb(nullptr)
    , m_finishUser(nullptr)
    , m_lapHead(0)
    , m_lapCount(0)
    , m_lapTotal(0)
    , m_lastLapUs(0)
{
    for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
        m_events[i].cb = nullptr;
        m_events[i].scb = nullptr;
        m_events[i].user = nullptr;
        m_events[i].valueMs = 0;
        m_events[i].nextUs = 0;
        m_events[i].kind = KindFree;
        m_events[i].armed = false;
    }
    for (uint8_t i = 0; i < CT_MAX_LAPS; i++) {
        m_laps[i].number = 0;
        m_laps[i].totalUs = 0;
        m_laps[i].lapUs = 0;
    }
}

CounterTimer::~CounterTimer() {
    if (m_backend) {
        m_backend->disarm();
        m_backend->attached(nullptr);
    }
}

// ------------------------------------------------------------- setup ---

bool CounterTimer::setBackend(CounterTimerBackend* backend) {
    if (!backend) {
        backend = &counterTimerDefaultBackend();
    }
    {
        Guard guard;
        if (m_state != State::Stopped) return false;
    }
    if (backend == m_backend) return true;

    m_backend->disarm();
    m_backend->attached(nullptr);
    m_backend = backend;
    m_backend->attached(this);
    return true;
}

bool CounterTimer::setMode(Mode mode) {
    Guard guard;
    if (m_state != State::Stopped) return false;
    m_mode = mode;
    return true;
}

void CounterTimer::setPrecision(Precision precision) {
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        m_precision = precision;
        if (m_state != State::Stopped) {
            const uint64_t interval = tickIntervalUs();
            m_tickNextUs = (elapsedLocked(now) / interval + 1) * interval;
            ++m_version;
        }
    }
    scheduleNext();
}

bool CounterTimer::setTargetMs(uint32_t milliseconds) {
    Guard guard;
    if (m_state != State::Stopped) return false;
    m_targetMs = milliseconds;
    return true;
}

bool CounterTimer::setTarget(uint16_t hours, uint8_t minutes, uint8_t seconds) {
    const uint64_t ms = ((uint64_t)hours * 3600ULL +
                         (uint64_t)minutes * 60ULL +
                         (uint64_t)seconds) * 1000ULL;
    if (ms > 0xFFFFFFFFULL) return false;
    return setTargetMs((uint32_t)ms);
}

// ----------------------------------------------------------- control ---

bool CounterTimer::start() {
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        if (m_state != State::Stopped) return false;
        if (m_mode == Mode::CountDown && m_targetMs == 0) return false;

        m_baseUs = 0;
        m_stampUs = now;
        m_finished = false;
        clearLapsLocked();
        armAllLocked(0);
        m_state = State::Running;
        ++m_version;
    }
    scheduleNext();
    return true;
}

bool CounterTimer::pause() {
    update();  // run everything that is already due before freezing time
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        if (m_state != State::Running) return false;
        m_baseUs = elapsedLocked(now);
        m_state = State::Paused;
        ++m_version;
    }
    scheduleNext();
    return true;
}

bool CounterTimer::resume() {
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        if (m_state != State::Paused) return false;
        m_stampUs = now;
        m_state = State::Running;
        ++m_version;
    }
    scheduleNext();
    return true;
}

bool CounterTimer::stop() {
    update();
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        if (m_state == State::Stopped) return false;
        m_baseUs = elapsedLocked(now);
        m_state = State::Stopped;
        ++m_version;
    }
    scheduleNext();
    return true;
}

void CounterTimer::reset() {
    {
        Guard guard;
        m_state = State::Stopped;
        m_baseUs = 0;
        m_stampUs = 0;
        m_finished = false;
        m_tickNextUs = 0;
        clearLapsLocked();
        for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
            m_events[i].armed = false;
        }
        ++m_version;
    }
    scheduleNext();
}

bool CounterTimer::restore(State state, uint64_t elapsedUs) {
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        if (m_state != State::Stopped) return false;

        m_baseUs = elapsedUs;
        m_stampUs = now;
        m_finished = false;
        clearLapsLocked();
        armAllLocked(elapsedUs);
        m_state = state;
        ++m_version;
    }
    scheduleNext();
    return true;
}

bool CounterTimer::lap() {
    const uint64_t now = m_backend->nowUs();
    Guard guard;
    if (m_state == State::Stopped) return false;

    const uint64_t elapsed = elapsedLocked(now);

    CounterTimerLap entry;
    entry.number = ++m_lapTotal;
    entry.totalUs = elapsed;
    entry.lapUs = (elapsed >= m_lastLapUs) ? (elapsed - m_lastLapUs) : 0;
    m_lastLapUs = elapsed;

    uint8_t index;
    if (m_lapCount < CT_MAX_LAPS) {
        index = (uint8_t)((m_lapHead + m_lapCount) % CT_MAX_LAPS);
        m_lapCount++;
    } else {
        index = m_lapHead;
        m_lapHead = (uint8_t)((m_lapHead + 1) % CT_MAX_LAPS);
    }
    m_laps[index] = entry;
    return true;
}

// ------------------------------------------------------------ update ---

uint8_t CounterTimer::addPending(Pending* list, uint8_t count, const Pending& p) {
    // Insertion sort by time; equal times keep their insertion order.
    uint8_t i = count;
    while (i > 0 && list[i - 1].atUs > p.atUs) {
        list[i] = list[i - 1];
        --i;
    }
    list[i] = p;
    return (uint8_t)(count + 1);
}

uint8_t CounterTimer::update() {
    const uint64_t now = m_backend->nowUs();
    Pending pending[CT_MAX_EVENTS + 2];
    uint8_t count = 0;

    {
        Guard guard;
        if (m_inUpdate) return 0;   // another context is already dispatching
        m_inUpdate = true;

        if (m_state == State::Running) {
            const uint64_t finish = finishUsLocked();
            uint64_t elapsed = rawElapsedLocked(now);
            const bool finishing = (finish != 0) && (elapsed >= finish);
            if (finishing) elapsed = finish;
            bool changed = false;

            for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
                Event& e = m_events[i];
                if (!e.armed || e.nextUs > elapsed) continue;

                Pending p;
                p.atUs = e.nextUs;
                p.cb = e.cb;
                p.scb = e.scb;
                p.user = e.user;
                count = addPending(pending, count, p);
                changed = true;

                if (e.kind == KindEvery) {
                    const uint64_t interval = (uint64_t)e.valueMs * kUsPerMs;
                    e.nextUs += interval;
                    if (e.nextUs <= elapsed) {
                        e.nextUs = (elapsed / interval + 1) * interval;
                    }
                } else {
                    e.armed = false;
                }
            }

            if ((m_tickCb || m_tickScb) && m_tickNextUs <= elapsed) {
                Pending p;
                p.atUs = m_tickNextUs;
                p.cb = m_tickCb;
                p.scb = m_tickScb;
                p.user = m_tickUser;
                count = addPending(pending, count, p);

                const uint64_t interval = tickIntervalUs();
                m_tickNextUs += interval;
                if (m_tickNextUs <= elapsed) {
                    m_tickNextUs = (elapsed / interval + 1) * interval;
                }
                changed = true;
            }

            if (finishing) {
                m_baseUs = finish;
                m_state = State::Stopped;
                m_finished = true;
                if (m_finishCb || m_finishScb) {
                    Pending p;
                    p.atUs = finish;
                    p.cb = m_finishCb;
                    p.scb = m_finishScb;
                    p.user = m_finishUser;
                    count = addPending(pending, count, p);
                }
                changed = true;
            }

            if (changed) ++m_version;
        }
    }

    // Callbacks run outside the critical section so they may use the API.
    for (uint8_t i = 0; i < count; i++) {
        if (pending[i].cb) {
            pending[i].cb(pending[i].user);
        } else if (pending[i].scb) {
            pending[i].scb();
        }
    }

    {
        Guard guard;
        m_inUpdate = false;
    }
    scheduleNext();
    return count;
}

void CounterTimer::scheduleNext() {
    if (!m_backend) return;

    // Re-arm until the deadline that was armed matches the final state, so
    // concurrent changes from another context can never leave a stale alarm.
    for (;;) {
        bool has;
        uint64_t deadline = 0;
        uint32_t version;
        {
            Guard guard;
            has = nextDeadlineLocked(deadline);
            version = m_version;
        }
        if (has) {
            m_backend->arm(deadline);
        } else {
            m_backend->disarm();
        }
        {
            Guard guard;
            if (version == m_version) return;
        }
    }
}

bool CounterTimer::nextDeadlineLocked(uint64_t& absoluteUs) const {
    if (m_state != State::Running) return false;

    bool has = false;
    uint64_t best = 0;

    for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
        if (m_events[i].armed && (!has || m_events[i].nextUs < best)) {
            best = m_events[i].nextUs;
            has = true;
        }
    }
    if ((m_tickCb || m_tickScb) && (!has || m_tickNextUs < best)) {
        best = m_tickNextUs;
        has = true;
    }
    const uint64_t finish = finishUsLocked();
    if (finish != 0 && (!has || finish < best)) {
        best = finish;
        has = true;
    }
    if (!has) return false;

    absoluteUs = (best > m_baseUs) ? (m_stampUs + (best - m_baseUs)) : m_stampUs;
    return true;
}

// --------------------------------------------------------- callbacks ---

int8_t CounterTimer::addEvent(uint8_t kind, uint32_t ms, Callback cb,
                              SimpleCallback scb, void* user) {
    if (!cb && !scb) return InvalidEvent;
    if (kind == KindEvery && ms == 0) return InvalidEvent;

    const uint64_t now = m_backend->nowUs();
    int8_t id = InvalidEvent;
    {
        Guard guard;
        if (kind == KindRemaining && m_mode != Mode::CountDown) return InvalidEvent;

        for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
            if (m_events[i].kind == KindFree) {
                id = (int8_t)i;
                break;
            }
        }
        if (id < 0) return InvalidEvent;

        Event& e = m_events[id];
        e.cb = cb;
        e.scb = scb;
        e.user = user;
        e.valueMs = ms;
        e.kind = kind;
        e.armed = false;
        e.nextUs = 0;
        if (m_state != State::Stopped) {
            armEventLocked(e, elapsedLocked(now));
        }
        ++m_version;
    }
    scheduleNext();
    return id;
}

int8_t CounterTimer::atElapsed(uint32_t ms, Callback cb, void* user) {
    return addEvent(KindElapsed, ms, cb, nullptr, user);
}
int8_t CounterTimer::atElapsed(uint32_t ms, SimpleCallback cb) {
    return addEvent(KindElapsed, ms, nullptr, cb, nullptr);
}
int8_t CounterTimer::atRemaining(uint32_t ms, Callback cb, void* user) {
    return addEvent(KindRemaining, ms, cb, nullptr, user);
}
int8_t CounterTimer::atRemaining(uint32_t ms, SimpleCallback cb) {
    return addEvent(KindRemaining, ms, nullptr, cb, nullptr);
}
int8_t CounterTimer::every(uint32_t intervalMs, Callback cb, void* user) {
    return addEvent(KindEvery, intervalMs, cb, nullptr, user);
}
int8_t CounterTimer::every(uint32_t intervalMs, SimpleCallback cb) {
    return addEvent(KindEvery, intervalMs, nullptr, cb, nullptr);
}

bool CounterTimer::removeEvent(int8_t id) {
    {
        Guard guard;
        if (id < 0 || id >= CT_MAX_EVENTS) return false;
        if (m_events[id].kind == KindFree) return false;
        m_events[id].kind = KindFree;
        m_events[id].armed = false;
        m_events[id].cb = nullptr;
        m_events[id].scb = nullptr;
        ++m_version;
    }
    scheduleNext();
    return true;
}

void CounterTimer::clearEvents() {
    {
        Guard guard;
        for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
            m_events[i].kind = KindFree;
            m_events[i].armed = false;
            m_events[i].cb = nullptr;
            m_events[i].scb = nullptr;
        }
        ++m_version;
    }
    scheduleNext();
}

void CounterTimer::onTick(Callback cb, void* user) {
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        m_tickCb = cb;
        m_tickScb = nullptr;
        m_tickUser = user;
        if (m_state != State::Stopped) {
            const uint64_t interval = tickIntervalUs();
            m_tickNextUs = (elapsedLocked(now) / interval + 1) * interval;
        }
        ++m_version;
    }
    scheduleNext();
}

void CounterTimer::onTick(SimpleCallback cb) {
    const uint64_t now = m_backend->nowUs();
    {
        Guard guard;
        m_tickCb = nullptr;
        m_tickScb = cb;
        m_tickUser = nullptr;
        if (m_state != State::Stopped) {
            const uint64_t interval = tickIntervalUs();
            m_tickNextUs = (elapsedLocked(now) / interval + 1) * interval;
        }
        ++m_version;
    }
    scheduleNext();
}

void CounterTimer::clearTick() {
    {
        Guard guard;
        m_tickCb = nullptr;
        m_tickScb = nullptr;
        m_tickUser = nullptr;
        ++m_version;
    }
    scheduleNext();
}

void CounterTimer::onFinish(Callback cb, void* user) {
    Guard guard;
    m_finishCb = cb;
    m_finishScb = nullptr;
    m_finishUser = user;
}

void CounterTimer::onFinish(SimpleCallback cb) {
    Guard guard;
    m_finishCb = nullptr;
    m_finishScb = cb;
    m_finishUser = nullptr;
}

void CounterTimer::clearFinish() {
    Guard guard;
    m_finishCb = nullptr;
    m_finishScb = nullptr;
    m_finishUser = nullptr;
}

// ------------------------------------------------------------- query ---

bool CounterTimer::hasFinished() const {
    const uint64_t now = m_backend->nowUs();
    Guard guard;
    if (m_finished) return true;
    const uint64_t finish = finishUsLocked();
    return m_state == State::Running && finish != 0 &&
           rawElapsedLocked(now) >= finish;
}

uint64_t CounterTimer::elapsedUs() const {
    const uint64_t now = m_backend->nowUs();
    Guard guard;
    return elapsedLocked(now);
}

uint32_t CounterTimer::elapsedMs() const {
    return (uint32_t)(elapsedUs() / kUsPerMs);
}

uint32_t CounterTimer::remainingMs() const {
    uint64_t elapsed, finish;
    snapshot(elapsed, finish);
    if (finish == 0) return 0;
    const uint64_t remaining = (finish > elapsed) ? (finish - elapsed) : 0;
    return (uint32_t)((remaining + kUsPerMs - 1) / kUsPerMs);
}

CounterTimerParts CounterTimer::timeParts() const {
    uint64_t elapsed, finish;
    snapshot(elapsed, finish);
    return partsFromUs(displayUs(m_mode, m_precision, elapsed, finish), m_precision);
}

void CounterTimer::snapshot(uint64_t& elapsed, uint64_t& finish) const {
    const uint64_t now = m_backend->nowUs();
    Guard guard;
    elapsed = elapsedLocked(now);
    finish = finishUsLocked();
}

// -------------------------------------------------------- formatting ---

size_t CounterTimer::formatDuration(uint64_t us, Precision precision,
                                    char* buffer, size_t size) {
    if (!buffer || size == 0) return 0;
    const CounterTimerParts t = partsFromUs(us, precision);
    int n;
    switch (precision) {
        case Precision::Seconds:
            n = snprintf(buffer, size, "%02lu:%02u:%02u",
                         (unsigned long)t.hours, (unsigned)t.minutes,
                         (unsigned)t.seconds);
            break;
        case Precision::Tenths:
            n = snprintf(buffer, size, "%02lu:%02u:%02u.%01u",
                         (unsigned long)t.hours, (unsigned)t.minutes,
                         (unsigned)t.seconds, (unsigned)(t.millis / 100));
            break;
        case Precision::Hundredths:
            n = snprintf(buffer, size, "%02lu:%02u:%02u.%02u",
                         (unsigned long)t.hours, (unsigned)t.minutes,
                         (unsigned)t.seconds, (unsigned)(t.millis / 10));
            break;
        default:
            n = snprintf(buffer, size, "%02lu:%02u:%02u.%03u",
                         (unsigned long)t.hours, (unsigned)t.minutes,
                         (unsigned)t.seconds, (unsigned)t.millis);
            break;
    }
    return clampLength(n, size);
}

size_t CounterTimer::formatPattern(uint64_t us, const char* pattern,
                                   Precision precision, bool roundUp,
                                   char* buffer, size_t size) {
    if (!buffer || size == 0) return 0;
    buffer[0] = '\0';
    if (!pattern) return 0;

    // Pass 1: the finest fraction in the pattern defines the resolution.
    uint8_t maxDigits = 0;
    for (const char* p = pattern; *p != '\0';) {
        if (*p++ != '%') continue;
        const Token t = parseToken(p);
        if (t.valid && t.kind == 'F') {
            const uint8_t d = fractionDigits(t, precision);
            if (d > maxDigits) maxDigits = d;
        }
        if (!t.valid && *p != '\0') p++;     // skip the offending character
    }

    const uint64_t quantum = quantumForDigits(maxDigits);
    const uint64_t value = roundUp ? ((us + quantum - 1) / quantum) * quantum
                                   : (us / quantum) * quantum;
    const uint64_t totalSeconds = value / 1000000ULL;
    const uint32_t fractionUs = (uint32_t)(value % 1000000ULL);

    // Pass 2: produce the text.
    Out out;
    out.buf = buffer;
    out.size = size;
    out.len = 0;

    for (const char* p = pattern; *p != '\0';) {
        const char c = *p++;
        if (c != '%') {
            putChar(out, c);
            continue;
        }

        const char* start = p - 1;           // the '%'
        const Token t = parseToken(p);
        if (!t.valid) {
            // Copy the malformed token unchanged.
            const char* end = (*p != '\0') ? p + 1 : p;
            for (const char* q = start; q < end; q++) putChar(out, *q);
            p = end;
            continue;
        }

        switch (t.kind) {
            case 'H': putNumber(out, totalSeconds / 3600ULL, t.hasWidth ? t.width : 2); break;
            case 'M': putNumber(out, (totalSeconds / 60ULL) % 60ULL, t.hasWidth ? t.width : 2); break;
            case 'S': putNumber(out, totalSeconds % 60ULL, t.hasWidth ? t.width : 2); break;
            case 'h': putNumber(out, totalSeconds / 3600ULL, t.hasWidth ? t.width : 1); break;
            case 'm': putNumber(out, totalSeconds / 60ULL, t.hasWidth ? t.width : 1); break;
            case 's': putNumber(out, totalSeconds, t.hasWidth ? t.width : 1); break;
            case 'F': {
                const uint8_t digits = fractionDigits(t, precision);
                if (digits > 0) {
                    if (t.dot) putChar(out, '.');
                    const uint32_t divisor = (digits == 1) ? 100000UL
                                           : (digits == 2) ? 10000UL : 1000UL;
                    putNumber(out, fractionUs / divisor, digits);
                }
                break;
            }
            default:  // '%'
                putChar(out, '%');
                break;
        }
    }

    const size_t last = (out.len < size) ? out.len : size - 1;
    buffer[last] = '\0';
    return last;
}

void CounterTimer::setFormat(const char* pattern) {
    Guard guard;
    m_format = pattern;
}

size_t CounterTimer::format(const char* pattern, char* buffer, size_t size) const {
    uint64_t elapsed, finish;
    snapshot(elapsed, finish);
    const bool down = (m_mode == Mode::CountDown);
    const uint64_t value = down ? ((finish > elapsed) ? (finish - elapsed) : 0)
                                : elapsed;
    return formatPattern(value, pattern, m_precision, down, buffer, size);
}

size_t CounterTimer::formatTime(char* buffer, size_t size) const {
    const char* pattern;
    {
        Guard guard;
        pattern = m_format;
    }
    if (pattern != nullptr) {
        return format(pattern, buffer, size);
    }
    uint64_t elapsed, finish;
    snapshot(elapsed, finish);
    return formatDuration(displayUs(m_mode, m_precision, elapsed, finish),
                          m_precision, buffer, size);
}

size_t CounterTimer::formatSeconds(char* buffer, size_t size) const {
    if (!buffer || size == 0) return 0;

    uint64_t elapsed, finish;
    snapshot(elapsed, finish);
    const uint64_t us = displayUs(m_mode, m_precision, elapsed, finish);
    const uint32_t ups = unitsPerSecond(m_precision);
    const uint64_t units = us / unitUs(m_precision);
    const unsigned long secs = (unsigned long)(units / ups);
    const unsigned frac = (unsigned)(units % ups);

    int n;
    switch (m_precision) {
        case Precision::Seconds:
            n = snprintf(buffer, size, "%06lu", secs);
            break;
        case Precision::Tenths:
            n = snprintf(buffer, size, "%06lu.%01u", secs, frac);
            break;
        case Precision::Hundredths:
            n = snprintf(buffer, size, "%06lu.%02u", secs, frac);
            break;
        default:
            n = snprintf(buffer, size, "%06lu.%03u", secs, frac);
            break;
    }
    return clampLength(n, size);
}

size_t CounterTimer::formatLap(uint8_t index, char* buffer, size_t size) const {
    if (!buffer || size == 0) return 0;
    buffer[0] = '\0';

    CounterTimerLap entry;
    if (!getLap(index, entry)) return 0;

    char lapText[28];
    char totalText[28];
    formatDuration(entry.lapUs, m_precision, lapText, sizeof(lapText));
    formatDuration(entry.totalUs, m_precision, totalText, sizeof(totalText));

    const int n = snprintf(buffer, size, "Lap %lu: %s (total %s)",
                           (unsigned long)entry.number, lapText, totalText);
    return clampLength(n, size);
}

#if defined(ARDUINO)
String CounterTimer::timeString() const {
    char buffer[28];
    formatTime(buffer, sizeof(buffer));
    return String(buffer);
}

String CounterTimer::timeString(const char* pattern) const {
    char buffer[48];
    format(pattern, buffer, sizeof(buffer));
    return String(buffer);
}

String CounterTimer::secondsString() const {
    char buffer[28];
    formatSeconds(buffer, sizeof(buffer));
    return String(buffer);
}

String CounterTimer::lapString(uint8_t index) const {
    char buffer[72];
    formatLap(index, buffer, sizeof(buffer));
    return String(buffer);
}
#endif

// -------------------------------------------------------------- laps ---

uint8_t CounterTimer::lapCount() const {
    Guard guard;
    return m_lapCount;
}

uint32_t CounterTimer::lapsRecorded() const {
    Guard guard;
    return m_lapTotal;
}

bool CounterTimer::getLap(uint8_t index, CounterTimerLap& out) const {
    Guard guard;
    if (index >= m_lapCount) return false;
    out = m_laps[(m_lapHead + index) % CT_MAX_LAPS];
    return true;
}

bool CounterTimer::getLastLap(CounterTimerLap& out) const {
    Guard guard;
    if (m_lapCount == 0) return false;
    out = m_laps[(m_lapHead + m_lapCount - 1) % CT_MAX_LAPS];
    return true;
}

void CounterTimer::clearLaps() {
    Guard guard;
    clearLapsLocked();
}

void CounterTimer::clearLapsLocked() {
    m_lapHead = 0;
    m_lapCount = 0;
    m_lapTotal = 0;
    m_lastLapUs = 0;
}

// ---------------------------------------------------------- internals ---

uint64_t CounterTimer::rawElapsedLocked(uint64_t nowUs) const {
    uint64_t elapsed = m_baseUs;
    if (m_state == State::Running && nowUs > m_stampUs) {
        elapsed += nowUs - m_stampUs;
    }
    return elapsed;
}

uint64_t CounterTimer::elapsedLocked(uint64_t nowUs) const {
    uint64_t elapsed = rawElapsedLocked(nowUs);
    const uint64_t finish = finishUsLocked();
    if (finish != 0 && elapsed > finish) elapsed = finish;
    return elapsed;
}

uint64_t CounterTimer::finishUsLocked() const {
    return (uint64_t)m_targetMs * kUsPerMs;   // 0 means "no target"
}

uint64_t CounterTimer::tickIntervalUs() const {
    return unitUs(m_precision);
}

void CounterTimer::armEventLocked(Event& e, uint64_t elapsed) const {
    const uint64_t value = (uint64_t)e.valueMs * kUsPerMs;
    switch (e.kind) {
        case KindElapsed:
            e.nextUs = value;
            e.armed = true;
            break;
        case KindRemaining: {
            const uint64_t target = finishUsLocked();
            if (m_mode == Mode::CountDown && target != 0) {
                e.nextUs = (value >= target) ? 0 : (target - value);
                e.armed = true;
            } else {
                e.armed = false;
            }
            break;
        }
        case KindEvery:
            e.nextUs = (elapsed / value + 1) * value;
            e.armed = true;
            break;
        default:
            e.armed = false;
            break;
    }
}

void CounterTimer::armAllLocked(uint64_t elapsed) {
    for (uint8_t i = 0; i < CT_MAX_EVENTS; i++) {
        if (m_events[i].kind != KindFree) {
            armEventLocked(m_events[i], elapsed);
        }
    }
    const uint64_t interval = tickIntervalUs();
    m_tickNextUs = (elapsed / interval + 1) * interval;
}
