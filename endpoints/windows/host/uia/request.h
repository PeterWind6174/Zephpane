#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace zeph::uia::detail {
inline constexpr unsigned maxDepth = 24, maxNodes = 256, maxVisited = 512;
inline constexpr unsigned maxRequest = 16 * 1024, maxResult = 144 * 1024;
inline constexpr unsigned budgetMs = 5000, tokenSeconds = 60;
inline constexpr size_t maxText = 4096, maxLabel = 256, tokenSize = 64;

enum class Op {
  tree, find, state, caret, protection,
  invoke, select, expand, collapse, toggle, focus, setValue
};
struct Failure {
  const wchar_t *code;
};
inline void require(bool ok, const wchar_t *code = L"invalid-request") {
  if (!ok)
    throw Failure{code};
}
inline Op operation(std::wstring_view action) {
  constexpr std::wstring_view names[] = {
      L"tree", L"find", L"state", L"caret", L"protection", L"invoke",
      L"select", L"expand", L"collapse", L"toggle", L"focus", L"setValue"};
  static_assert(sizeof(names) / sizeof(*names) == unsigned(Op::setValue) + 1);
  for (unsigned i = 0; i < sizeof(names) / sizeof(*names); ++i)
    if (action == names[i])
      return Op(i);
  throw Failure{L"invalid-request"};
}
inline bool writes(Op op) { return op >= Op::invoke; }
inline bool allowedKey(Op op, std::wstring_view key) {
  if (key == L"action")
    return true;
  if (op == Op::tree || op == Op::find)
    return key == L"depth" || key == L"limit" ||
           (op == Op::find &&
            (key == L"role" || key == L"name" || key == L"automationId" ||
             key == L"focused"));
  return (op != Op::protection && key == L"element") ||
         (op == Op::setValue && key == L"text");
}
inline unsigned bounded(double n, unsigned low, unsigned high) {
  require(n >= low && n <= high && std::floor(n) == n);
  return static_cast<unsigned>(n);
}
inline bool plain(std::wstring_view s) {
  for (size_t i = 0; i < s.size(); ++i) {
    uint32_t c = s[i];
    if (c < 0x20 || c == 0x7f || c > 0x10ffff ||
        (c >= 0xdc00 && c <= 0xdfff))
      return false;
    if (c >= 0xd800 && c <= 0xdbff) {
      if (++i == s.size() || s[i] < 0xdc00 || s[i] > 0xdfff)
        return false;
    }
  }
  return true;
}
inline bool validToken(std::wstring_view s) {
  return s.size() == tokenSize &&
         s.find_first_not_of(L"0123456789abcdef") == s.npos;
}
struct Request {
  Op op{};
  unsigned depth = maxDepth, limit = maxNodes;
  std::wstring element, role, name, automationId, text;
  std::optional<bool> focused;

  bool matches(std::wstring_view kind, std::wstring_view label,
               std::wstring_view id, bool hasFocus) const {
    return (!focused.has_value() || *focused == hasFocus) &&
           (role.empty() || role == kind) &&
           (name.empty() || label.find(name) != label.npos) &&
           (automationId.empty() || automationId == id);
  }
  void authorize(bool query, bool input) const {
    require(query && (!writes(op) || input), L"denied");
    if (op == Op::find)
      require(!role.empty() || !automationId.empty() || !name.empty() ||
              focused.has_value());
    if (op == Op::state || writes(op) || !element.empty())
      require(validToken(element));
    for (const auto *value : {&role, &name, &automationId})
      require(value->size() <= maxLabel && plain(*value));
    require(text.size() <= maxText && plain(text));
  }
};
} // namespace zeph::uia::detail
