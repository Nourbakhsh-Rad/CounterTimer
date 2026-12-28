#if defined(ARDUINO_ARCH_ESP32)
#include <WiFi.h>
#include "AppNet.h"

static const uint32_t TRY_TIMEOUT_MS = 15000;
static const uint32_t BACKOFF_FIRST_MS = 30000;
static const uint32_t BACKOFF_MAX_MS = 300000;
static const uint32_t AP_GRACE_MS = 30000;   // after the last phone left

static NetSettings s_cfg;
static bool s_apOn = false;
static uint32_t s_apDeadline = 0;
static uint32_t s_apLastStation = 0;

enum StaState : uint8_t { STA_IDLE, STA_TRYING };
static StaState s_sta = STA_IDLE;
static uint32_t s_tryStart = 0, s_nextTry = 0, s_backoff = BACKOFF_FIRST_MS;
static bool s_wasUp = false;
static void (*s_onUp)() = nullptr;

static NetInfo s_info = {};
static char s_lastStaIp[16] = "";
static volatile uint32_t s_changes = 0;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static bool staConfigured() { return s_cfg.ssid.length() > 0; }

static void apStart() {
  const uint32_t now = millis();
  if (s_cfg.apMinutes > 0) s_apDeadline = now + (uint32_t)s_cfg.apMinutes * 60000UL;
  if (s_apOn) return;
  s_apLastStation = now;
  WiFi.mode(staConfigured() ? WIFI_AP_STA : WIFI_AP);
  const bool ok = WiFi.softAP(s_cfg.host.c_str(), s_cfg.apPass.c_str());     // 192.168.4.1
  if (!ok) {
    Serial.printf("[net] access point FAILED to start (password must have 8-63 characters, now %u)\n", (unsigned)s_cfg.apPass.length());
    return;
  }
  s_apOn = true;
  s_changes++;
  if (s_cfg.apMinutes > 0) {
    Serial.printf("[net] access point on: \"%s\", IP %s, off after %u min\n", s_cfg.host.c_str(), WiFi.softAPIP().toString().c_str(), (unsigned)s_cfg.apMinutes);
  } else {
    Serial.printf("[net] access point on: \"%s\", IP %s, always on\n", s_cfg.host.c_str(), WiFi.softAPIP().toString().c_str());
  }
}

static void apStop() {
  WiFi.softAPdisconnect(true);
  WiFi.mode(staConfigured() ? WIFI_STA : WIFI_OFF);
  s_apOn = false;
  s_changes++;
  Serial.println("[net] access point off (time is up, no phone connected)");
}

void netBegin(const NetSettings& settings) {
  s_cfg = settings;
  WiFi.persistent(false);                 // retries must not wear the flash
  WiFi.setAutoReconnect(false);           // netLoop() decides when to retry
  WiFi.mode(staConfigured() ? WIFI_AP_STA : WIFI_AP);
  WiFi.setHostname(s_cfg.host.c_str());
  if (staConfigured() && !s_cfg.dhcp) {
    IPAddress ip, mask, gw, dns;
    if (ip.fromString(s_cfg.ip) && mask.fromString(s_cfg.mask)) {
      gw.fromString(s_cfg.gw);
      dns.fromString(s_cfg.dns);
      WiFi.config(ip, gw, mask, dns);
    }
  }
  apStart();
  s_nextTry = millis();                   // first attempt right away
  netLoop();
}

void netApRequest() { apStart(); }

static void staStep(uint32_t now) {
  const wl_status_t st = WiFi.status();
  WiFi.setAutoReconnect(false);           // the panel's network scan switches it back on

  if (st == WL_CONNECTED) {
    if (!s_wasUp) {
      s_wasUp = true;
      s_sta = STA_IDLE;
      s_backoff = BACKOFF_FIRST_MS;
      s_changes++;
      Serial.printf("[net] router connected: \"%s\", IP %s, signal %d dBm\n", s_cfg.ssid.c_str(), WiFi.localIP().toString().c_str(), (int)WiFi.RSSI());
      if (s_onUp) s_onUp();
    }
    return;
  }
  if (s_wasUp) {                          // link lost
    s_wasUp = false;
    s_sta = STA_IDLE;
    s_nextTry = now + 5000;
    s_changes++;
    Serial.println("[net] router connection lost, retrying");
  }
  if (s_sta == STA_TRYING) {
    if (now - s_tryStart > TRY_TIMEOUT_MS || st == WL_CONNECT_FAILED) {
      WiFi.disconnect(false, false);      // stop scanning for the router
      s_sta = STA_IDLE;
      s_nextTry = now + s_backoff;
      Serial.printf("[net] router \"%s\" not reachable, next try in %lu s\n", s_cfg.ssid.c_str(), (unsigned long)(s_backoff / 1000));
      s_backoff = min(s_backoff * 2, BACKOFF_MAX_MS);
    }
    return;
  }
  if (s_apOn && WiFi.softAPgetStationNum() > 0) {         // a phone is configuring
    static bool said = false;
    if (!said && (int32_t)(now - s_nextTry) >= 0) { said = true; Serial.println("[net] phone connected to the access point: router attempts wait"); }
    return;
  }
  if ((int32_t)(now - s_nextTry) >= 0) {
    Serial.printf("[net] connecting to router \"%s\"\n", s_cfg.ssid.c_str());
    WiFi.begin(s_cfg.ssid.c_str(), s_cfg.pass.c_str());
    s_sta = STA_TRYING;
    s_tryStart = now;
  }
}

void netLoop() {
  static uint32_t last = 0;
  const uint32_t now = millis();
  if (now - last < 250) return;
  last = now;

  if (s_apOn) {
    if (WiFi.softAPgetStationNum() > 0) s_apLastStation = now;
    else if (s_cfg.apMinutes > 0 && (int32_t)(now - s_apDeadline) >= 0 && now - s_apLastStation >= AP_GRACE_MS) apStop();
  }
  if (staConfigured()) staStep(now);

  NetInfo n = {};
  n.apOn = s_apOn;
  n.apLimited = s_apOn && s_cfg.apMinutes > 0;
  if (n.apLimited) {
    const int32_t left = (int32_t)(s_apDeadline - now);
    n.apLeftSec = left > 0 ? (uint32_t)left / 1000 : 0;
  }
  strlcpy(n.apSsid, s_cfg.host.c_str(), sizeof(n.apSsid));
  if (s_apOn) strlcpy(n.apIp, WiFi.softAPIP().toString().c_str(), sizeof(n.apIp));
  n.staConfigured = staConfigured();
  n.staUp = s_wasUp;
  if (s_wasUp) strlcpy(n.staIp, WiFi.localIP().toString().c_str(), sizeof(n.staIp));
  if (strcmp(n.staIp, s_lastStaIp) != 0) {
    strlcpy(s_lastStaIp, n.staIp, sizeof(s_lastStaIp));
    s_changes++;
  }
  portENTER_CRITICAL(&s_mux);
  s_info = n;
  portEXIT_CRITICAL(&s_mux);
}

void netInfo(NetInfo& out) {
  portENTER_CRITICAL(&s_mux);
  out = s_info;
  portEXIT_CRITICAL(&s_mux);
}

uint32_t netChanges() { return s_changes; }
void netOnStaConnected(void (*callback)()) { s_onUp = callback; }
#endif
