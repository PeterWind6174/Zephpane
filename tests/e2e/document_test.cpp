#include "../../endpoints/windows/host/documents.h"
#include "../../endpoints/windows/host/document-watch.h"
#include "../../endpoints/windows/host/temporary-documents.h"
#include "../../endpoints/windows/host/file-drop.h"
#include "transfer.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <thread>
#include <shlobj.h>
#include <shobjidl.h>
#include <winrt/base.h>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
namespace {
void require(bool ok, const char *what) {
  if (!ok)
    throw std::runtime_error(what);
}
struct Fixture {
  fs::path root;
  explicit Fixture(const std::string &id) {
    auto path = fs::canonical(fs::temp_directory_path()) / id;
    require(fs::create_directory(path), "create fixture");
    root = path;
  }
  ~Fixture() {
    std::error_code ec;
    fs::remove(root / "drawing.bmp", ec);
    fs::remove(root / "run.exe", ec);
    fs::remove(root / (root.filename().wstring() + L".bmp"), ec);
    fs::remove(root, ec);
  }
};

std::string sha(const fs::path &root, const std::string &name) {
  std::unique_ptr<ZpFiles, decltype(&zp_files_free)> grant(
      zp_files_new(winrt::to_string(root.native()).c_str(), ZP_FILE_READ),
      zp_files_free);
  ZpTransfer *ptr = nullptr;
  require(grant && !zp_file_send(grant.get(), name.c_str(), &ptr),
          "read sample");
  std::unique_ptr<ZpTransfer, decltype(&zp_file_free)> in(ptr, zp_file_free);
  return zp_file_sha256(ptr);
}
void makeBitmap(const fs::path &name) {
  std::vector<uint32_t> row(256, 0xff2876e0);
  BITMAPINFOHEADER info{};
  info.biSize = sizeof(info);
  info.biWidth = info.biHeight = 256;
  info.biBitCount = 32;
  info.biPlanes = 1;
  info.biSizeImage = 256 * 256 * 4;
  BITMAPFILEHEADER head{};
  head.bfType = 0x4d42;
  head.bfOffBits = sizeof(head) + sizeof(info);
  head.bfSize = head.bfOffBits + info.biSizeImage;
  std::ofstream out(name, std::ios::binary);
  out.write(reinterpret_cast<const char *>(&head), sizeof(head));
  out.write(reinterpret_cast<const char *>(&info), sizeof(info));
  for (int i = 0; i < 256; ++i)
    out.write(reinterpret_cast<const char *>(row.data()), row.size() * 4);
  require(out.flush().good(), "make bitmap");
}
void launchPaint(const fs::path &root, const std::string &file,
                 const std::string &digest, const std::wstring &id) {
  auto list = applications();
  auto app = std::find_if(list.begin(), list.end(), [](const auto &kv) {
    return lower(kv.second.launch) == L"microsoft.paint_8wekyb3d8bbwe!app";
  });
  require(app != list.end() && supportsDocument(app->second), "paint catalog");
  auto key = app->first;
  auto used = [&](bool match) {
    for (const auto &s : windows(list, {}))
      if (s.app == key && (!match || s.title.starts_with(id)))
        return s.window;
    return HWND{};
  };
  require(!used(false), "paint already in use");
  auto trial = [&](bool approve) {
    DocumentOpening job(app->second, root, file, digest);
    bool reached = false;
    for (int i = 0; i < 600; ++i) {
      if (job.awaitingApproval()) {
        reached = true;
        if (!approve) {
          job.cancel();
          require(!job.approve(), "revoked launch approved");
        } else {
          require(job.approve(), "approval expired");
          require(!job.approve(), "approval replay");
        }
      }
      if (auto result = job.result()) {
        require(reached, "handler did not reach final authorization");
        return *result;
      }
      std::this_thread::sleep_for(20ms);
    }
    throw std::runtime_error("handler timeout");
  };
  require(!trial(false) && !used(false), "revoked open");
  std::cout << "revoke=blocked replay=blocked\n";
  require(trial(true), "activate Paint with selected file");
  HWND target = nullptr;
  for (int i = 0; i < 100 && !target; ++i) {
    std::this_thread::sleep_for(150ms);
    target = used(true);
  }
  require(target && used(true) == target,
          "Paint did not present the expected test document");
  std::cout << "package=Paint title=fixture-match\n";
  // Only the uniquely titled view just created, never another Paint window.
  require(PostMessageW(target, WM_CLOSE, 0, 0) != 0, "close test document");
  for (int i = 0; i < 50 && IsWindow(target); ++i)
    std::this_thread::sleep_for(100ms);
  require(!IsWindow(target) && !used(true), "test view was not closed");
  std::cout << "closed=verified\n";
}
} // namespace
int main(int argc, char **argv) {
  try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    require(documentProfile(App{L"v", L"Visual Studio", L"devenv.exe", L"v"}) == L"studio" &&
                documentProfile(App{L"c", L"Code", L"Code.exe", L"c"}) == L"code" &&
                documentProfile(App{L"z", L"ZCode", L"ZCode.exe", L"z"}) == L"code",
            "document type suggestions");
    std::string id = "ZP-Doc-" + std::to_string(std::random_device{}()) + "-" +
                     std::to_string(std::random_device{}());
    require(notepadText(L"sample.TXT") && notepadText(L"笔记.md") &&
            notepadText(L"debug.LoG") && notepadText(L"config.json") &&
            !notepadText(L"note.txt.exe") && !notepadText(L"photo.png") &&
            !notepadText(L"data") && !notepadText(L"link.lnk"), "notepad drop type");
    windowdrop::RowHit hit{{-100, 60}};
    require(!hit.blank(-1) && !hit.blank(5) && !hit.blank(300) && hit.blank(0),
            "unavailable row lookup is not an empty list");
    hit.inspectedRows = 4;
    require(hit.blank(4) && !hit.blank(5), "partial row lookup cannot confirm blank space");
    hit.listBackground = true;
    require(hit.blank(300), "direct list background hit in a large folder");
    hit.consider({-200, 20, 0, 60}, L"Previous");
    require(!hit.ambiguous && hit.label.empty(), "adjacent row is not a hit");
    hit.consider({-200, 60, 0, 100}, L"..\\elsewhere");
    require(hit.ambiguous && hit.label.empty() && !hit.blank(0) && !hit.blank(4) &&
                !windowdrop::RowHit::valid(L"..") &&
                !windowdrop::RowHit::valid(L"C:") &&
                !windowdrop::RowHit::valid(std::wstring(L"bad\0name", 8)), "reject paths and misses");
    hit = windowdrop::RowHit{{-100, 60}};
    hit.consider({-200, 60, 0, 100}, L"");
    hit.consider({-200, 60, 0, 100}, L"unrelated");
    require(hit.ambiguous && hit.label.empty(), "unreadable row is not empty space");
    hit = windowdrop::RowHit{{-100, 60}};
    hit.consider({-200, 60, 0, 100}, L"目标文件夹");
    const windowdrop::Target marked{L"C:\\Downloads\\Notes", true, nullptr, true, hit.area};
    require(hit.label == L"目标文件夹" && marked.contains({-3, 62}) &&
            !marked.contains({-3, 100}), "child at release on secondary display");
    hit.consider({-200, 60, 0, 100}, L"Other");
    require(hit.ambiguous && hit.label.empty(), "overlapping items");
    const HWND pane = reinterpret_cast<HWND>(101);
    const windowdrop::Target child{L"C:\\Downloads\\Notes", true, nullptr, true, {}, pane};
    require(child.sameFolder(child) &&
            !child.sameFolder({L"C:\\Downloads", true, nullptr, true, {}, pane}) &&
            !child.sameFolder({child.directory, true, nullptr, false, {}, pane}) &&
            !child.sameFolder({child.directory, true, L"changed", true, {}, pane}) &&
            !child.sameFolder({child.directory, true, nullptr, true, {}, reinterpret_cast<HWND>(202)}) &&
            !child.sameFolder({child.directory, true, nullptr, true}) &&
            !child.sameFolder({}), "do not redirect a previewed folder after a tab or row change");
    Fixture temp(id);
    {
      const auto root = temp.root / L"Exchange";
      const auto sub = std::string("Temporary/Zephpane-") + std::string(32, 'a') + "/";
      fs::create_directories(root / sub);
      TemporaryDocuments pool(root, std::string(64, 'c')), other(root, std::string(64, 'd'));
      for (auto name : {"recent", "expired", "untracked", "open", "replaced"}) {
        const auto relative = sub + name + ".txt";
        const auto path = root / relative;
        std::ofstream(path) << "temporary";
        if (name != std::string("untracked")) pool.record(relative);
        if (name == std::string("replaced")) {
          fs::rename(path, root / sub / "renamed.txt");
          std::ofstream(path) << "other";
        }
        fs::last_write_time(path, fs::file_time_type::clock::now() -
            std::chrono::days(name == std::string("recent") ? 10 : 15));
      }
      auto openPath = root / sub / "open.txt";
      auto held = CreateFileW(openPath.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
      require(held != INVALID_HANDLE_VALUE, "editor lock");
      require(!pool.clean(0) && !pool.clean(2) && !other.clean(14), "disabled, invalid or wrong owner");
      require(pool.clean(14) == 1 && !fs::exists(root / sub / "expired.txt") &&
              fs::exists(root / sub / "recent.txt") && fs::exists(root / sub / "untracked.txt") &&
              fs::exists(openPath) && fs::exists(root / sub / "replaced.txt"), "per-file age and identity");
      const auto now = std::chrono::steady_clock::now();
      DocumentWatch watch(1, L"editor", openPath, L"text", now);
      require(!watch.poll(now) && !watch.poll(now + 500ms), "no return while open");
      CloseHandle(held);
      require(!watch.poll(now + 1s), "settling");
      std::ofstream(openPath, std::ios::app) << "final";
      require(!watch.poll(now + 2100ms) && watch.poll(now + 3200ms).value_or(false), "stable final save");
      DocumentWatch unknown(2, L"editor", openPath, L"text", now);
      require(unknown.poll(now + 35s) == false, "unconfirmed editor remains manual");
      require(pool.clean(7) == 1 && !fs::exists(root / sub / "recent.txt"), "changed retention");
      const auto leaf = std::string("Temporary/Zephpane-") + std::string(32, 'e') + "/";
      fs::create_directories(root / leaf);
      std::ofstream(root / leaf / "only.md") << "single file";
      pool.record(leaf + "only.md");
      fs::last_write_time(root / leaf / "only.md", fs::file_time_type::clock::now() - 40 * 24h);
      require(pool.clean(30) == 1 && !fs::exists(root / leaf), "empty generated directory");
      // A message-only window has normal lifetime semantics without displaying test UI.
      Source editor;
      editor.window = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
      require(editor.window != nullptr, "message-only editor");
      editor.pid = GetCurrentProcessId();
      editor.app = L"editor";
      editor.title = L"open.txt - Editor";
      DocumentWatch tab(3, editor.app, openPath, L"text", now);
      tab.observe(editor);
      editor.title = L"other.txt - Editor";
      tab.observe(editor);
      require(!tab.poll(now + 40s), "tab change is not an exit");
      DocumentWatch word(4, editor.app, openPath, L"word", now);
      editor.title = L"open - Word";
      word.observe(editor);
      editor.title = L"Word";
      word.observe(editor);
      require(!word.poll(now + 4s) && word.poll(now + 6s).value_or(false), "empty Office frame");
      DestroyWindow(editor.window);
      require(!tab.poll(now + 41s) && tab.poll(now + 43s).value_or(false), "closed editor");
      fs::remove_all(root);
      fs::remove_all(temp.root / L"TemporaryReceipts");
    }
    auto file = id + ".bmp";
    makeBitmap(temp.root / file);
    auto digest = sha(temp.root, file);
    require(!verifyDocument(temp.root, file, std::string(64, '1')),
            "wrong digest");
    require(!verifyDocument(temp.root, "../" + file, digest), "outside");
    require(!verifyDocument(temp.root, file + std::string("\0.exe", 5), digest),
            "NUL");
    fs::copy_file(temp.root / file, temp.root / "run.exe");
    require(!verifyDocument(temp.root, "run.exe", digest), "executable");
    require(!verifyDocument(temp.root, "run.exe", digest, true), "unrelated type");
    fs::copy_file(temp.root / file, temp.root / "sample.MyNotes");
    require(bool(verifyDocument(temp.root, "sample.MyNotes", digest)), "custom document extension");
    fs::remove(temp.root / "sample.MyNotes");
    for (auto name : {"example.sln", "examPle.SLNX"}) {
      fs::copy_file(temp.root / file, temp.root / name);
      require(!verifyDocument(temp.root, name, digest) &&
              verifyDocument(temp.root, name, digest, true), "solution review");
    }
    if (argc == 2 && std::string(argv[1]) == "--associations") {
      for (auto suffix : {L".sln", L".slnx"}) {
        winrt::com_ptr<IEnumAssocHandlers> handlers;
        if (FAILED(SHAssocEnumHandlers(suffix, ASSOC_FILTER_NONE, handlers.put()))) continue;
        for (unsigned i = 0; i < 64; ++i) {
          winrt::com_ptr<IAssocHandler> handler;
          ULONG fetched{};
          if (handlers->Next(1, handler.put(), &fetched) != S_OK || !fetched) break;
          PWSTR path{};
          if (SUCCEEDED(handler->GetName(&path)) && path &&
              !_wcsicmp(fs::path(path).filename().c_str(), L"devenv.exe"))
            std::wcout << suffix << L" Visual Studio registered\n";
          CoTaskMemFree(path);
        }
      }
    }
    require(!supportsDocument({}), "missing app");
    require(!supportsDocument({L"id", L"Untitled", L"", L"shell:any", L""}),
            "generic app");
    auto doc = verifyDocument(temp.root, file, digest);
    require(bool(doc), "valid bitmap");
    std::error_code ec;
    fs::rename(temp.root / file, temp.root / "drawing.bmp", ec);
    require(bool(ec), "document not protected against replacement");
    std::cout << "hash=verified path=bound executable=denied locked=1\n";
    if (argc == 2 && std::string(argv[1]) == "--paint")
      launchPaint(temp.root, file, digest, std::wstring(id.begin(), id.end()));
    doc.reset();
    fs::rename(temp.root / file, temp.root / "drawing.bmp");
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << "\n";
    return 1;
  }
}
