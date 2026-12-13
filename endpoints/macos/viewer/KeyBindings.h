#pragma once
#include <array>
#include <optional>
#include <string_view>

namespace zeph::keys {
enum Modifier : unsigned { shift = 1, control = 2, option = 4, command = 8 };
struct Chord {
  int vk{};
  unsigned mods{};
  constexpr bool operator==(const Chord &) const = default;
};
constexpr bool profile(std::string_view id) {
  return id == "office" || id == "terminal" || id == "developer";
}
// Keep macOS and proxy commands local. This check also applies to a keyDown
// delivered directly to a first responder without performKeyEquivalent.
constexpr bool local(Chord key) {
  if (!(key.mods & command))
    return false;
  if (key.mods & control)
    return true;
  switch (key.vk) {
  case 0:
  case 'Q':
  case 'W':
  case 'M':
  case 'H':
  case 0xc0:
  case 9:
  case 32:
  case 27:
    return true;
  case 'K':
    return key.mods == command;
  case '3':
  case '4':
  case '5':
  case '6':
    return key.mods & shift;
  default:
    return false;
  }
}
struct NamedKey {
  std::string_view name;
  int vk;
};
constexpr NamedKey names[] = {
    {"RETURN", 13},   {"ESC", 27},    {"SPACE", 32},  {"TAB", 9},
    {"BACKSPACE", 8}, {"DELETE", 46}, {"INSERT", 45}, {"HOME", 36},
    {"END", 35},      {"LEFT", 37},   {"UP", 38},     {"RIGHT", 39},
    {"DOWN", 40},     {"PGUP", 33},   {"PGDN", 34},   {"/", 0xbf},
    {"[", 0xdb},      {"]", 0xdd},    {"\\", 0xdc},   {"-", 0xbd},
    {"=", 0xbb},      {";", 0xba},    {",", 0xbc},    {".", 0xbe},
    {"'", 0xde}};
constexpr int keyCode(std::string_view name) {
  if (name.size() == 1 && ((name.front() >= 'A' && name.front() <= 'Z') ||
                           (name.front() >= '0' && name.front() <= '9')))
    return name.front();
  if (name.starts_with('F') && name.size() >= 2 && name.size() <= 3 &&
      name[1] != '0') {
    int value = 0;
    for (char c : name.substr(1)) {
      if (c < '0' || c > '9')
        return 0;
      value = value * 10 + c - '0';
    }
    return value >= 1 && value <= 12 ? 111 + value : 0;
  }
  for (auto item : names)
    if (item.name == name)
      return item.vk;
  return 0;
}
// One explicit physical Command chord to one Windows chord. No timing,
// sequences or synthesized text. Modifiers are platform-specific.
constexpr std::optional<Chord> parse(std::string_view text, bool mac) {
  if (text.empty() || text.size() > 32)
    return {};
  unsigned mods = 0;
  for (;;) {
    auto index = text.find('+');
    if (index == text.npos)
      break;
    auto prefix = text.substr(0, index);
    unsigned flag;
    if (prefix == "SHIFT")
      flag = shift;
    else if (prefix == (mac ? "OPT" : "ALT"))
      flag = option;
    else if (prefix == (mac ? "CMD" : "CTRL"))
      flag = mac ? command : control;
    else
      return {};
    if (mods & flag)
      return {};
    mods |= flag;
    text.remove_prefix(index + 1);
  }
  Chord key{keyCode(text), mods};
  if (!key.vk || (mac && (!(mods & command) || local(key))) ||
      (!mac && key.vk == 46 &&
       (mods & (option | control)) == (option | control)))
    return {};
  return key;
}
struct KeyMap {
  static constexpr size_t capacity = 32;
  struct Entry {
    Chord source, target;
  };
  std::array<Entry, capacity> entries{};
  size_t count{};
  bool bind(std::string_view from, std::string_view to) {
    auto a = parse(from, true), b = parse(to, false);
    if (!a || !b || count >= capacity)
      return false;
    for (size_t i = 0; i < count; ++i)
      if (entries[i].source == *a)
        return false;
    entries[count++] = {*a, *b};
    return true;
  }
  std::optional<Chord> resolve(std::string_view id, Chord pressed) const {
    if (!pressed.vk || local(pressed))
      return {};
    if (!(pressed.mods & command))
      return pressed;
    for (size_t i = 0; i < count; ++i)
      if (entries[i].source == pressed)
        return entries[i].target;
    if (id == "terminal" && (pressed.vk == 'C' || pressed.vk == 'V') &&
        pressed.mods == command)
      return Chord{pressed.vk, control | shift};
    if (id == "developer") {
      if (pressed.vk == 'G' && !(pressed.mods & option))
        return Chord{114, pressed.mods & shift}; // F3 / Shift-F3
      if (pressed.mods == (command | option) &&
          (pressed.vk == 37 || pressed.vk == 39))
        return Chord{pressed.vk == 37 ? 33 : 34, control};
    }
    return Chord{pressed.vk, (pressed.mods & ~command) | control};
  }
};
} // namespace zeph::keys
