#pragma once
// Each endpoint gets an empty, independent root. Generate and verify the
// same sample without reading files outside the temporary test directory.
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <stdexcept>
#include <string>

namespace transfer_sample {
namespace fs = std::filesystem;
inline void require(bool ok, const char *where) {
  if (!ok)
    throw std::runtime_error(where);
}
inline std::string utf8(const fs::path &name) {
  auto s = name.u8string();
  return std::string(s.begin(), s.end());
}
struct Scratch {
  fs::path root;
  Scratch(const Scratch &) = delete;
  Scratch &operator=(const Scratch &) = delete;
  explicit Scratch(bool needed) {
    if (!needed)
      return;
    auto unique = std::to_string(std::random_device{}()) + "-" +
                  std::to_string(std::random_device{}());
    auto temp =
        fs::canonical(fs::temp_directory_path()) / ("zp-exchange-" + unique);
    require(fs::create_directory(temp), "scratch");
    root = temp;
  }
  ~Scratch() {
    if (!root.empty()) {
      std::error_code ec;
      fs::remove_all(root, ec);
    }
  }
};
inline void pattern(const fs::path &path, uint64_t size, bool verify) {
  std::array<uint32_t, 16384> words{}, other{};
  std::fstream io(path,
                  std::ios::binary | (verify ? std::ios::in : std::ios::out));
  uint32_t seed = 0x6570685a;
  for (uint64_t i = 0; i < size / sizeof(words); ++i) {
    for (auto &w : words) {
      seed ^= seed << 13;
      seed ^= seed >> 17;
      seed ^= seed << 5;
      w = seed;
    }
    std::memcpy(words.data(), &i, sizeof(i));
    if (!verify)
      io.write(reinterpret_cast<const char *>(words.data()), sizeof(words));
    else {
      io.read(reinterpret_cast<char *>(other.data()), sizeof(other));
      require(other == words, "read-back mismatch");
    }
    require(io.good(), "scratch IO");
  }
  if (verify)
    require(io.peek() == EOF, "trailing bytes");
  io.close();
}
} // namespace transfer_sample
