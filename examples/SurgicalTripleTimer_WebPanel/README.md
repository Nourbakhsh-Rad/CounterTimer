# SurgicalTripleTimer_WebPanel

[SurgicalTripleTimer](../SurgicalTripleTimer) with a web panel built on
[SHN_WebPanel](https://github.com/Nourbakhsh-Rad/SHN_WebPanel): three
independent timers with keypad, OLED, status LEDs and buzzer, plus live
monitoring, remote control, settings and an event log in the browser.

This is an example application, not a certified medical device.

## What the web panel adds

| Page | Content |
|---|---|
| Dashboard | One card per timer (name, time, state, alert interval) and a system health card |
| **Timers** (live) | Clock and state of each timer; start / pause / resume / stop / reset per timer and for all timers; stop and reset ask for confirmation |
| **Timers** (log) | Event log (last 30 events, newest first) with the source of every action: `keypad` or `web` |
| **Setup** | Timer names, alert interval and beeps per timer, sound, LED brightness, alert LED time, keypad hold times, permission for remote control |
| **Device** | Host name and access point password (restart required) |
| Network, Security, System, Diagnostics, About | Provided by SHN_WebPanel |

All settings are validated by the firmware, stored in NVS and applied without a
restart (except the Device page).

## Hardware

Same as SurgicalTripleTimer: SSD1306 128x64 on GPIO 21/22, four WS2812B LEDs on
GPIO 4, 4-bit binary keypad on GPIO 16..19, active buzzer on GPIO 25. The BOOT
button (GPIO 0) held for 10 s restores factory settings.

## Libraries

Adafruit GFX, Adafruit SSD1306, Adafruit NeoPixel,
[LEDSignal](https://github.com/Nourbakhsh-Rad/LEDSignal),
[SmartKey](https://github.com/Nourbakhsh-Rad/SmartKey),
[SHN_WebPanel](https://github.com/Nourbakhsh-Rad/SHN_WebPanel),
[ArduinoJson](https://arduinojson.org) 7 and CounterTimer.
Arduino-ESP32 core 3.x.

## First use

1. Upload the `data` folder to LittleFS (LittleFS uploader plugin), then upload
   the sketch.
2. Join the Wi-Fi network `surgical-timer` (password `change-me-123`) and open
   `http://192.168.4.1`. The OLED shows the address after boot.
3. On **Device** change the access point password, on **Security** set a panel
   password, on **Network** enter your Wi-Fi. Then open `http://surgical-timer.local`.

## Keypad

| Keys | Function |
|---|---|
| 1 / 2 | Timer A: start (click) or stop (hold) / pause and resume (click) or reset (hold) |
| 3 / 4 | Timer B, same |
| 5 / 6 | Timer C, same |
| 7 / 8 | All timers, same |
| 9 | Sound on / off until the next reboot |

Stop and reset need a hold on purpose: a stopped or reset timer cannot be
restored. The hold times can be changed on the Setup page.

## How it works

- Every timer owns a `CounterTimerEsp32Backend`. The periodic alert is an
  `every()` event; when the interval is changed on the Setup page the event is
  removed and registered again, so the new interval applies immediately.
- The event callbacks only post a message to a FreeRTOS queue. `loop()` turns
  it into a log entry, a beep and an LED blink.
- SHN_WebPanel runs its apply, status and action callbacks in `loop()`, so the
  web commands use the same functions as the keypad (`cmdStart()`, `cmdStop()`,
  ...) without any locking. The settings validator is the only code that runs
  in the web server task; it only checks values.
- The web page receives the elapsed time about once per second and advances
  running clocks locally, so the browser clock can differ from the OLED by up
  to one second. The OLED is authoritative.
- Log times are the device uptime (the example has no real-time clock).

### Web API

| Endpoint | Body | Effect |
|---|---|---|
| `POST /api/action/timer` | `{"id": 0..2 or -1, "cmd": "start" \| "stop" \| "pause" \| "resume" \| "reset"}` | Command for one timer, or for all timers with `id` -1 (`pause` then means pause / resume) |
| `POST /api/action/clear_log` | none | Clear the event log |
| `GET /api/status` | | The `surgical` object holds `timers`, `events`, `remote`, `sound`, `health` |

A successful action reply only means "queued"; the result appears in the status
and in the log. When remote control is switched off, `timer` commands are
refused, logged, and answered with two short beeps.

## Web files

`data/` contains the shared SHN_WebPanel web core (`index.html`,
`panel-core.js`, `panel-pages.js`, `style.css`, `qr.js`, images) next to this
example's own files:

| File | Purpose |
|---|---|
| `surgical.js` | The Timers page (live and log) |
| `app.js` | The Setup and Device pages |

To update the web core, run `extras/tools/sync_web.py` of SHN_WebPanel for a
folder that holds this `data` directory, or copy the files from
`SHN_WebPanel/examples/Basic/data` and keep `surgical.js` listed in
`index.html` before `app.js`.

## Memory

HTTPS (enabled by default in SHN_WebPanel) needs noticeable heap. The system
health LED turns orange when less than 25 KB of heap is free. If memory is
tight, set `SHN_PANEL_HTTPS` to 0 in `SHNPanelConfig.h` of SHN_WebPanel.
