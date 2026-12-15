#pragma once
// Only included by the synthetic desktop_probe executable. The open and save
// dialogs return no data to the test client and never open or write a file.
#include <commdlg.h>

namespace layoutProbe {
static std::wstring dialog;
static ULONGLONG deadline{};

static void tick() {
  if (dialog.empty() ||
      (GetTickCount64() < deadline &&
       GetFileAttributesW(stopFile.c_str()) == INVALID_FILE_ATTRIBUTES))
    return;
  auto h = FindWindowW(L"#32770", dialog.c_str());
  if (h && GetWindow(h, GW_OWNER) == windows[0])
    PostMessageW(h, WM_CLOSE, 0, 0);
}

static void picker(bool save) {
  if (!dialog.empty())
    return;
  dialog = title + (save ? L" save" : L" open");
  deadline = GetTickCount64() + 45000;
  wchar_t file[1024]{}, folder[1024]{};
  GetCurrentDirectoryW(DWORD(std::size(folder)), folder);
  OPENFILENAMEW request{sizeof(request)};
  request.hwndOwner = windows[0];
  request.lpstrTitle = dialog.c_str();
  request.lpstrInitialDir = folder;
  request.lpstrFile = file;
  request.nMaxFile = DWORD(std::size(file));
  request.Flags = OFN_DONTADDTORECENT | OFN_EXPLORER | OFN_NOCHANGEDIR |
                  OFN_HIDEREADONLY | OFN_NOTESTFILECREATE | OFN_PATHMUSTEXIST |
                  (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
  auto result = save ? GetSaveFileNameW(&request) : GetOpenFileNameW(&request);
  std::cout << "picker=" << (save ? "save" : "open") << " selected=" << !!result
            << " error=" << CommDlgExtendedError() << "\n";
  dialog.clear();
}

static std::wstring module() {
  std::wstring path(32768, 0);
  DWORD n = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
  if (!n || n >= path.size())
    return {};
  path.resize(n);
  return path;
}

static void external() {
  // Launch only this executable. The fixture token has already been
  // restricted to hexadecimal digits. There is no supplied command line.
  auto program = module();
  if (program.empty())
    return;
  auto args = L"\"" + program + L"\" " + title.substr(title.rfind(L' ') + 1) +
              L" --owned";
  STARTUPINFOW startup{sizeof(startup)};
  PROCESS_INFORMATION child{};
  if (!CreateProcessW(program.c_str(), args.data(), nullptr, nullptr, FALSE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &startup, &child))
    return;
  std::cout << "popup-child=" << child.dwProcessId
            << " parent=" << GetCurrentProcessId() << "\n";
  CloseHandle(child.hThread);
  CloseHandle(child.hProcess);
}

static HWND probeOwner() {
  // No arbitrary HWND argument. Locate the designated fixture's A window
  // and check the process image before attaching the owned test window.
  auto path = module();
  if (path.empty())
    return nullptr;
  HWND h{};
  while ((h = FindWindowExW(nullptr, h, cls, title.c_str()))) {
    if (GetWindowLongPtrW(h, GWLP_USERDATA) != 1)
      continue;
    DWORD pid{};
    GetWindowThreadProcessId(h, &pid);
    if (!pid || pid == GetCurrentProcessId())
      continue;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
      continue;
    std::wstring image(32768, 0);
    DWORD n = DWORD(image.size());
    bool match = QueryFullProcessImageNameW(process, 0, image.data(), &n) &&
                 !_wcsicmp(image.c_str(), path.c_str());
    CloseHandle(process);
    if (match)
      return h;
  }
  return nullptr;
}
} // namespace layoutProbe
