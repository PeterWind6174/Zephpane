#include "health.h"
#include <windows.h>
#include <netfw.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#include <wrl/client.h>
#include <QThreadPool>
#include <mutex>
#include <string>

namespace zeph::health {
using Microsoft::WRL::ComPtr;
namespace {
void firewall(unsigned &report) {
  ComPtr<INetFwPolicy2> policy;
  if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(&policy))))
    return;
  long current = 0;
  if (SUCCEEDED(policy->get_CurrentProfileTypes(&current)) && current) {
    report |= Profiles;
    if (current & NET_FW_PROFILE2_PRIVATE)
      report |= Private;
    if (current & NET_FW_PROFILE2_PUBLIC)
      report |= Public;
    if (current & NET_FW_PROFILE2_DOMAIN)
      report |= Domain;
  }
  ComPtr<INetFwRules> rules;
  wchar_t path[32768]{};
  if (FAILED(policy->get_Rules(&rules)) || !GetModuleFileNameW(nullptr, path, 32768))
    return;
  constexpr long both = NET_FW_PROFILE2_PRIVATE | NET_FW_PROFILE2_PUBLIC;
  report |= Rules;
  for (bool tcp : {true, false}) {
    ComPtr<INetFwRule> rule;
    auto name = SysAllocString(tcp ? L"Zephpane LAN (TCP)" : L"Zephpane LAN (UDP)");
    auto hr = rules->Item(name, &rule);
    SysFreeString(name);
    if (FAILED(hr) || !rule) {
      if (hr == E_ACCESSDENIED)
        report &= ~Rules;
      continue;
    }
    BSTR exe = nullptr;
    long profiles{}, proto{};
    NET_FW_RULE_DIRECTION direction{};
    NET_FW_ACTION action{};
    VARIANT_BOOL enabled{};
    const bool match = SUCCEEDED(rule->get_ApplicationName(&exe)) && exe &&
        !_wcsicmp(exe, path) && SUCCEEDED(rule->get_Enabled(&enabled)) && enabled &&
        SUCCEEDED(rule->get_Profiles(&profiles)) && (profiles & both) == both &&
        SUCCEEDED(rule->get_Protocol(&proto)) &&
        proto == (tcp ? NET_FW_IP_PROTOCOL_TCP : NET_FW_IP_PROTOCOL_UDP) &&
        SUCCEEDED(rule->get_Direction(&direction)) && direction == NET_FW_RULE_DIR_IN &&
        SUCCEEDED(rule->get_Action(&action)) && action == NET_FW_ACTION_ALLOW;
    SysFreeString(exe);
    if (match)
      report |= tcp ? Tcp : Udp;
  }
}
// A standard user may see the service's child PID but cannot open it
// for ProcessIdToSessionId. Query only our own session in that case.
// A filtered list cannot establish absence.
bool listedInSession(DWORD pid, DWORD session) {
  DWORD level = 0, count = 0;
  LPWSTR data = nullptr;
  if (!WTSEnumerateProcessesExW(WTS_CURRENT_SERVER_HANDLE, &level, session, &data, &count))
    return false;
  const auto *rows = reinterpret_cast<const WTS_PROCESS_INFOW *>(data);
  bool present = false;
  for (DWORD i = 0; i < count; ++i)
    if (rows[i].ProcessId == pid && rows[i].SessionId == session) {
      present = true;
      break;
    }
  WTSFreeMemory(data);
  return present;
}
void inspectService(unsigned &report) {
  SC_HANDLE manager = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!manager)
    return;
  auto service = OpenServiceW(manager, L"Zephpane", SERVICE_QUERY_STATUS);
  auto error = GetLastError();
  CloseServiceHandle(manager);
  if (!service) {
    if (error == ERROR_SERVICE_DOES_NOT_EXIST)
      report |= ServiceKnown;
    return;
  }
  SERVICE_STATUS_PROCESS state{};
  DWORD bytes{}, session{};
  bool ok = QueryServiceStatusEx(service, SC_STATUS_PROCESS_INFO,
      reinterpret_cast<BYTE *>(&state), sizeof(state), &bytes);
  CloseServiceHandle(service);
  if (!ok)
    return;
  report |= ServiceKnown | Installed;
  if (state.dwCurrentState != SERVICE_RUNNING || !state.dwProcessId)
    return;
  report |= ServiceRunning;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session) || !session)
    return;
  HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snap == INVALID_HANDLE_VALUE)
    return;
  // Observe the service's companion in the current session. This does not
  // attach to it, invoke an elevated operation or claim a successful input.
  PROCESSENTRY32W entry{sizeof(entry)};
  bool unknown = false;
  BOOL more = Process32FirstW(snap, &entry);
  for (; more; more = Process32NextW(snap, &entry)) {
    if (entry.th32ParentProcessID != state.dwProcessId ||
        entry.th32ProcessID == GetCurrentProcessId() ||
        _wcsicmp(entry.szExeFile, L"ZephpaneHost.exe"))
      continue;
    DWORD other{};
    if (ProcessIdToSessionId(entry.th32ProcessID, &other)) {
      if (other != session)
        continue;
    } else if (!listedInSession(entry.th32ProcessID, session)) {
      unknown = true;
      continue;
    }
    report |= BridgeKnown | HelperPresent;
    break;
  }
  if (!more && !unknown && GetLastError() == ERROR_NO_MORE_FILES)
    report |= BridgeKnown;
  CloseHandle(snap);
}
} // namespace

Inspection inspectWindows() {
  static std::mutex gate;
  static std::weak_ptr<std::atomic<unsigned>> pending;
  std::lock_guard lock(gate);
  if (auto current = pending.lock(); current && !current->load())
    return current;
  auto status = std::make_shared<std::atomic<unsigned>>(0);
  pending = status;
  QThreadPool::globalInstance()->start([status] {
    unsigned report = 0;
    inspectService(report);
    if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
      firewall(report);
      CoUninitialize();
    }
    status->store(report | Complete);
  });
  return status;
}
} // namespace zeph::health
