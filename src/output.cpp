#include "output.h"

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <atomic>
#include <cstring>

namespace out {
namespace {

struct Line {
    std::uint8_t len;
    char text[63];
};

constexpr std::size_t kQueueLen = 512; // 32 KiB
QueueHandle_t queue = nullptr;
std::atomic<std::uint32_t> droppedLines{0};

} // namespace

void begin()
{
    queue = xQueueCreate(kQueueLen, sizeof(Line));
}

bool line(const char* text, std::size_t len)
{
    Line l;
    if (len > sizeof(l.text) - 1) {
        len = sizeof(l.text) - 1;
    }
    std::memcpy(l.text, text, len);
    l.text[len] = '\r';
    l.len = static_cast<std::uint8_t>(len + 1);
    if (xQueueSend(queue, &l, 0) != pdTRUE) {
        droppedLines.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    return true;
}

bool line(const char* text)
{
    return line(text, std::strlen(text));
}

void ok()
{
    line("", 0);
}

void error()
{
    const char bel = '\a';
    Line l;
    l.text[0] = bel;
    l.len = 1;
    if (xQueueSend(queue, &l, 0) != pdTRUE) {
        droppedLines.fetch_add(1, std::memory_order_relaxed);
    }
}

void flush()
{
    // Collect up to one USB-friendly block, then write it in one call.
    static char buf[2048];
    std::size_t room = sizeof(buf);
#if !ARDUINO_USB_CDC_ON_BOOT
    // UART: write() would block until the bytes fit. Take only what fits now; the rest waits in
    // the queue, and when the host link is too slow the queue overflows and counts the loss.
    const int free = Serial.availableForWrite();
    if (free <= 0) {
        return;
    }
    if (static_cast<std::size_t>(free) < room) {
        room = static_cast<std::size_t>(free);
    }
#endif
    std::size_t n = 0;
    Line l;
    while (n + sizeof(l.text) + 1 <= room && xQueueReceive(queue, &l, 0) == pdTRUE) {
        std::memcpy(buf + n, l.text, l.len);
        n += l.len;
    }
    if (n > 0) {
        // No host reading: HWCDC drops after its TX timeout instead of blocking forever.
        Serial.write(reinterpret_cast<const std::uint8_t*>(buf), n);
    }
}

std::uint32_t dropped()
{
    return droppedLines.load(std::memory_order_relaxed);
}

char* hex(char* p, std::uint32_t value, int digits)
{
    static const char kHex[] = "0123456789ABCDEF";
    for (int i = digits - 1; i >= 0; --i) {
        p[i] = kHex[value & 0xF];
        value >>= 4;
    }
    return p + digits;
}

} // namespace out
