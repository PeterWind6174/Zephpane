#include "workspace.h"
#include <aclapi.h>
#include <appmodel.h>
#include <objbase.h>
#include <sddl.h>
#include <shlobj.h>
#include <stdexcept>
#include <wincrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>

using namespace winrt;
using namespace Windows::Data::Json;
namespace fs = std::filesystem;

std::optional<ApplicationImage>
applicationImage(const Source &s, const App &app,
                 const std::set<std::wstring> &deny) {
  // Resolve through the real process. A frame host, title or advertised
  // AppUserModelID alone never gives automation permission.
  DWORD pid = 0;
  if (!s.window || !s.pid || !GetWindowThreadProcessId(s.window, &pid) ||
      pid != s.pid)
    return {};
  handle target{OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, s.pid)};
  if (!target)
    return {};
  std::vector<wchar_t> path(32768);
  DWORD n = DWORD(path.size());
  if (!QueryFullProcessImageNameW(target.get(), 0, path.data(), &n))
    return {};
  auto identity = lower(std::wstring(path.data(), n));
  zeph::uia::Content content;
  if (zeph::uia::hasClass(s.window, L"ApplicationFrameWindow") ||
      fs::path(identity).filename() == L"applicationframehost.exe") {
    wchar_t system[MAX_PATH]{};
    auto size = GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH || s.owner ||
        identity !=
            lower(std::wstring(system) + L"\\ApplicationFrameHost.exe") ||
        deny.contains(identity) || deny.contains(L"applicationframehost.exe"))
      return {};
    content = zeph::uia::framedContent(s.window);
    if (!content.window || content.pid == s.pid)
      return {};
    handle appProcess{
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, content.pid)};
    wchar_t appId[2048]{};
    UINT32 length = 2048;
    n = DWORD(path.size());
    if (!appProcess ||
        !QueryFullProcessImageNameW(appProcess.get(), 0, path.data(), &n) ||
        GetApplicationUserModelId(appProcess.get(), &length, appId) !=
            ERROR_SUCCESS ||
        !*appId || (lower(appId) != s.app && lower(appId) != lower(app.launch)))
      return {};
    identity = lower(std::wstring(path.data(), n));
  }
  if (!fs::path(identity).is_absolute() || deny.contains(identity) ||
      deny.contains(lower(fs::path(identity).filename().wstring())))
    return {};
  if (s.owner) {
    DWORD parent{};
    if (!GetWindowThreadProcessId(s.owner, &parent) || parent != s.pid)
      return {};
  }
  return ApplicationImage{std::move(identity), content};
}

namespace {
constexpr size_t maxPrivate = 2u << 20;
struct ClearBlock {
  DATA_BLOB blob{};
  ~ClearBlock() {
    if (blob.pbData) {
      SecureZeroMemory(blob.pbData, blob.cbData);
      LocalFree(blob.pbData);
    }
  }
};
void check(bool condition) {
  if (!condition)
    throw std::runtime_error("cannot validate private host data");
}
} // namespace
std::string readPrivate(const fs::path &file) {
  const auto opened = CreateFileW(
      file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (opened == INVALID_HANDLE_VALUE) {
    check(GetLastError() == ERROR_FILE_NOT_FOUND);
    return {};
  }
  handle input{opened};
  BY_HANDLE_FILE_INFORMATION info{};
  check(input && GetFileInformationByHandle(input.get(), &info) &&
        !(info.dwFileAttributes &
          (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) &&
        !info.nFileSizeHigh && info.nFileSizeLow &&
        info.nFileSizeLow <= maxPrivate);
  std::vector<BYTE> cipher(info.nFileSizeLow);
  DWORD read{};
  check(
      ReadFile(input.get(), cipher.data(), info.nFileSizeLow, &read, nullptr) &&
      read == info.nFileSizeLow);
  DATA_BLOB source{read, cipher.data()};
  ClearBlock clear;
  check(CryptUnprotectData(&source, nullptr, nullptr, nullptr, nullptr,
                           CRYPTPROTECT_UI_FORBIDDEN, &clear.blob) &&
        clear.blob.cbData);
  return {reinterpret_cast<char *>(clear.blob.pbData), clear.blob.cbData};
}
static bool writePrivateScoped(const fs::path &file, std::string_view data,
                               DWORD flags) {
  if (data.empty() || data.size() > maxPrivate - 4096)
    return false;
  DATA_BLOB source{DWORD(data.size()),
                   reinterpret_cast<BYTE *>(const_cast<char *>(data.data()))};
  ClearBlock cipher;
  if (!CryptProtectData(&source, L"Zephpane local settings", nullptr, nullptr,
                        nullptr, flags, &cipher.blob))
    return false;
  GUID guid{};
  wchar_t text[40]{};
  if (FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, text, 40))
    return false;
  auto temp = file.parent_path() / (std::wstring(text) + L".tmp");
  const auto fileHandle =
      CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                  FILE_ATTRIBUTE_NORMAL, nullptr);
  if (fileHandle == INVALID_HANDLE_VALUE)
    return false;
  handle out{fileHandle};
  DWORD written{};
  bool ok = WriteFile(out.get(), cipher.blob.pbData, cipher.blob.cbData,
                      &written, nullptr) &&
            written == cipher.blob.cbData && FlushFileBuffers(out.get());
  out.close();
  if (ok && MoveFileExW(temp.c_str(), file.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return true;
  DeleteFileW(temp.c_str());
  return false;
}
bool writePrivate(const fs::path &file, std::string_view data) {
  return writePrivateScoped(file, data, CRYPTPROTECT_UI_FORBIDDEN);
}
std::filesystem::path machineStateDirectory(bool testInstance) {
  PWSTR raw{};
  if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT,
                                  nullptr, &raw)))
    return {};
  std::filesystem::path base(raw);
  CoTaskMemFree(raw);
  return base / (testInstance ? L"ZephpaneTest" : L"Zephpane") / L"Host";
}
bool writeMachinePrivate(const fs::path &file, std::string_view data) {
  std::error_code ec;
  const auto parent = file.parent_path();
  if (!parent.empty()) {
    fs::create_directories(parent, ec);
    if (ec)
      return false;
    // Lock machine-scoped secrets to SYSTEM and Administrators only.
    PSECURITY_DESCRIPTOR sd{};
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"D:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &sd,
            nullptr)) {
      BOOL present = FALSE, defaulted = FALSE;
      PACL dacl{};
      if (GetSecurityDescriptorDacl(sd, &present, &dacl, &defaulted) && present)
        SetNamedSecurityInfoW(
            const_cast<LPWSTR>(parent.c_str()), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            nullptr, nullptr, dacl, nullptr);
      LocalFree(sd);
    }
  }
  return writePrivateScoped(
      file, data, CRYPTPROTECT_UI_FORBIDDEN | CRYPTPROTECT_LOCAL_MACHINE);
}
namespace {
std::mutex mirrorMutex;
std::function<void(std::wstring_view, std::string_view)> mirrorCallback;
} // namespace
void setMachineStateMirror(
    std::function<void(std::wstring_view, std::string_view)> fn) {
  std::lock_guard lock(mirrorMutex);
  mirrorCallback = std::move(fn);
}
void mirrorMachineState(std::wstring_view fileName, std::string_view data) {
  std::function<void(std::wstring_view, std::string_view)> cb;
  {
    std::lock_guard lock(mirrorMutex);
    cb = mirrorCallback;
  }
  if (cb)
    cb(fileName, data);
}
HostOptions HostOptions::load(const fs::path &state) {
  HostOptions prefs;
  auto bytes = readPrivate(state / L"workspace.dat");
  if (bytes.empty())
    return prefs;
  auto data = JsonObject::Parse(to_hstring(bytes));
  check(data.GetNamedNumber(L"version") == 1);
  auto lang = data.GetNamedNumber(L"language");
  check(lang == 0 || lang == 1 || lang == 2);
  prefs.tr.value = int(lang);
  auto theme = data.GetNamedString(L"theme", L"system");
  if (theme == L"light" || theme == L"dark")
    prefs.theme = theme;
  auto accent = data.GetNamedString(L"accent", L"");
  if (HostOptions::validAccent(accent))
    prefs.accent = accent;
  prefs.systemAccent = data.GetNamedBoolean(L"systemAccent", false);
  prefs.contrast = data.GetNamedBoolean(L"contrast", false);
  prefs.reducedMotion = data.GetNamedBoolean(L"reduceMotion", false);
  prefs.opaque = data.GetNamedBoolean(L"opaque", false);
  prefs.compact = data.GetNamedBoolean(L"compact", false);
  prefs.dense = data.GetNamedBoolean(L"dense", false);
  prefs.deviceGrid = data.GetNamedBoolean(L"deviceGrid", false);
  prefs.muteRemote = data.GetNamedBoolean(L"muteRemote", true);
  prefs.allowPrivacy = data.GetNamedBoolean(L"allowPrivacy", true);
  prefs.standby = data.GetNamedBoolean(L"standby", false);
  prefs.nearby = data.GetNamedBoolean(L"nearby", false);
  prefs.confirmEach = data.GetNamedBoolean(L"confirmEach", false);
  prefs.recoverCrash = data.GetNamedBoolean(L"recoverCrash", false);
  prefs.closeToTray = data.GetNamedBoolean(L"closeToTray", true);
  prefs.hideOnShare = data.GetNamedBoolean(L"hideOnShare", true);
  prefs.mac = data.GetNamedString(L"mac");
  auto seconds = data.GetNamedNumber(L"delay");
  check(seconds >= 1 && seconds <= 30 && prefs.mac.size() <= 96);
  prefs.delay = unsigned(seconds) * 1000;
  auto set = [&](const wchar_t *key, auto &target) {
    for (const auto &v : data.GetNamedArray(key)) {
      std::wstring text(v.GetString());
      check(!text.empty() && text.size() <= 32767 &&
            text.find(L'\0') == std::wstring::npos);
      target.insert(lower(text));
    }
  };
  set(L"hide", prefs.hide);
  set(L"noLaunch", prefs.noLaunch);
  set(L"inspect", prefs.agentAllow);
  set(L"deny", prefs.agentDeny);
  set(L"capture", prefs.agentCapture);
  return prefs;
}
bool HostOptions::store(const fs::path &state) const {
  JsonObject data;
  data.Insert(L"version", JsonValue::CreateNumberValue(1));
  data.Insert(L"language", JsonValue::CreateNumberValue(tr.value));
  data.Insert(L"theme", JsonValue::CreateStringValue(theme));
  data.Insert(L"accent", JsonValue::CreateStringValue(accent));
  data.Insert(L"systemAccent", JsonValue::CreateBooleanValue(systemAccent));
  data.Insert(L"contrast", JsonValue::CreateBooleanValue(contrast));
  data.Insert(L"reduceMotion", JsonValue::CreateBooleanValue(reducedMotion));
  data.Insert(L"opaque", JsonValue::CreateBooleanValue(opaque));
  data.Insert(L"compact", JsonValue::CreateBooleanValue(compact));
  data.Insert(L"dense", JsonValue::CreateBooleanValue(dense));
  data.Insert(L"deviceGrid", JsonValue::CreateBooleanValue(deviceGrid));
  data.Insert(L"muteRemote", JsonValue::CreateBooleanValue(muteRemote));
  data.Insert(L"allowPrivacy", JsonValue::CreateBooleanValue(allowPrivacy));
  data.Insert(L"standby", JsonValue::CreateBooleanValue(standby));
  data.Insert(L"nearby", JsonValue::CreateBooleanValue(nearby));
  data.Insert(L"confirmEach", JsonValue::CreateBooleanValue(confirmEach));
  data.Insert(L"recoverCrash", JsonValue::CreateBooleanValue(recoverCrash));
  data.Insert(L"closeToTray", JsonValue::CreateBooleanValue(closeToTray));
  data.Insert(L"hideOnShare", JsonValue::CreateBooleanValue(hideOnShare));
  data.Insert(L"mac", JsonValue::CreateStringValue(mac));
  data.Insert(L"delay", JsonValue::CreateNumberValue(delay / 1000));
  auto put = [&](const wchar_t *name, const auto &strings) {
    JsonArray array;
    for (auto &value : strings)
      array.Append(JsonValue::CreateStringValue(value));
    data.Insert(name, array);
  };
  put(L"hide", hide);
  put(L"noLaunch", noLaunch);
  put(L"inspect", agentAllow);
  put(L"deny", agentDeny);
  put(L"capture", agentCapture);
  return writePrivate(state / L"workspace.dat", to_string(data.Stringify()));
}
