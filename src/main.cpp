// ESP32 CAN/LIN adapter for XCP-Ray (and every SLCAN tool).
//
// Host link (ESP32-S3: native USB, classic ESP32: UART0 through the USB-UART bridge)
//   <-> SLCAN text protocol + LIN extension (docs/PROTOCOL.md)
// CAN: TWAI controller + 3.3 V transceiver, LIN: UART1 + LIN transceiver (docs/BAUANLEITUNG.md)
//
// Status LED, RGB (WS2812 on the S3 DevKitC-1): dim white = ready, green flash = CAN frame,
// blue flash = LIN frame, red = CAN bus error / bus off.
// Single-colour (GPIO2 on the classic DevKit): on = ready, flickers off = CAN/LIN frame,
// blinks fast = CAN bus error / bus off.

#include "can_bus.h"
#include "config.h"
#include "lin_bus.h"
#include "output.h"
#include "protocol.h"

#include <Arduino.h>

namespace {

void showMono(std::uint8_t color, std::uint32_t now)
{
    static int lastLevel = -1;
    const int level = color == 0 || (color == 3 && (now / 125) % 2 == 0) ? HIGH : LOW;
    if (level != lastLevel) {
        lastLevel = level;
        digitalWrite(cfg::kStatusLedPin, level);
    }
}

void updateLed()
{
    if (cfg::kRgbPin < 0 && cfg::kStatusLedPin < 0) {
        return;
    }
    static std::uint32_t lastMs = 0;
    static std::uint32_t lastCan = 0;
    static std::uint32_t lastLines = 0;
    static std::uint8_t lastColor = 0xFF;
    const std::uint32_t now = millis();
    if (now - lastMs < 30) {
        return;
    }
    lastMs = now;

    const std::uint32_t canNow = can::rxCount() + can::txCount();
    const std::uint32_t lines = lin::frameCount();
    std::uint8_t color = 0; // 0 ready, 1 green, 2 blue, 3 red
    if (can::isOpen() && can::busState() >= 2) {
        color = 3;
    } else if (can::isOpen() && canNow != lastCan) {
        color = 1;
    } else if (lin::isOpen() && lines != lastLines) {
        color = 2;
    }
    lastCan = canNow;
    lastLines = lines;
    if (cfg::kRgbPin < 0) {
        showMono(color, now);
        return;
    }
    if (color == lastColor) {
        return;
    }
    lastColor = color;
    switch (color) {
    case 1: rgbLedWrite(cfg::kRgbPin, 0, 40, 0); break;
    case 2: rgbLedWrite(cfg::kRgbPin, 0, 0, 40); break;
    case 3: rgbLedWrite(cfg::kRgbPin, 40, 0, 0); break;
    default: rgbLedWrite(cfg::kRgbPin, 4, 4, 4); break;
    }
}

} // namespace

void setup()
{
    Serial.setRxBufferSize(4096);
    Serial.setTxBufferSize(4096);
#if ARDUINO_USB_CDC_ON_BOOT
    Serial.setTxTimeoutMs(0); // nobody reading: drop instead of blocking the adapter
#endif
    Serial.begin(cfg::kHostBaud); // native USB ignores it; UART0 runs at this rate

    if (cfg::kStatusLedPin >= 0) {
        pinMode(cfg::kStatusLedPin, OUTPUT);
    }

    out::begin();
    can::begin();
    lin::begin();
}

void loop()
{
    char buf[256];
    int n = Serial.available();
    while (n > 0) {
        const int got = Serial.readBytes(buf, n > static_cast<int>(sizeof(buf)) ? sizeof(buf) : n);
        if (got <= 0) {
            break;
        }
        protocol::feed(buf, static_cast<std::size_t>(got));
        n = Serial.available();
    }
    out::flush();
    updateLed();
    delay(1);
}
