#include "documents.h"
#include "document-types.h"
#include "transfer.h"
#include <algorithm>
#include <functional>
#include <thread>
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
  const auto suffix = lower(path.extension().wstring());
  return suffix.size() > 1 && zeph::document::dataExtension(
      winrt::to_string(suffix.substr(1)));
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

bool solutionFile(const fs::path &path) {
  const auto ext = lower(path.extension().wstring());
  return ext == L".sln" || ext == L".slnx";
}
bool notepadText(const std::filesystem::path &name) {
  static const std::set<std::wstring> text{
      L".txt", L".log", L".md", L".csv", L".tsv", L".json", L".xml"};
  return text.contains(lower(name.extension().wstring())) && permitted(name);
}

bool supportsDocument(const App &app) {
  return !app.launch.empty() && (package(app) || executable(app.exe));
}
// Finder needs a short list of likely document types for a user-created
// shortcut. This hint never authorizes an open or discloses an executable path.
std::wstring documentProfile(const App &app) {
  auto exe = lower(fs::path(app.exe).filename().wstring());
  if (exe == L"winword.exe") return L"word";
  if (exe == L"excel.exe") return L"sheet";
  if (exe == L"powerpnt.exe") return L"slides";
  if (exe == L"devenv.exe") return L"studio";
  if (exe == L"code.exe" || exe == L"code - insiders.exe" || exe == L"zcode.exe" ||
      exe == L"notepad++.exe" || exe == L"rider64.exe") return L"code";
  if (exe == L"notepad.exe" || lower(app.launch).starts_with(L"microsoft.windowsnotepad_"))
    return L"text";
  if (exe == L"acrord32.exe" || exe == L"acrobat.exe" || exe == L"sumatrapdf.exe")
    return L"pdf";
  if (exe == L"mspaint.exe" || exe == L"photoshop.exe") return L"image";
  return {};
}
DocumentLock verifyDocument(const fs::path &root, const std::string &name,
                            const std::string &digest, bool reviewedSolution) {
  if (!root.is_absolute() || name.empty() || name.find('\0') != name.npos ||
      !zp_file_valid(name.c_str()) || digest.size() != 64)
    return {};
  try {
    fs::path relative{std::wstring(winrt::to_hstring(name))};
    if (relative.has_root_path() ||
        (!permitted(relative) && !(reviewedSolution && solutionFile(relative))))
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
  if (!doc || !supportsDocument(app) ||
      (solutionFile(doc->path) &&
       (package(app) || documentProfile(app) != L"studio")))
    return false;
  com_ptr<IShellItem> item;
  if (!ok("item", SHCreateItemFromParsingName(doc->path.c_str(), nullptr,
                                              IID_PPV_ARGS(item.put()))))
    return false;
  // An existing handler for this file type and exact application. Packaged
  // desktop apps may register an AUMID instead of an executable and use an
  // association verb other than "open". Leave the verb to that handler.
  // Never interpolate a path into a command, or invoke the default handler.
  const auto suffix = lower(doc->path.extension().wstring());
  const auto profile = documentProfile(app);
  const bool editor = profile == L"text" || profile == L"code";
  // Script sources are documents only in a text editor. Selecting a
  // registered interpreter must never run them through a file association.
  static const std::set<std::wstring> sources{
      L".py", L".pyw", L".js", L".mjs", L".cjs", L".rb", L".pl", L".sh",
      L".bash", L".zsh", L".php", L".ahk", L".lua", L".r", L".sql"};
  if (sources.contains(suffix) && !editor) return false;
  // An editor registered for text can accept a custom suffix even when
  // Windows has no association for it. Never change the selected program.
  for (int pass = 0; pass < (editor && suffix != L".txt" ? 2 : 1); ++pass) {
    com_ptr<IEnumAssocHandlers> handlers;
    if (!ok("handlers", SHAssocEnumHandlers(pass ? L".txt" : suffix.c_str(),
                                            ASSOC_FILTER_NONE, handlers.put())) || !handlers)
      continue;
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

// A third-party Shell extension can outlive the session. It owns only this
// request and its verified file, never the host, connection or original job.
struct DocumentOpening::Request {
  std::atomic<Stage> stage{Stage::Checking};
  std::atomic<int> outcome{-1};
  const std::chrono::steady_clock::time_point deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  bool authorized() {
    Stage from = Stage::Checking;
    if (!stage.compare_exchange_strong(from, Stage::Waiting)) return false;
    stage.wait(Stage::Waiting);
    from = Stage::Approved;
    return std::chrono::steady_clock::now() < deadline && interactiveDesktop() &&
           std::chrono::steady_clock::now() < deadline &&
           stage.compare_exchange_strong(from, Stage::Invoking);
  }
};

DocumentOpening::DocumentOpening(App app, fs::path root, std::string name,
                                 std::string digest, bool reviewedSolution)
    : request(std::make_shared<Request>()) {
  // Allow another document while one handler is stuck, but never accumulate
  // more workers after a series of timed-out Shell calls.
  static std::atomic<int> active{};
  if (active.fetch_add(1) >= 2) {
    --active;
    request->outcome = 0;
    return;
  }
  try {
    std::thread([r = request, app = std::move(app), root = std::move(root),
                 name = std::move(name), digest = std::move(digest), reviewedSolution] {
      bool opened = false;
      try {
        auto doc = verifyDocument(root, name, digest, reviewedSolution);
        if (doc && r->stage.load() == Stage::Checking) {
          winrt::init_apartment(winrt::apartment_type::single_threaded);
          struct Apartment {
            ~Apartment() { winrt::uninit_apartment(); }
          } local;
          opened = activateDocument(app, doc, [r] { return r->authorized(); });
        }
      } catch (...) {}
      --active;
      r->outcome = opened ? 1 : 0;
    }).detach();
  } catch (...) {
    --active;
    throw;
  }
}
DocumentOpening::~DocumentOpening() { cancel(); }
bool DocumentOpening::awaitingApproval() const {
  return request->stage.load() == Stage::Waiting;
}
bool DocumentOpening::approve() {
  auto expected = Stage::Waiting;
  if (std::chrono::steady_clock::now() >= request->deadline ||
      !request->stage.compare_exchange_strong(expected, Stage::Approved))
    return false;
  request->stage.notify_all();
  return true;
}
void DocumentOpening::cancel() {
  auto &stage = request->stage;
  Stage value = stage.load();
  while (value != Stage::Invoking && value != Stage::Canceled) {
    if (stage.compare_exchange_weak(value, Stage::Canceled)) {
      stage.notify_all();
      break;
    }
  }
}
std::optional<bool> DocumentOpening::result() {
  const auto result = request->outcome.load();
  if (result >= 0) return result == 1;
  if (std::chrono::steady_clock::now() < request->deadline &&
      request->stage.load() != Stage::Canceled) return {};
  cancel();
  timedOut = request->stage.load() == Stage::Invoking;
  return false;
}
