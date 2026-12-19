// Wi-Fi policy:
//   - The access point (AP) is a temporary helper. It runs for a set time after
//     start (0 = always) and for the same time after the BOOT button is pressed.
//     It stays on while a phone is connected.
//   - The router connection (if configured) is retried with growing pauses,
//     and not at all while a phone is connected to the AP.
#pragma once
#include <Arduino.h>

struct NetSettings {
  String   host, apPass, ssid, pass;
  bool     dhcp = true;
  String   ip, mask, gw, dns;
  uint16_t apMinutes = 3;
};

struct NetInfo {
  bool     apOn;
  bool     apLimited;
  uint32_t apLeftSec;
  char     apSsid[32];
  char     apIp[16];
  bool     staConfigured;
  bool     staUp;
  char     staIp[16];
};

void netLoop();
void netBegin(const NetSettings& settings);                              // call from loop()
void netApRequest();                         // AP on again for the set time
void netInfo(NetInfo& out);
uint32_t netChanges();                       // counts AP and router changes
void netOnStaConnected(void (*callback)());
