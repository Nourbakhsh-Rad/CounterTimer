// Wall clock: ESP32 system time (UTC), backed by an optional DS3231 and NTP.
// The timers do not use it, so setting the clock never changes a running timer.
#pragma once
#include <time.h>
#include "Config.h"

void clockBegin();                       // after Wire.begin() and lookLoad()
void clockStartNtp();                    // router connected, or NTP settings changed
int32_t clockNtpAgoSec();                // seconds since the last NTP sync, -1 = none yet
void clockApplyTimezone();
void clockLoop();
bool clockSetUtc(time_t utc);
bool clockSetLocal(int y, int mo, int d, int h, int mi);
bool clockValid();
bool clockHasRtc();
const char* clockSource();               // "RTC", "NTP", "Web" or "Not set"
void clockDateText(char* out, size_t n); // YYYY/MM/DD in the selected calendar
void clockTimeText(char* out, size_t n); // HH:MM:SS
