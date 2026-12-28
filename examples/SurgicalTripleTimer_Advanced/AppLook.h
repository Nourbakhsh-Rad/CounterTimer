// Colours, calendar and time zone, stored in NVS.
#pragma once
#include "Config.h"

struct Look {
  uint32_t title[TIMER_COUNT];   // 0xRRGGBB
  uint32_t value[TIMER_COUNT];
  uint32_t date;
  uint32_t time;
  uint8_t  jalali;               // 0 = Gregorian, 1 = Jalali
  char     tz[48];               // POSIX TZ string
};

struct NtpCfg {
  bool     enabled;
  uint16_t minutes;              // sync interval
  char     server1[40];
  char     server2[40];
};

extern Look g_look;
extern NtpCfg g_ntp;
extern uint32_t g_dim[TIMER_COUNT];   // 0xRRGGBB of inactive text per timer (leading zeros, idle state)

void lookLoad();
void lookSave();
void lookErase();
