// A hidden dialog belonging to this test executable only. There is no peer,
// session, host process, network, application launch or user directory.
#include "sharing.h"
#include <stdexcept>

static void require(bool ok, const char *msg) {
  if (!ok)
    throw std::runtime_error(msg);
}
struct ApprovalFixture {
  LocalApproval box;
  HWND h{};
  explicit ApprovalFixture(uint32_t ceiling = zeph::knownRights) {
    box.maximum = zeph::sanitize(ceiling & box.supported);
    box.dialog = h = CreateDialogParamW(
        GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), nullptr,
        LocalApproval::dispatch, reinterpret_cast<LPARAM>(&box));
    require(h && !IsWindowVisible(h), "hidden fixture");
  }
  void tick(int id, bool value) {
    require(CheckDlgButton(h, id, value ? BST_CHECKED : BST_UNCHECKED) != 0,
            "set fixture field");
  }
  void update() { LocalApproval::refresh(h); }
  bool enabled(int id) { return IsWindowEnabled(GetDlgItem(h, id)); }
  void approve() {
    SendMessageW(h, WM_COMMAND, MAKEWPARAM(IDYES, BN_CLICKED),
                 reinterpret_cast<LPARAM>(GetDlgItem(h, IDYES)));
  }
};
static void folderTest() {
  namespace fs = std::filesystem;
  const auto root = fs::current_path() /
                    (L"QA-Shared-" + std::to_wstring(GetCurrentProcessId()));
  const auto state = root / L"local state";
  const auto project = root / L"项目 文件夹";
  const auto after = root / L"released";
  require(fs::create_directory(root), "new temporary root");
  struct Cleanup {
    fs::path a, b, c, d;
    ~Cleanup() {
      std::error_code ec;
      for (const auto &p : {a, b, c, d})
        fs::remove(p, ec);
    }
  } cleanup{after, project, state, root};
  require(fs::create_directory(state) && fs::create_directory(project),
          "new subdirectories");
  SessionFolder choice;
  require(!choice.select(root.root_path(), state) &&
              !choice.select(root, state) && !choice.select(state, state) &&
              !choice.select(root / L"missing", state) &&
              !choice.select(project / L".." / L"local state", state) &&
              !choice.select(L"relative", state) && !choice,
          "refuse broad or stale path");
  wchar_t shortState[1024]{};
  auto count = GetShortPathNameW(state.c_str(), shortState, 1024);
  if (count && count < 1024)
    require(!choice.select(state, shortState) &&
                !choice.select(shortState, state),
            "state alias");
  require(!choice.select(project, root / L"invalid-state"), "missing state");
  require(choice.select(project, state) && choice &&
              fs::equivalent(choice.path(), project),
          "local project");
  std::error_code ec;
  fs::rename(project, after, ec);
  require(bool(ec), "folder not pinned");
  require(!choice.select(state, state) &&
              fs::equivalent(choice.path(), project),
          "no implicit replacement");
  choice = {};
  fs::rename(project, after);
  require(!choice && choice.path().empty() && !fs::exists(project), "released");
}
int main() try {
  using namespace zeph;
  folderTest();
  {
    ApprovalFixture f(Desktop);
    f.tick(132, true);
    f.tick(129, true);
    f.tick(213, true);
    f.update();
    require(f.box.rights() == Desktop && !f.enabled(132) && !f.enabled(129),
            "ceiling");
    f.approve();
    require(f.box.decision() == IDYES && f.box.rights() == Desktop,
            "view only");
    SendMessageW(f.h, WM_CLOSE, 0, 0);
    require(f.box.decision() == IDNO && !f.box.rights(), "withdraw");
  }
  {
    ApprovalFixture f;
    require(f.box.rights() == standard && !f.enabled(132) &&
                !f.box.openDocuments(),
            "default");
    f.tick(213, true);
    f.update();
    require(f.enabled(132) && !f.enabled(129) && !f.enabled(135), "receive");
    f.tick(132, true);
    f.tick(203, false);
    f.update();
    require(!f.box.openDocuments() && !f.enabled(132), "lost launch");
    f.tick(203, true);
    f.tick(212, true);
    f.tick(214, true);
    f.update();
    require(f.enabled(132) && !f.box.openDocuments() && f.enabled(129) &&
                !f.enabled(IDYES),
            "reselect");
    SetDlgItemTextW(f.h, 130, L"47172,47173");
    f.update();
    require(f.enabled(IDYES), "valid ports");
    f.approve();
    require(f.box.decision() == IDYES && !f.enabled(132) && !f.enabled(129) &&
                !f.enabled(130),
            "locked controls");
    f.tick(132, true);
    f.tick(129, true);
    f.tick(204, true);
    f.tick(135, true);
    require(!f.box.recycle() && !f.enabled(135), "post-approval recycle");
    SetDlgItemTextW(f.h, 130, L"47174");
    require(!f.box.openDocuments() && !f.box.writeback() &&
                f.box.rights() == (standard | fileRights | Forward) &&
                f.box.targets() == Targets{47172, 47173},
            "grant mutated after local decision");
    f.box.close();
    require(f.box.rights() == 0 && f.box.targets().empty(),
            "decision retained");
  }
  {
    ApprovalFixture f;
    f.tick(213, true);
    f.tick(212, true);
    f.update();
    f.tick(132, true);
    f.tick(129, true);
    f.approve();
    f.tick(213, false);
    f.tick(132, false);
    f.tick(129, false);
    require(f.box.openDocuments() && f.box.writeback() &&
                f.box.rights() == (standard | fileRights),
            "frozen choices");
  }
  {
    ApprovalFixture f;
    f.tick(212, true);
    f.tick(213, true);
    f.update();
    require(f.enabled(135) && !f.box.recycle(), "default no recycle");
    f.tick(135, true);
    f.tick(213, false);
    f.update();
    require(!f.enabled(135) && !f.box.recycle(),
            "recycle needs both directions");
    f.tick(213, true);
    f.update();
    require(!f.box.recycle(), "recycle must be reselected");
    f.tick(135, true);
    f.approve();
    f.tick(135, false);
    require(f.box.recycle() && !f.box.writeback(), "independent consent");
    SendMessageW(f.h, WM_CLOSE, 0, 0);
    require(!f.box.recycle(), "recycle withdrawn");
  }
  std::cout
      << "hidden dialog: ceiling, dependency, freeze, withdrawal passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << "\n";
  return 1;
}
