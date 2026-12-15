#include "session-recovery.h"
#include "catalog.h"
#include <objbase.h>
#include <cstdint>
#include <cwchar>
#include <string>
#include <string_view>

namespace {
constexpr std::wstring_view prefix = L"Local\\Zephpane.Crash.";
constexpr auto personal = L"-";

std::wstring executable(HANDLE process) {
  std::wstring path(32768, L'\0');
  DWORD size = DWORD(path.size());
  if (!QueryFullProcessImageNameW(process, 0, path.data(), &size))
    return {};
  path.resize(size);
  return path;
}

bool workspaceArgument(std::wstring_view arg) {
  if (arg == personal)
    return true;
  if (arg.size() < 4 || arg.size() > 32000 ||
      arg.find_first_of(L"\"\r\n") != arg.npos || arg.back() == L'\\' ||
      arg[1] != L':' || arg[2] != L'\\')
    return false;
  const std::filesystem::path path(arg);
  return path.is_absolute() && path.lexically_normal().native() == arg;
}

winrt::handle startSelf(const std::wstring &exe, const std::wstring &args) {
  // Start only the exact same executable, with an explicit application
  // path. No shell, inherited handles, command files or user-supplied verbs.
  if (exe.empty() || exe.find(L'"') != exe.npos)
    return {};
  auto cmd = L"\"" + exe + L"\" " + args;
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &startup, &pi))
    return {};
  winrt::handle thread{pi.hThread};
  return winrt::handle{pi.hProcess};
}
} // namespace

bool SessionRecovery::crash(DWORD code) {
  // Normal exits, closing the console, task-manager termination and
  // shutdown must not cause a relaunch. Limit this to known crash statuses.
  switch (code) {
  case EXCEPTION_ACCESS_VIOLATION:
  case EXCEPTION_ILLEGAL_INSTRUCTION:
  case EXCEPTION_INT_DIVIDE_BY_ZERO:
  case EXCEPTION_STACK_OVERFLOW:
  case 0xc0000374u: // heap corruption
  case 0xc0000409u: // fail-fast
  case 0xe06d7363u: // unhandled MSVC exception
    return true;
  default:
    return false;
  }
}

DWORD SessionRecovery::readExit(const wchar_t *arg) {
  // Accept just the canonical decimal form of a known exception status.
  // No arbitrary command-line text goes to the workspace or its diagnostics.
  if (!arg || std::wcslen(arg) != 10)
    return 0;
  uint64_t number{};
  for (const auto c : std::wstring_view(arg)) {
    if (c < L'0' || c > L'9')
      return 0;
    number = number * 10 + (c - L'0');
  }
  return number <= MAXDWORD && crash(DWORD(number)) ? DWORD(number) : 0;
}

bool SessionRecovery::active() const {
  return helper && WaitForSingleObject(helper.get(), 0) == WAIT_TIMEOUT;
}
void SessionRecovery::disarm() {
  if (cancel)
    SetEvent(cancel.get());
  cancel.close();
  helper.close();
}
bool SessionRecovery::arm(const std::filesystem::path &isolated) {
  if (active())
    return true;
  disarm();
  const auto target = isolated.empty() ? std::wstring(personal) : isolated.wstring();
  GUID guid{};
  wchar_t text[40]{};
  if (!workspaceArgument(target) || FAILED(CoCreateGuid(&guid)) ||
      !StringFromGUID2(guid, text, 40))
    return false;
  const auto name = std::wstring(prefix) + text;
  winrt::handle stop{CreateEventW(nullptr, TRUE, FALSE, name.c_str())};
  if (!stop || GetLastError() == ERROR_ALREADY_EXISTS)
    return false;
  const auto args = L"--crash-recovery " + std::to_wstring(GetCurrentProcessId()) +
                    L" " + name + L" \"" + target + L"\"";
  auto process = startSelf(executable(GetCurrentProcess()), args);
  if (!process)
    return false;
  helper = std::move(process);
  cancel = std::move(stop);
  return true;
}

int SessionRecovery::monitor(const wchar_t *parent, const wchar_t *event,
                             const wchar_t *isolated) {
  const std::wstring_view name(event);
  wchar_t *end{};
  const DWORD pid = wcstoul(parent, &end, 10);
  DWORD local{}, other{};
  if (!pid || !end || *end || pid == GetCurrentProcessId() ||
      !name.starts_with(prefix) || name.size() != prefix.size() + 38 ||
      !ProcessIdToSessionId(pid, &other) ||
      !ProcessIdToSessionId(GetCurrentProcessId(), &local) || other != local ||
      !workspaceArgument(isolated))
    return 2;
  winrt::handle cancel{OpenEventW(SYNCHRONIZE, FALSE, event)};
  winrt::handle gui{OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
                                FALSE, pid)};
  const auto exe = executable(GetCurrentProcess());
  if (!cancel || !gui || exe.empty() || executable(gui.get()) != exe)
    return 2;
  const HANDLE events[]{cancel.get(), gui.get()};
  if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1)
    return 0;
  DWORD code{};
  if (!GetExitCodeProcess(gui.get(), &code) || !crash(code))
    return 0;
  // Allow the desktop and any window-layout journal to settle. Never
  // attempt to start on the secure desktop. No polling after a minute.
  for (int i = 0; i < 30; ++i) {
    if (WaitForSingleObject(cancel.get(), 2000) != WAIT_TIMEOUT)
      return 0;
    if (!interactiveDesktop())
      continue;
    return startSelf(exe, std::wstring(L"--recovered \"") + isolated + L"\" " +
                              std::to_wstring(code))
               ? 0 : 1;
  }
  return 0;
}
