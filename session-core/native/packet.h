#pragma once
#include "port.h"
#include <string>
#include <string_view>
#include <utility>
namespace zeph::wire {
struct Malformed {};
inline void expect(bool condition) {
  if (!condition)
    throw Malformed{};
}

// Little endian integers and length-prefixed, NUL-free strings. All lengths
// are checked before allocation. Binary data is always the final field.
struct Packet {
  Bytes data;
  explicit Packet(uint8_t tag) : data{tag} {}
  Packet &number(uint64_t value, unsigned size = 8) {
    expect(size <= 8);
    for (unsigned i = 0; i < size; i++, value >>= 8)
      data.push_back(static_cast<uint8_t>(value));
    expect(!value);
    return *this;
  }
  Packet &text(std::string_view s) {
    expect(s.size() <= 4096 && s.find('\0') == s.npos);
    number(s.size(), 2);
    data.insert(data.end(), s.begin(), s.end());
    return *this;
  }
  Packet &bytes(std::span<const uint8_t> bytes) {
    expect(bytes.size() + data.size() <= DataPort::maxPacket);
    data.insert(data.end(), bytes.begin(), bytes.end());
    return *this;
  }
};
class Cursor {
  Bytes data;
  size_t pos = 0;

public:
  explicit Cursor(Bytes bytes) : data(std::move(bytes)) {
    expect(!data.empty() && data.size() <= DataPort::maxPacket);
  }
  uint64_t number(unsigned n = 8) {
    expect(n <= 8 && n <= data.size() - pos);
    uint64_t value = 0;
    for (unsigned i = 0; i < n; i++)
      value |= uint64_t(data[pos++]) << (8 * i);
    return value;
  }
  uint8_t tag() { return static_cast<uint8_t>(number(1)); }
  bool flag() {
    auto b = tag();
    expect(b <= 1);
    return b == 1;
  }
  std::string text() {
    auto n = number(2);
    expect(n <= 4096 && n <= data.size() - pos);
    std::string s(reinterpret_cast<const char *>(data.data() + pos),
                  static_cast<size_t>(n));
    expect(s.find('\0') == s.npos);
    pos += n;
    return s;
  }
  std::span<const uint8_t> tail() const {
    return std::span<const uint8_t>(data).subspan(pos);
  }
  void done() const { expect(pos == data.size()); }
};
} // namespace zeph::wire
