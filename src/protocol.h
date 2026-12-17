#pragma once

// Host protocol: SLCAN (Lawicel) for CAN, extended by LIN commands. See docs/PROTOCOL.md.

#include <cstddef>

namespace protocol {

/// Feeds bytes received from the host; complete commands (ending with CR or LF) are executed.
void feed(const char* data, std::size_t len);

} // namespace protocol
