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
#include <map>
#include <optional>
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
               bool hd = false, bool documents = false, uint32_t onceLimit = 0) {
    if (channel)
      channel->confirm(requestId, persistent, watch, GetTickCount64(), returning,
                       hd, documents, onceLimit);
    if (onceLimit && !channel) {
      maximum = zeph::sanitize(maximum & onceLimit);
      if (result == IDYES && (chosen.scope & ~maximum))
        result = IDNO;
      if (!result && dialog)
        refresh(dialog);
    }
    if (!persistent || onceLimit)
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
  HWND title{}, stopButton{}, fold{}, permissions{}, grantsLabel{}, hint{}, noData{}, tips{};
  bool placedByUser = false;
  std::wstring pauseHint;
  bool revokeRequested = false;
  std::wstring dataNotice, device;
  std::filesystem::path localFolder;
  bool expanded = true, privatePanel = false, details = false;
  int rowHeight{}, panelWidth{}, headHeight{};
  bool displayChanged{};
  SIZE lastShape{};
  std::map<std::wstring, std::wstring> moved;
  std::optional<std::wstring> restoreNow;
  uint32_t currentGrants{};
  POINT offset{};

  void showPermissions(uint32_t value) {
    currentGrants = value;
    std::wstring names;
    auto grant = [&](uint32_t mask, const wchar_t *name) {
      if (value & mask) {
        if (!names.empty())
          names += L"  ·  ";
        names += name;
      }
    };
    grant(zeph::Desktop, tr(L"整屏", L"整個桌面", L"Desktop"));
    grant(zeph::Fusion, tr(L"融合", L"融合", L"Fusion"));
    grant(zeph::Input, tr(L"键鼠", L"鍵鼠", L"Input"));
    grant(zeph::Launch, tr(L"启动应用", L"啟動應用程式", L"Launch"));
    grant(zeph::Layout, tr(L"窗口布局", L"視窗配置", L"Layout"));
    grant(zeph::Inspect, tr(L"查询控件", L"查詢控制項", L"Inspect"));
    grant(zeph::CaptureWindow, tr(L"窗口截图", L"視窗截圖", L"Screenshots"));
    grant(zeph::Automate, tr(L"Agent 操作", L"Agent 操作", L"Automation"));
    grant(zeph::Background, tr(L"后台", L"背景", L"Background"));
    grant(zeph::AgentConnect, tr(L"Agent 连接", L"Agent 連線", L"Agent link"));
    grant(zeph::Audio, tr(L"声音", L"音訊", L"Audio"));
    grant(zeph::ClipText, tr(L"剪贴板文字", L"剪貼簿文字", L"Text clipboard"));
    grant(zeph::ClipImage, tr(L"剪贴板图片", L"剪貼簿圖片", L"Image clipboard"));
    grant(zeph::ClipFile, tr(L"剪贴板文件", L"剪貼簿檔案", L"File clipboard"));
    grant(zeph::FileSend, tr(L"发送文件", L"傳送檔案", L"Send files"));
    grant(zeph::FileReceive, tr(L"接收文件", L"接收檔案", L"Receive files"));
    grant(zeph::Forward, tr(L"端口转发", L"連接埠轉送", L"Forwarding"));
    SetWindowTextW(grantsLabel, names.c_str());
  }
  void place(POINT at, int height) {
    const auto monitor = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{sizeof(info)};
    if (GetMonitorInfoW(monitor, &info)) {
      const RECT &r = info.rcWork;
      at.x = std::clamp(at.x, r.left, std::max(r.left, r.right - panelWidth));
      at.y = std::clamp(at.y, r.top, std::max(r.top, r.bottom - height));
    }
    SetWindowPos(panel, nullptr, at.x, at.y, panelWidth, height,
                 SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
  }
  void arrange(const RECT *suggested = nullptr) {
    if (!panel)
      return;
    const bool displayUpdate = std::exchange(displayChanged, false);
    const bool control = access == ShareAccess::Control;
    const auto header = style.header(expanded, control);
    panelWidth = header.width;
    headHeight = header.height;
    rowHeight = style.pixels(40);
    const int pad = style.pixels(8), w = panelWidth - 2 * pad;
    struct ChildSlot {
      HWND hwnd;
      bool visible;
      int x, y, width, height;
    };
    ChildSlot slots[16]{};
    int slotCount = 0;
    auto push = [&](HWND child, bool visible, int x, int cy, int width, int h) {
      if (slotCount < 16)
        slots[slotCount++] = {child, visible, x, cy, width, h};
    };
    int y = pad;
    const int head = headHeight - pad * 2;
    push(title, true, 0, y, header.title, head);
    push(pauseButton, control, header.pause, y, header.action, head);
    push(stopButton, true, header.stop, y, header.action, head);
    push(fold, true, header.fold, y, header.chevron, head);
    y = headHeight;
    SetWindowTextW(fold, expanded ? tr(L"收起", L"收起", L"Less")
                                  : tr(L"展开", L"展開", L"More"));
    const bool notice = expanded && !pauseHint.empty();
    const int noticeHeight = notice ? style.textHeight(hint, w - 2 * pad) : 0;
    push(hint, notice, pad * 2, y, w - 2 * pad, noticeHeight);
    if (notice)
      y += noticeHeight;
    const bool active = !moved.empty();
    const bool apps = active && expanded;
    const int listHeight = int(std::min<size_t>(moved.size(), 4)) *
        int(std::max<LRESULT>(1, SendMessageW(list, LB_GETITEMHEIGHT, 0, 0))) + style.pixels(6);
    push(list, apps, pad * 2, y, w - 2 * pad, listHeight);
    if (apps)
      y += listHeight + style.pixels(4);
    push(toggle, apps, pad, y, w / 2, rowHeight);
    push(restore, apps, pad + w / 2, y, w - w / 2, rowHeight);
    if (apps)
      y += rowHeight;
    push(permissions, expanded, pad, y, w * 2 / 5, rowHeight);
    push(endData, expanded && !dataNotice.empty(), pad + w * 2 / 5, y, w - w * 2 / 5, rowHeight);
    push(noData, expanded && dataNotice.empty(), pad + w * 2 / 5, y, w - w * 2 / 5, rowHeight);
    if (expanded)
      y += rowHeight;
    const bool folder = expanded && !dataNotice.empty() && !localFolder.empty();
    push(exchangeFolder, folder, pad, y, w, rowHeight);
    if (folder)
      y += rowHeight;
    const bool info = expanded && details;
    const auto grantHeight = info ? style.textHeight(grantsLabel, w - pad * 2) : 0;
    if (info)
      y += pad;
    push(grantsLabel, info, pad * 2, y, w - pad * 2, grantHeight);
    y += grantHeight;
    const int height = y + (expanded ? pad : 0);
    RECT rect{};
    if (suggested)
      rect = *suggested;
    else
      GetWindowRect(panel, &rect);
    RECT work{};
    if (!placedByUser && SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0)) {
      // Keep the local HD notice prominent on the physical display. Ordinary
      // sessions use the compact lower corner until someone drags the panel.
      rect.left = active ? work.left + (work.right - work.left - panelWidth) / 2
                         : work.right - panelWidth - style.pixels(22);
      // Local pointer movement itself can show the handoff hint. Keep
      // Pause and Stop under the pointer while the hint appears or goes away.
      const int space = expanded && control ? std::max(style.pixels(46), noticeHeight) : 0;
      rect.top = active ? work.top + style.pixels(10)
                        : work.bottom - (height - noticeHeight + space) - style.pixels(22);
    }
    // Resize the parent window and its rounded region *before* repositioning
    // child controls so newly lowered buttons are never clipped to the old height.
    place({rect.left, rect.top}, height);
    if (displayUpdate || suggested || lastShape.cx != panelWidth || lastShape.cy != height) {
      style.corners(panel, panelWidth, height, FALSE);
      lastShape = {panelWidth, height};
    }
    for (int i = 0; i < slotCount; ++i) {
      const auto &s = slots[i];
      if (s.visible)
        SetWindowPos(s.hwnd, nullptr, s.x, s.y, s.width, s.height,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS |
                         SWP_NOREDRAW | SWP_SHOWWINDOW);
      else
        ShowWindow(s.hwnd, SW_HIDE);
    }
    // A title, permission or application-list change leaves the capture
    // setting intact. Reassert it when the display configuration changes.
    if (displayUpdate || privatePanel != active) {
      if (SetWindowDisplayAffinity(panel, active ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE))
        privatePanel = active;
      else if (active)
        privatePanel = false;
    }
    RedrawWindow(panel, nullptr, nullptr,
                 RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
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
        self->style.draw(*reinterpret_cast<const DRAWITEMSTRUCT *>(l),
            self->desktopAway || self->gate.paused(), self->gate.explicitPause(), self->expanded))
      return TRUE;
    if (self && msg == WM_NOTIFY && self->tips && l) {
      auto info = reinterpret_cast<NMTTDISPINFOW *>(l);
      if (info->hdr.hwndFrom == self->tips && info->hdr.code == TTN_GETDISPINFOW) {
        HWND child = reinterpret_cast<HWND>(info->hdr.idFrom);
        if (child == self->pauseButton || child == self->fold || child == self->stopButton)
          GetWindowTextW(child, info->szText, int(std::size(info->szText)));
        return 0;
      }
    }
    if (self && msg == WM_DPICHANGED && self->list && l) {
      self->style.setDpi(HIWORD(w));
      for (HWND child = GetWindow(h, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
        SendMessageW(child, WM_SETFONT, WPARAM(self->style.font()), TRUE);
      self->arrange(reinterpret_cast<const RECT *>(l));
      return 0;
    }
    if (self && msg == WM_ERASEBKGND) {
      RECT client{};
      GetClientRect(h, &client);
      auto dc = reinterpret_cast<HDC>(w);
      auto brush = self->style.background(dc);
      FillRect(dc, &client, brush ? brush : GetSysColorBrush(COLOR_WINDOW));
      return TRUE;
    }
    if (self && (msg == WM_CTLCOLORSTATIC || msg == WM_CTLCOLORLISTBOX))
      if (auto fill = self->style.background(reinterpret_cast<HDC>(w)))
        return reinterpret_cast<LRESULT>(fill);
    if (msg == WM_MOUSEACTIVATE)
      return MA_NOACTIVATE;
    // Drag only the local heading. Avoid a modal system move loop on
    // the worker thread so transport and the stop control stay live.
    if (self && msg == WM_LBUTTONDOWN && short(HIWORD(l)) < self->headHeight) {
      self->offset = {short(LOWORD(l)), short(HIWORD(l))};
      SetCapture(h);
      return 0;
    }
    if (self && GetCapture() == h && (msg == WM_LBUTTONUP || msg == WM_MOUSEMOVE)) {
      POINT pt{};
      RECT r{};
      if (msg == WM_MOUSEMOVE && (w & MK_LBUTTON) && GetCursorPos(&pt) && GetWindowRect(h, &r)) {
        self->placedByUser = true;
        self->place({pt.x - self->offset.x, pt.y - self->offset.y}, r.bottom - r.top);
      } else
        ReleaseCapture();
      return 0;
    }
    if (self && msg == WM_DISPLAYCHANGE) {
      self->sampled = false;
      // This is a synchronous broadcast. Never wait on the compositor or
      // rearrange child controls inside the monitor change itself.
      self->displayChanged = true;
      return 0;
    }
    if (self && msg == WM_COMMAND && HIWORD(w) == BN_CLICKED) {
      if (LOWORD(w) == 7 && HWND(l) == self->fold) {
        self->expanded = !self->expanded;
        self->arrange();
        return 0;
      }
      if (LOWORD(w) == 8 && HWND(l) == self->permissions) {
        self->details = !self->details;
        self->arrange();
        return 0;
      }
    }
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
        self->restoreNow = std::wstring{};
        return 0;
      }
      if (LOWORD(w) == 4 && HWND(l) == self->toggle) {
        const auto index = SendMessageW(self->list, LB_GETCURSEL, 0, 0);
        if (index >= 0 && size_t(index) < self->moved.size())
          self->restoreNow = std::next(self->moved.begin(), index)->first;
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
  std::optional<std::wstring> takeRestore() {
    return std::exchange(restoreNow, std::nullopt);
  }
  bool takeRevoke() { return std::exchange(revokeRequested, false); }
  void data(const std::filesystem::path &folder, const std::wstring &notice,
            bool shared, ShareAccess next, uint32_t grants) {
    const bool grantsChanged = currentGrants != grants;
    const bool accessChanged = access != next;
    if (grantsChanged)
      showPermissions(grants);
    if (accessChanged) {
      access = next;
      EnableWindow(pauseButton, !desktopAway && access == ShareAccess::Control);
      update();
    }
    if (!accessChanged && !(details && grantsChanged) &&
        localFolder == folder && dataNotice == notice)
      return;
    localFolder = folder;
    SetWindowTextW(exchangeFolder,
                   shared ? tr(L"共享目录", L"共享目錄", L"Shared folder")
                          : tr(L"交换目录", L"交換目錄", L"Exchange"));
    dataNotice = notice;
    SetWindowTextW(endData, dataNotice.c_str());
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
  void refreshDisplay() {
    if (displayChanged)
      arrange();
  }
  void status(std::map<std::wstring, std::wstring> value) {
    if (value == moved || !panel)
      return;
    std::wstring selected;
    const auto index = SendMessageW(list, LB_GETCURSEL, 0, 0);
    if (index >= 0 && size_t(index) < moved.size())
      selected = std::next(moved.begin(), index)->first;
    moved = std::move(value);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int selection = 0;
    bool valid = true;
    for (const auto &[key, name] : moved) {
      auto label = std::wstring(tr(L"虚拟屏  ·  ", L"虛擬螢幕  ·  ", L"HD  ·  ")) + name;
      auto added = SendMessageW(list, LB_ADDSTRING, 0, LPARAM(label.c_str()));
      if (added < 0) {
        valid = false;
        break;
      }
      if (key == selected)
        selection = int(added);
    }
    EnableWindow(toggle, valid);
    SendMessageW(list, LB_SETCURSEL, selection, 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    arrange();
    InvalidateRect(list, nullptr, TRUE);
    std::cout << "layout=panel active=" << !moved.empty()
              << " excluded=" << privatePanel << "\n";
  }
  void setPeerName(const std::wstring &name) {
    if (name.empty() || !panel)
      return;
    if (device != name) {
      device = name;
      update();
    }
  }
  void update() {
    const bool control = access == ShareAccess::Control;
    const auto status = desktopAway ? tr(L"共享已暂停", L"分享已暫停", L"Suspended")
        : access == ShareAccess::View ? tr(L"仅观看", L"僅檢視", L"View only")
        : !control ? tr(L"键鼠关闭", L"鍵鼠關閉", L"No input")
        : gate.explicitPause() ? tr(L"操作已暂停", L"操作已暫停", L"Paused")
        : gate.waitingForLink() ? tr(L"网络延迟", L"網路延遲", L"Link slow")
        : gate.paused() ? tr(L"本机优先", L"本機優先", L"Local input")
                        : tr(L"正在共享", L"正在分享", L"Sharing");
    SetWindowTextW(title, (device + L"\n" + status).c_str());
    InvalidateRect(title, nullptr, FALSE);
    SetWindowTextW(pauseButton,
        gate.explicitPause() ? tr(L"恢复操作", L"恢復操作", L"Resume")
                             : tr(L"暂停操作", L"暫停操作", L"Pause"));
    std::wstring message;
    if (control && !desktopAway && !gate.explicitPause() && gate.paused())
      message = gate.waitingForLink()
          ? tr(L"网络尚未恢复，已暂停远程输入。", L"網路尚未恢復，已暫停遠端輸入。",
               L"Remote input is paused until the network recovers.")
          : tr(L"本机键鼠优先。停止操作后可交还控制。", L"本機鍵鼠優先。停止操作後可交還控制。",
               L"Local input takes priority. Stop typing or moving the mouse to hand back control.");
    if (pauseHint != message) {
      pauseHint = std::move(message);
      SetWindowTextW(hint, pauseHint.c_str());
      arrange();
    }
  }
  void show(std::wstring_view theme, uint32_t grants, const std::string &key) {
    const auto scope = shareAccess(grants);
    device = L"Zephpane";
    if (key.size() >= 4 && key.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")
                               == std::string::npos)
      device = L"Mac · " + std::wstring(key.end() - 4, key.end());
    remoteInputTag();
    traceMotion = traceLocalPriority();
    access = scope;
    style.configure(theme);
    WNDCLASSW cls{};
    cls.style = CS_HREDRAW | CS_VREDRAW;
    cls.lpfnWndProc = dispatch;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"ZephpaneSharing";
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
      throw std::runtime_error("cannot register stop control");
    RECT area{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0))
      throw std::runtime_error("no work area for stop control");
    auto header = style.header(expanded, access == ShareAccess::Control);
    panelWidth = header.width;
    headHeight = header.height;
    panel = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            cls.lpszClassName, L"Zephpane", WS_POPUP | WS_CLIPCHILDREN,
                            area.left + (area.right - area.left - panelWidth) / 2,
                            area.top + style.pixels(10), panelWidth, headHeight,
                            nullptr, nullptr, cls.hInstance, nullptr);
    if (!panel)
      throw std::runtime_error("cannot create stop control");
    if (const UINT winDpi = GetDpiForWindow(panel); winDpi > 0)
      style.setDpi(int(winDpi));
    SetWindowLongPtrW(panel, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    auto child = [&](LPCWSTR kind, LPCWSTR caption, int id, DWORD flags) {
      HWND h = CreateWindowExW(0, kind, caption, WS_CHILD | flags, 0, 0, 0, 0, panel,
                               reinterpret_cast<HMENU>(INT_PTR(id)), cls.hInstance, nullptr);
      if (!h)
        throw std::runtime_error("cannot create sharing control");
      SendMessageW(h, WM_SETFONT, WPARAM(style.font()), FALSE);
      return h;
    };
    auto button = [&](int id, LPCWSTR name) {
      auto control = child(L"BUTTON", name, id, style.button());
      style.track(control);
      return control;
    };
    title = child(L"STATIC", L"", 10, SS_OWNERDRAW | SS_NOPREFIX);
    pauseButton = button(2, L"");
    stopButton = button(1, tr(L"结束共享", L"結束分享", L"Stop"));
    fold = button(7, L"");
    permissions = button(8, tr(L"本次权限", L"本次權限", L"Permissions"));
    grantsLabel = child(L"STATIC", L"", 9, SS_LEFT | SS_NOPREFIX);
    hint = child(L"STATIC", L"", 12, SS_LEFT | SS_NOPREFIX);
    noData = child(L"STATIC", tr(L"无数据共享", L"無資料共享", L"No data shared"), 13,
                   SS_CENTER | SS_CENTERIMAGE | SS_NOPREFIX);
    toggle = button(4, tr(L"放回所选应用", L"還原選取的應用程式", L"Restore selected"));
    restore = button(3, tr(L"全部放回原屏", L"全部還原", L"Restore all"));
    list = child(L"LISTBOX", L"", 11, LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
    endData = button(5, L"");
    exchangeFolder = button(6, tr(L"交换目录", L"交換目錄", L"Exchange"));
    tips = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        CW_USEDEFAULT, panel, nullptr, cls.hInstance, nullptr);
    if (tips) {
      for (const auto item : {pauseButton, stopButton, fold}) {
        TOOLINFOW tool{sizeof(tool)};
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = panel;
        tool.uId = reinterpret_cast<UINT_PTR>(item);
        tool.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(tips, TTM_ADDTOOLW, 0, LPARAM(&tool));
      }
    }
    EnableWindow(pauseButton, access == ShareAccess::Control);
    showPermissions(grants);
    update();
    arrange();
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
