#pragma once

// Pins and constants of the ESP32 CAN/LIN adapter, one block per board (chosen by the build
// environment in platformio.ini). Change them here if your board or wiring differs
// (docs/BAUANLEITUNG.md).

#include <sdkconfig.h>

#include <cstdint>

namespace cfg {

#if defined(CONFIG_IDF_TARGET_ESP32S3)

// ESP32-S3-DevKitC-1: no strapping pins (0, 3, 45, 46), no USB (19, 20), no flash/PSRAM (26..37).

// --- CAN (TWAI controller + 3.3 V transceiver module, e.g. SN65HVD230) ---
constexpr int kCanTxPin = 4;  // -> transceiver CTX / TXD
constexpr int kCanRxPin = 5;  // <- transceiver CRX / RXD

// --- LIN (UART1 + LIN transceiver module, e.g. TJA1021 / MCP2003) ---
constexpr int kLinTxPin = 17;     // -> transceiver TXD
constexpr int kLinRxPin = 18;     // <- transceiver RXD (open drain: internal pull-up is enabled)
constexpr int kLinSleepPin = 16;  // -> transceiver SLP_N / EN (high = normal mode), -1 = not wired
constexpr int kLinMasterPullupPin = 15; // -> optional transistor for the 1 kOhm master pull-up, -1 = none

// --- Status LED: WS2812 on the DevKitC-1 (GPIO48 on v1.0, GPIO38 on v1.1) ---
#ifdef RGB_BUILTIN
constexpr int kRgbPin = RGB_BUILTIN;
#else
constexpr int kRgbPin = -1;
#endif
constexpr int kStatusLedPin = -1; // single-colour LED, -1 = none

// --- Host link: native USB, the baud rate means nothing ---
constexpr std::uint32_t kHostBaud = 115200;

constexpr const char* kHardwareName = "ESP32S3-CANLIN";

#elif defined(CONFIG_IDF_TARGET_ESP32)

// Classic ESP32 DevKit (ESP32-WROOM-32): no strapping pins (0, 2, 5, 12, 15), no flash (6..11),
// not 16/17 (PSRAM on WROVER modules), not 34..39 (input only, no pull-up), not 1/3 (UART0 = host).

// --- CAN (TWAI controller + 3.3 V transceiver module, e.g. SN65HVD230) ---
constexpr int kCanTxPin = 21; // -> transceiver CTX / TXD
constexpr int kCanRxPin = 22; // <- transceiver CRX / RXD

// --- LIN (UART1 + LIN transceiver module, e.g. TJA1021 / MCP2003) ---
constexpr int kLinTxPin = 25;     // -> transceiver TXD
constexpr int kLinRxPin = 26;     // <- transceiver RXD (open drain: internal pull-up is enabled)
constexpr int kLinSleepPin = 27;  // -> transceiver SLP_N / EN (high = normal mode), -1 = not wired
constexpr int kLinMasterPullupPin = 33; // -> optional transistor for the 1 kOhm master pull-up, -1 = none

// --- Status LED: the blue LED on GPIO2 of most DevKits (a strapping pin, but fine as an output) ---
constexpr int kRgbPin = -1;
constexpr int kStatusLedPin = 2;

// --- Host link: UART0 through the USB-UART bridge (CP2102 up to 1 Mbaud, CH340 up to 2 Mbaud) ---
constexpr std::uint32_t kHostBaud = 921600;

constexpr const char* kHardwareName = "ESP32-CANLIN";

#else
#error "Unsupported chip: add a pin block for it to include/config.h"
#endif

constexpr const char* kFirmwareVersion = "0.1.0";

} // namespace cfg
