#pragma once
#include <windows.h>
#include <string_view>

// The host's local safety controls must keep working independently of the
// Qt renderer. Keep native button roles, messages, and high-contrast mode.
class SharingStyle {
  HBRUSH surface{};
  HFONT label{};
  bool dark{};
  int dpi = 96;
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
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    if (SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics),
                                   &metrics, 0, dpi)) {
      metrics.lfMessageFont.lfHeight = -pixels(14);
      metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
      label = CreateFontIndirectW(&metrics.lfMessageFont);
    }
  }
  DWORD button() const { return surface ? BS_OWNERDRAW : BS_PUSHBUTTON; }
  HFONT font() const {
    return label ? label : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
  }
  void corners(HWND window, int width, int height) const {
    if (!surface)
      return;
    HRGN shape = CreateRoundRectRgn(0, 0, width + 1, height + 1, pixels(22), pixels(22));
    if (shape && !SetWindowRgn(window, shape, TRUE))
      DeleteObject(shape); // a successful SetWindowRgn transfers ownership
  }
  HBRUSH background(HDC dc) const {
    if (surface) {
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, text());
    }
    return surface;
  }
  bool draw(const DRAWITEMSTRUCT &item) const {
    if (!surface || item.CtlType != ODT_BUTTON || !item.hDC)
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
    const bool down = item.itemState & ODS_SELECTED;
    const auto fill = danger ? (down ? RGB(161, 40, 51) : RGB(194, 49, 62))
                     : dark ? (down ? RGB(51, 76, 114) : RGB(39, 53, 77))
                            : (down ? RGB(211, 226, 249) : RGB(232, 240, 254));
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, fill);
    RoundRect(dc, box.left, box.top, box.right, box.bottom, pixels(14), pixels(14));
    SetTextColor(dc, danger ? RGB(255, 255, 255)
                     : primary ? (dark ? RGB(181, 211, 255) : RGB(21, 76, 169))
                               : text());
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, font());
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
