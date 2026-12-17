#include "lin_bus.h"

#include "config.h"
#include "output.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/uart.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>

#include <atomic>
#include <cstring>

namespace lin {
namespace {

constexpr uart_port_t kPort = UART_NUM_1;

// ---- configuration and shared state (written by the command side, read by the LIN task) ----
std::uint32_t cfgBaud = 19200;
bool cfgMaster = true;
std::atomic<bool> running{false};
std::atomic<std::uint32_t> reported{0};

portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
Entry entries[64];
Slot pendingSlots[kMaxSlots];
int pendingSlotCount = 0;
bool scheduleChanged = false;

enum class CmdType : std::uint8_t { Frame, WakeUp };
struct Cmd {
    CmdType type = CmdType::Frame;
    std::uint8_t id = 0;
    std::uint8_t len = 0;
    bool hasData = false;
    std::uint8_t data[8]{};
};
QueueHandle_t cmdQueue = nullptr;

// open/close are done by the LIN task itself (it owns the UART driver and its event queue)
enum class Request : std::uint8_t { None, Open, Close };
std::atomic<Request> request{Request::None};
std::atomic<bool> requestResult{false};
SemaphoreHandle_t requestDone = nullptr;
TaskHandle_t task = nullptr;

// ---- task-local state ----
QueueHandle_t uartQueue = nullptr;
std::uint32_t bitUs = 52; // rounded bit time

Slot slots[kMaxSlots];
int slotCount = 0;
int slotIndex = 0;
std::int64_t nextSlotUs = 0;
bool pendingSingleValid = false;
Cmd pendingSingle;

struct OneShot {
    bool valid = false;
    std::uint8_t id = 0;
    std::uint8_t len = 0;
    std::uint8_t data[8]{};
} oneShot;

struct HeaderWatch { // master: the echo of our own header must come back
    bool active = false;
    std::uint8_t id = 0;
    std::int64_t sentUs = 0;
} headerWatch;

enum class RxState : std::uint8_t { Idle, WaitSync, WaitPid, Data };
struct RxFrame {
    RxState state = RxState::Idle;
    std::int64_t startUs = 0;
    std::int64_t deadlineUs = 0;
    std::int64_t lastByteUs = 0;
    std::uint8_t id = 0;
    std::uint8_t pid = 0;
    std::uint8_t buf[12]{};
    std::uint8_t n = 0;
    std::uint16_t errors = 0;
    bool published = false;
    std::uint8_t sent[9]{};
    std::uint8_t sentLen = 0;
} rx;

// ---------------------------------------------------------------------------------------------

std::uint8_t checksum(const std::uint8_t* d, int n, std::uint8_t pid, bool enhanced)
{
    unsigned s = enhanced ? pid : 0;
    for (int i = 0; i < n; ++i) {
        s += d[i];
        if (s > 0xFF) {
            s -= 0xFF;
        }
    }
    return static_cast<std::uint8_t>(~s & 0xFF);
}

bool classicOnly(std::uint8_t id)
{
    return id == 0x3C || id == 0x3D; // diagnostic frames
}

Entry entryOf(std::uint8_t id)
{
    taskENTER_CRITICAL(&mux);
    Entry e = entries[id & 0x3F];
    taskEXIT_CRITICAL(&mux);
    return e;
}

std::int64_t frameTimeUs(int dataBytes)
{
    // ISO 17987: T_frame_max = 1.4 * (34 + 10 * (N + 1)) bit times, plus margin for task latency
    return static_cast<std::int64_t>(14 * (34 + 10 * (dataBytes + 1)) / 10) * bitUs + 2000;
}

void emit(const RxFrame& f, std::uint8_t len, bool enhanced, std::uint16_t errors)
{
    // lf<id:2><len:1><data:2*len><errors:4><cs:1><pub:1><time:8>
    char buf[48];
    char* p = buf;
    *p++ = 'l';
    *p++ = 'f';
    p = out::hex(p, f.id, 2);
    p = out::hex(p, len, 1);
    for (std::uint8_t i = 0; i < len; ++i) {
        p = out::hex(p, f.buf[i], 2);
    }
    p = out::hex(p, errors, 4);
    *p++ = enhanced ? '1' : '0';
    *p++ = f.published ? '1' : '0';
    p = out::hex(p, static_cast<std::uint32_t>(f.startUs), 8);
    out::line(buf, static_cast<std::size_t>(p - buf));
    reported.fetch_add(1, std::memory_order_relaxed);
}

void finalize()
{
    if (rx.state == RxState::Idle) {
        return;
    }
    if (rx.state != RxState::Data) {
        // break without (complete) header: report only real errors, not a lone break/wake-up
        if (rx.errors != 0) {
            emit(rx, 0, true, rx.errors);
        }
        rx.state = RxState::Idle;
        return;
    }

    const Entry e = entryOf(rx.id);
    if (e.direction == Direction::Disabled && !rx.published) {
        rx.state = RxState::Idle; // identifier switched off: neither answered nor reported
        return;
    }
    const bool classic = classicOnly(rx.id) || !e.enhanced;
    std::uint16_t errors = rx.errors;
    std::uint8_t len = 0;
    bool enhanced = !classic;
    const int n = rx.n; // bytes after the PID: data + checksum (+ maybe the 0x00 of the next break)

    if (n == 0) {
        errors |= err::kNoResponse;
    } else if (e.direction == Direction::Publisher || e.direction == Direction::Subscriber || rx.published) {
        const std::uint8_t want = rx.published ? static_cast<std::uint8_t>(rx.sentLen - 1) : e.len;
        if (n < want + 1) {
            errors |= err::kTimeout;
            len = static_cast<std::uint8_t>(n);
        } else {
            len = want;
            if (checksum(rx.buf, len, rx.pid, !classic) != rx.buf[len]) {
                errors |= err::kChecksum;
            }
        }
    } else {
        // any length: the last byte is the checksum; a trailing 0x00 may belong to the next break
        bool found = false;
        for (int cut = 0; cut <= 1 && !found; ++cut) {
            const int l = n - 1 - cut;
            if (l < 1 || l > 8 || (cut == 1 && rx.buf[n - 1] != 0x00)) {
                continue;
            }
            if (!classicOnly(rx.id) && checksum(rx.buf, l, rx.pid, true) == rx.buf[l]) {
                len = static_cast<std::uint8_t>(l);
                enhanced = true;
                found = true;
            } else if (checksum(rx.buf, l, rx.pid, false) == rx.buf[l]) {
                len = static_cast<std::uint8_t>(l);
                enhanced = false;
                found = true;
            }
        }
        if (!found) {
            if (n == 1) {
                errors |= err::kTimeout;
                len = 1;
            } else {
                errors |= err::kChecksum;
                len = static_cast<std::uint8_t>(n - 1 > 8 ? 8 : n - 1);
            }
        }
    }

    if (rx.published) {
        const int cmp = n < rx.sentLen ? n : rx.sentLen;
        if (std::memcmp(rx.buf, rx.sent, static_cast<std::size_t>(cmp)) != 0) {
            errors |= err::kOther; // another node drove the bus during our response
        }
    }
    emit(rx, len, enhanced, errors);
    rx.state = RxState::Idle;
}

void publish(const std::uint8_t* data, std::uint8_t len, bool enhanced)
{
    std::uint8_t b[9];
    std::memcpy(b, data, len);
    b[len] = checksum(data, len, rx.pid, enhanced);
    uart_write_bytes(kPort, reinterpret_cast<const char*>(b), len + 1);
    rx.published = true;
    std::memcpy(rx.sent, b, len + 1U);
    rx.sentLen = static_cast<std::uint8_t>(len + 1);
    rx.deadlineUs = rx.startUs + frameTimeUs(len);
}

void onBreak(std::int64_t now)
{
    finalize();
    rx = RxFrame{};
    rx.state = RxState::WaitSync;
    rx.startUs = now - 13 * static_cast<std::int64_t>(bitUs); // the break began ~13 bits earlier
    rx.deadlineUs = now + frameTimeUs(8);
    headerWatch.active = false;
}

void onByte(std::uint8_t b, std::int64_t now)
{
    rx.lastByteUs = now;
    switch (rx.state) {
    case RxState::Idle:
        return; // bytes without a break: ignore
    case RxState::WaitSync:
        if (b == 0x00) {
            return; // the break character itself
        }
        if (b != 0x55) {
            rx.errors |= err::kSync;
            finalize();
            return;
        }
        rx.state = RxState::WaitPid;
        return;
    case RxState::WaitPid: {
        rx.pid = b;
        rx.id = b & 0x3F;
        if (protectedId(rx.id) != b) {
            rx.errors |= err::kParity;
            rx.state = RxState::Data; // report the frame with the parity error
            finalize();
            return;
        }
        rx.state = RxState::Data;
        if (oneShot.valid && oneShot.id == rx.id) {
            oneShot.valid = false;
            publish(oneShot.data, oneShot.len, !classicOnly(rx.id) && entryOf(rx.id).enhanced);
            return;
        }
        const Entry e = entryOf(rx.id);
        if (e.direction == Direction::Publisher) {
            publish(e.data, e.len, e.enhanced && !classicOnly(rx.id));
        } else if (e.direction == Direction::Subscriber) {
            rx.deadlineUs = rx.startUs + frameTimeUs(e.len);
        }
        return;
    }
    case RxState::Data:
        if (rx.n < sizeof(rx.buf)) {
            rx.buf[rx.n++] = b;
        }
        if (rx.published && rx.n >= rx.sentLen) {
            finalize();
            return;
        }
        {
            const Entry e = entryOf(rx.id);
            if (e.direction == Direction::Subscriber && rx.n >= e.len + 1) {
                finalize();
            } else if (rx.n >= 10) {
                finalize(); // 8 data + checksum + the 0x00 of a break
            }
        }
        return;
    }
}

void breakPulse(std::uint32_t lowUs, std::uint32_t highUs)
{
    // Inverting TXD while the UART is idle drives the line dominant: the break.
    uart_set_line_inverse(kPort, UART_SIGNAL_TXD_INV);
    esp_rom_delay_us(lowUs);
    uart_set_line_inverse(kPort, 0);
    esp_rom_delay_us(highUs);
}

void sendHeader(std::uint8_t id)
{
    finalize();
    uart_wait_tx_done(kPort, pdMS_TO_TICKS(20));
    breakPulse(13 * bitUs, 2 * bitUs);
    const std::uint8_t h[2] = {0x55, protectedId(id)};
    uart_write_bytes(kPort, reinterpret_cast<const char*>(h), 2);
    headerWatch.active = true;
    headerWatch.id = id;
    headerWatch.sentUs = esp_timer_get_time();
}

void sendSingle(const Cmd& c)
{
    if (c.hasData) {
        oneShot.valid = true;
        oneShot.id = c.id;
        oneShot.len = c.len;
        std::memcpy(oneShot.data, c.data, c.len);
    }
    sendHeader(c.id);
}

bool installUart()
{
    uart_config_t c{};
    c.baud_rate = static_cast<int>(cfgBaud);
    c.data_bits = UART_DATA_8_BITS;
    c.parity = UART_PARITY_DISABLE;
    c.stop_bits = UART_STOP_BITS_1;
    c.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    c.source_clk = UART_SCLK_DEFAULT;
    if (uart_driver_install(kPort, 1024, 0, 64, &uartQueue, 0) != ESP_OK) {
        return false;
    }
    if (uart_param_config(kPort, &c) != ESP_OK ||
        uart_set_pin(kPort, cfg::kLinTxPin, cfg::kLinRxPin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE) != ESP_OK) {
        uart_driver_delete(kPort);
        return false;
    }
    gpio_pullup_en(static_cast<gpio_num_t>(cfg::kLinRxPin)); // RXD of LIN transceivers is open drain
    uart_set_rx_full_threshold(kPort, 1);                     // an event per byte: fast responses
    uart_set_rx_timeout(kPort, 2);
    bitUs = (1000000U + cfgBaud / 2) / cfgBaud;
    return true;
}

void doOpen()
{
    if (running.load()) {
        requestResult.store(false);
        return;
    }
    if (cfg::kLinSleepPin >= 0) {
        pinMode(cfg::kLinSleepPin, OUTPUT);
        digitalWrite(cfg::kLinSleepPin, HIGH); // transceiver: normal mode
        delay(1);
    }
    if (!installUart()) {
        requestResult.store(false);
        return;
    }
    setMasterPullup(cfgMaster);
    rx = RxFrame{};
    headerWatch.active = false;
    oneShot.valid = false;
    pendingSingleValid = false;
    slotCount = 0;
    xQueueReset(cmdQueue);
    running.store(true);
    requestResult.store(true);
}

void doClose()
{
    if (!running.exchange(false)) {
        requestResult.store(true);
        return;
    }
    uart_driver_delete(kPort);
    uartQueue = nullptr;
    if (cfg::kLinSleepPin >= 0) {
        digitalWrite(cfg::kLinSleepPin, LOW);
    }
    setMasterPullup(false);
    requestResult.store(true);
}

void handleRequest()
{
    const Request r = request.exchange(Request::None);
    if (r == Request::Open) {
        doOpen();
        xSemaphoreGive(requestDone);
    } else if (r == Request::Close) {
        doClose();
        xSemaphoreGive(requestDone);
    }
}

void pollUart(TickType_t wait)
{
    uart_event_t ev;
    if (xQueueReceive(uartQueue, &ev, wait) != pdTRUE) {
        return;
    }
    do {
        const std::int64_t now = esp_timer_get_time();
        switch (ev.type) {
        case UART_DATA: {
            std::uint8_t b[64];
            std::size_t left = ev.size;
            while (left > 0) {
                const int got = uart_read_bytes(kPort, b, left > sizeof(b) ? sizeof(b) : left, 0);
                if (got <= 0) {
                    break;
                }
                for (int i = 0; i < got; ++i) {
                    onByte(b[i], now);
                }
                left -= static_cast<std::size_t>(got);
            }
            break;
        }
        case UART_BREAK:
            onBreak(now);
            break;
        case UART_FIFO_OVF:
        case UART_BUFFER_FULL:
            uart_flush_input(kPort);
            xQueueReset(uartQueue);
            rx.errors |= err::kOther;
            finalize();
            return;
        default: // UART_FRAME_ERR comes with every break; parity is off
            break;
        }
    } while (xQueueReceive(uartQueue, &ev, 0) == pdTRUE);
}

void runMaster(std::int64_t now)
{
    // schedule update from the command side
    taskENTER_CRITICAL(&mux);
    if (scheduleChanged) {
        scheduleChanged = false;
        slotCount = pendingSlotCount;
        std::memcpy(slots, pendingSlots, sizeof(Slot) * static_cast<std::size_t>(slotCount));
        slotIndex = 0;
        nextSlotUs = now;
    }
    taskEXIT_CRITICAL(&mux);

    Cmd c;
    while (!pendingSingleValid && xQueueReceive(cmdQueue, &c, 0) == pdTRUE) {
        if (c.type == CmdType::WakeUp) {
            finalize();
            uart_wait_tx_done(kPort, pdMS_TO_TICKS(20));
            breakPulse(1000, 0);
        } else {
            pendingSingle = c;
            pendingSingleValid = true;
        }
    }

    const bool busBusy = rx.state != RxState::Idle && now < rx.deadlineUs;
    if (slotCount == 0) {
        if (pendingSingleValid && !busBusy && !headerWatch.active) {
            pendingSingleValid = false;
            sendSingle(pendingSingle);
        }
        return;
    }
    if (now < nextSlotUs) {
        return;
    }
    std::uint16_t delayMs;
    if (pendingSingleValid) { // a single frame takes the place of one slot, then the schedule goes on
        pendingSingleValid = false;
        sendSingle(pendingSingle);
        delayMs = slots[slotIndex].delayMs;
    } else {
        const Slot& s = slots[slotIndex];
        sendHeader(s.id);
        delayMs = s.delayMs;
        slotIndex = (slotIndex + 1) % slotCount;
    }
    nextSlotUs += static_cast<std::int64_t>(delayMs) * 1000;
    if (nextSlotUs < now) {
        nextSlotUs = now + static_cast<std::int64_t>(delayMs) * 1000; // fell behind: no burst
    }
}

void linTask(void*)
{
    for (;;) {
        handleRequest();
        if (!running.load()) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
            continue;
        }

        // wait for bus traffic until the next thing to do, at most 2 ms
        std::int64_t now = esp_timer_get_time();
        std::int64_t until = now + 2000;
        if (rx.state != RxState::Idle && rx.deadlineUs < until) until = rx.deadlineUs;
        if (cfgMaster && slotCount > 0 && nextSlotUs < until) until = nextSlotUs;
        const std::int64_t waitUs = until - now;
        const TickType_t wait = waitUs <= 0 ? 0 : pdMS_TO_TICKS((waitUs + 999) / 1000);
        pollUart(wait);

        now = esp_timer_get_time();
        if (rx.state != RxState::Idle) {
            // a response of any length is over after 3 byte times of silence with a valid checksum
            bool quiet = false;
            if (rx.state == RxState::Data && rx.n >= 2 && rx.n <= 9 && !rx.published &&
                now - rx.lastByteUs > 30 * static_cast<std::int64_t>(bitUs)) {
                const int l = rx.n - 1;
                quiet = checksum(rx.buf, l, rx.pid, true) == rx.buf[l] ||
                        checksum(rx.buf, l, rx.pid, false) == rx.buf[l];
            }
            if (now >= rx.deadlineUs || quiet) {
                finalize();
            }
        }
        if (headerWatch.active && now - headerWatch.sentUs > 5000) {
            // our own header never came back: transceiver not supplied (12 V?) or bus shorted
            headerWatch.active = false;
            RxFrame f{};
            f.id = headerWatch.id;
            f.startUs = headerWatch.sentUs;
            emit(f, 0, true, err::kBus | err::kNoResponse);
            oneShot.valid = false;
        }
        if (cfgMaster) {
            runMaster(now);
        }
    }
}

bool requestAndWait(Request r)
{
    request.store(r);
    xTaskNotifyGive(task);
    if (xSemaphoreTake(requestDone, pdMS_TO_TICKS(500)) != pdTRUE) {
        return false;
    }
    return requestResult.load();
}

} // namespace

std::uint8_t protectedId(std::uint8_t id)
{
    id &= 0x3F;
    const int p0 = ((id >> 0) ^ (id >> 1) ^ (id >> 2) ^ (id >> 4)) & 1;
    const int p1 = (~((id >> 1) ^ (id >> 3) ^ (id >> 4) ^ (id >> 5))) & 1;
    return static_cast<std::uint8_t>(id | (p0 << 6) | (p1 << 7));
}

std::uint32_t frameCount()
{
    return reported.load(std::memory_order_relaxed);
}

void begin()
{
    cmdQueue = xQueueCreate(16, sizeof(Cmd));
    requestDone = xSemaphoreCreateBinary();
    if (cfg::kLinMasterPullupPin >= 0) {
        pinMode(cfg::kLinMasterPullupPin, OUTPUT);
        digitalWrite(cfg::kLinMasterPullupPin, LOW);
    }
    if (cfg::kLinSleepPin >= 0) {
        pinMode(cfg::kLinSleepPin, OUTPUT);
        digitalWrite(cfg::kLinSleepPin, LOW);
    }
    xTaskCreatePinnedToCore(linTask, "lin", 4096, nullptr, configMAX_PRIORITIES - 2, &task, 0);
}

bool setBaudrate(std::uint32_t baud)
{
    if (running.load() || baud < 1000 || baud > 20000) {
        return false;
    }
    cfgBaud = baud;
    return true;
}

bool setMaster(bool master)
{
    if (running.load()) {
        return false;
    }
    cfgMaster = master;
    return true;
}

bool open()
{
    return requestAndWait(Request::Open);
}

void close()
{
    requestAndWait(Request::Close);
}

bool isOpen()
{
    return running.load();
}

bool isMaster()
{
    return cfgMaster;
}

std::uint32_t baudrate()
{
    return cfgBaud;
}

void setEntry(std::uint8_t id, const Entry& entry)
{
    taskENTER_CRITICAL(&mux);
    entries[id & 0x3F] = entry;
    taskEXIT_CRITICAL(&mux);
}

bool setSchedule(const Slot* s, int n)
{
    if (!cfgMaster || n < 0 || n > kMaxSlots) {
        return false;
    }
    taskENTER_CRITICAL(&mux);
    std::memcpy(pendingSlots, s, sizeof(Slot) * static_cast<std::size_t>(n));
    pendingSlotCount = n;
    scheduleChanged = true;
    taskEXIT_CRITICAL(&mux);
    return true;
}

bool sendFrame(std::uint8_t id, const std::uint8_t* data, std::uint8_t len, bool hasData)
{
    if (!running.load() || !cfgMaster || id > 0x3F || len > 8) {
        return false;
    }
    Cmd c;
    c.type = CmdType::Frame;
    c.id = id;
    c.len = len;
    c.hasData = hasData;
    if (hasData) {
        std::memcpy(c.data, data, len);
    }
    return xQueueSend(cmdQueue, &c, 0) == pdTRUE;
}

bool wakeUp()
{
    if (!running.load() || !cfgMaster) {
        return false;
    }
    Cmd c;
    c.type = CmdType::WakeUp;
    return xQueueSend(cmdQueue, &c, 0) == pdTRUE;
}

bool setMasterPullup(bool on)
{
    if (cfg::kLinMasterPullupPin < 0) {
        return false;
    }
    digitalWrite(cfg::kLinMasterPullupPin, on ? HIGH : LOW);
    return true;
}

} // namespace lin
