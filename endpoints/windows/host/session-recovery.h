#pragma once

#include <filesystem>
#include <windows.h>
#include <winrt/base.h>

// Opt-in, scoped to the interactive GUI process. No service, system setting,
// saved command, credential, or remote session is needed by the helper.
class SessionRecovery final {
  winrt::handle cancel;
  winrt::handle helper;

public:
  ~SessionRecovery() { disarm(); }
  bool active() const;
  bool arm(const std::filesystem::path &isolated);
  void disarm();
  static bool crash(DWORD code);
  static DWORD readExit(const wchar_t *arg);
  static int monitor(const wchar_t *parent, const wchar_t *event,
                     const wchar_t *isolated);
};
