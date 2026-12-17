/*
 * CounterTimerPcnt.cpp
 */

#include "CounterTimerPcnt.h"

#if COUNTERTIMER_HAS_PCNT

#include <Arduino.h>

CounterTimerPcnt::CounterTimerPcnt()
    : m_unit(nullptr)
    , m_channel(nullptr)
    , m_running(false)
{
}

CounterTimerPcnt::~CounterTimerPcnt() {
    end();
}

bool CounterTimerPcnt::begin(int gpio, bool countRising, bool countFalling,
                             uint32_t glitchFilterNs, bool pullup) {
    if (m_unit != nullptr) return false;
    if (!countRising && !countFalling) return false;

    pinMode(gpio, pullup ? INPUT_PULLUP : INPUT);

    pcnt_unit_config_t unitConfig = {};
    unitConfig.low_limit = -32768;
    unitConfig.high_limit = 32767;
    unitConfig.flags.accum_count = 1;   // extend the 16-bit counter on overflow
    if (pcnt_new_unit(&unitConfig, &m_unit) != ESP_OK) {
        m_unit = nullptr;
        return false;
    }

    if (glitchFilterNs > 0) {
        pcnt_glitch_filter_config_t filter = {};
        filter.max_glitch_ns = glitchFilterNs;
        if (pcnt_unit_set_glitch_filter(m_unit, &filter) != ESP_OK) {
            end();
            return false;
        }
    }

    pcnt_chan_config_t channelConfig = {};
    channelConfig.edge_gpio_num = gpio;
    channelConfig.level_gpio_num = -1;
    if (pcnt_new_channel(m_unit, &channelConfig, &m_channel) != ESP_OK) {
        m_channel = nullptr;
        end();
        return false;
    }

    // Arguments: positive (rising) edge action, negative (falling) edge action.
    if (pcnt_channel_set_edge_action(
            m_channel,
            countRising ? PCNT_CHANNEL_EDGE_ACTION_INCREASE
                        : PCNT_CHANNEL_EDGE_ACTION_HOLD,
            countFalling ? PCNT_CHANNEL_EDGE_ACTION_INCREASE
                         : PCNT_CHANNEL_EDGE_ACTION_HOLD) != ESP_OK) {
        end();
        return false;
    }

    if (pcnt_unit_enable(m_unit) != ESP_OK) {
        end();
        return false;
    }
    pcnt_unit_clear_count(m_unit);
    return true;
}

void CounterTimerPcnt::end() {
    if (m_unit != nullptr) {
        if (m_running) {
            pcnt_unit_stop(m_unit);
            m_running = false;
        }
        pcnt_unit_disable(m_unit);   // fails harmlessly if it was never enabled
    }
    if (m_channel != nullptr) {
        pcnt_del_channel(m_channel);
        m_channel = nullptr;
    }
    if (m_unit != nullptr) {
        pcnt_del_unit(m_unit);
        m_unit = nullptr;
    }
}

bool CounterTimerPcnt::start() {
    if (m_unit == nullptr) return false;
    if (m_running) return true;
    if (pcnt_unit_start(m_unit) != ESP_OK) return false;
    m_running = true;
    return true;
}

bool CounterTimerPcnt::stop() {
    if (m_unit == nullptr || !m_running) return false;
    if (pcnt_unit_stop(m_unit) != ESP_OK) return false;
    m_running = false;
    return true;
}

bool CounterTimerPcnt::clear() {
    if (m_unit == nullptr) return false;
    return pcnt_unit_clear_count(m_unit) == ESP_OK;
}

int32_t CounterTimerPcnt::count() const {
    if (m_unit == nullptr) return 0;
    int value = 0;
    if (pcnt_unit_get_count(m_unit, &value) != ESP_OK) return 0;
    return (int32_t)value;
}

#endif // COUNTERTIMER_HAS_PCNT
