#include "AccessibilityRefresh.h"
#include <iostream>

int main() {
  using Refresh = zeph::AccessibilityRefresh;
  using Kind = Refresh::Kind;
  Refresh a;
  if (a.observed(1.) || a.pending() || a.actionable(1.) || a.invalidate(1.))
    return 1;
  a.observe(1.);
  auto token = a.start(Kind::Tree, 1.);
  if (!token || a.start(Kind::Tree, 1.01) ||
      a.accept(token, Kind::Action, 1.01) ||
      !a.accept(token, Kind::Tree, 1.1) || a.accept(token, Kind::Tree, 1.1))
    return 2;
  a.publish(1.1);
  if (a.shouldRead(1.7) || !a.actionable(1.2))
    return 3;
  // A caret probe must leave the displayed controls and read cooldown alone.
  token = a.start(Kind::Caret, 1.2);
  if (!a.actionable(1.2) || !a.accept(token, Kind::Caret, 1.3) ||
      a.shouldRead(1.4))
    return 4;
  token = a.start(Kind::Action, 1.5);
  if (!token || a.actionable(1.5) || a.start(Kind::Action, 1.6) ||
      !a.accept(token, Kind::Action, 1.7) || !a.invalidate(1.7) ||
      !a.shouldRead(1.8))
    return 5;
  // A mouse click while reading discards the read in flight immediately.
  token = a.start(Kind::Tree, 1.8);
  if (!a.invalidate(1.9) || a.accept(token, Kind::Tree, 1.95))
    return 6;
  for (auto delay : {.12, .35, 0.}) {
    auto next = a.start(Kind::Tree, 2.);
    if (!next || a.accept(token, Kind::Tree, 2.) ||
        !a.accept(next, Kind::Tree, 2.) || a.readFailure(true, 2.) != delay)
      return 7;
  }
  if (a.shouldRead(2.2) || !a.shouldRead(2.36))
    return 8;
  token = a.start(Kind::Tree, 2.4);
  a.revoke();
  if (a.observed(2.5) || a.pending() || a.accept(token, Kind::Tree, 2.5) ||
      a.actionable(2.5) || a.invalidate(2.6))
    return 9;
  a.observe(3.);
  token = a.start(Kind::Tree, 3.);
  if (!a.accept(token, Kind::Tree, 3.1))
    return 10;
  a.publish(3.1);
  if (a.shouldRead(5.) || !a.shouldRead(5.2) || !a.start(Kind::Tree, 5.2) ||
      !a.published())
    return 11;
  if (a.expired(13.1) || !a.expired(13.3) ||
      a.accept(a.serial(), Kind::Tree, 13.4) || !a.invalidate(13.4))
    return 12;
  if (a.start(Kind::Action, 13.6) || a.observed(18.1) || a.invalidate(18.1) ||
      a.readFailure(true, 18.1) != 0)
    return 13;
  a.observe(19.);
  if (a.readFailure(false, 19.) != 0 || a.shouldRead(19.1))
    return 14;
  a.publish(20.);
  if (!a.start(Kind::Tree, 30.1) || a.published())
    return 15;
  a.invalidate(31.);
  a.publish(31.);
  if (!a.start(Kind::Tree, 33.1) || !a.published() || !a.invalidate(33.2) ||
      a.published())
    return 16;
  a.observe(35.);
  auto read = a.start(Kind::Tree, 35.);
  if (!read || a.refreshActions(read, 35.1) ||
      !a.accept(read, Kind::Tree, 35.2))
    return 17;
  a.publish(35.2);
  if (a.shouldRead(35.3) || a.refreshActions(read - 1, 35.3) ||
      !a.refreshActions(read, 35.4) || !a.shouldRead(35.4))
    return 18;
  auto next = a.start(Kind::Tree, 35.4);
  if (!next || a.refreshActions(read, 35.5) ||
      !a.accept(next, Kind::Tree, 35.6))
    return 19;
  a.publish(35.6);
  if (a.refreshActions(next, 51.))
    return 20;
  a.revoke();
  a.observe(52.);
  if (a.refreshActions(next, 52.1) || a.refreshActions(a.serial(), 52.1))
    return 21;
  std::cout << "AX retirement, late replies, bounded busy retries, expiry and "
               "revocation OK\n";
}
