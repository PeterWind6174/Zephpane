#pragma once
#include <windows.h>
#include <commctrl.h>
#include <iterator>
#include <string>
#include <string_view>

// The host's local safety controls must keep working independently of the
// Qt renderer. Keep native button roles, messages, and high-contrast mode.
class SharingStyle {
  HBRUSH surface{};
  HFONT label{};
  bool dark{};
  int dpi = 96;
  static LRESULT CALLBACK hover(HWND button, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR) {
    if (msg == WM_MOUSEMOVE && !GetPropW(button, L"Zeph.Share.Hot")) {
      TRACKMOUSEEVENT tracking{sizeof(tracking), TME_LEAVE, button, 0};
      if (TrackMouseEvent(&tracking)) {
        SetPropW(button, L"Zeph.Share.Hot", reinterpret_cast<HANDLE>(1));
        InvalidateRect(button, nullptr, FALSE);
      }
    } else if (msg == WM_MOUSELEAVE || msg == WM_NCDESTROY) {
      RemovePropW(button, L"Zeph.Share.Hot");
      if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(button, hover, id);
      else
        InvalidateRect(button, nullptr, FALSE);
    }
    return DefSubclassProc(button, msg, w, l);
  }
  COLORREF text() const { return dark ? RGB(235, 241, 255) : RGB(31, 43, 62); }

public:
  SharingStyle() = default;
  SharingStyle(const SharingStyle &) = delete;
  SharingStyle &operator=(const SharingStyle &) = delete;
  ~SharingStyle() {
    if (label)
      DeleteObject(label);
    if (surface)
      DeleteObject(surface);
  }
  int pixels(int value) const { return MulDiv(value, dpi, 96); }
  void configure(std::wstring_view theme) {
    dpi = GetDpiForSystem();
    HIGHCONTRASTW contrast{sizeof(contrast)};
    if (!SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast),
                               &contrast, 0) ||
        contrast.dwFlags & HCF_HIGHCONTRASTON)
      return;
    DWORD light = 1, size = sizeof(light);
    if (theme == L"system")
      RegGetValueW(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size);
    dark = theme == L"dark" || (theme == L"system" && !light);
    surface = CreateSolidBrush(dark ? RGB(28, 36, 52) : RGB(249, 251, 255));
    setDpi(dpi);
  }
  void setDpi(int value) {
    if (value > 0)
      dpi = value;
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics),
                                   &metrics, 0, dpi)) {
      metrics.lfMessageFont.lfHeight = -pixels(13);
      metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
      if (auto next = CreateFontIndirectW(&metrics.lfMessageFont)) {
        if (label)
          DeleteObject(label);
        label = next;
      }
    }
  }
  // Keep text buttons for high contrast. The compact header retains the
  // original HWND names for Narrator and the same hit targets at every DPI.
  struct Header { int width, height, title, pause, stop, fold, action, chevron; };
  Header header(bool expanded, bool control) const {
    int width = pixels(surface ? expanded ? 318 : 276 : 396);
    int chevron = pixels(surface ? 38 : 66), action = pixels(surface ? 38 : 94);
    int fold = width - pixels(6) - chevron, stop = fold - action, pause = stop - action;
    return {width, pixels(59), control ? pause : stop, pause, stop, fold, action, chevron};
  }
  void track(HWND button) const {
    if (surface)
      SetWindowSubclass(button, hover, 1, 0);
  }
  int textHeight(HWND control, int width) const {
    wchar_t text[640]{};
    GetWindowTextW(control, text, int(std::size(text)));
    RECT bounds{0, 0, width, 0};
    HDC dc = GetDC(control);
    if (!dc)
      return pixels(128);
    auto original = SelectObject(dc, font());
    DrawTextW(dc, text, -1, &bounds, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, original);
    ReleaseDC(control, dc);
    return bounds.bottom + pixels(8);
  }
  DWORD button() const { return surface ? BS_OWNERDRAW : BS_PUSHBUTTON; }
  HFONT font() const {
    return label ? label : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  }
  void corners(HWND window, int width, int height, BOOL redraw = TRUE) const {
    if (!surface)
      return;
    HRGN shape = CreateRoundRectRgn(0, 0, width + 1, height + 1, pixels(34), pixels(34));
    if (shape && !SetWindowRgn(window, shape, redraw))
      DeleteObject(shape); // a successful SetWindowRgn transfers ownership
  }
  HBRUSH background(HDC dc) const {
    if (surface) {
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, text());
    }
    return surface;
  }
  bool draw(const DRAWITEMSTRUCT &item, bool paused, bool resume, bool expanded) const {
    if (!item.hDC)
      return false;
    if (item.CtlType == ODT_STATIC && item.CtlID == 10) {
      const auto dc = item.hDC;
      const int saved = SaveDC(dc);
      if (!saved)
        return false;
      auto r = item.rcItem;
      auto icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1));
      FillRect(dc, &r, surface ? surface : GetSysColorBrush(COLOR_WINDOW));
      const auto fg = surface ? text() : GetSysColor(COLOR_WINDOWTEXT);
      const int size = pixels(27), mid = r.bottom / 2;
      if (icon)
        DrawIconEx(dc, pixels(12), mid - size / 2, icon, size, size, 0, nullptr, DI_NORMAL);
      SelectObject(dc, font());
      SetTextColor(dc, fg);
      SetBkMode(dc, TRANSPARENT);
      wchar_t caption[180]{};
      GetWindowTextW(item.hwndItem, caption, 180);
      wchar_t *detail = wcschr(caption, L'\n');
      if (detail)
        *detail++ = 0;
      r.left = pixels(48);
      r.bottom = mid;
      constexpr auto flags = DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS;
      DrawTextW(dc, caption, -1, &r, flags | DT_BOTTOM);
      if (detail) {
        const auto dot = !surface ? fg : paused ? (dark ? RGB(252,183,93) : RGB(164,91,10))
                                                : (dark ? RGB(87,212,173) : RGB(5,134,97));
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(NULL_PEN));
        SetDCBrushColor(dc, dot);
        Ellipse(dc, r.left, mid + pixels(7), r.left + pixels(7), mid + pixels(14));
        r.top = mid + pixels(2);
        r.bottom = item.rcItem.bottom;
        r.left += pixels(12);
        SetTextColor(dc, dot);
        DrawTextW(dc, detail, -1, &r, flags | DT_TOP);
      }
      RestoreDC(dc, saved);
      return true;
    }
    if (!surface || item.CtlType != ODT_BUTTON)
      return false;
    const auto dc = item.hDC;
    const int saved = SaveDC(dc);
    if (!saved)
      return false;
    auto box = item.rcItem;
    FillRect(dc, &box, surface);
    InflateRect(&box, -pixels(4), -pixels(4));
    const bool danger = item.CtlID == 1 || item.CtlID == 5;
    const bool primary = item.CtlID == 2;
    const bool disabled = item.itemState & ODS_DISABLED;
    const bool down = !disabled && (item.itemState & ODS_SELECTED);
    const bool hot = !disabled && GetPropW(item.hwndItem, L"Zeph.Share.Hot");
    const auto fill = danger ? (dark ? (down ? RGB(116, 47, 57) : RGB(79, 40, 52))
                                      : (down ? RGB(255, 208, 208) : RGB(255, 236, 237)))
                     : dark ? (down ? RGB(51, 76, 114) : RGB(39, 53, 77))
                            : (down ? RGB(211, 226, 249) : RGB(232, 240, 254));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, disabled ? (dark ? RGB(40,47,60) : RGB(237,240,245))
                             : !hot || down ? fill
                             : danger ? (dark ? RGB(103,44,56) : RGB(255,220,223))
                                      : (dark ? RGB(47,69,103) : RGB(219,232,252)));
    RoundRect(dc, box.left, box.top, box.right, box.bottom, pixels(14), pixels(14));
    SetTextColor(dc, disabled ? (dark ? RGB(145,156,173) : RGB(115,127,146))
                     : danger ? (dark ? RGB(255, 162, 170) : RGB(181, 35, 52))
                     : primary ? (dark ? RGB(181, 211, 255) : RGB(21, 76, 169))
                               : text());
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, font());
    if (item.CtlID == 1 || item.CtlID == 2 || item.CtlID == 7) {
      const int cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
      const auto ink = GetTextColor(dc);
      auto pen = CreatePen(PS_SOLID, pixels(2), ink);
      SelectObject(dc, pen);
      auto stroke = [&](int x1, int y1, int x2, int y2) {
        MoveToEx(dc, cx + pixels(x1), cy + pixels(y1), nullptr);
        LineTo(dc, cx + pixels(x2), cy + pixels(y2));
      };
      if (item.CtlID == 7) {
        const int sign = expanded ? 1 : -1;
        stroke(-5, -2 * sign, 0, 3 * sign);
        stroke(0, 3 * sign, 5, -2 * sign);
      } else if (item.CtlID == 1) {
        SelectObject(dc, GetStockObject(NULL_BRUSH));
        Arc(dc, cx - pixels(7), cy - pixels(6), cx + pixels(7), cy + pixels(8),
            cx - pixels(4), cy - pixels(5), cx + pixels(4), cy - pixels(5));
        stroke(0, -8, 0, 1);
      } else if (resume) {
        stroke(-4, -6, 6, 0);
        stroke(6, 0, -4, 6);
        stroke(-4, 6, -4, -6);
      } else {
        stroke(-3, -6, -3, 6);
        stroke(3, -6, 3, 6);
      }
      if (item.itemState & ODS_FOCUS)
        DrawFocusRect(dc, &box);
      RestoreDC(dc, saved);
      if (pen)
        DeleteObject(pen);
      return true;
    }
    wchar_t caption[320]{};
    GetWindowTextW(item.hwndItem, caption, 320);
    InflateRect(&box, -pixels(6), -pixels(2));
    DrawTextW(dc, caption, -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE |
                                      DT_NOPREFIX | DT_END_ELLIPSIS);
    if (item.itemState & ODS_FOCUS)
      DrawFocusRect(dc, &box);
    RestoreDC(dc, saved);
    return true;
  }
};
