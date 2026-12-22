#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace zeph {
// Version 2 shipped before peers advertised a range. The v3 additions
// are optional. They do not replace capability or consent checks.
inline constexpr unsigned protocolMin = 2, protocolMax = 3;
constexpr unsigned commonProtocol(uint64_t first, uint64_t last) {
  if (!first || first > last || last > 65535 || last < protocolMin || first > protocolMax)
    return 0;
  return last < protocolMax ? unsigned(last) : protocolMax;
}
inline std::string reportedBuild(std::string_view value) {
  if (value.size() > 40 || value.empty() ||
      value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-_")
          != std::string_view::npos)
    return {};
  return std::string(value);
}
} // namespace zeph
