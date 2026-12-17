/*
 * CounterTimerEsp32.cpp
 */

#include "CounterTimerEsp32.h"

#if defined(ARDUINO_ARCH_ESP32)

#include "CounterTimer.h"

CounterTimerEsp32Backend::CounterTimerEsp32Backend()
    : m_owner(nullptr)
    , m_alarm(nullptr)
    , m_task(nullptr)
    , m_exit(false)
{
}

CounterTimerEsp32Backend::~CounterTimerEsp32Backend() {
    end();
}

bool CounterTimerEsp32Backend::begin(uint32_t stackBytes,
                                     UBaseType_t priority,
                                     BaseType_t core) {
    if (m_task != nullptr) return false;

    esp_timer_create_args_t args = {};
    args.callback = &CounterTimerEsp32Backend::alarmCallback;
    args.arg = this;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "ct_alarm";

    if (m_alarm == nullptr) {
        if (esp_timer_create(&args, &m_alarm) != ESP_OK) {
            m_alarm = nullptr;
            return false;
        }
    }

    m_exit = false;
    TaskHandle_t handle = nullptr;
    const BaseType_t ok = xTaskCreatePinnedToCore(
        &CounterTimerEsp32Backend::taskEntry, "CounterTimer",
        stackBytes, this, priority, &handle, core);
    if (ok != pdPASS) {
        esp_timer_delete(m_alarm);
        m_alarm = nullptr;
        return false;
    }
    m_task = handle;

    // Make the task run update() once so deadlines of an already running
    // timer are armed.
    xTaskNotifyGive(handle);
    return true;
}

void CounterTimerEsp32Backend::end() {
    if (m_alarm != nullptr) {
        esp_timer_stop(m_alarm);
    }
    TaskHandle_t handle = m_task;
    if (handle != nullptr) {
        m_exit = true;
        xTaskNotifyGive(handle);
        while (m_task != nullptr) {     // the task clears this just before exiting
            vTaskDelay(1);
        }
    }
    if (m_alarm != nullptr) {
        esp_timer_delete(m_alarm);
        m_alarm = nullptr;
    }
}

uint64_t CounterTimerEsp32Backend::nowUs() {
    return (uint64_t)esp_timer_get_time();
}

void CounterTimerEsp32Backend::arm(uint64_t deadlineUs) {
    if (m_alarm == nullptr) return;     // not started: behaves like polled mode

    const uint64_t now = (uint64_t)esp_timer_get_time();
    const uint64_t delay = (deadlineUs > now) ? (deadlineUs - now) : 0;

    esp_timer_stop(m_alarm);            // ESP_ERR_INVALID_STATE if idle: ignored
    if (esp_timer_start_once(m_alarm, delay) == ESP_ERR_INVALID_STATE) {
        // Another context armed the alarm in between; the last writer wins.
        esp_timer_stop(m_alarm);
        esp_timer_start_once(m_alarm, delay);
    }
}

void CounterTimerEsp32Backend::disarm() {
    if (m_alarm != nullptr) {
        esp_timer_stop(m_alarm);
    }
}

void CounterTimerEsp32Backend::attached(CounterTimer* owner) {
    m_owner = owner;
}

void CounterTimerEsp32Backend::alarmCallback(void* arg) {
    CounterTimerEsp32Backend* self = static_cast<CounterTimerEsp32Backend*>(arg);
    TaskHandle_t handle = self->m_task;
    if (handle != nullptr) {
        xTaskNotifyGive(handle);
    }
}

void CounterTimerEsp32Backend::taskEntry(void* arg) {
    CounterTimerEsp32Backend* self = static_cast<CounterTimerEsp32Backend*>(arg);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (self->m_exit) break;
        CounterTimer* owner = self->m_owner;
        if (owner != nullptr) {
            owner->update();
        }
    }
    self->m_task = nullptr;
    vTaskDelete(nullptr);
}

#endif // ARDUINO_ARCH_ESP32
