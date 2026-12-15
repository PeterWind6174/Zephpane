#include "../../../endpoints/windows/host/uia/request.h"
#include <array>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace zeph::uia::detail;

static void check(bool ok) {
  if (!ok)
    throw std::runtime_error("request contract failed");
}
template <typename T>
static bool rejected(T f, std::wstring_view expected = L"invalid-request") {
  try {
    f();
  } catch (const Failure &e) {
    return e.code == expected;
  }
  return false;
}
int main() {
  constexpr std::array names{
      L"tree", L"find", L"state", L"caret", L"protection", L"invoke",
      L"select", L"expand", L"collapse", L"toggle", L"focus", L"setValue"};
  for (unsigned i = 0; i < names.size(); ++i) {
    Request r;
    r.op = operation(names[i]);
    check(unsigned(r.op) == i && writes(r.op) == (i >= 5));
    check(allowedKey(r.op, L"action"));
    check(allowedKey(r.op, L"text") == (i == 11));
    check(allowedKey(r.op, L"element") == (i == 2 || i == 3 || i >= 5));
    for (auto key : {L"role", L"name", L"automationId", L"focused"})
      check(allowedKey(r.op, key) == (i == 1));
    for (auto key : {L"limit", L"depth"})
      check(allowedKey(r.op, key) == (i <= 1));
    for (auto key : {L"hwnd", L"pid", L"source", L"event", L"query",
                     L"input", L"x", L"y", L"command", L"keys", L"args",
                     L"walk", L"screen", L"epoch", L"access", L"geometry"})
      check(!allowedKey(r.op, key));
    check(rejected([&] { r.authorize(false, true); }, L"denied"));
    if (i >= 5)
      check(rejected([&] { r.authorize(true, false); }, L"denied"));
    if (i == 1 || i == 2 || i >= 5)
      check(rejected([&] { r.authorize(true, true); }));
    if (i == 1) {
      r.role = L"Button";
      r.name = L"标记";
      r.automationId = L"9";
      check(r.matches(L"Button", L"测试标记A", L"9", false));
      check(!r.matches(L"Edit", L"测试标记A", L"9", false));
      check(!r.matches(L"Button", L"测试标记A", L"99", false));
      check(!r.matches(L"Button", L"测试", L"9", false));
      r.focused = true;
      check(r.matches(L"Button", L"测试标记A", L"9", true));
      check(!r.matches(L"Button", L"测试标记A", L"9", false));
      check(!r.matches(L"Edit", L"测试标记A", L"9", true));
    }
    if (i == 2 || i >= 5)
      r.element.assign(tokenSize, L'a');
    r.authorize(true, true);
    if (i < 5)
      r.authorize(true, false);
  }
  check(validToken(std::wstring(tokenSize, L'0')));
  for (const auto &token : {std::wstring(tokenSize, L'g'),
                            std::wstring(tokenSize - 1, L'0'),
                            std::wstring(tokenSize + 1, L'0')})
    check(!validToken(token));
  for (auto action : {L"", L"Tree", L"click", L"paste", L"type", L"shell",
                      L"tree ", L"../find", L"setValue\n"})
    check(rejected([&] { operation(action); }));
  for (double n : {-0.1, -1., 0., 1.5, double(maxNodes) + 1,
                   std::numeric_limits<double>::quiet_NaN(),
                   std::numeric_limits<double>::infinity()})
    check(rejected([&] { bounded(n, 1, maxNodes); }));
  check(bounded(0, 0, maxDepth) == 0);
  check(bounded(maxNodes, 1, maxNodes) == maxNodes);
  check(plain(L"合成标记") && plain(std::wstring{wchar_t(0xd83d), wchar_t(0xde0a)}));
  for (unsigned i = 0; i <= 0xffff; ++i) {
    wchar_t unit = static_cast<wchar_t>(i);
    bool single = i >= 32 && i != 127 && (i < 0xd800 || i > 0xdfff);
    check(plain(std::wstring_view(&unit, 1)) == single);
    wchar_t two[]{wchar_t(0xd83d), unit};
    check(plain(std::wstring_view(two, 2)) == (i >= 0xdc00 && i <= 0xdfff));
  }
  for (wchar_t c : {L'\0', L'\n', L'\r', L'\t', wchar_t(0xd800), wchar_t(0xdfff)})
    check(!plain(std::wstring{L'a', c, L'b'}));
  Request r;
  r.op = Op::setValue;
  r.element.assign(tokenSize, L'c');
  r.text.assign(maxText, L'测');
  r.authorize(true, true);
  r.text += L'试';
  check(rejected([&] { r.authorize(true, true); }));
  r = {};
  r.op = Op::find;
  r.focused = false;
  r.authorize(true, false);
  check(r.matches(L"Edit", L"", L"", false));
  check(!r.matches(L"Edit", L"", L"", true));
  r.focused.reset();
  r.name.assign(maxLabel, L'z');
  r.authorize(true, false);
  r.name += L'z';
  check(rejected([&] { r.authorize(true, false); }));
  std::cout << "UIA action schema, permissions, filters, tokens, UTF-16 and limits OK\n";
}
