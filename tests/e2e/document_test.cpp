#include "../../endpoints/windows/host/documents.h"
#include "../../endpoints/windows/host/file-drop.h"
#include "transfer.h"
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <thread>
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
    std::string id = "ZP-Doc-" + std::to_string(std::random_device{}()) + "-" +
                     std::to_string(std::random_device{}());
    require(notepadText(L"sample.TXT") && notepadText(L"笔记.md") &&
            notepadText(L"debug.LoG") && notepadText(L"config.json") &&
            !notepadText(L"note.txt.exe") && !notepadText(L"photo.png") &&
            !notepadText(L"data") && !notepadText(L"link.lnk"), "notepad drop type");
    windowdrop::RowHit hit{{-100, 60}};
    hit.consider({-200, 20, 0, 60}, L"Previous");
    hit.consider({-200, 60, 0, 100}, L"..\\elsewhere");
    require(hit.label.empty() && !windowdrop::RowHit::valid(L"..") &&
                !windowdrop::RowHit::valid(L"C:") &&
                !windowdrop::RowHit::valid(std::wstring(L"bad\0name", 8)), "reject paths and misses");
    hit.consider({-200, 60, 0, 100}, L"目标文件夹");
    const windowdrop::Target marked{L"C:\\Downloads\\Notes", true, nullptr, true, hit.area};
    require(hit.label == L"目标文件夹" && marked.contains({-3, 62}) &&
            !marked.contains({-3, 100}), "child at release on secondary display");
    hit.consider({-200, 60, 0, 100}, L"Other");
    require(hit.ambiguous && hit.label.empty(), "overlapping items");
    const windowdrop::Target child{L"C:\\Downloads\\Notes", true, nullptr, true};
    require(child.sameFolder(child) &&
            !child.sameFolder({L"C:\\Downloads", true}) &&
            !child.sameFolder({child.directory, true}) &&
            !child.sameFolder({child.directory, true, L"changed", true}) &&
            !child.sameFolder({}), "do not redirect a previewed folder after a tab or row change");
    Fixture temp(id);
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
