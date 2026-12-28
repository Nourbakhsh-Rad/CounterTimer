# SurgicalTripleTimer_Advanced

[SurgicalTripleTimer_WebPanel](../SurgicalTripleTimer_WebPanel) with a
real-time clock, a colour display and configurable colours. Keypad, LEDs,
buzzer, web pages and web API of that example work the same way here.

This is an example application, not a certified medical device.

## Features

- Optional SSD1306 OLED, ILI9341 TFT and DS3231 RTC (`USE_OLED`, `USE_TFT`,
  `USE_RTC` in `Config.h`; any combination, or web panel only). A missing OLED
  or RTC is skipped at run time. The TFT cannot be detected.
- Clock sources: DS3231, NTP (when Wi-Fi has internet) and the browser
  (sync button or manual entry). The RTC stores UTC.
- Gregorian or Jalali date, POSIX time zone (default: Tehran).
- NTP: on/off, two servers and the interval are set on the Clock & Colors page
  (defaults: `pool.ntp.org`, `time.nist.gov`, every 60 minutes). A server can be
  a host name or an IPv4 address (for example an NTP server on your LAN). The page shows
  when the last sync happened and has a Sync now button.
- Title, value and inactive colour per timer, date and time colour (TFT and web
  panel). Inactive text is the leading zeros of the timer value and the idle
  state label: `00:00:12` shows `00:00:` dim and `12` normal. `DimLeadingZeros.h`
  holds the rules, `data/dimzeros.js` is the same for the web panel.
- The monochrome OLED does not draw the leading zeros (the digits keep their
  place). `#define OLED_HIDE_ZEROS 0` in `Config.h` draws them again.
- Timers are independent of the clock.
- Keypad, buzzer, LEDs and displays run in their own task. A slow web client
  or a Wi-Fi retry cannot delay them.
- Timers survive a restart (see Restart behaviour).
- The access point is temporary (default 3 minutes). The router connection is
  retried with growing pauses.

## Restart behaviour

A running timer keeps running after a reset or a power loss, and the time the
device was off is added. This needs a valid clock (DS3231 or NTP).

| Situation | Result |
|---|---|
| Software reset, watchdog, brown-out | Restored from RTC memory (no flash wear), running |
| Power loss, clock valid | Restored from flash, off-time added |
| Power loss, no valid clock | Restored paused at the last known value |
| Off for more than 12 hours (`RESTORE_MAX_GAP_SEC`) | Restored paused |

Paused and stopped timers are restored as they were. Flash is written only when
a timer changes state, never every second. Factory reset clears the saved
state. The event log shows `RESTORED` lines after a restart.

## Wi-Fi

- At start the access point is on for **Access point stays on for** minutes
  (Device page, 0 = always). It never switches off while a phone is connected
  and for 30 seconds after the last phone left.
- Holding key 10 for half a second switches it on again for the same time and
  shows the addresses. A single click on key 10 only shows the addresses.
  Any key hides that screen, and it is also shown when a timer is running if you
  asked for it.
- The BOOT button on the board does the same as holding key 10 (short press).
  Holding BOOT for 10 s restores the factory settings; the keypad has no such
  function, to avoid accidents.
- A router is optional. Leave **Network (SSID)** empty (the default) to use only
  the access point. To forget a saved network, use **Remove network** on
  Network > Wi-Fi, or empty the name and save. Both apply after a restart.
  Without a router the access point is the only way in, so use key 10 or BOOT
  to open it again.
- With a router configured, the connection is tried at start and then after
  30 s, 1 min, 2 min, 4 min and every 5 min. No attempt is made while a phone
  is connected to the access point.
- The panel address (access point and router IP) is shown on the display for a
  few seconds at start and when the Wi-Fi state changes, but only while no
  timer is running or paused.

## Wiring

| Signal | ESP32-WROOM | ESP32-S3 |
|---|---|---|
| I2C SDA / SCL (OLED, DS3231) | 21 / 22 | 8 / 9 |
| WS2812B x4 | 4 | 4 |
| Keypad bits 0..3 | 16, 17, 18, 19 | 15, 16, 17, 18 |
| Buzzer | 25 | 7 |
| Factory reset (BOOT) | 0 | 0 |
| TFT SCK / MOSI / CS | 14 / 13 / 33 | 12 / 11 / 10 |
| TFT DC / RST / backlight | 27 / 26 / 32 | 13 / 14 / 6 |

Power the DS3231 and OLED from 3.3 V so the I2C pull-ups stay at 3.3 V.

## Keys

| Key | Click | Hold (stop time) | Hold (reset time) |
|---|---|---|---|
| 1, 3, 5 | start timer A, B, C | stop | |
| 2, 4, 6 | pause / resume | | reset |
| 7 | start all | stop all | |
| 8 | pause / resume all | | reset all |
| 9 | sound on / off | | |
| 10 | show the web panel addresses | access point on (0.5 s) | |

Hold times are set in the panel (Setup).

## Device information and links

Names, links and credits of the web panel are set in one place: the `PanelInfo`
block in `SurgicalTripleTimer_Advanced.ino` (search for `PanelInfo info`).

| Field | Shown in |
|---|---|
| `deviceId`, `deviceName`, `deviceDesc` | header, sign-in screen, About |
| `vendor` | About and footer line (`All rights reserved © year vendor`) |
| `website` | link on every logo (no link while empty) |
| `contact` | support e-mail on About (hidden while empty) |
| `about` | description on About |
| `designer`, `designerContact` | `designed by ...` line on About, linked to the e-mail address (defaults come from SHN_WebPanel; `designer = ""` hides the line) |
| `fwVersion`, `hwVersion`, `webVersion`, `devVersion` | About and System |

Logos: `data/logo.png`, `data/logo-day.png` (light theme) and `data/icon.png`.
Page texts of this example are in `data/surgical.js` and `data/clockpage.js`;
the generic pages are in `data/panel-pages.js` (shared with SHN_WebPanel).

## Libraries

Adafruit GFX, Adafruit SSD1306, Adafruit ILI9341, Adafruit NeoPixel,
ArduinoJson 7, [ZamanKit](https://github.com/Nourbakhsh-Rad/ZamanKit),
[LEDSignal](https://github.com/Nourbakhsh-Rad/LEDSignal),
[SmartKey](https://github.com/Nourbakhsh-Rad/SmartKey),
[SHN_WebPanel](https://github.com/Nourbakhsh-Rad/SHN_WebPanel) and
CounterTimer. Arduino-ESP32 core 3.x.

## First use

1. Upload the `data` folder to LittleFS, then upload the sketch.
2. Join Wi-Fi `surgical-timer` (password `change-me-123`) and open
   `http://192.168.4.1`.
3. Sign in with user `admin` and password `12345678`. The panel then asks for
   a new password; nothing else works until you set one. (Factory reset brings
   the default password back.)
4. Change the access point password (Device page), then open **Clock & Colors**
   to set the clock, calendar, time zone and colours.

## Web panel preview (no hardware)

Open `preview/preview.html` in a browser, edit the files in `data/` and reload.
`preview/preview-standalone.html` is the same panel in one file. Sample values
are in `preview/mock.js`; saved settings and actions appear in the browser
console. Sign-in is simulated: the toolbar buttons **Login** (password shown on
the sign-in screen) and **First use** (default password, forced change) behave
like the device, including wrong-password errors and the lockout after five
failures. After changing `index.html`, or to refresh the standalone file, run
`python preview/make_preview.py`. The preview does not run firmware.

## Troubleshooting

- **The web page stays on the loading symbol.** After 12 seconds it says so, and
  a script error is shown on the same screen. Upload the `data` folder to
  LittleFS again (the page files must come from the same version as the
  firmware) and reload the page.
- **No access point.** The serial monitor (115200 baud) shows `[boot]` steps and
  `[net]` lines, including an error if the access point password is shorter than
  8 characters. Send `i` for the current network and clock state.
- **Resets while Wi-Fi starts.** The serial monitor shows `Brownout detector`.
  Check the 5 V supply: Wi-Fi, the TFT backlight and the LEDs together need
  a supply that can deliver short current peaks.

## Additional web API

| Endpoint | Body |
|---|---|
| `POST /api/action/clock` | `{"epoch": 1797500000}` or `{"y":2026,"mo":12,"d":17,"h":10,"mi":30}` (local) |
| `POST /api/action/clock` | `{"syncNow": true}` starts an NTP sync |
| `POST /api/action/look` | `{"jalali":0,"tz":"UTC0","ntp":{"enabled":true,"server1":"pool.ntp.org","server2":"","minutes":60},"title":["#00E5FF",...],"value":[...],"date":"#B0BEC5","time":"#69F0AE"}` |

The "remote control" switch applies to timer commands only.
