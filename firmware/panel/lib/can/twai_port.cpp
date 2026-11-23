#include "twai_port.h"

#include <driver/twai.h>

static_assert(mcan::BITRATE == 500000, "TWAI timing below is for 500 kbit/s");

bool TwaiPort::begin(int txPin, int rxPin, Mode mode, int silentPin) {
    if (_installed) end();
    _silentPin = silentPin;
    if (_silentPin >= 0) {
        pinMode(_silentPin, OUTPUT);
        digitalWrite(_silentPin, mode == Mode::ListenOnly ? HIGH : LOW);
    }
    twai_mode_t m = mode == Mode::SelfTest ? TWAI_MODE_NO_ACK
                    : mode == Mode::ListenOnly ? TWAI_MODE_LISTEN_ONLY
                                               : TWAI_MODE_NORMAL;
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT((gpio_num_t)txPin, (gpio_num_t)rxPin, m);
    g.tx_queue_len = 16;
    g.rx_queue_len = 64;  // a full round of telemetry from several nodes
    g.alerts_enabled = TWAI_ALERT_BUS_OFF | TWAI_ALERT_BUS_RECOVERED | TWAI_ALERT_BUS_ERROR |
                       TWAI_ALERT_RX_QUEUE_FULL | TWAI_ALERT_RX_FIFO_OVERRUN | TWAI_ALERT_TX_FAILED;
    twai_timing_config_t t = TWAI_TIMING_CONFIG_500KBITS();
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) return false;
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        return false;
    }
    _installed = true;
    _recovering = false;
    return true;
}

void TwaiPort::end() {
    if (!_installed) return;
    twai_stop();
    twai_driver_uninstall();
    _installed = false;
    if (_silentPin >= 0) digitalWrite(_silentPin, HIGH);
}

bool TwaiPort::send(const mcan::Frame& f, uint32_t timeoutMs, bool selfReceive) {
    if (!_installed || _recovering) return false;
    twai_message_t m = {};
    m.identifier = f.id;
    m.data_length_code = f.len;
    m.self = selfReceive ? 1 : 0;
    memcpy(m.data, f.data, f.len);
    if (twai_transmit(&m, pdMS_TO_TICKS(timeoutMs)) == ESP_OK) {
        _txOk++;
        return true;
    }
    _txFailed++;
    return false;
}

bool TwaiPort::receive(mcan::Frame& f, uint32_t timeoutMs) {
    if (!_installed) return false;
    twai_message_t m;
    for (;;) {
        if (twai_receive(&m, pdMS_TO_TICKS(timeoutMs)) != ESP_OK) return false;
        // the protocol only uses classic data frames with 11-bit ids
        if (m.extd || m.rtr || m.data_length_code > 8) continue;
        f.id = (uint16_t)m.identifier;
        f.len = m.data_length_code;
        memset(f.data, 0, sizeof(f.data));
        memcpy(f.data, m.data, f.len);
        _rxOk++;
        return true;
    }
}

void TwaiPort::poll() {
    if (!_installed) return;
    uint32_t alerts = 0;
    if (twai_read_alerts(&alerts, 0) != ESP_OK) return;
    if (alerts & TWAI_ALERT_BUS_OFF) {
        _busOff++;
        _recovering = true;
        twai_initiate_recovery();  // waits for 128 x 11 recessive bits
    }
    if (alerts & TWAI_ALERT_BUS_RECOVERED) {
        _recovering = false;
        twai_start();
    }
}

CanStats TwaiPort::stats() {
    CanStats s;
    s.txOk = _txOk;
    s.txFailed = _txFailed;
    s.rxOk = _rxOk;
    s.busOffCount = _busOff;
    twai_status_info_t i;
    if (!_installed || twai_get_status_info(&i) != ESP_OK) return s;
    s.tec = (uint8_t)min<uint32_t>(i.tx_error_counter, 255);
    s.rec = (uint8_t)min<uint32_t>(i.rx_error_counter, 255);
    s.rxMissed = i.rx_missed_count + i.rx_overrun_count;
    s.busErrors = i.bus_error_count;
    s.state = i.state == TWAI_STATE_RUNNING      ? "running"
              : i.state == TWAI_STATE_BUS_OFF    ? "bus-off"
              : i.state == TWAI_STATE_RECOVERING ? "recovering"
                                                 : "stopped";
    return s;
}
