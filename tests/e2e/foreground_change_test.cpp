#include "foreground-change.h"
#include <cstdio>
#include <initializer_list>

using Change = zeph::ForegroundChange;

static bool check(bool accepted, bool responsive, std::initializer_list<int> observed,
                  Change expected, int flushes, int delays) {
  auto next = observed.begin();
  int drains = 0, waits = 0;
  const auto actual = zeph::confirmForeground(
      1, 2, accepted, [&] { ++drains; return responsive; },
      [&] { return next == observed.end() ? -1 : *next++; },
      [&] {
        if (next == observed.end())
          return false;
        ++waits;
        return true;
      });
  return actual == expected && drains == flushes && waits == delays &&
         next == observed.end();
}

int main() {
  // On three installed hosts the request was refused. Neither the target
  // queue nor a later switch initiated elsewhere can confirm that operation.
  if (!check(false, true, {}, Change::Denied, 0, 0) ||
      !check(false, false, {}, Change::Denied, 0, 0))
    return 1;
  if (!check(true, false, {}, Change::Unresponsive, 1, 0))
    return 2;
  if (!check(true, true, {2}, Change::Ready, 1, 0) ||
      !check(true, true, {1, 0, 1, 2}, Change::Ready, 1, 3))
    return 3;
  if (!check(true, true, {3}, Change::Superseded, 1, 0) ||
      !check(true, true, {1, 0, 3}, Change::Superseded, 1, 2))
    return 4;
  if (!check(true, true, {0, 1, 0}, Change::Expired, 1, 2))
    return 5;
  std::puts("foreground: refusal, queue failure, delayed switch, supersession, timeout OK");
}
