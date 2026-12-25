#include "compact-description.h"
#include "third_party/zlib/zlib.h"
#include <cstdint>

namespace zeph::description {
namespace {
// 'Z' + little-endian decoded length + one independent zlib stream. No
// dictionary or compression context shared with input, clipboard or files.
constexpr size_t prefix = 5;
}
std::string encode(std::string_view sdp, bool compact) {
  if (sdp.empty() || sdp.size() >= maxWire)
    return {};
  if (compact && sdp.size() >= 512) {
    const auto raw = static_cast<uLong>(sdp.size());
    uLongf n = compressBound(raw);
    std::string wire(prefix + n, '\0');
    wire[0] = 'Z';
    for (unsigned i = 0; i < 4; ++i)
      wire[i + 1] = static_cast<char>((raw >> (8 * i)) & 255);
    if (compress2(reinterpret_cast<Bytef *>(wire.data() + prefix), &n,
                  reinterpret_cast<const Bytef *>(sdp.data()), raw,
                  Z_BEST_SPEED) == Z_OK && prefix + n < sdp.size() + 1) {
      wire.resize(prefix + n);
      return wire;
    }
  }
  return std::string("S").append(sdp);
}

std::string decodeCompact(std::string_view wire) {
  if (wire.size() <= prefix || wire.size() > maxWire || wire.front() != 'Z')
    return {};
  uint32_t raw = 0;
  for (unsigned i = 0; i < 4; ++i)
    raw |= uint32_t(static_cast<uint8_t>(wire[i + 1])) << (8 * i);
  if (!raw || raw >= maxWire)
    return {};
  std::string sdp(raw, '\0');
  uLongf n = raw;
  uLong used = static_cast<uLong>(wire.size() - prefix);
  if (uncompress2(reinterpret_cast<Bytef *>(sdp.data()), &n,
                  reinterpret_cast<const Bytef *>(wire.data() + prefix),
                  &used) != Z_OK || n != raw || used != wire.size() - prefix ||
      sdp.find('\0') != std::string::npos)
    return {};
  return sdp;
}
} // namespace zeph::description
