#pragma once
#include <string>
#include <string_view>

namespace zeph::description {
// This framing is only for renegotiation inside the verified DTLS session.
// The initial SDP and legacy 'S' messages stay byte-for-byte compatible.
constexpr size_t maxWire = 256 * 1024;
std::string encode(std::string_view sdp, bool compact);
std::string decodeCompact(std::string_view wire);
} // namespace zeph::description
