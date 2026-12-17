#include "can_bus.h"

#include "config.h"
#include "output.h"

#include <Arduino.h>
#include <driver/twai.h>
#include <esp_timer.h>

#include <atomic>

namespace can {
namespace {

std::atomic<bool> isRunning{false};
std::atomic<bool> stopRequest{false};
std::uint32_t currentBitrate = 500000;
std::atomic<TimestampMode> tsMode{TimestampMode::None};
std::atomic<std::uint8_t> latchedFlags{0};
std::atomic<std::uint32_t> rxFrames{0};
std::atomic<std::uint32_t> txFrames{0};
TaskHandle_t rxTask = nullptr;

bool timingFor(std::uint32_t bitrate, twai_timing_config_t& t)
{
    switch (bitrate) {
#ifdef TWAI_TIMING_CONFIG_10KBITS
    // Classic ESP32: only with ESP32 rev >= 2 as the minimum revision of the build (prescaler > 128).
    // The prebuilt Arduino core supports rev 0, so the classic ESP32 starts at 25 kbit/s.
    case 10000: t = TWAI_TIMING_CONFIG_10KBITS(); return true;
    case 20000: t = TWAI_TIMING_CONFIG_20KBITS(); return true;
#endif
    case 50000: t = TWAI_TIMING_CONFIG_50KBITS(); return true;
    case 100000: t = TWAI_TIMING_CONFIG_100KBITS(); return true;
    case 125000: t = TWAI_TIMING_CONFIG_125KBITS(); return true;
    case 250000: t = TWAI_TIMING_CONFIG_250KBITS(); return true;
    case 500000: t = TWAI_TIMING_CONFIG_500KBITS(); return true;
    case 800000: t = TWAI_TIMING_CONFIG_800KBITS(); return true;
    case 1000000: t = TWAI_TIMING_CONFIG_1MBITS(); return true;
    default: return false;
    }
}

void emitFrame(const twai_message_t& m, std::int64_t tUs)
{
    char buf[48];
    char* p = buf;
    const bool ext = m.extd;
    const bool rtr = m.rtr;
    *p++ = rtr ? (ext ? 'R' : 'r') : (ext ? 'T' : 't');
    p = out::hex(p, m.identifier, ext ? 8 : 3);
    const std::uint8_t len = m.data_length_code > 8 ? 8 : m.data_length_code;
    *p++ = static_cast<char>('0' + len);
    if (!rtr) {
        for (std::uint8_t i = 0; i < len; ++i) {
            p = out::hex(p, m.data[i], 2);
        }
    }
    switch (tsMode.load(std::memory_order_relaxed)) {
    case TimestampMode::Millis:
        p = out::hex(p, static_cast<std::uint32_t>((tUs / 1000) % 60000), 4);
        break;
    case TimestampMode::Micros:
        p = out::hex(p, static_cast<std::uint32_t>(tUs), 8);
        break;
    case TimestampMode::None:
        break;
    }
    out::line(buf, static_cast<std::size_t>(p - buf));
}

std::uint8_t lastStateLine = 0xFF;
std::atomic<std::uint8_t> currentState{0};

void emitStateIfChanged(std::uint8_t state)
{
    currentState.store(state);
    // Extension (only with Z2): "E<state>" when the bus state changes,
    // 0 = error active, 1 = warning, 2 = passive, 3 = bus off.
    if (tsMode.load(std::memory_order_relaxed) != TimestampMode::Micros || state == lastStateLine) {
        return;
    }
    lastStateLine = state;
    char buf[4] = {'E', static_cast<char>('0' + state)};
    out::line(buf, 2);
}

void rxLoop(void*)
{
    for (;;) {
        if (!isRunning.load()) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        twai_message_t m;
        if (twai_receive(&m, pdMS_TO_TICKS(5)) == ESP_OK) {
            const std::int64_t t = esp_timer_get_time();
            rxFrames.fetch_add(1, std::memory_order_relaxed);
            emitFrame(m, t);
        }
        std::uint32_t alerts = 0;
        if (twai_read_alerts(&alerts, 0) == ESP_OK && alerts != 0) {
            std::uint8_t f = 0;
            if (alerts & TWAI_ALERT_RX_QUEUE_FULL) f |= 0x01;
            if (alerts & TWAI_ALERT_ABOVE_ERR_WARN) f |= 0x04;
            if (alerts & TWAI_ALERT_ERR_PASS) f |= 0x20;
            if (alerts & TWAI_ALERT_ARB_LOST) f |= 0x40;
            if (alerts & (TWAI_ALERT_BUS_ERROR | TWAI_ALERT_BUS_OFF)) f |= 0x80;
            latchedFlags.fetch_or(f);
            if (alerts & TWAI_ALERT_BUS_OFF) {
                emitStateIfChanged(3);
                twai_initiate_recovery(); // leaves bus off after 128 x 11 recessive bits
            }
            if (alerts & TWAI_ALERT_BUS_RECOVERED) {
                twai_start();
            }
            if (alerts & TWAI_ALERT_ERR_PASS) emitStateIfChanged(2);
            else if (alerts & TWAI_ALERT_ABOVE_ERR_WARN) emitStateIfChanged(1);
            else if (alerts & (TWAI_ALERT_ERR_ACTIVE | TWAI_ALERT_BELOW_ERR_WARN)) emitStateIfChanged(0);
        }
    }
}

} // namespace

void begin()
{
    xTaskCreatePinnedToCore(rxLoop, "can_rx", 4096, nullptr, configMAX_PRIORITIES - 3, &rxTask, 0);
}

bool setBitrate(std::uint32_t bitrate)
{
    twai_timing_config_t t;
    if (isRunning.load() || !timingFor(bitrate, t)) {
        return false;
    }
    currentBitrate = bitrate;
    return true;
}

std::uint32_t bitrate()
{
    return currentBitrate;
}

bool open(bool listenOnly)
{
    if (isRunning.load()) {
        return false;
    }
    twai_general_config_t g = TWAI_GENERAL_CONFIG_DEFAULT(
        static_cast<gpio_num_t>(cfg::kCanTxPin), static_cast<gpio_num_t>(cfg::kCanRxPin),
        listenOnly ? TWAI_MODE_LISTEN_ONLY : TWAI_MODE_NORMAL);
    g.rx_queue_len = 128;
    g.tx_queue_len = 16;
    g.alerts_enabled = TWAI_ALERT_RX_QUEUE_FULL | TWAI_ALERT_ABOVE_ERR_WARN | TWAI_ALERT_BELOW_ERR_WARN |
                       TWAI_ALERT_ERR_ACTIVE | TWAI_ALERT_ERR_PASS | TWAI_ALERT_BUS_OFF |
                       TWAI_ALERT_BUS_RECOVERED | TWAI_ALERT_ARB_LOST | TWAI_ALERT_BUS_ERROR;
    twai_timing_config_t t;
    timingFor(currentBitrate, t);
    twai_filter_config_t f = TWAI_FILTER_CONFIG_ACCEPT_ALL();
    if (twai_driver_install(&g, &t, &f) != ESP_OK) {
        return false;
    }
    if (twai_start() != ESP_OK) {
        twai_driver_uninstall();
        return false;
    }
    lastStateLine = 0xFF;
    currentState.store(0);
    latchedFlags.store(0);
    isRunning.store(true);
    xTaskNotifyGive(rxTask);
    return true;
}

void close()
{
    if (!isRunning.exchange(false)) {
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(10)); // let the receive task leave twai_receive()
    twai_stop();
    twai_driver_uninstall();
}

bool isOpen()
{
    return isRunning.load();
}

bool send(const Frame& frame)
{
    if (!isRunning.load()) {
        return false;
    }
    twai_message_t m{};
    m.identifier = frame.id;
    m.extd = frame.extended;
    m.rtr = frame.rtr;
    m.data_length_code = frame.len;
    for (std::uint8_t i = 0; i < frame.len && i < 8; ++i) {
        m.data[i] = frame.data[i];
    }
    if (twai_transmit(&m, 0) != ESP_OK) {
        latchedFlags.fetch_or(0x02); // TX queue full (or bus off)
        return false;
    }
    txFrames.fetch_add(1, std::memory_order_relaxed);
    return true;
}

void setTimestampMode(TimestampMode mode)
{
    tsMode.store(mode);
}

TimestampMode timestampMode()
{
    return tsMode.load();
}

std::uint8_t statusFlags()
{
    static std::uint32_t droppedSeen = 0;
    std::uint8_t f = latchedFlags.exchange(0);
    const std::uint32_t d = out::dropped();
    if (d != droppedSeen) { // lines to the host lost since the last F
        droppedSeen = d;
        f |= 0x08;
    }
    return f;
}

std::uint8_t busState()
{
    return currentState.load();
}

std::uint32_t rxCount()
{
    return rxFrames.load();
}

std::uint32_t txCount()
{
    return txFrames.load();
}

} // namespace can
