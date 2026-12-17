/*
 * CounterTimerConfig.h
 *
 * Compile-time configuration and version information.
 * Every option can be overridden from the build system, for example:
 *   -DCT_MAX_EVENTS=4 -DCT_MAX_LAPS=10
 */

#ifndef COUNTER_TIMER_CONFIG_H
#define COUNTER_TIMER_CONFIG_H

#define COUNTERTIMER_VERSION_MAJOR 2
#define COUNTERTIMER_VERSION_MINOR 0
#define COUNTERTIMER_VERSION_PATCH 0
#define COUNTERTIMER_VERSION "2.0.0"

// Maximum number of events (at/every callbacks) per CounterTimer instance.
#ifndef CT_MAX_EVENTS
#define CT_MAX_EVENTS 8
#endif

// Number of laps kept in the per-instance ring buffer.
#ifndef CT_MAX_LAPS
#define CT_MAX_LAPS 20
#endif

#if (CT_MAX_EVENTS < 1) || (CT_MAX_EVENTS > 100)
#error "CT_MAX_EVENTS must be in the range 1..100"
#endif

#if (CT_MAX_LAPS < 1) || (CT_MAX_LAPS > 250)
#error "CT_MAX_LAPS must be in the range 1..250"
#endif

#endif // COUNTER_TIMER_CONFIG_H
