#include "documents.h"
#include "transfer.h"
#include <algorithm>
#include <functional>
#ifdef ZP_DOCUMENT_TEST
#include <iostream>
#endif
#include <shlobj.h>
#include <shobjidl.h>
#include <winrt/base.h>

using winrt::com_ptr;
namespace fs = std::filesystem;
namespace {
bool ok(const char *stage, HRESULT hr) {
#ifdef ZP_DOCUMENT_TEST
  std::cerr << stage << "=0x" << std::hex << hr << std::dec << "\n";
#else
  (void)stage;
#endif
  return SUCCEEDED(hr);
}
constexpr uint64_t maxOpenSize = 128 * 1024 * 1024;
bool package(const App &app) {
  auto split = app.launch.find(L'!');
  return split != app.launch.npos && split && split + 1 < app.launch.size() &&
         app.launch.size() <= 256 &&
         app.launch.find_first_of(L"/\\:\"") == app.launch.npos &&
         app.launch.find(L'!', split + 1) == app.launch.npos;
}
bool executable(const std::wstring &path) {
  return path.size() > 6 && path[1] == L':' && path[2] == L'\\' &&
         lower(fs::path(path).extension().wstring()) == L".exe";
}
bool identifies(IAssocHandler *handler, const App &app) {
  if (package(app)) {
    com_ptr<IObjectWithAppUserModelID> identity;
    if (SUCCEEDED(handler->QueryInterface(IID_PPV_ARGS(identity.put()))) &&
        identity) {
      PWSTR id = nullptr;
      const auto status = identity->GetAppID(&id);
      const bool match =
          SUCCEEDED(status) && id && lower(id) == lower(app.launch);
      CoTaskMemFree(id);
      if (match)
        return true;
    }
  }
  PWSTR raw = nullptr;
  const auto status = handler->GetName(&raw);
  std::wstring path = raw ? raw : L"";
  CoTaskMemFree(raw);
  return SUCCEEDED(status) &&
         (package(app) ? lower(path) == lower(app.launch)
                       : executable(path) && lower(path) == lower(app.exe));
}
bool permitted(const fs::path &path) {
  static const std::set<std::wstring> types = {
      L".txt",  L".log",  L".md",   L".csv",  L".tsv", L".rtf",
      L".docx", L".xlsx", L".pptx", L".odt",  L".ods", L".odp",
      L".pdf",  L".png",  L".jpg",  L".jpeg", L".bmp", L".tif",
      L".tiff", L".webp", L".json", L".xml"};
  return types.contains(lower(path.extension().wstring()));
}
} // namespace
struct CheckedDocument {
  fs::path path;
  std::vector<HANDLE> locks;
  std::unique_ptr<ZpFiles, decltype(&zp_files_free)> grant{nullptr,
                                                           zp_files_free};
  ~CheckedDocument() {
    for (HANDLE h : locks)
      CloseHandle(h);
  }
  bool hold(const fs::path &part, bool dir) {
    HANDLE h = CreateFileW(
        part.c_str(),
        dir ? FILE_LIST_DIRECTORY | FILE_READ_ATTRIBUTES : GENERIC_READ,
        FILE_SHARE_READ | (dir ? FILE_SHARE_WRITE : 0), nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | (dir ? FILE_FLAG_BACKUP_SEMANTICS : 0),
        nullptr);
    if (h == INVALID_HANDLE_VALUE)
      return false;
    locks.push_back(h);
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        bool(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != dir)
      return false;
    return dir || (info.nNumberOfLinks == 1 && !info.nFileSizeHigh &&
                   info.nFileSizeLow <= maxOpenSize);
  }
};

bool notepadText(const std::filesystem::path &name) {
  static const std::set<std::wstring> text{
      L".txt", L".log", L".md", L".csv", L".tsv", L".json", L".xml"};
  return text.contains(lower(name.extension().wstring())) && permitted(name);
}

bool supportsDocument(const App &app) {
  return !app.launch.empty() && (package(app) || executable(app.exe));
}
DocumentLock verifyDocument(const fs::path &root, const std::string &name,
                            const std::string &digest) {
  if (!root.is_absolute() || name.empty() || name.find('\0') != name.npos ||
      !zp_file_valid(name.c_str()) || digest.size() != 64)
    return {};
  try {
    fs::path relative{std::wstring(winrt::to_hstring(name))};
    if (relative.has_root_path() || !permitted(relative))
      return {};
    auto doc = std::make_shared<CheckedDocument>();
    doc->path = root;
    if (!doc->hold(root, true))
      return {};
    for (auto it = relative.begin(); it != relative.end(); ++it) {
      doc->path /= *it;
      if (!doc->hold(doc->path, std::next(it) != relative.end()))
        return {};
    }
    // Bind a queued request to the received bytes, even if the user has
    // moved or edited the document since upload. Reuse Rust grant checks.
    auto utf8 = winrt::to_string(root.native());
    doc->grant.reset(zp_files_new(utf8.c_str(), ZP_FILE_READ));
    ZpTransfer *input = nullptr;
    if (!doc->grant ||
        zp_file_send(doc->grant.get(), name.c_str(), &input) != 0)
      return {};
    std::unique_ptr<ZpTransfer, decltype(&zp_file_free)> file(input,
                                                              zp_file_free);
    if (zp_file_size(input) > maxOpenSize || digest != zp_file_sha256(input))
      return {};
    return doc;
  } catch (...) {
    return {};
  }
}
bool activateDocument(const App &app, const DocumentLock &doc,
                      const std::function<bool()> &authorize) {
  if (!doc || !supportsDocument(app))
    return false;
  com_ptr<IShellItem> item;
  if (!ok("item", SHCreateItemFromParsingName(doc->path.c_str(), nullptr,
                                              IID_PPV_ARGS(item.put()))))
    return false;
  // An existing handler for this file type and exact application. Packaged
  // desktop apps may register an AUMID instead of an executable and use an
  // association verb other than "open". Leave the verb to that handler.
  // Never interpolate a path into a command, or invoke the default handler.
  com_ptr<IEnumAssocHandlers> handlers;
  auto suffix = lower(doc->path.extension().wstring());
  if (!ok("handlers", SHAssocEnumHandlers(suffix.c_str(), ASSOC_FILTER_NONE,
                                          handlers.put())))
    return false;
  for (unsigned i = 0; i < 512; ++i) {
    com_ptr<IAssocHandler> handler;
    ULONG count{};
    if (handlers->Next(1, handler.put(), &count) != S_OK || !count || !handler)
      break;
    if (!identifies(handler.get(), app))
      continue;
    com_ptr<IDataObject> data;
    return ok("data", item->BindToHandler(nullptr, BHID_DataObject,
                                          IID_PPV_ARGS(data.put()))) &&
           authorize() && ok("invoke", handler->Invoke(data.get()));
  }
  if (package(app)) {
    com_ptr<IShellItemArray> items;
    com_ptr<IApplicationActivationManager> manager;
    if (!ok("array", SHCreateShellItemArrayFromShellItem(
                         item.get(), IID_PPV_ARGS(items.put()))) ||
        !ok("manager",
            CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
                             CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(manager.put()))))
      return false;
    DWORD pid = 0;
    return authorize() &&
           ok("activate",
              manager->ActivateForFile(app.launch.c_str(), items.get(), L"open",
                                       &pid)) &&
           pid;
  }
  return false;
}

// Resolve Shell associations off the host loop. Neither verification nor
// waiting for a handler to return should stall input release or revocation.
DocumentOpening::DocumentOpening(App app, fs::path root, std::string name,
                                 std::string digest)
    : deadline(std::chrono::steady_clock::now() + std::chrono::seconds(10)) {
  worker = std::async(
      std::launch::async, [this, app = std::move(app), root = std::move(root),
                           name = std::move(name), digest = std::move(digest)] {
        try {
          auto doc = verifyDocument(root, name, digest);
          if (!doc || stage.load() != Stage::Checking)
            return false;
          winrt::init_apartment(winrt::apartment_type::single_threaded);
          struct Apartment {
            ~Apartment() { winrt::uninit_apartment(); }
          } local;
          return activateDocument(app, doc, [this] { return authorized(); });
        } catch (...) {
          return false;
        }
      });
}
DocumentOpening::~DocumentOpening() {
  cancel();
  if (worker.valid())
    worker.wait();
}
bool DocumentOpening::awaitingApproval() const {
  return stage.load() == Stage::Waiting;
}
bool DocumentOpening::approve() {
  auto expected = Stage::Waiting;
  if (std::chrono::steady_clock::now() >= deadline ||
      !stage.compare_exchange_strong(expected, Stage::Approved))
    return false;
  stage.notify_all();
  return true;
}
void DocumentOpening::cancel() {
  Stage value = stage.load();
  while (value != Stage::Invoking && value != Stage::Canceled) {
    if (stage.compare_exchange_weak(value, Stage::Canceled)) {
      stage.notify_all();
      break;
    }
  }
}
bool DocumentOpening::authorized() {
  Stage from = Stage::Checking;
  if (!stage.compare_exchange_strong(from, Stage::Waiting))
    return false;
  stage.wait(Stage::Waiting);
  from = Stage::Approved;
  return std::chrono::steady_clock::now() < deadline && interactiveDesktop() &&
         stage.compare_exchange_strong(from, Stage::Invoking);
}
std::optional<bool> DocumentOpening::result() {
  if (std::chrono::steady_clock::now() >= deadline)
    cancel();
  if (!worker.valid() || worker.wait_for(std::chrono::milliseconds(0)) !=
                             std::future_status::ready)
    return {};
  return worker.get();
}
