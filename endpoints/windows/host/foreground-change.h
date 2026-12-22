#pragma once

namespace zeph {
enum class ForegroundChange { Ready, Denied, Superseded, Unresponsive, Expired };
inline constexpr int humanForegroundMs = 400;
enum class ForegroundPath { Direct, Attached, Motion, Refused };

// Only an explicit human request may retry. Re-sample local activity and
// window identity on both sides of the one optional, tagged zero move.
inline ForegroundPath requestForeground(auto request, auto stillAllowed,
                                        auto attached, auto motion) {
  if (request())
    return ForegroundPath::Direct;
  if (!stillAllowed())
    return ForegroundPath::Refused;
  if (attached())
    return ForegroundPath::Attached;
  if (stillAllowed() && motion() && stillAllowed() && request())
    return ForegroundPath::Motion;
  return ForegroundPath::Refused;
}

// Keep the native request and the OS clock in the adapter. Only the
// foreground window (not WM_SETFOCUS) confirms a cross-queue activation.
template <class Window>
ForegroundChange confirmForeground(Window before, Window wanted, bool accepted,
                                   auto flush, auto current, auto wait) {
  if (!accepted)
    return ForegroundChange::Denied;
  if (!flush())
    return ForegroundChange::Unresponsive;
  for (;;) {
    const auto now = current();
    if (now == wanted)
      return ForegroundChange::Ready;
    if (now && now != before)
      return ForegroundChange::Superseded;
    if (!wait())
      return ForegroundChange::Expired;
  }
}
} // namespace zeph
