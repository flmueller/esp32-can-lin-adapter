#pragma once

// Lines to the host. Any task may queue a line without blocking; the USB writer in loop()
// sends them in order. A full queue drops the line and counts it (status flag "data overrun").

#include <cstddef>
#include <cstdint>

namespace out {

void begin();
/// Queues one line (without the terminating CR, which is added). Thread-safe, never blocks.
bool line(const char* text, std::size_t len);
bool line(const char* text);
/// The single-character replies of the SLCAN protocol: CR = ok, BEL = error.
void ok();
void error();
/// Sends what is queued; called from loop().
void flush();
std::uint32_t dropped();

// Hex helpers for building lines.
char* hex(char* p, std::uint32_t value, int digits);

} // namespace out
