#if defined(ARDUINO_ARCH_ESP32)
#include <Preferences.h>
#include "AppLook.h"

static const Look DEFAULT_LOOK = {
  {0x00E5FF, 0xFFD600, 0xFF80AB},
  {0xFFFFFF, 0xFFFFFF, 0xFFFFFF},
  0xB0BEC5, 0x69F0AE, 0, "<+0330>-3:30"
};

static const NtpCfg DEFAULT_NTP = {true, 60, "pool.ntp.org", "time.nist.gov"};

Look g_look = DEFAULT_LOOK;
NtpCfg g_ntp = DEFAULT_NTP;
static const uint32_t DEFAULT_DIM = 0x4E5B66;
uint32_t g_dim[TIMER_COUNT] = {DEFAULT_DIM, DEFAULT_DIM, DEFAULT_DIM};

void lookLoad() {
  Preferences p;
  g_look = DEFAULT_LOOK;
  g_ntp = DEFAULT_NTP;
  for (uint8_t i = 0; i < TIMER_COUNT; i++) g_dim[i] = DEFAULT_DIM;
  if (!p.begin("stt-look", true)) return;
  if (p.getBytesLength("look") == sizeof(Look)) p.getBytes("look", &g_look, sizeof(Look));
  g_look.tz[sizeof(g_look.tz) - 1] = '\0';
  if (p.getBytesLength("ntp") == sizeof(NtpCfg)) p.getBytes("ntp", &g_ntp, sizeof(NtpCfg));
  g_ntp.server1[sizeof(g_ntp.server1) - 1] = '\0';
  g_ntp.server2[sizeof(g_ntp.server2) - 1] = '\0';
  if (g_ntp.minutes < 1 || g_ntp.minutes > 1440) g_ntp.minutes = DEFAULT_NTP.minutes;
  if (p.getBytesLength("dimv") == sizeof(g_dim)) {
    p.getBytes("dimv", g_dim, sizeof(g_dim));
  } else {                                   // earlier version: one colour for all timers
    const uint32_t old = p.getUInt("dim", 0xFFFFFFFF);
    if (old != 0xFFFFFFFF) for (uint8_t i = 0; i < TIMER_COUNT; i++) g_dim[i] = old;
  }
  for (uint8_t i = 0; i < TIMER_COUNT; i++) g_dim[i] &= 0xFFFFFF;
  p.end();
}

void lookSave() {
  Preferences p;
  if (!p.begin("stt-look", false)) return;
  p.putBytes("look", &g_look, sizeof(Look));
  p.putBytes("ntp", &g_ntp, sizeof(NtpCfg));
  p.putBytes("dimv", g_dim, sizeof(g_dim));
  p.remove("dim");
  p.end();
}

void lookErase() {
  Preferences p;
  if (!p.begin("stt-look", false)) return;
  p.clear();
  p.end();
}
#endif
