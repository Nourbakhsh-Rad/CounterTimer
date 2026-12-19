# Changelog

All notable changes to this project are documented in this file.
The format follows [Keep a Changelog](https://keepachangelog.com/) and the
project uses [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Added
- `SurgicalTripleTimer_Advanced` example: optional OLED, ILI9341 and DS3231,
  NTP and browser clock setting, Gregorian or Jalali date, configurable colours,
  own control task, timer restore after a restart, temporary access point.
- `CounterTimer::restore(state, elapsedUs)`: puts a stopped timer into a given
  state and value, for example after a restart.

## [2.0.0]

Complete redesign of the former `ESP32CounterTimer` 1.0.0. The API is **not**
backwards compatible.

### Added
- Hardware independent core; works on any Arduino core with a `micros()` clock.
- Pluggable backends (`CounterTimerBackend`): polled default backend and an
  ESP32 backend (`esp_timer` alarm plus dispatcher task) for Arduino-ESP32
  core 2.x and 3.x.
- Optional PCNT based hardware pulse counter for ESP32 targets
  (`CounterTimerPcnt`, ESP-IDF 5.x `pulse_cnt` driver).
- Events: `atElapsed()`, `atRemaining()`, `every()`, plus `onTick()` and
  `onFinish()`.
- 64-bit microsecond time base; no 49 day overflow.
- Display value rounds up in count-down mode, down in count-up mode.
- Custom format patterns (`setFormat()`, `format()`, `formatPattern()`) with
  clock components, total hours/minutes/seconds, widths and fraction digits.
- Three complete OLED applications: `ESP32_Timer_SSD1306`,
  `DebateTimer-DualDisplayMode` and `SurgicalTripleTimer` (SSD1306 128x64,
  WS2812B status LEDs, 4-bit binary keypad).
- `SurgicalTripleTimer_WebPanel`: the surgical example with an SHN_WebPanel
  web panel (live clocks, remote control, settings, event log).
- Lap ring buffer with fixed capacity (`CT_MAX_LAPS`).
- Host unit tests and a GitHub Actions workflow.

### Changed
- `stop()` now keeps the value, `reset()` clears it. A finished countdown
  keeps showing zero instead of jumping back to the full time.
- Callbacks never run in an interrupt or in the `esp_timer` task.
- No heap allocation, no `std::vector`/`std::function`, no `Serial` output
  from inside the library.

### Removed
- `Mode::COUNTER` (it duplicated the stopwatch). Use the pulse counter for real
  event counting.
- `toString(format)` with a user supplied `printf` format; use the safe
  pattern based `format()` instead.
- `setAutoReset()` (it never did anything). Restart from `onFinish()` instead.

### Fixed
- Repeatable callbacks fired on every tick instead of once per interval.
- Data races between the timer task and the application on the callback list.
