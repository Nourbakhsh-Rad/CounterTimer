// Timer state that survives a restart.
//   RTC memory: refreshed every second; survives software resets, watchdog and
//               most brown-outs. No flash wear.
//   NVS flash : written only when a timer changes state (start, pause, ...);
//               survives a power loss. While a timer runs, its value is
//               "value at that moment + wall-clock time since", which needs a
//               valid clock (DS3231 or NTP).
#pragma once
#include <stddef.h>
#include "Config.h"

enum : uint32_t { SNAP_IDLE = 0, SNAP_RUN = 1, SNAP_PAUSE = 2, SNAP_STOP = 3 };

struct TimerSnap {
  uint32_t state;
  uint32_t elapsedMs;
  uint32_t utc;          // when elapsedMs was taken, 0 = clock was not valid
};

void persistBegin();
// True if timer i has something to restore. `note` is a short remark for the log.
bool persistRestore(uint8_t i, uint32_t& state, uint64_t& elapsedMs, char* note, size_t noteSize);
void persistUpdate(const TimerSnap now[TIMER_COUNT]);   // often, from one task
void persistFlush();                                    // from loop(): flash writes
void persistErase();
