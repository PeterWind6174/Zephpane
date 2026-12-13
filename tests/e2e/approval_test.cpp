// A hidden dialog belonging to this test executable only. There is no peer,
// session, host process, network, application launch or real directory grant.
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
int main() try {
  using namespace zeph;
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
    require(f.enabled(132) && !f.enabled(129), "receive");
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
  std::cout
      << "hidden dialog: ceiling, dependency, freeze, withdrawal passed\n";
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << "\n";
  return 1;
}
