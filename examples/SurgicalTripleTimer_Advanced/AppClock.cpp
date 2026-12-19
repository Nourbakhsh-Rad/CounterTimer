#if defined(ARDUINO_ARCH_ESP32)
#include <Wire.h>
#include <sys/time.h>
#include <esp_sntp.h>
#include <esp_idf_version.h>
#include <ZamanKit.h>
#include "AppBus.h"
#include "AppClock.h"
#include "AppLook.h"

static const time_t VALID_AFTER = 1704067200;   // 2024-01-01

static bool s_rtc = false;
static const char* s_source = "Not set";
static volatile bool s_ntpSynced = false;
static uint32_t s_syncMs = 0;
static bool s_everSynced = false;

static zamankit::TzRule s_tz;

static bool rtcRead(uint8_t reg, uint8_t* buf, uint8_t n) {
  I2cLock lock;
  Wire.beginTransmission(RTC_ADDRESS);
  Wire.write(reg);
  if (Wire.endTransmission() != 0) return false;
  if (Wire.requestFrom(RTC_ADDRESS, n) != n) return false;
  for (uint8_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}

static void systemSet(time_t utc) {
  const timeval tv = {utc, 0};
  settimeofday(&tv, nullptr);
}

// DS3231 -> system time. Fails if the oscillator has stopped (empty battery).
static bool loadFromRtc() {
  uint8_t status, regs[7];
  if (!s_rtc || !rtcRead(0x0F, &status, 1) || (status & 0x80) || !rtcRead(0x00, regs, 7)) return false;
  zamankit::DateTimeFields f;
  int64_t utc;
  if (zamankit::fromRtcRegisters(regs, f) != zamankit::DtStatus::Ok) return false;
  if (!zamankit::toUnixSec(f, 0, utc) || utc < VALID_AFTER) return false;
  systemSet((time_t)utc);
  return true;
}

static void saveToRtc(time_t utc) {
  I2cLock lock;
  uint8_t regs[7], status;
  if (!s_rtc || !zamankit::toRtcRegisters(zamankit::fromUnixSec(utc), regs)) return;
  Wire.beginTransmission(RTC_ADDRESS);
  Wire.write((uint8_t)0x00);
  Wire.write(regs, sizeof(regs));
  if (Wire.endTransmission() != 0 || !rtcRead(0x0F, &status, 1)) return;
  Wire.beginTransmission(RTC_ADDRESS);      // clear the "oscillator stopped" flag
  Wire.write((uint8_t)0x0F);
  Wire.write((uint8_t)(status & 0x7F));
  Wire.endTransmission();
}

void clockApplyTimezone() {
  s_tz = zamankit::TzRule::fromString(g_look.tz);
}

static zamankit::LocalTime localNow() {
  return zamankit::toLocal((int64_t)time(nullptr), s_tz);
}

void clockBegin() {
  clockApplyTimezone();
#if USE_RTC
  I2cLock lock;
  Wire.beginTransmission(RTC_ADDRESS);
  s_rtc = Wire.endTransmission() == 0;
  if (loadFromRtc()) s_source = "RTC";
#endif
}

// (Re)starts NTP with the saved servers and interval, or stops it. The server
// names must stay valid while NTP runs, so they are read from the global settings.
void clockStartNtp() {
  if (!g_ntp.enabled || !g_ntp.server1[0]) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
    esp_sntp_stop();
#else
    sntp_stop();
#endif
    return;
  }
  sntp_set_sync_interval((uint32_t)g_ntp.minutes * 60000UL);
  sntp_set_time_sync_notification_cb([](struct timeval*) { s_ntpSynced = true; });
  configTime(0, 0, g_ntp.server1, g_ntp.server2[0] ? g_ntp.server2 : nullptr);   // system time is UTC
}

int32_t clockNtpAgoSec() {
  return s_everSynced ? (int32_t)((millis() - s_syncMs) / 1000) : -1;
}

void clockLoop() {
  if (s_ntpSynced) {                       // the callback runs in another task
    s_ntpSynced = false;
    s_syncMs = millis();
    s_everSynced = true;
    s_source = "NTP";
    saveToRtc(time(nullptr));
  }
  static uint32_t last = 0;                // hourly: follow the RTC without NTP
  if (millis() - last >= 3600000UL) {
    last = millis();
    if (strcmp(s_source, "NTP") != 0) loadFromRtc();
  }
}

bool clockSetUtc(time_t utc) {
  if (utc < VALID_AFTER) return false;
  systemSet(utc);
  saveToRtc(utc);
  s_source = "Web";
  return true;
}

bool clockSetLocal(int y, int mo, int d, int h, int mi) {
  if (y < 2024 || y > 2099 || mo < 1 || mo > 12 || d < 1 || d > 31 || h < 0 || h > 23 || mi < 0 || mi > 59) return false;
  if (!zamankit::isValidDate(y, mo, d)) return false;
  zamankit::LocalTime l;
  l.year = y;
  l.month = (uint8_t)mo;
  l.day = (uint8_t)d;
  l.hour = (uint8_t)h;
  l.minute = (uint8_t)mi;
  return clockSetUtc((time_t)zamankit::toUtc(l, s_tz).utcSec);
}

bool clockValid()  { return time(nullptr) >= VALID_AFTER; }
bool clockHasRtc() { return s_rtc; }
const char* clockSource() { return s_source; }

void clockDateText(char* out, size_t n) {
  if (!clockValid()) { snprintf(out, n, "----/--/--"); return; }
  zamankit::CalDate d = zamankit::toCalDate(localNow());
  if (g_look.jalali) d = zamankit::gregorianToJalali(d);
  snprintf(out, n, "%04u/%02u/%02u", (unsigned)d.year, (unsigned)d.month, (unsigned)d.mday);
}

void clockTimeText(char* out, size_t n) {
  if (!clockValid()) { snprintf(out, n, "--:--:--"); return; }
  const zamankit::LocalTime l = localNow();
  snprintf(out, n, "%02u:%02u:%02u", (unsigned)l.hour, (unsigned)l.minute, (unsigned)l.second);
}
#endif
