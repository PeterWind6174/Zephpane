#pragma once

namespace zeph {
enum class ForegroundChange { Ready, Denied, Superseded, Unresponsive, Expired };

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
