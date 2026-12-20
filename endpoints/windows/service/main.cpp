// Session 0 owns the service, never a desktop or a network session.
// Only the installing user's ordinary host runs on their Default desktop.
#include "lifecycle.h"
#include "build-id.h"
#include <windows.h>
#include <bcrypt.h>
#include <sddl.h>
#include <shlobj.h>
#include <userenv.h>
#include <wtsapi32.h>
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {
namespace fs = std::filesystem;
using namespace zeph::service;
struct Close {
  void operator()(void *h) const noexcept { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Close>;
using Local = std::unique_ptr<void, decltype(&LocalFree)>;
struct Key {
  HKEY value{};
  ~Key() {
    if (value)
      RegCloseKey(value);
  }
};
struct Installation {
  fs::path directory;
  const wchar_t *name{};
  bool test{};
};
Installation package;
Handle stopEvent, wakeEvent, reopenEvent;
// SCM user-defined control. No caller-supplied command, path or session.
constexpr DWORD reopenWorkspace = 128;
SERVICE_STATUS_HANDLE reportHandle{};

bool regular(const fs::path &path, bool directory = false) {
  auto a = GetFileAttributesW(path.c_str());
  return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_REPARSE_POINT) &&
         bool(a & FILE_ATTRIBUTE_DIRECTORY) == directory;
}

bool loadPackage() {
  wchar_t exe[MAX_PATH]{};
  auto length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
  if (!length || length >= MAX_PATH || !regular(exe))
    return false;
  PWSTR folder{};
  if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, KF_FLAG_DEFAULT,
                                  nullptr, &folder)))
    return false;
  std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(folder, CoTaskMemFree);
  auto path = fs::path(exe).parent_path();
  for (auto name : {L"Zephpane", L"ZephpaneTest"}) {
    auto root = fs::path(folder) / name;
    auto expected = root / "versions" / zeph::buildId();
    if (_wcsicmp(exe, (expected / L"ZephpaneService.exe").c_str()) == 0 &&
        regular(root, true) && regular(root / "versions", true) &&
        regular(path, true) && regular(path / "ZephpaneHost.exe")) {
      package = {path, name, std::wstring_view(name) == L"ZephpaneTest"};
      return true;
    }
  }
  return false;
}

// An interactive logon is identified by its LUID, not by an account name
// or by the numeric session alone. Never duplicate a service token.
struct User {
  Console console;
  Handle token;
};
template <class T> bool tokenInfo(HANDLE token, TOKEN_INFORMATION_CLASS type, T &out) {
  DWORD bytes{};
  return GetTokenInformation(token, type, &out, sizeof(out), &bytes) &&
         bytes == sizeof(out);
}
User currentUser(PSID owner) {
  const auto session = WTSGetActiveConsoleSessionId();
  PWSTR data{};
  DWORD size{};
  if (!session || session == 0xffffffff ||
      !WTSQuerySessionInformationW(WTS_CURRENT_SERVER_HANDLE, session,
                                   WTSSessionInfoEx, &data, &size))
    return {};
  std::unique_ptr<wchar_t, decltype(&WTSFreeMemory)> info(data, WTSFreeMemory);
  auto state = reinterpret_cast<WTSINFOEXW *>(data);
  if (size < sizeof(*state) || state->Level != 1)
    return {};
  const auto &row = state->Data.WTSInfoExLevel1;
  if (row.SessionId != session || row.SessionState != WTSActive)
    return {};
  HANDLE raw{};
  if (!WTSQueryUserToken(session, &raw))
    return {};
  Handle token(raw);
  alignas(TOKEN_USER) BYTE userBuffer[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
  DWORD read{}, tokenSession{}, uiAccess{};
  TOKEN_STATISTICS stats{};
  TOKEN_ELEVATION elevation{};
  if (!GetTokenInformation(raw, TokenUser, userBuffer, sizeof(userBuffer), &read) ||
      !EqualSid(owner, reinterpret_cast<TOKEN_USER *>(userBuffer)->User.Sid) ||
      !tokenInfo(raw, TokenType, stats.TokenType) || stats.TokenType != TokenPrimary ||
      !tokenInfo(raw, TokenSessionId, tokenSession) || tokenSession != session ||
      !tokenInfo(raw, TokenElevation, elevation) || elevation.TokenIsElevated ||
      !tokenInfo(raw, TokenUIAccess, uiAccess) || uiAccess ||
      !tokenInfo(raw, TokenStatistics, stats) ||
      WTSGetActiveConsoleSessionId() != session)
    return {};
  auto luid = (uint64_t(DWORD(stats.AuthenticationId.HighPart)) << 32) |
              stats.AuthenticationId.LowPart;
  return {{{session, luid}, true, true,
           row.SessionFlags == WTS_SESSIONSTATE_UNLOCK}, std::move(token)};
}

Handle eventFor(const std::wstring &name, const std::wstring &sid, bool signal) {
  auto policy = std::wstring(L"O:SYD:P(A;;GA;;;SY)(A;;") +
                (signal ? L"0x00020002;;;" : L"0x00120000;;;") + sid + L")";
  PSECURITY_DESCRIPTOR descriptor{};
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          policy.c_str(), SDDL_REVISION_1, &descriptor, nullptr))
    return {};
  Local sd(descriptor, LocalFree);
  SECURITY_ATTRIBUTES attrs{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
  SetLastError(ERROR_SUCCESS);
  Handle event(CreateEventW(&attrs, TRUE, FALSE, name.c_str()));
  if (!event || GetLastError() == ERROR_ALREADY_EXISTS)
    return {};
  return event;
}
bool signaled(HANDLE handle) {
  return WaitForSingleObject(handle, 0) == WAIT_OBJECT_0;
}
struct Child {
  Handle process, stop, ready, recover;
  DWORD pid{};
  bool begin(const User &user, const std::wstring &owner) {
    // Non-inheritable object handles. The user may only observe the stop
    // event and report readiness / crash-recovery preference for this run.
    std::array<UCHAR, 16> nonce{};
    if (!BCRYPT_SUCCESS(BCryptGenRandom(nullptr, nonce.data(), ULONG(nonce.size()),
                                       BCRYPT_USE_SYSTEM_PREFERRED_RNG)))
      return false;
    constexpr wchar_t hex[] = L"0123456789abcdef";
    std::wstring lease(leasePrefix);
    for (auto byte : nonce) {
      lease += hex[byte >> 4];
      lease += hex[byte & 15];
    }
    stop = eventFor(lease, owner, false);
    ready = eventFor(lease + L".ready", owner, true);
    recover = eventFor(lease + L".recover", owner, true);
    if (!stop || !ready || !recover || !validLeaseName(lease))
      return false;
    LPVOID env{};
    if (!CreateEnvironmentBlock(&env, user.token.get(), FALSE))
      return false;
    std::unique_ptr<void, decltype(&DestroyEnvironmentBlock)> environment(
        env, DestroyEnvironmentBlock);
    const auto host = package.directory / "ZephpaneHost.exe";
    auto command = L"\"" + host.wstring() +
                   (package.test ? L"\" --managed-test " : L"\" --managed ") + lease;
    wchar_t desktop[] = L"winsta0\\default";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.lpDesktop = desktop;
    PROCESS_INFORMATION created{};
    if (!regular(host) || !user.console.eligible() || !user.console.unlocked ||
        WTSGetActiveConsoleSessionId() != user.console.id.session ||
        signaled(stopEvent.get()) ||
        !CreateProcessAsUserW(user.token.get(), host.c_str(), command.data(),
                              nullptr, nullptr, FALSE,
                              CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW,
                              env, package.directory.c_str(), &startup, &created))
      return false;
    process.reset(created.hProcess);
    CloseHandle(created.hThread);
    pid = created.dwProcessId;
    return true;
  }
};

void report(DWORD state, DWORD error = NO_ERROR, DWORD checkpoint = 0) {
  SERVICE_STATUS status{};
  status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  status.dwCurrentState = state;
  status.dwWin32ExitCode = error;
  if (state == SERVICE_RUNNING)
    status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN |
                                SERVICE_ACCEPT_SESSIONCHANGE;
  if (checkpoint) {
    status.dwCheckPoint = checkpoint;
    status.dwWaitHint = 15000;
  }
  SetServiceStatus(reportHandle, &status);
}
DWORD WINAPI control(DWORD code, DWORD, void *, void *) {
  switch (code) {
  case SERVICE_CONTROL_STOP:
  case SERVICE_CONTROL_SHUTDOWN:
    SetEvent(stopEvent.get());
    break;
  case reopenWorkspace:
    SetEvent(reopenEvent.get());
    SetEvent(wakeEvent.get());
    break;
  case SERVICE_CONTROL_SESSIONCHANGE:
    SetEvent(wakeEvent.get());
    break;
  case SERVICE_CONTROL_INTERROGATE:
    break;
  default:
    return ERROR_CALL_NOT_IMPLEMENTED;
  }
  return NO_ERROR;
}

struct Status {
  Key key;
  DWORD pid{};
  std::wstring value;
  void set(const wchar_t *state, DWORD current = 0) {
    if (value == state && pid == current)
      return;
    pid = current;
    value = state;
    RegSetValueExW(key.value, L"HostPid", 0, REG_DWORD,
                   reinterpret_cast<const BYTE *>(&pid), sizeof(pid));
    RegSetValueExW(key.value, L"HostState", 0, REG_SZ,
                   reinterpret_cast<const BYTE *>(state),
                   DWORD((wcslen(state) + 1) * sizeof(wchar_t)));
  }
};

DWORD supervise() {
  Status status;
  auto key = std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") +
             package.name + L"\\Parameters";
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, key.c_str(), 0,
                    KEY_QUERY_VALUE | KEY_SET_VALUE, &status.key.value))
    return ERROR_INVALID_DATA;
  wchar_t text[192]{};
  DWORD bytes = sizeof(text);
  PSID raw{};
  if (RegGetValueW(status.key.value, nullptr, L"OwnerSid", RRF_RT_REG_SZ,
                   nullptr, text, &bytes) != ERROR_SUCCESS ||
      !std::wstring_view(text).starts_with(L"S-1-5-21-") ||
      std::wstring_view(text).find_first_not_of(L"S0123456789-") != std::wstring_view::npos ||
      !ConvertStringSidToSidW(text, &raw))
    return ERROR_INVALID_DATA;
  Local sid(raw, LocalFree);
  status.set(L"Waiting");
  report(SERVICE_RUNNING);
  Lifecycle policy;
  Child child;
  bool draining = false;
  uint64_t started{};
  while (!signaled(stopEvent.get())) {
    auto now = GetTickCount64();
    // Never carry an Open request made while running across a later Quit.
    const bool reopen = signaled(reopenEvent.get()) && !child.process;
    if (child.process && signaled(child.process.get())) {
      DWORD code{};
      const bool crashed = GetExitCodeProcess(child.process.get(), &code) &&
                           crash(code);
      const bool restart = crashed && signaled(child.ready.get()) &&
                           signaled(child.recover.get());
      policy.finished(draining ? End::Requested :
                      restart ? End::Recoverable : End::Quit, now);
      child = {};
      draining = false;
      status.set(L"Waiting");
    }
    // Close the token before waiting. A missed notification cannot leave a
    // previous logon running permanently, even on fast user switching.
    {
      auto user = currentUser(raw);
      if (reopen)
        policy.reopen(user.console);
      switch (policy.poll(user.console, now)) {
      case Decision::Idle:
        status.set(policy.idleState(user.console));
        break;
      case Decision::Start:
        if (child.begin(user, text)) {
          started = now;
          policy.started(user.console.id);
          status.set(L"Starting", child.pid);
        } else {
          child = {};
          policy.failed(user.console.id, now);
          status.set(policy.idleState(user.console));
        }
        break;
      case Decision::Keep:
        if (signaled(child.ready.get()))
          status.set(user.console.unlocked ? L"Ready" : L"Suspended", child.pid);
        else if (now - started > 30000)
          status.set(L"NotReady", child.pid);
        break;
      case Decision::Drain:
        draining = true;
        SetEvent(child.stop.get());
        status.set(L"Draining", child.pid);
        break;
      }
    }
    HANDLE waits[]{stopEvent.get(), wakeEvent.get(), child.process.get()};
    if (WaitForMultipleObjects(child.process ? 3 : 2, waits, FALSE,
                               child.process ? 1500 : 3000) == WAIT_FAILED)
      break;
  }
  report(SERVICE_STOP_PENDING, NO_ERROR, 1);
  if (child.process) {
    status.set(L"Draining", child.pid);
    SetEvent(child.stop.get());
    for (DWORD step = 2; step <= 13; ++step) {
      if (WaitForSingleObject(child.process.get(), 1000) == WAIT_OBJECT_0)
        break;
      report(SERVICE_STOP_PENDING, NO_ERROR, step);
    }
    if (!signaled(child.process.get())) {
      status.set(L"StopTimeout", child.pid);
      return ERROR_TIMEOUT; // No process-wide kills or file deletion here.
    }
  }
  status.set(L"Stopped");
  return NO_ERROR;
}
void WINAPI serviceMain(DWORD, LPWSTR *) {
  reportHandle = RegisterServiceCtrlHandlerExW(package.name, control, nullptr);
  if (!reportHandle)
    return;
  report(SERVICE_START_PENDING, NO_ERROR, 1);
  DWORD rc = ERROR_GEN_FAILURE;
  try {
    rc = supervise();
  } catch (...) {
    // Loss of the stop-event handle also invalidates the host's lease.
  }
  report(SERVICE_STOPPED, rc);
}
} // namespace

int wmain(int argc, wchar_t **argv) {
  if (argc == 2 && std::wstring_view(argv[1]) == L"--version") {
    std::printf("ZephpaneService %s\n", zeph::buildId());
    return 0;
  }
  if (argc != 1 || !loadPackage())
    return ERROR_INVALID_PARAMETER;
  stopEvent.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  wakeEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
  reopenEvent.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
  if (!stopEvent || !wakeEvent || !reopenEvent)
    return ERROR_NOT_ENOUGH_MEMORY;
  SERVICE_TABLE_ENTRYW table[]{{const_cast<LPWSTR>(package.name), serviceMain},
                              {nullptr, nullptr}};
  return StartServiceCtrlDispatcherW(table) ? 0 : int(GetLastError());
}
