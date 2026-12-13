#include "session-folder.h"
#include "transfer.h"
#include "workspace.h"
#include <algorithm>
#include <array>
#include <shlobj.h>
#include <shobjidl.h>
#include <winrt/base.h>

namespace fs = std::filesystem;
namespace {
bool under(const fs::path &child, const fs::path &root) {
  if (root.empty())
    return false;
  auto it = child.begin();
  for (auto &part : root) {
    if (it == child.end() || CompareStringOrdinal(it->c_str(), -1, part.c_str(),
                                                  -1, TRUE) != CSTR_EQUAL)
      return false;
    ++it;
  }
  return true;
}
fs::path known(REFKNOWNFOLDERID id) {
  PWSTR raw = nullptr;
  auto hr = SHGetKnownFolderPath(id, KF_FLAG_DONT_VERIFY, nullptr, &raw);
  if (FAILED(hr) || !raw)
    return {};
  fs::path path(raw);
  CoTaskMemFree(raw);
  return path;
}
fs::path resolved(const fs::path &path) {
  winrt::handle file(
      CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr));
  if (!file)
    return {};
  std::array<wchar_t, 32768> name{};
  auto count =
      GetFinalPathNameByHandleW(file.get(), name.data(), DWORD(name.size()),
                                FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
  if (!count || count >= name.size() ||
      !std::wstring_view(name.data()).starts_with(L"\\\\?\\"))
    return {};
  return name.data() + 4;
}
bool localDirectory(const fs::path &path) {
  const auto &s = path.native();
  if (s.size() < 4 || s.size() > 1024 || s[1] != L':' || s[2] != L'\\' ||
      s.find_first_of(L"*?\"<>|/") != s.npos || s.find(L':', 2) != s.npos ||
      s.find(L'\0') != s.npos || !path.is_absolute() ||
      path.filename().empty() || path.lexically_normal() != path)
    return false;
  for (wchar_t c : s)
    if (c < 32 || (c >= 0x7f && c <= 0x9f) || (c >= 0x2028 && c <= 0x202e) ||
        (c >= 0x2066 && c <= 0x2069))
      return false;
  for (const auto &part : path.relative_path()) {
    const auto &name = part.native();
    if (name.empty() || name.front() == L'.' || name.back() == L'.' ||
        name.back() == L' ' ||
        CompareStringOrdinal(name.c_str(), -1, L"$Recycle.Bin", -1, TRUE) ==
            CSTR_EQUAL)
      return false;
  }
  return GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED;
}
} // namespace
bool SessionFolder::select(const fs::path &folder, const fs::path &state) {
  try {
    if (!localDirectory(folder) || state.empty())
      return false;
    auto name = winrt::to_string(folder.native());
    // Directory::root in the Rust transfer layer forbids every reparse
    // component and pins the directory chain against renames on Windows.
    std::shared_ptr<ZpFiles> holder(zp_files_new(name.c_str(), ZP_FILE_READ),
                                    zp_files_free);
    if (!holder)
      return false;
    std::array<wchar_t, 32768> longPath{};
    DWORD count = GetLongPathNameW(folder.c_str(), longPath.data(),
                                   DWORD(longPath.size()));
    if (!count || count >= longPath.size())
      return false;
    fs::path full(longPath.data());
    // Resolve aliases while pinned. Refuse a drive substitution or short
    // name that masks a protected ancestor or a dot-prefixed directory.
    auto actual = resolved(full);
    if (!localDirectory(full) || actual.empty() || !under(actual, full) ||
        !under(full, actual))
      return false;
    const auto profile = known(FOLDERID_Profile);
    if (profile.empty() || under(profile, full))
      return false;
    for (const auto &protectedDir :
         {known(FOLDERID_Windows), known(FOLDERID_ProgramFiles),
          known(FOLDERID_ProgramFilesX86), known(FOLDERID_ProgramData),
          profile / L"AppData",
          resolved(fs::absolute(state).lexically_normal())}) {
      if (protectedDir.empty() || under(full, protectedDir) ||
          under(protectedDir, full))
        return false;
    }
    std::array<wchar_t, 32768> exe{};
    auto n = GetModuleFileNameW(nullptr, exe.data(), DWORD(exe.size()));
    if (!n || n >= exe.size())
      return false;
    const auto program = resolved(exe.data());
    if (program.empty() || under(program, full))
      return false;
    local = full;
    pin = std::move(holder);
    return true;
  } catch (...) {
    return false;
  }
}
SessionFolder::Result SessionFolder::choose(HWND parent, const Language &tr,
                                            const fs::path &state) {
  winrt::com_ptr<IFileOpenDialog> picker;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                              CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(picker.put()))))
    return Result::Invalid;
  FILEOPENDIALOGOPTIONS options{};
  if (FAILED(picker->GetOptions(&options)) ||
      FAILED(picker->SetOptions(
          options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST |
          FOS_NODEREFERENCELINKS | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT)))
    return Result::Invalid;
  picker->SetTitle(tr(L"仅本次连接的共享目录", L"僅本次連線的共享目錄",
                      L"Shared folder for this connection only"));
  picker->SetOkButtonLabel(tr(L"选择目录", L"選取目錄", L"Choose folder"));
  auto hr = picker->Show(parent);
  if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED))
    return Result::Canceled;
  winrt::com_ptr<IShellItem> item;
  PWSTR raw = nullptr;
  if (FAILED(hr) || FAILED(picker->GetResult(item.put())) ||
      FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw)) || !raw)
    return Result::Invalid;
  fs::path selected(raw);
  CoTaskMemFree(raw);
  return select(selected, state) ? Result::Selected : Result::Invalid;
}
