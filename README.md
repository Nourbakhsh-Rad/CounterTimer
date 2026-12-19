# CounterTimer

Portable stopwatch, countdown and lap timer library for Arduino-compatible
boards, with an optional event-driven backend and a hardware pulse counter for
the ESP32.

- Count-up (stopwatch) and count-down modes, optional target / limit
- 64-bit microsecond time base: no 49-day overflow, no drift
- One-shot and periodic events, tick and finish callbacks
- Lap ring buffer, no heap allocation, no `std::vector` / `std::function`
- Callbacks never run in an interrupt handler
- Pluggable backends: **polled** (works on every Arduino core) and **ESP32**
  (`esp_timer` alarm + dispatcher task, no polling needed)
- Optional **PCNT** hardware pulse counter for ESP32 targets
- Thread-safe on ESP32 (FreeRTOS); single-context on all other platforms

## Contents

1. [Installation](#installation)
2. [Quick start](#quick-start)
3. [Concepts](#concepts)
4. [API reference](#api-reference)
5. [Custom formats](#custom-formats)
6. [ESP32 backend](#esp32-backend)
7. [Pulse counter (PCNT)](#pulse-counter-pcnt)
8. [Writing your own backend](#writing-your-own-backend)
9. [Configuration and memory](#configuration-and-memory)
10. [Limitations](#limitations)
11. [Testing](#testing)
12. [License](#license)

## Installation

**Arduino IDE (manual):** download the repository as a ZIP and use
*Sketch > Include Library > Add .ZIP Library...*

**Arduino CLI / Library Manager:** once the library is listed, install it with
`arduino-cli lib install CounterTimer`.

**PlatformIO:** add the repository to `lib_deps`:

```ini
lib_deps =
    https://github.com/Nourbakhsh-Rad/CounterTimer.git
```

## Quick start

```cpp
#include <CounterTimer.h>

CounterTimer countdown(CounterTimer::Mode::CountDown,
                       CounterTimer::Precision::Seconds);

void onTick()   { char t[24]; countdown.formatTime(t, sizeof(t)); Serial.println(t); }
void onFinish() { Serial.println("Time is up"); }

void setup() {
  Serial.begin(115200);
  countdown.setTarget(0, 1, 0);        // 1 minute
  countdown.onTick(onTick);            // once per second
  countdown.onFinish(onFinish);
  countdown.start();
}

void loop() {
  countdown.update();                  // polled mode: run due callbacks
}
```

More examples are in the [`examples`](examples) folder:

| Example | Shows | Boards |
|---|---|---|
| `BasicStopwatch` | start / pause / resume / stop, formatting | all |
| `CountdownWithEvents` | `atRemaining`, `every`, `onTick`, `onFinish` | all |
| `LapTiming` | laps, user pointer in callbacks, lap table | all |
| `Esp32BackgroundDispatch` | event-driven dispatch without `update()` | ESP32 |
| `Esp32PulseCounter` | PCNT frequency meter driven by a timer event | ESP32 with PCNT |
| `ESP32_Timer_SSD1306` | stopwatch / countdown with laps, OLED UI, keypad, LEDs, custom formats | ESP32 + hardware below |
| `DebateTimer-DualDisplayMode` | presets, alert levels, overtime, settings menu | ESP32 + hardware below |
| `SurgicalTripleTimer` | three independent timers, per-timer and global keys, status LEDs | ESP32 + hardware below |
| `SurgicalTripleTimer_WebPanel` | the same, plus a web panel: live clocks, remote control, settings, event log | ESP32 + hardware below |
| `SurgicalTripleTimer_Advanced` | the web panel version plus DS3231, ILI9341, Jalali date and colours | ESP32 / ESP32-S3 |

The last four are complete applications built on the ESP32 background
dispatch. They need an SSD1306 128x64 I2C OLED, four WS2812B LEDs, a 4-bit
binary keypad (10 keys) and an active buzzer, and these libraries:
[Adafruit GFX](https://github.com/adafruit/Adafruit-GFX-Library),
[Adafruit SSD1306](https://github.com/adafruit/Adafruit_SSD1306),
[LEDSignal](https://github.com/Nourbakhsh-Rad/LEDSignal) (which needs
Adafruit NeoPixel) and [SmartKey](https://github.com/Nourbakhsh-Rad/SmartKey).
The web panel version also needs [SHN_WebPanel](https://github.com/Nourbakhsh-Rad/SHN_WebPanel)
and ArduinoJson 7 and its `data` folder uploaded to LittleFS. The wiring is
described at the top of each sketch. Callbacks only post events
to a FreeRTOS queue; all drawing, LED and buzzer work happens in `loop()`.

## Concepts

### Modes, states and precision

| Mode | Meaning |
|---|---|
| `CountUp` | Stopwatch. Time runs from 0. If a target is set it acts as a limit and the timer finishes there. |
| `CountDown` | Time runs from the target down to 0. A target is required. |

| State | Meaning |
|---|---|
| `Stopped` | Not running. The value is frozen (or zero after `reset()`). |
| `Running` | Time is advancing. |
| `Paused` | Time is frozen; `resume()` continues. |

`start()` always begins from zero and clears the laps. `stop()` keeps the value,
`reset()` clears it. When a countdown (or a limited stopwatch) reaches its
target the timer becomes `Stopped`, `hasFinished()` returns `true`, and the
value stays at its final reading until the next `start()` or `reset()`.

`Precision` (`Seconds`, `Tenths`, `Hundredths`, `Milliseconds`) selects the
number of fractional digits in the formatted output and the interval of
`onTick()`. It does **not** limit the timing accuracy of events or of the
finish; those are exact to the clock resolution.

The displayed value of a countdown is rounded **up** to the precision, so the
display shows `00:00:10` for the whole first second of a 10 s countdown and
reaches `00:00:00` only when the countdown has actually finished. Count-up
values are rounded down.

### Time base

All internal arithmetic uses 64-bit microseconds. Targets and event times are
given in milliseconds as `uint32_t` (maximum about 49.7 days); `elapsedUs()`
returns the full 64-bit value. `elapsedMs()` wraps like `millis()`.

On 32-bit `micros()` platforms the library extends `micros()` to 64 bits by
detecting wrap-arounds, which requires that the clock is read at least once
every ~70 minutes. Any sketch that calls `update()` from `loop()` satisfies
this. On ESP32 `esp_timer_get_time()` is used directly.

### Dispatch model

Callbacks are executed by `CounterTimer::update()`. Who calls `update()` is
decided by the backend:

| Backend | `update()` is called by | Callbacks run in | Accuracy of events |
|---|---|---|---|
| Default (polled) | your `loop()` | your `loop()` | loop period |
| `CounterTimerEsp32Backend` | dispatcher task, woken by an `esp_timer` alarm at the exact next deadline | dispatcher task | scheduler latency (typically far below 1 ms) |

Callbacks may call any method of the timer (for example restart from
`onFinish()`). They always run **outside** the internal critical section.

Callback functions are plain function pointers, either `void f()` or
`void f(void* user)`. Non-capturing lambdas convert to `void f()`.

### Event semantics

- `atElapsed(ms, cb)`: fires once when the elapsed time reaches `ms`.
- `atRemaining(ms, cb)`: fires once when the remaining time drops to `ms`
  (count-down only). If `ms` is not smaller than the target it fires at start.
- `every(ms, cb)`: fires at `ms`, `2*ms`, `3*ms`, ... of elapsed time. If
  `update()` is late by more than one interval, the missed occurrences are
  skipped, not replayed.
- Events are re-armed by every `start()`. Registered events survive `stop()`
  and `reset()`.
- When several callbacks are due in one `update()` they run in chronological
  order; `onFinish()` runs last.
- Time spent in `Paused` does not count; event times are on the elapsed-time
  axis.

## API reference

### Construction and setup

| Method | Description |
|---|---|
| `CounterTimer(Mode = CountUp, Precision = Tenths)` | Create a timer. Not copyable. |
| `bool setBackend(CounterTimerBackend*)` | Select clock/alarm backend (`nullptr` = default). Only while `Stopped`. |
| `bool setMode(Mode)` | Only while `Stopped`. |
| `void setPrecision(Precision)` | Any time. |
| `bool setTargetMs(uint32_t)` / `bool setTarget(h, m, s)` | Target or limit; `0` = none. Only while `Stopped`. |

### Control

| Method | Description |
|---|---|
| `bool start()` | `Stopped` -> `Running` from zero. Fails for a countdown without target. |
| `bool pause()` / `bool resume()` | `Running` <-> `Paused`. |
| `bool stop()` | `Running`/`Paused` -> `Stopped`, value kept. |
| `void reset()` | Back to the initial value, clears laps, keeps callbacks. |
| `bool lap()` | Record a lap while `Running` or `Paused`. |
| `uint8_t update()` | Run all due callbacks; returns how many ran. |

### Callbacks

| Method | Description |
|---|---|
| `int8_t atElapsed(ms, cb [, user])` | One-shot on elapsed time. |
| `int8_t atRemaining(ms, cb [, user])` | One-shot on remaining time (count-down). |
| `int8_t every(ms, cb [, user])` | Periodic. |
| `bool removeEvent(id)` / `void clearEvents()` | Remove events. |
| `void onTick(cb [, user])` / `clearTick()` | Once per precision step. |
| `void onFinish(cb [, user])` / `clearFinish()` | When the target is reached. |

Registration functions return an event id or `CounterTimer::InvalidEvent`
(table full, `ms == 0` for `every`, or `atRemaining` in count-up mode).

### Query

| Method | Description |
|---|---|
| `state()`, `mode()`, `precision()` | Current settings. |
| `isRunning()`, `isPaused()`, `isStopped()` | State helpers. |
| `hasFinished()` | Target reached (true even before the next `update()`). |
| `elapsedUs()`, `elapsedMs()`, `remainingMs()`, `targetMs()` | Raw values. |
| `timeParts()` | Display value as hours / minutes / seconds / millis. |

### Formatting

All formatters write a NUL-terminated string into your buffer and return its
length (never overrunning the buffer). 24 bytes are enough for one time value.

| Method | Example output |
|---|---|
| `formatTime(buf, size)` | `00:01:05`, `00:01:05.3`, `00:01:05.34`, `00:01:05.347` |
| `formatSeconds(buf, size)` | `000065`, `000065.3`, ... (total seconds, zero padded) |
| `formatLap(index, buf, size)` | `Lap 3: 00:00:12.3 (total 00:00:41.8)` |
| `static formatDuration(us, precision, buf, size)` | Any duration |
| `format(pattern, buf, size)` | Displayed value with a [custom pattern](#custom-formats) |
| `static formatPattern(us, pattern, precision, roundUp, buf, size)` | Any duration with a custom pattern (laps, ...) |
| `setFormat(pattern)` | Default pattern for `formatTime()` / `timeString()` (`nullptr` = built-in) |

On Arduino builds `timeString()`, `timeString(pattern)`, `secondsString()` and
`lapString(index)` return `String` for convenience.

### Laps

`lapCount()`, `lapsRecorded()`, `getLap(index, out)` (0 = oldest),
`getLastLap(out)`, `clearLaps()`. Laps live in a ring buffer of
`CT_MAX_LAPS` entries; when it is full the oldest lap is overwritten while
`CounterTimerLap::number` keeps counting.

## Custom formats

The built-in output (`HH:MM:SS.f`) can be replaced by a pattern. A pattern is
text with `%` tokens; it is **not** a `printf` format, so it is safe to use
with any user-supplied string and never reads beyond the buffer.

| Token | Meaning | Default width |
|---|---|---|
| `%H` `%M` `%S` | hours, minutes (0-59), seconds (0-59) | 2 |
| `%h` `%m` `%s` | **total** hours, minutes, seconds | 1 |
| `%F` | fraction digits as defined by the precision (none for `Seconds`) | |
| `%.F` | like `%F` with a leading `.`; prints nothing when there are no digits | |
| `%1F` `%2F` `%3F` | exactly 1, 2 or 3 fraction digits (`%.2F` adds the `.`) | |
| `%%` | a literal `%` | |

A number between `%` and the letter sets the minimum width, zero padded:
`%2m:%S` -> `75:03`, `%6s` -> `003723`, `%1M` -> `2`. All other text is copied
unchanged; unknown or malformed tokens are copied as they are.

| Pattern | Output for 1 h 02 min 03.456 s |
|---|---|
| `%H:%M:%S` | `01:02:03` |
| `%H:%M:%S%.F` (precision `Tenths`) | `01:02:03.4` |
| `%2m:%S%.2F` | `62:03.45` |
| `%6s.%1F` | `003723.4` |
| `%h h %M min` | `1 h 02 min` |

```cpp
timer.setFormat("%2m:%S%.F");            // formatTime() / timeString() now use it

char text[24];
timer.format("%H:%M:%S", text, sizeof(text));          // one-off pattern

CounterTimerLap lap;                                   // any duration, e.g. a lap
if (timer.getLastLap(lap)) {
  CounterTimer::formatPattern(lap.lapUs, "%2m:%S%.2F", timer.precision(),
                              false, text, sizeof(text));
}
```

The pattern also defines the **display resolution**. The finest fraction it
contains decides how the value is rounded: a count-down is rounded up and a
count-up is rounded down to that resolution, and a pattern without a fraction
works in whole seconds. `setPrecision()` therefore only changes what a plain
`%F` means and the interval of `onTick()`; set a matching precision when you
refresh a display with sub-second digits. `setFormat()` stores the pointer, so
pass a string literal or a global array.

## ESP32 backend

```cpp
#include <CounterTimer.h>
#include <CounterTimerEsp32.h>

CounterTimer timer;
CounterTimerEsp32Backend backend;      // one backend per timer

void setup() {
  timer.setBackend(&backend);
  backend.begin(4096 /* stack bytes */, 2 /* priority */);
  timer.every(1000, []() { /* runs in the dispatcher task */ });
  timer.start();
}

void loop() { /* no update() needed */ }
```

- The alarm is an `esp_timer` one-shot armed for the *next* deadline only, so
  an idle timer costs nothing and a busy one wakes up exactly when needed.
- `esp_timer` shares one hardware timer between all users, so many
  `CounterTimer` instances can coexist without consuming the 2-4 general
  purpose hardware timers of the chip.
- The callbacks run in a task of their own with the stack size you choose; give
  it more stack if a callback draws on a display or formats large strings.
- Compatible with Arduino-ESP32 core 2.x and 3.x; the `esp_timer` API is the
  same in both.
- If `begin()` is not called, the backend still provides the 64-bit clock and
  the timer then behaves like in polled mode.

## Pulse counter (PCNT)

`CounterTimerPcnt` counts edges on a GPIO entirely in hardware (ESP32,
ESP32-S2, ESP32-S3, ESP32-C6, ESP32-H2) using the ESP-IDF 5.x `pulse_cnt`
driver, available with Arduino-ESP32 core 3.x. It is independent of the timer
classes and is not included by `CounterTimer.h`:

```cpp
#include <CounterTimerPcnt.h>

#if COUNTERTIMER_HAS_PCNT
CounterTimerPcnt pulses;

void setup() {
  pulses.begin(4 /* GPIO */, true /* rising */, false /* falling */,
               1000 /* glitch filter ns */);
  pulses.start();
}
// pulses.count() returns the accumulated 32-bit count
#endif
```

Combine it with a timer `every()` event to build a frequency meter; see
`examples/Esp32PulseCounter`. `COUNTERTIMER_HAS_PCNT` is `0` on cores/targets
without the driver, so sketches can still compile elsewhere.

## Writing your own backend

A backend supplies a monotonic microsecond clock and, optionally, a wake-up
alarm. The minimum is the clock:

```cpp
class MyBackend : public CounterTimerBackend {
public:
  uint64_t nowUs() { return myHardwareMicros64(); }

  // Optional: wake the dispatcher at `deadlineUs` (absolute backend time).
  // A deadline in the past means "now". Must be cheap and must not call
  // back into CounterTimer.
  void arm(uint64_t deadlineUs)  { /* program a hardware alarm */ }
  void disarm()                  { /* cancel it */ }
  void attached(CounterTimer* t) { /* remember t; call t->update() from the
                                      alarm handler's deferred context */ }
};
```

Rules: never run user callbacks from an interrupt - set a flag or notify a
task and call `update()` from a normal context. Use one backend instance per
timer.

## Configuration and memory

Override with build flags (`-DCT_MAX_EVENTS=4`) or before including the header.

| Macro | Default | Meaning |
|---|---|---|
| `CT_MAX_EVENTS` | `8` | Event slots per timer (1..100) |
| `CT_MAX_LAPS` | `20` | Lap ring size per timer (1..250) |

A `CounterTimer` instance needs roughly 0.8 KB of RAM on 32-bit targets with
the defaults (about 1 KB on a 64-bit host); lower the two macros on small AVR
boards. `update()` additionally uses a few hundred bytes of stack for the
list of due callbacks.

## Limitations

- Targets and event times are limited to `uint32_t` milliseconds (~49.7 days).
- Callbacks are plain function pointers; use the `void* user` argument to pass
  context.
- Outside ESP32 the library assumes a single execution context (no locking).
  Do not call it from interrupt handlers.
- Polled mode can only fire events as often as `update()` is called.
- The ESP32 backend and the PCNT counter depend on ESP-IDF APIs (`esp_timer`,
  `pulse_cnt`); they are compiled only for `ARDUINO_ARCH_ESP32`.

## Testing

Host unit tests (no hardware needed) cover the state machine, events, laps,
formatting, 64-bit behaviour, re-entrancy, alarm deadlines and the
`micros()` wrap-around extension:

```sh
make -C test/host
```

The GitHub Actions workflow additionally compiles every example for ESP32
(core 2.x and 3.x, with and without PCNT), AVR, RP2040 and ESP8266.

## License

MIT. See [LICENSE](LICENSE).
