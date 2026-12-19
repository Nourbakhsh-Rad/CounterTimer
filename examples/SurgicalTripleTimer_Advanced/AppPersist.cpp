#if defined(ARDUINO_ARCH_ESP32)
#include <Preferences.h>
#include <time.h>
#include "AppPersist.h"
#include "AppClock.h"

static const uint32_t MAGIC = 0x53545432;     // "STT2"

struct Blob {                                  // 32-bit fields only: no padding
  uint32_t  magic;
  TimerSnap t[TIMER_COUNT];
  uint32_t  crc;
};

static RTC_NOINIT_ATTR Blob s_rtc;
static Blob s_nvs;
static bool s_rtcOk = false, s_nvsOk = false;

static Blob s_last;                            // what the NVS copy was last based on
static bool s_haveLast = false;
static Blob s_pending;
static volatile bool s_dirty = false;
static uint32_t s_rtcStamp = 0;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t crcOf(const Blob& b) {
  const uint8_t* p = (const uint8_t*)&b;
  uint32_t h = 2166136261UL;
  for (size_t i = 0; i < offsetof(Blob, crc); i++) { h ^= p[i]; h *= 16777619UL; }
  return h;
}

static bool valid(const Blob& b) { return b.magic == MAGIC && b.crc == crcOf(b); }

static void seal(Blob& b) {
  b.magic = MAGIC;
  b.crc = crcOf(b);
}

void persistBegin() {
  s_rtcOk = valid(s_rtc);
  s_nvsOk = false;
  memset(&s_nvs, 0, sizeof(s_nvs));
  Preferences p;
  if (p.begin("stt-run", true)) {
    if (p.getBytesLength("snap") == sizeof(Blob)) p.getBytes("snap", &s_nvs, sizeof(Blob));
    p.end();
    s_nvsOk = valid(s_nvs);
  }
}

bool persistRestore(uint8_t i, uint32_t& state, uint64_t& elapsedMs, char* note, size_t noteSize) {
  note[0] = '\0';
  const Blob* src = s_rtcOk ? &s_rtc : (s_nvsOk ? &s_nvs : nullptr);
  if (!src || i >= TIMER_COUNT || src->t[i].state == SNAP_IDLE || src->t[i].state > SNAP_STOP) return false;

  const TimerSnap& t = src->t[i];
  state = t.state;
  elapsedMs = t.elapsedMs;
  if (state != SNAP_RUN) return true;

  const uint32_t now = clockValid() ? (uint32_t)time(nullptr) : 0;
  if (now && t.utc && now >= t.utc) {
    const uint32_t gap = now - t.utc;
    if (gap <= RESTORE_MAX_GAP_SEC) {
      elapsedMs += (uint64_t)gap * 1000ULL;
      snprintf(note, noteSize, "+%lus", (unsigned long)gap);
    } else {
      state = SNAP_PAUSE;
      snprintf(note, noteSize, "off too long");
    }
  } else if (!s_rtcOk) {                       // power was lost and the time of the loss is unknown
    state = SNAP_PAUSE;
    snprintf(note, noteSize, "no clock");
  }
  return true;
}

void persistUpdate(const TimerSnap now[TIMER_COUNT]) {
  bool changed = !s_haveLast;
  for (uint8_t i = 0; i < TIMER_COUNT && !changed; i++) {
    changed = now[i].state != s_last.t[i].state || (now[i].utc && !s_last.t[i].utc);
  }
  const uint32_t ms = millis();
  if (!changed && ms - s_rtcStamp < 1000) return;
  s_rtcStamp = ms;

  Blob b = {};
  for (uint8_t i = 0; i < TIMER_COUNT; i++) b.t[i] = now[i];
  seal(b);
  s_rtc = b;
  if (changed) {
    s_last = b;
    s_haveLast = true;
    portENTER_CRITICAL(&s_mux);
    s_pending = b;
    s_dirty = true;
    portEXIT_CRITICAL(&s_mux);
  }
}

void persistFlush() {
  if (!s_dirty) return;
  Blob b;
  portENTER_CRITICAL(&s_mux);
  b = s_pending;
  s_dirty = false;
  portEXIT_CRITICAL(&s_mux);
  Preferences p;
  if (!p.begin("stt-run", false)) return;
  p.putBytes("snap", &b, sizeof(Blob));
  p.end();
}

void persistErase() {
  Preferences p;
  if (p.begin("stt-run", false)) { p.clear(); p.end(); }
  memset(&s_rtc, 0, sizeof(s_rtc));
  s_dirty = false;
}
#endif
