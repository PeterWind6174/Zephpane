#pragma once
#include "catalog.h"
#include "clipboard.h"
#include "mouse-input.h"
#include "policy.h"
#include "sharing-style.h"
#include "tcp.h"
#include "workspace.h"
#include <bcrypt.h>
#include <iostream>
#include <shellapi.h>
#include <stdexcept>
#include <string>
#include <utility>
#include <windows.h>
#include <wtsapi32.h>

inline bool traceLocalPriority() {
  wchar_t value[2]{};
  return GetEnvironmentVariableW(L"ZP_TRACE_TIMING", value, 2) == 1 &&
         value[0] == L'1';
}

// Called only before granting or returning control. Look at
// the current down bit of drag buttons and modifiers, never the "pressed
// since" bit, ordinary keys or text. No per-key data is saved or sent.
inline bool localControlHeld() {
  if (!interactiveDesktop())
    return true;
  for (int key : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2,
                  VK_SHIFT, VK_CONTROL, VK_MENU, VK_LWIN, VK_RWIN})
    if (GetAsyncKeyState(key) < 0) {
      if (traceLocalPriority())
        std::cout << "local-hold=extended tick_ms=" << GetTickCount64() << "\n";
      return true;
    }
  return false;
}

// Per-process origin tag. It distinguishes our own SendInput echo from
// local activity. A hardware device always takes priority, including on
// collisions. This tag never confers a remote permission.
inline ULONG remoteInputTag() {
  static const ULONG value = [] {
    ULONG tag{};
    if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&tag), sizeof(tag),
                        BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
      throw std::runtime_error("input origin unavailable");
    return tag | 1ul;
  }();
  return value;
}
using ElevatedInputHook = UINT (*)(UINT count, const INPUT *items, ULONG tag);
inline ElevatedInputHook &elevatedInputHook() {
  static ElevatedInputHook hook{};
  return hook;
}
inline UINT sendRemoteInput(UINT count, INPUT *items) {
  for (UINT n = 0; n < count; ++n) {
    if (items[n].type == INPUT_MOUSE)
      items[n].mi.dwExtraInfo = remoteInputTag();
    else
      items[n].ki.dwExtraInfo = remoteInputTag();
  }
  if (auto hook = elevatedInputHook()) {
    if (UINT sent = hook(count, items, remoteInputTag()))
      return sent;
  }
  return SendInput(count, items, sizeof(INPUT));
}

// Modeless so transport faults, expiry and Q are handled even while the
// other computer is waiting. No callback from a former session can approve.
class LocalApproval {
#ifdef ZP_APPROVAL_TEST
  friend struct ApprovalFixture;
#endif
  // Freeze the grant at the user's decision, including extra choices that
  // are deliberately never persisted with a trusted device.
  ConsentChannel::Decision chosen;
  ConsentChannel *channel{};
  uint64_t requestId{};
  HWND dialog{};
  int result{};
  ULONGLONG deadline{};
  static constexpr uint32_t supported =
      zeph::standard | zeph::Inspect | zeph::CaptureWindow | zeph::Automate |
      zeph::Background | zeph::Layout | zeph::fileRights |
      zeph::clipboardRights | zeph::Forward | zeph::Audio;
  static zeph::Targets readPorts(HWND h) {
    wchar_t ports[97]{};
    if (GetWindowTextLengthW(GetDlgItem(h, 130)) > 96 ||
        !GetDlgItemTextW(h, 130, ports, 97))
      return {};
    return zeph::allowedPorts(ports);
  }
  Language lang;
  uint32_t maximum = supported;
  static void refresh(HWND h) {
    auto self =
        reinterpret_cast<LocalApproval *>(GetWindowLongPtrW(h, DWLP_USER));
    unsigned selected = 0;
    for (unsigned i = 0; i < zeph::rightNames.size(); ++i)
      if (IsDlgButtonChecked(h, 200 + i) == BST_CHECKED)
        selected |= 1u << i;
    for (unsigned i = 0; i < zeph::rightNames.size(); ++i) {
      const auto bit = 1u << i;
      const bool available =
          self && zeph::granted((selected | bit) & self->maximum, bit);
      if (auto item = GetDlgItem(h, 200 + i)) {
        EnableWindow(item, available);
        if (!available)
          CheckDlgButton(h, 200 + i, BST_UNCHECKED);
      }
    }
    const bool documents =
        self && zeph::granted(selected & self->maximum,
                              zeph::Fusion | zeph::Launch | zeph::Input |
                                  zeph::FileReceive);
    EnableWindow(GetDlgItem(h, 132), documents);
    if (!documents)
      CheckDlgButton(h, 132, BST_UNCHECKED);
    bool canEdit =
        self && zeph::granted(selected & self->maximum, zeph::fileRights);
    for (int id : {129, 135}) {
      EnableWindow(GetDlgItem(h, id), canEdit);
      if (!canEdit)
        CheckDlgButton(h, id, BST_UNCHECKED);
    }
    const bool tcp = self && (selected & self->maximum & zeph::Forward);
    ShowWindow(GetDlgItem(h, 125), tcp ? SW_HIDE : SW_SHOWNA);
    for (int id : {130, 131})
      ShowWindow(GetDlgItem(h, id), tcp ? SW_SHOWNA : SW_HIDE);
    EnableWindow(GetDlgItem(h, IDYES),
                 (selected & (zeph::Desktop | zeph::Fusion)) &&
                     (!tcp || !readPorts(h).empty()));
  }
  static INT_PTR CALLBACK dispatch(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
      SetWindowLongPtrW(h, DWLP_USER, l);
      SendDlgItemMessageW(h, 130, EM_SETLIMITTEXT, 96, 0);
      for (int i = 0; i < 4; ++i)
        CheckDlgButton(h, 200 + i, BST_CHECKED);
      refresh(h);
      SetFocus(GetDlgItem(h, IDNO));
      return FALSE;
    }
    auto self =
        reinterpret_cast<LocalApproval *>(GetWindowLongPtrW(h, DWLP_USER));
    if (!self)
      return FALSE;
    if (self->result) {
      if (msg == WM_CLOSE ||
          (msg == WM_COMMAND && (LOWORD(w) == IDNO || LOWORD(w) == IDCANCEL))) {
        self->result = IDNO;
        return TRUE;
      }
      return FALSE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == 130 && HIWORD(w) == EN_CHANGE) {
      refresh(h);
      return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == 128 && HIWORD(w) == CBN_SELCHANGE) {
      auto n = SendDlgItemMessageW(h, 128, CB_GETCURSEL, 0, 0);
      // Presets never silently check a data, layout or trust option.
      const uint32_t preset[] = {zeph::Desktop, zeph::standard,
                                 zeph::standard | zeph::Inspect};
      if (n >= 0 && n < 3) {
        for (unsigned i = 0; i < zeph::rightNames.size(); ++i)
          if (GetDlgItem(h, 200 + i))
            CheckDlgButton(h, 200 + i,
                           (preset[n] & (1u << i)) ? BST_CHECKED
                                                   : BST_UNCHECKED);
        refresh(h);
      }
      return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) >= 200 && LOWORD(w) < 217) {
      SendDlgItemMessageW(h, 128, CB_SETCURSEL, 3, 0);
      refresh(h);
      return TRUE;
    }
    if (msg == WM_CLOSE ||
        (msg == WM_COMMAND && (LOWORD(w) == IDNO || LOWORD(w) == IDCANCEL))) {
      self->result = IDNO;
      return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDYES && HIWORD(w) == BN_CLICKED &&
        reinterpret_cast<HWND>(l) == GetDlgItem(h, IDYES)) {
      if (!IsWindowEnabled(GetDlgItem(h, IDYES)) ||
          ((self->rights() & zeph::Forward) && readPorts(h).empty()))
        return TRUE;
      const auto selected = self->rights();
      if (!(selected & (zeph::Desktop | zeph::Fusion)))
        return TRUE;
      self->chosen = {selected,          self->remember(),
                      self->writeback(), self->openDocuments(),
                      self->recycle(),   self->targets()};
      self->result = IDYES;
      for (int id = 200; id <= 216; ++id)
        EnableWindow(GetDlgItem(h, id), FALSE);
      for (int id : {IDYES, 126, 128, 129, 130, 132, 135})
        EnableWindow(GetDlgItem(h, id), FALSE);
      SetDlgItemTextW(h, 121,
                      self->lang(L"等待 Mac 确认…", L"等候 Mac 確認…",
                                 L"Waiting for Mac approval…"));
      return TRUE;
    }
    return FALSE;
  }

public:
  void show(const wchar_t *codes, Language tr = {}, bool offerTrust = false,
            uint32_t ceiling = zeph::knownRights,
            const std::filesystem::path &folder = {},
            ConsentChannel *workspace = nullptr, bool known = false) {
    maximum = zeph::sanitize(ceiling & (supported | (workspace && offerTrust &&
        folder.empty() ? uint32_t(zeph::AgentConnect) : 0u)));
    lang = tr;
    if (pending() || result)
      throw std::runtime_error("unexpected second pairing");
    if (workspace) {
      channel = workspace;
      const auto now = GetTickCount64();
      deadline = now + 90000;
      requestId = channel->begin(codes, maximum, offerTrust, folder.wstring(),
                                 now, known);
      if (!requestId)
        throw std::runtime_error("cannot begin consent");
      return;
    }
    dialog =
        CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
                           nullptr, dispatch, reinterpret_cast<LPARAM>(this));
    if (!dialog || !SetDlgItemTextW(dialog, 102, codes))
      throw std::runtime_error("cannot display pairing codes");
    setApprovalLanguage(dialog, tr);
    SetDlgItemTextW(dialog, 134, folder.empty() ? L"Exchange" : folder.c_str());
    if (!folder.empty()) {
      SetDlgItemTextW(dialog, 123,
                      tr(L"额外权限 · 文件操作作用于下方所选目录",
                         L"額外權限 · 檔案操作會套用至下方所選目錄",
                         L"Additional grants · Files in the selected folder"));
      SetDlgItemTextW(dialog, 212, tr(L"读取文件", L"讀取檔案", L"Read files"));
      SetDlgItemTextW(dialog, 213,
                      tr(L"新建文件", L"新增檔案", L"Create files"));
    }
    for (auto label :
         {tr(L"只看", L"僅檢視", L"View only"), tr(L"办公", L"辦公", L"Office"),
          tr(L"办公与查询", L"辦公與查詢", L"Office + query"),
          tr(L"自定义", L"自訂", L"Custom")})
      SendDlgItemMessageW(dialog, 128, CB_ADDSTRING, 0,
                          reinterpret_cast<LPARAM>(label));
    SendDlgItemMessageW(dialog, 128, CB_SETCURSEL, 1, 0);
    if (!offerTrust)
      ShowWindow(GetDlgItem(dialog, 126), SW_HIDE);
    deadline = GetTickCount64() + 90000;
    ShowWindow(dialog, SW_SHOW);
    SetFocus(GetDlgItem(dialog, IDNO));
  }
  bool dispatchKey(MSG &msg) const {
    return dialog && IsDialogMessageW(dialog, &msg);
  }
  bool pending() const { return dialog != nullptr || requestId; }
  bool expired() const { return GetTickCount64() >= deadline; }
  int decision() {
    if (channel && !result) {
      if (auto answer = channel->decision(requestId)) {
        chosen = std::move(*answer);
        result = chosen.scope ? IDYES : IDNO;
      }
    }
    return result;
  }
  void confirm(bool persistent, bool watch, bool returning = false,
               bool hd = false, bool documents = false) {
    if (channel)
      channel->confirm(requestId, persistent, watch, GetTickCount64(), returning,
                       hd, documents);
    if (!persistent)
      oneTime();
  }
  bool nearby(std::wstring pin, bool persist, bool watch) {
    return channel && channel->nearby(requestId, GetTickCount64(), std::move(pin), persist, watch);
  }
  bool requireLocal(uint32_t scope, bool watch, bool remember = false) {
    return channel && channel->requireLocal(requestId, GetTickCount64(), scope, watch, remember);
  }
  bool verifiedCode() {
    return channel && channel->allowNearby(requestId, GetTickCount64(), true);
  }
  bool personal() const { return result == IDYES && chosen.personal; }
  int days() const { return chosen.days; }
  uint32_t persist() const { return chosen.persist; }
  bool remember() const {
    if (result)
      return result == IDYES && chosen.remember;
    return dialog && IsWindowVisible(GetDlgItem(dialog, 126)) &&
           IsWindowEnabled(GetDlgItem(dialog, 126)) &&
           IsDlgButtonChecked(dialog, 126) == BST_CHECKED;
  }
  void oneTime() {
    chosen.remember = false;
    if (!dialog)
      return;
    CheckDlgButton(dialog, 126, BST_UNCHECKED);
    EnableWindow(GetDlgItem(dialog, 126), FALSE);
    SetDlgItemTextW(dialog, 126,
                    lang(L"Mac 选择仅本次连接", L"Mac 選擇僅本次連線",
                         L"Mac requested a one-time session"));
  }
  zeph::Targets targets() const {
    if (result)
      return result == IDYES ? chosen.ports : zeph::Targets{};
    return dialog && (rights() & zeph::Forward) ? readPorts(dialog)
                                                : zeph::Targets{};
  }
  bool openDocuments() const {
    if (result)
      return result == IDYES && chosen.documents;
    return dialog && IsDlgButtonChecked(dialog, 132) == BST_CHECKED &&
           zeph::granted(rights(), zeph::Fusion | zeph::Launch | zeph::Input |
                                       zeph::FileReceive);
  }
  bool recycle() const {
    if (result)
      return result == IDYES && chosen.recycle;
    return dialog && IsDlgButtonChecked(dialog, 135) == BST_CHECKED &&
           zeph::granted(rights(), zeph::fileRights);
  }
  bool writeback() const {
    if (result)
      return result == IDYES && chosen.writeback;
    return dialog && IsDlgButtonChecked(dialog, 129) == BST_CHECKED &&
           zeph::granted(rights(), zeph::fileRights);
  }
  uint32_t rights() const {
    if (result)
      return result == IDYES ? chosen.scope : 0;
    uint32_t value = 0;
    for (unsigned i = 0; i < zeph::rightNames.size(); ++i)
      if (IsDlgButtonChecked(dialog, 200 + i) == BST_CHECKED)
        value |= 1u << i;
    return zeph::sanitize(value & maximum);
  }
  void close() {
    if (channel)
      channel->close(requestId);
    channel = nullptr;
    requestId = 0;
    if (dialog)
      DestroyWindow(dialog);
    dialog = nullptr;
    chosen = {};
  }
  ~LocalApproval() { close(); }
};

// Kept on the host's message loop. Do not activate over the shared app.
class SharingPanel {
  Language tr;
  SharingStyle style;
  ShareAccess access{ShareAccess::Idle};
  HWND panel{}, pauseButton{};
  HWND list{}, restore{}, toggle{}, endData{}, exchangeFolder{};
  bool revokeRequested = false;
  std::wstring dataNotice;
  std::filesystem::path localFolder;
  bool expanded = true, restoreNow = false, privatePanel = false;
  int rowHeight{}, panelWidth{};
  std::wstring moved;
  void arrange() {
    bool active = !moved.empty();
    SetWindowTextW(
        toggle, expanded
                    ? tr(L"虚拟屏应用  ▴", L"虛擬螢幕程式  ▴", L"HD apps  ▴")
                    : tr(L"虚拟屏应用  ▾", L"虛擬螢幕程式  ▾", L"HD apps  ▾"));
    std::wstring label = tr(L"  已移到虚拟屏  ", L"  已移至虛擬螢幕  ",
                            L"  On virtual display  ") +
                         moved;
    SetWindowTextW(list, label.c_str());
    ShowWindow(list, active && expanded ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(restore, active ? SW_SHOWNOACTIVATE : SW_HIDE);
    ShowWindow(toggle, active ? SW_SHOWNOACTIVATE : SW_HIDE);
    auto rows = active ? (expanded ? 4 : 2) : 1;
    if (!dataNotice.empty()) {
      int left = localFolder.empty() ? 0 : panelWidth * 2 / 5;
      SetWindowPos(exchangeFolder, nullptr, 0, rows * rowHeight, left,
                   rowHeight, SWP_NOZORDER | SWP_NOACTIVATE);
      SetWindowPos(endData, nullptr, left, rows * rowHeight, panelWidth - left,
                   rowHeight, SWP_NOZORDER | SWP_NOACTIVATE);
      SetWindowTextW(endData, dataNotice.c_str());
      ++rows;
    }
    ShowWindow(exchangeFolder, !dataNotice.empty() && !localFolder.empty()
                                   ? SW_SHOWNOACTIVATE
                                   : SW_HIDE);
    ShowWindow(endData, !dataNotice.empty() ? SW_SHOWNOACTIVATE : SW_HIDE);
    SetWindowPos(panel, nullptr, 0, 0, panelWidth, rowHeight * rows,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    style.corners(panel, panelWidth, rowHeight * rows);
    privatePanel =
        active && SetWindowDisplayAffinity(panel, WDA_EXCLUDEFROMCAPTURE);
    if (!active)
      SetWindowDisplayAffinity(panel, WDA_NONE);
  }
  zeph::ControlGate &gate;
  bool receiveActivity = false;
  bool stopped = false;
  bool sessionEnded = false, lockBoundary = false, desktopAway = false;
  const char *lastOrigin = "none";
  bool traceMotion = false, sampled = false, reportedStationary = false;
  POINT priorCursor{};
  // Keep the position from the previous mouse event. Sampling continuously
  // could accidentally consume movement before its WM_INPUT is dispatched.
  bool stationary(const RAWMOUSE &mouse, bool device) {
    const POINT before = priorCursor;
    const bool hadSample = sampled;
    sampled = !desktopAway && GetCursorPos(&priorCursor) != FALSE;
    if (device || mouse.usButtonFlags || !(mouse.usFlags & MOUSE_MOVE_ABSOLUTE))
      return false;
    const bool known = sampled && hadSample;
    const bool same = known && before.x == priorCursor.x && before.y == priorCursor.y;
    const bool still = same && zeph::stationaryReport(
        mouse, device, before, priorCursor,
        zeph::pointerBounds((mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0));
    if (traceMotion && !desktopAway && (!still || !reportedStationary) &&
        !gate.paused()) {
      std::cout << "absolute-motion cursor="
                << (!known ? "unknown" : same ? "same" : "moved")
                << " disposition=" << (still ? "stationary" : "local") << "\n";
      reportedStationary |= still;
    }
    return still;
  }
  void activity(HRAWINPUT input) {
    if (!receiveActivity)
      return;
    RAWINPUTHEADER header{};
    UINT size = sizeof(header);
    if (GetRawInputData(input, RID_HEADER, &header, &size, sizeof(header)) !=
        sizeof(header))
      return;
    // Only examine the origin tag for synthetic keyboards. Do not inspect
    // key codes, characters, or messages. A missing tag is local by default.
    if (header.dwType == RIM_TYPEKEYBOARD) {
      if (!header.hDevice) {
        RAWINPUT raw{};
        size = sizeof(raw);
        bool own = GetRawInputData(input, RID_INPUT, &raw, &size,
                                   sizeof(header)) != UINT(-1) &&
                   raw.data.keyboard.ExtraInformation == remoteInputTag();
        SecureZeroMemory(&raw, sizeof(raw));
        if (own)
          return;
      }
      if (gate.activity(GetTickCount64(), true))
        lastOrigin = header.hDevice ? "keyboard" : "unknown-keyboard";
    } else if (header.dwType == RIM_TYPEMOUSE) {
      RAWINPUT data{};
      size = sizeof(data);
      if (GetRawInputData(input, RID_INPUT, &data, &size, sizeof(header)) ==
          UINT(-1))
        return;
      const auto &mouse = data.data.mouse;
      if (!header.hDevice && mouse.ulExtraInformation == remoteInputTag()) {
        sampled = !desktopAway && GetCursorPos(&priorCursor) != FALSE;
        return;
      }
      if (stationary(mouse, header.hDevice != nullptr))
        return;
      const bool explicitInput = mouse.usButtonFlags != 0;
      const unsigned amount =
          (mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
              ? 8u
              : unsigned(
                    std::min<int64_t>(64, std::abs(int64_t(mouse.lLastX)) +
                                              std::abs(int64_t(mouse.lLastY))));
      if (gate.activity(GetTickCount64(), explicitInput, amount)) {
        if (header.hDevice)
          lastOrigin = "pointer";
        else if (explicitInput)
          lastOrigin = "unknown-pointer-button-or-wheel";
        else
          lastOrigin = (mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
                           ? "unknown-pointer-absolute"
                           : "unknown-pointer-relative";
      }
    }
  }
  static LRESULT CALLBACK dispatch(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto self =
        reinterpret_cast<SharingPanel *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (self && msg == WM_DRAWITEM && l &&
        self->style.draw(*reinterpret_cast<const DRAWITEMSTRUCT *>(l)))
      return TRUE;
    if (self && msg == WM_CTLCOLORSTATIC)
      if (auto fill = self->style.background(reinterpret_cast<HDC>(w)))
        return reinterpret_cast<LRESULT>(fill);
    if (msg == WM_MOUSEACTIVATE)
      return MA_NOACTIVATE;
    if (self && msg == WM_DISPLAYCHANGE)
      self->sampled = false;
    if (self && msg == WM_WTSSESSION_CHANGE) {
      // A lock followed by an unlock between polls ends continuity unless the
      // personal owner session is actively bridged through the SYSTEM helper.
      if (w == WTS_SESSION_LOCK || w == WTS_SESSION_UNLOCK)
        self->lockBoundary = true;
      else
        self->sessionEnded = true;
      return 0;
    }
    if (self && msg == WM_INPUT)
      self->activity(reinterpret_cast<HRAWINPUT>(l));
    if (self && msg == WM_COMMAND && HIWORD(w) == BN_CLICKED &&
        !self->moved.empty()) {
      if (LOWORD(w) == 3 && HWND(l) == self->restore) {
        self->restoreNow = true;
        return 0;
      }
      if (LOWORD(w) == 4 && HWND(l) == self->toggle) {
        self->expanded = !self->expanded;
        self->arrange();
        return 0;
      }
    }
    if (self && msg == WM_COMMAND && HIWORD(w) == BN_CLICKED &&
        !self->dataNotice.empty()) {
      if (LOWORD(w) == 5 && HWND(l) == self->endData) {
        self->revokeRequested = true;
        return 0;
      }
      if (LOWORD(w) == 6 && HWND(l) == self->exchangeFolder &&
          !self->localFolder.empty()) {
        const auto flags = GetFileAttributesW(self->localFolder.c_str());
        if (flags != INVALID_FILE_ATTRIBUTES &&
            (flags & FILE_ATTRIBUTE_DIRECTORY) &&
            !(flags & FILE_ATTRIBUTE_REPARSE_POINT))
          ShellExecuteW(h, L"open", self->localFolder.c_str(), nullptr, nullptr,
                        SW_SHOWNORMAL);
        return 0;
      }
    }
    if (self && self->access == ShareAccess::Control && msg == WM_COMMAND &&
        LOWORD(w) == 2 && HIWORD(w) == BN_CLICKED && HWND(l) == self->pauseButton) {
      self->gate.pause(!self->gate.explicitPause(), GetTickCount64());
      return 0;
    }
    if (self && (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == 1 &&
                                     HIWORD(w) == BN_CLICKED))) {
      self->stopped = true;
      return 0;
    }
    return DefWindowProcW(h, msg, w, l);
  }

public:
  explicit SharingPanel(zeph::ControlGate &g, Language language = {})
      : tr(language), gate(g) {}
  // A receive batch or a slow foreground activation can outlast a local
  // hardware event. Sample origin tags before injecting the next action.
  bool pollActivity() {
    if (!panel || !receiveActivity)
      return true;
    MSG event{};
    for (int i = 0; i < 64; ++i) {
      if (!PeekMessageW(&event, panel, WM_INPUT, WM_INPUT, PM_REMOVE))
        return true;
      if (event.message == WM_QUIT) {
        PostQuitMessage(int(event.wParam));
        stopped = true;
        return false;
      }
      DispatchMessageW(&event);
    }
    return !PeekMessageW(&event, panel, WM_INPUT, WM_INPUT, PM_NOREMOVE);
  }
  const char *activitySource() const { return lastOrigin; }
  bool takeRestore() {
    bool old = restoreNow;
    restoreNow = false;
    return old;
  }
  bool takeRevoke() { return std::exchange(revokeRequested, false); }
  void data(const std::filesystem::path &folder, const std::wstring &notice,
            bool shared, ShareAccess next) {
    if (access != next) {
      access = next;
      EnableWindow(pauseButton, access == ShareAccess::Control);
      update();
    }
    if (localFolder == folder && dataNotice == notice)
      return;
    localFolder = folder;
    SetWindowTextW(exchangeFolder,
                   shared ? tr(L"共享目录", L"共享目錄", L"Shared folder")
                          : tr(L"交换目录", L"交換目錄", L"Exchange"));
    dataNotice = notice;
    arrange();
  }
  HWND clipboardOwner() const { return panel; }
  bool sameSession(bool allowLockUnlock = false) const {
    return !sessionEnded && (allowLockUnlock || !lockBoundary);
  }
  void clearLockBoundary() { lockBoundary = false; }
  void waitForDesktop(bool value) {
    desktopAway = value;
    sampled = false;
    EnableWindow(pauseButton, !value && access == ShareAccess::Control);
    update();
  }
  bool excluded() const { return privatePanel; }
  void status(const std::wstring &value) {
    if (value == moved)
      return;
    moved = value;
    arrange();
    std::cout << "layout=panel active=" << !value.empty()
              << " excluded=" << privatePanel << "\n";
  }
  void update() {
    SetWindowTextW(
        pauseButton,
        desktopAway ? tr(L"画面与输入已暂停", L"畫面與輸入已暫停", L"Screen and input paused")
        : access == ShareAccess::View
            ? tr(L"仅观看 · 共享中", L"僅檢視 · 分享中", L"View only · Live")
        : access != ShareAccess::Control
            ? tr(L"自定义 · 键鼠关闭", L"自訂 · 鍵鼠關閉", L"Custom · No input")
        : gate.explicitPause()
            ? tr(L"已暂停 · 交还操作", L"已暫停 · 交還操作", L"Resume control")
        : gate.waitingForLink()
            ? tr(L"网络延迟 · 保持暂停", L"網路延遲 · 保持暫停",
                 L"Link slow · Pause")
            : (gate.paused()
                   ? tr(L"本机优先 · 保持暂停", L"本機優先 · 保持暫停",
                        L"Keep paused")
                   : tr(L"暂停远程操作", L"暫停遠端操作", L"Pause control")));
  }
  void show(std::wstring_view theme, ShareAccess scope) {
    remoteInputTag();
    traceMotion = traceLocalPriority();
    access = scope;
    style.configure(theme);
    WNDCLASSW cls{};
    cls.lpfnWndProc = dispatch;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"ZephpaneSharing";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      throw std::runtime_error("cannot register stop control");
    RECT area{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0))
      throw std::runtime_error("no work area for stop control");
    int width = style.pixels(352);
    int height = style.pixels(44);
    panel = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            cls.lpszClassName, L"Zephpane", WS_POPUP,
                            area.left + (area.right - area.left - width) / 2,
                            area.top + style.pixels(10), width,
                            height, nullptr, nullptr, cls.hInstance, nullptr);
    if (!panel)
      throw std::runtime_error("cannot create stop control");
    SetWindowLongPtrW(panel, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    pauseButton = CreateWindowExW(
        0, L"BUTTON", tr(L"暂停远程操作", L"暫停遠端操作", L"Pause control"),
        WS_CHILD | WS_VISIBLE | style.button(), 0, 0, width / 2, height, panel,
        reinterpret_cast<HMENU>(2), cls.hInstance, nullptr);
    HWND button = CreateWindowExW(
        0, L"BUTTON",
        tr(L"Zephpane · 结束共享", L"Zephpane · 結束共享", L"Stop sharing"),
        WS_CHILD | WS_VISIBLE | style.button(), width / 2, 0, width - width / 2,
        height, panel, reinterpret_cast<HMENU>(1), cls.hInstance, nullptr);
    if (!button || !pauseButton)
      throw std::runtime_error("cannot create stop button");
    rowHeight = height;
    panelWidth = width;
    toggle = CreateWindowExW(
        0, L"BUTTON", L"", WS_CHILD | style.button(), 0, height, width / 2,
        height, panel, reinterpret_cast<HMENU>(4), cls.hInstance, nullptr);
    restore = CreateWindowExW(
        0, L"BUTTON", tr(L"全部放回原屏", L"全部還原", L"Restore all"),
        WS_CHILD | style.button(), width / 2, height, width - width / 2, height,
        panel, reinterpret_cast<HMENU>(3), cls.hInstance, nullptr);
    list = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | SS_LEFT | SS_NOPREFIX,
                           0, 2 * height, width, 2 * height, panel, nullptr,
                           cls.hInstance, nullptr);
    endData = CreateWindowExW(
        0, L"BUTTON", L"", WS_CHILD | style.button(), 0, height, width, height,
        panel, reinterpret_cast<HMENU>(5), cls.hInstance, nullptr);
    exchangeFolder = CreateWindowExW(
        0, L"BUTTON", tr(L"交换目录", L"交換目錄", L"Exchange"),
        WS_CHILD | style.button(), 0, height, width / 2, height, panel,
        reinterpret_cast<HMENU>(6), cls.hInstance, nullptr);
    if (!list || !toggle || !restore || !endData || !exchangeFolder)
      throw std::runtime_error("cannot create layout control");
    for (auto item : {list, toggle, restore, endData, exchangeFolder, button,
                      pauseButton})
      SendMessageW(item, WM_SETFONT, WPARAM(style.font()), FALSE);
    EnableWindow(pauseButton, access == ShareAccess::Control);
    update();
    style.corners(panel, width, height);
    RAWINPUTDEVICE devices[] = {{1, 2, RIDEV_INPUTSINK, panel},
                                {1, 6, RIDEV_INPUTSINK, panel}};
    receiveActivity =
        RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE));
    if (!receiveActivity)
      throw std::runtime_error("local input priority unavailable");
    sampled = GetCursorPos(&priorCursor) != FALSE;
    ShowWindow(panel, SW_SHOWNOACTIVATE);
  }
  bool requested() const { return stopped || (panel && !IsWindow(panel)); }
  bool owns(HWND h) const {
    // The desktop stream can also cover the local workspace and any of
    // its dialogs. Never forward a remote click into the host itself.
    DWORD pid{};
    return h && ((panel && h == panel) ||
                 (GetWindowThreadProcessId(h, &pid) && pid == GetCurrentProcessId()));
  }
  ~SharingPanel() {
    if (receiveActivity) {
      RAWINPUTDEVICE devices[] = {{1, 2, RIDEV_REMOVE, nullptr},
                                  {1, 6, RIDEV_REMOVE, nullptr}};
      RegisterRawInputDevices(devices, 2, sizeof(RAWINPUTDEVICE));
    }
    if (panel)
      DestroyWindow(panel);
  }
};
