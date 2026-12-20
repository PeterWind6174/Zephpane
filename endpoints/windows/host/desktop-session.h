#pragma once
#include <windows.h>
#include <wtsapi32.h>

// Session continuity only. A non-default desktop does not identify a UAC
// dialog. Never query its windows, send it input or enter another session.
class DesktopSession {
  HWND window{};
  DWORD session{};

public:
  DesktopSession() = default;
  DesktopSession(const DesktopSession &) = delete;
  DesktopSession &operator=(const DesktopSession &) = delete;
  ~DesktopSession() {
    if (window)
      WTSUnRegisterSessionNotification(window);
  }
  void observe(HWND panel) {
    if (!window && panel && ProcessIdToSessionId(GetCurrentProcessId(), &session) &&
        session && WTSRegisterSessionNotification(panel, NOTIFY_FOR_THIS_SESSION))
      window = panel;
  }
  bool unlocked() const { return matches(WTS_SESSIONSTATE_UNLOCK); }
  bool locked() const { return matches(WTS_SESSIONSTATE_LOCK); }

private:
  // A failed query or an inactive/changed session proves neither state.
  bool matches(LONG expected) const {
    if (!window || !IsWindow(window) || WTSGetActiveConsoleSessionId() != session)
      return false;
    LPWSTR data{};
    DWORD size{};
    if (!WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session,
                                     WTSSessionInfoEx, &data, &size) || !data)
      return false;
    const auto *info = reinterpret_cast<const WTSINFOEXW *>(data);
    const bool ok = size >= sizeof(WTSINFOEXW) && info->Level == 1 &&
                    info->Data.WTSInfoExLevel1.SessionId == session &&
                    info->Data.WTSInfoExLevel1.SessionState == WTSActive &&
                    info->Data.WTSInfoExLevel1.SessionFlags == expected;
    WTSFreeMemory(data);
    return ok;
  }
};
