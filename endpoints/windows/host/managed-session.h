#pragma once

#include "../service/lifecycle.h"
#include <windows.h>
#include <aclapi.h>
#include <string>

// An event conveys liveness only. It can end this instance but cannot
// provide peer identity, change access or request any desktop action.
namespace zeph::managed {
inline bool event(const std::wstring &lease, const wchar_t *suffix, bool value) {
  if (!service::validLeaseName(lease))
    return false;
  const bool monitor = !*suffix;
  auto handle = OpenEventW(READ_CONTROL | (monitor ? SYNCHRONIZE : EVENT_MODIFY_STATE),
                           FALSE, (lease + suffix).c_str());
  if (!handle)
    return false;
  PSECURITY_DESCRIPTOR descriptor{};
  PSID owner{};
  const bool system = GetSecurityInfo(handle, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION,
                                      &owner, nullptr, nullptr, nullptr, &descriptor) ==
                          ERROR_SUCCESS &&
                      owner && IsWellKnownSid(owner, WinLocalSystemSid);
  const bool ok = system &&
      (monitor ? WaitForSingleObject(handle, 0) == WAIT_TIMEOUT
               : (value ? SetEvent(handle) : ResetEvent(handle)) != FALSE);
  LocalFree(descriptor);
  CloseHandle(handle);
  return ok;
}
inline bool active(const std::wstring &lease) { return event(lease, L"", false); }
inline bool ready(const std::wstring &lease) { return event(lease, L".ready", true); }
inline bool recover(const std::wstring &lease, bool enabled) {
  return event(lease, L".recover", enabled);
}
} // namespace zeph::managed
