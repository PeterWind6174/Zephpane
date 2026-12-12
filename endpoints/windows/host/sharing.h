#pragma once
#include <stdexcept>
#include <windows.h>

// Modeless so transport faults, expiry and Q are handled even while the
// other computer is waiting. No callback from a former session can approve.
class LocalApproval {
  HWND dialog{};
  int result{};
  ULONGLONG deadline{};
  static INT_PTR CALLBACK dispatch(HWND h, UINT msg, WPARAM w, LPARAM l) {
    if (msg == WM_INITDIALOG) {
      SetWindowLongPtrW(h, DWLP_USER, l);
      SetFocus(GetDlgItem(h, IDNO));
      return FALSE;
    }
    auto self =
        reinterpret_cast<LocalApproval *>(GetWindowLongPtrW(h, DWLP_USER));
    if (!self || self->result)
      return FALSE;
    if (msg == WM_CLOSE ||
        (msg == WM_COMMAND && (LOWORD(w) == IDNO || LOWORD(w) == IDCANCEL))) {
      self->result = IDNO;
      return TRUE;
    }
    if (msg == WM_COMMAND && LOWORD(w) == IDYES && HIWORD(w) == BN_CLICKED &&
        reinterpret_cast<HWND>(l) == GetDlgItem(h, IDYES)) {
      self->result = IDYES;
      return TRUE;
    }
    return FALSE;
  }

public:
  void show(const wchar_t *codes) {
    if (dialog || result)
      throw std::runtime_error("unexpected second pairing");
    dialog =
        CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101),
                           nullptr, dispatch, reinterpret_cast<LPARAM>(this));
    if (!dialog || !SetDlgItemTextW(dialog, 102, codes))
      throw std::runtime_error("cannot display pairing codes");
    deadline = GetTickCount64() + 90000;
    ShowWindow(dialog, SW_SHOW);
    SetFocus(GetDlgItem(dialog, IDNO));
  }
  bool dispatchKey(MSG &msg) const {
    return dialog && IsDialogMessageW(dialog, &msg);
  }
  bool pending() const { return dialog != nullptr; }
  bool expired() const { return GetTickCount64() >= deadline; }
  int decision() const { return result; }
  void close() {
    if (dialog)
      DestroyWindow(dialog);
    dialog = nullptr;
  }
  ~LocalApproval() { close(); }
};

// Kept on the host's message loop. Do not activate over the shared app.
class SharingPanel {
  HWND panel{};
  bool stopped = false;
  static LRESULT CALLBACK dispatch(HWND h, UINT msg, WPARAM w, LPARAM l) {
    auto self =
        reinterpret_cast<SharingPanel *>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (msg == WM_MOUSEACTIVATE)
      return MA_NOACTIVATE;
    if (self && (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(w) == 1 &&
                                     HIWORD(w) == BN_CLICKED))) {
      self->stopped = true;
      return 0;
    }
    return DefWindowProcW(h, msg, w, l);
  }

public:
  void show() {
    WNDCLASSW cls{};
    cls.lpfnWndProc = dispatch;
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpszClassName = L"ZephpaneSharing";
    if (!RegisterClassW(&cls))
      throw std::runtime_error("cannot register stop control");
    RECT area{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0))
      throw std::runtime_error("no work area for stop control");
    int width = MulDiv(228, GetDpiForSystem(), 96);
    int height = MulDiv(42, GetDpiForSystem(), 96);
    panel = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                            cls.lpszClassName, L"Zephpane", WS_POPUP,
                            area.right - width - 12, area.top + 12, width,
                            height, nullptr, nullptr, cls.hInstance, nullptr);
    if (!panel)
      throw std::runtime_error("cannot create stop control");
    SetWindowLongPtrW(panel, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    HWND button = CreateWindowExW(
        0, L"BUTTON", L"Zephpane  正在共享 · 结束共享",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 0, 0, width, height, panel,
        reinterpret_cast<HMENU>(1), cls.hInstance, nullptr);
    if (!button)
      throw std::runtime_error("cannot create stop button");
    SendMessageW(button, WM_SETFONT, WPARAM(GetStockObject(DEFAULT_GUI_FONT)),
                 FALSE);
    ShowWindow(panel, SW_SHOWNOACTIVATE);
  }
  bool requested() const { return stopped || (panel && !IsWindow(panel)); }
  bool owns(HWND h) const { return panel && h == panel; }
  ~SharingPanel() {
    if (panel)
      DestroyWindow(panel);
  }
};
