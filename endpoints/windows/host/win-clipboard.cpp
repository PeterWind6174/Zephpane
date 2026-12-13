#include "win-clipboard.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <shellapi.h>
#include <winrt/base.h>
using namespace zeph;

Bytes dibClipboardImage(const Clip &item) {
  if (item.right() != ClipImage || !item.valid())
    return {};
  BITMAPV5HEADER h{};
  h.bV5Size = sizeof(h);
  h.bV5Width = LONG(item.width);
  h.bV5Height = -LONG(item.height);
  h.bV5Planes = 1;
  h.bV5BitCount = 32;
  h.bV5Compression = BI_BITFIELDS;
  h.bV5SizeImage = DWORD(item.bgra.size());
  h.bV5RedMask = 0x00ff0000;
  h.bV5GreenMask = 0x0000ff00;
  h.bV5BlueMask = 0x000000ff;
  h.bV5AlphaMask = 0xff000000;
  h.bV5CSType = LCS_sRGB;
  h.bV5Intent = LCS_GM_IMAGES;
  Bytes out(sizeof(h) + item.bgra.size());
  std::memcpy(out.data(), &h, sizeof(h));
  std::memcpy(out.data() + sizeof(h), item.bgra.data(), item.bgra.size());
  return out;
}
// Offer an explicit bottom-up BI_RGB bitmap as well as the alpha-capable V5
// item. Older editors may only understand positive heights and 24-bit DIBs.
Bytes legacyClipboardImage(const Clip &item) {
  if (item.right() != ClipImage || !item.valid())
    return {};
  const size_t stride = (size_t(item.width) * 3 + 3) & ~size_t(3);
  BITMAPINFOHEADER h{};
  h.biSize = sizeof(h);
  h.biWidth = LONG(item.width);
  h.biHeight = LONG(item.height);
  h.biPlanes = 1;
  h.biBitCount = 24;
  h.biCompression = BI_RGB;
  h.biSizeImage = DWORD(stride * item.height);
  Bytes out(sizeof(h) + h.biSizeImage);
  std::memcpy(out.data(), &h, sizeof(h));
  for (size_t y = 0; y < item.height; ++y) {
    const auto *src = item.bgra.data() + y * item.width * 4;
    auto *dst = out.data() + sizeof(h) + (item.height - 1 - y) * stride;
    for (size_t x = 0; x < item.width; ++x) {
      // The fallback has no alpha. Composite straight BGRA on white.
      unsigned a = src[3];
      for (int channel = 0; channel < 3; ++channel)
        dst[channel] = uint8_t((src[channel] * a + 127) / 255 + 255 - a);
      src += 4;
      dst += 3;
    }
  }
  return out;
}
std::optional<Clip> readClipboardImage(std::span<const uint8_t> packed) {
  BITMAPINFOHEADER h{};
  if (packed.size() < sizeof(h))
    return {};
  std::memcpy(&h, packed.data(), sizeof(h));
  if ((h.biSize != sizeof(h) && h.biSize != sizeof(BITMAPV4HEADER) &&
       h.biSize != sizeof(BITMAPV5HEADER)) ||
      h.biSize > packed.size() || h.biPlanes != 1 || h.biWidth <= 0 ||
      h.biWidth > 8192 || h.biHeight == 0 || h.biHeight > 8192 ||
      h.biHeight < -8192 || (h.biBitCount != 24 && h.biBitCount != 32) ||
      h.biClrUsed)
    return {};
  bool alpha = false;
  size_t start = h.biSize;
  if (h.biSize == sizeof(BITMAPV5HEADER)) {
    BITMAPV5HEADER v{};
    std::memcpy(&v, packed.data(), sizeof(v));
    if (v.bV5ProfileSize || v.bV5ProfileData)
      return {};
  }
  if (h.biCompression == BI_BITFIELDS) {
    DWORD masks[4]{};
    const auto n = h.biSize == sizeof(h) ? 3 : 4;
    if (h.biBitCount != 32 || packed.size() < sizeof(h) + n * 4)
      return {};
    std::memcpy(masks, packed.data() + sizeof(h), n * 4);
    if (masks[0] != 0xff0000 || masks[1] != 0xff00 || masks[2] != 0xff ||
        (masks[3] && masks[3] != 0xff000000))
      return {};
    alpha = masks[3] != 0;
    if (n == 3)
      start += 12;
  } else if (h.biCompression != BI_RGB)
    return {};
  Clip c;
  c.width = h.biWidth;
  c.height = uint32_t(std::abs(h.biHeight));
  auto step = h.biBitCount / 8;
  auto stride = (size_t(c.width) * step + 3) & ~size_t(3);
  if (size_t(c.width) * c.height > maxImagePixels ||
      start + stride * c.height > packed.size())
    return {};
  c.bgra.resize(size_t(c.width) * c.height * 4);
  for (size_t y = 0; y < c.height; ++y) {
    auto row = packed.data() + start +
               (h.biHeight < 0 ? y : c.height - 1 - y) * stride;
    auto dst = c.bgra.data() + y * c.width * 4;
    for (size_t x = 0; x < c.width; ++x) {
      std::memcpy(dst + 4 * x, row + step * x, 3);
      dst[4 * x + 3] = alpha ? row[x * step + 3] : 255;
    }
  }
  return c;
}

namespace {
struct Lock {
  HGLOBAL data;
  size_t size;
  const uint8_t *ptr;
  explicit Lock(UINT format)
      : data(GetClipboardData(format)), size(data ? GlobalSize(data) : 0),
        ptr(data ? static_cast<const uint8_t *>(GlobalLock(data)) : nullptr) {}
  ~Lock() {
    if (ptr)
      GlobalUnlock(data);
  }
  std::string string() const {
    if (!ptr || size > maxTextBytes + 4096)
      return {};
    auto end = static_cast<const uint8_t *>(std::memchr(ptr, 0, size));
    return std::string(reinterpret_cast<const char *>(ptr),
                       end ? end - ptr : size);
  }
};
struct Open {
  bool ok;
  explicit Open(HWND owner) : ok(OpenClipboard(owner) != FALSE) {}
  ~Open() {
    if (ok)
      CloseClipboard();
  }
};
UINT format(const wchar_t *name) { return RegisterClipboardFormatW(name); }
bool markedPrivate(UINT flag) {
  if (!flag)
    return true;
  if (!IsClipboardFormatAvailable(flag))
    return false;
  Lock value(flag);
  DWORD allowed{};
  if (value.ptr && value.size >= 4)
    std::memcpy(&allowed, value.ptr, 4);
  return allowed != 1;
}
struct Payload {
  HGLOBAL data{};
  UINT kind{};
  Payload(UINT fmt, const void *p, size_t len) : kind(fmt) {
    if (!fmt || !len)
      return;
    auto handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, len);
    if (!handle)
      return;
    auto mem = GlobalLock(handle);
    if (!mem) {
      GlobalFree(handle);
      return;
    }
    std::memcpy(mem, p, len);
    GlobalUnlock(handle);
    data = handle;
  }
  Payload(const Payload &) = delete;
  ~Payload() {
    if (data)
      GlobalFree(data);
  }
  bool send() {
    if (!data || !SetClipboardData(kind, data))
      return false;
    data = nullptr;
    return true;
  }
};
class Board final : public ClipboardDevice {
  HWND owner;
  bool occupied{};
  std::filesystem::path root;
  UINT marker = format(L"Zephpane received v1"),
       local = format(L"ExcludeClipboardContentFromMonitorProcessing"),
       history = format(L"CanIncludeInClipboardHistory"),
       cloud = format(L"CanUploadToCloudClipboard"),
       html = format(L"HTML Format"), rtf = format(L"Rich Text Format");
  std::optional<Clip> offers() {
    auto handle = static_cast<HDROP>(GetClipboardData(CF_HDROP));
    if (!handle || root.empty())
      return {};
    auto count = DragQueryFileW(handle, 0xffffffff, nullptr, 0);
    if (!count || count > 256)
      return {};
    Clip item;
    std::wstring prefix = root.wstring() + L"\\";
    for (UINT i = 0; i < count; ++i) {
      auto n = DragQueryFileW(handle, i, nullptr, 0);
      if (!n || n > 32766)
        return {};
      std::wstring path(n + 1, 0);
      if (n != DragQueryFileW(handle, i, path.data(), n + 1))
        return {};
      path.resize(n);
      if (path.size() <= prefix.size() ||
          CompareStringOrdinal(path.c_str(), int(prefix.size()), prefix.c_str(),
                               int(prefix.size()), TRUE) != CSTR_EQUAL)
        return {};
      auto relative = path.substr(prefix.size());
      std::replace(relative.begin(), relative.end(), L'\\', L'/');
      item.files.push_back(winrt::to_string(relative));
    }
    if (!item.valid())
      return {};
    return item;
  }

public:
  Board(HWND h, const std::filesystem::path &dir) : owner(h), root(dir) {}
  uint64_t sequence() const override { return GetClipboardSequenceNumber(); }
  bool busy() const override { return occupied; }
  std::optional<Clip> read(uint32_t rights, bool rich) override try {
    occupied = false;
    if (!marker || !local || !history || !cloud)
      return {};
    Open access(owner);
    if (!access.ok) {
      occupied = true;
      return {};
    }
    if (IsClipboardFormatAvailable(marker) ||
        IsClipboardFormatAvailable(local) || markedPrivate(history) ||
        markedPrivate(cloud))
      return {};
    if (IsClipboardFormatAvailable(CF_HDROP)) {
      if (rights & ClipFile)
        return offers();
      return {};
    }
    if ((rights & ClipImage) && (IsClipboardFormatAvailable(CF_DIBV5) ||
                                 IsClipboardFormatAvailable(CF_DIB))) {
      for (auto kind : {CF_DIBV5, CF_DIB}) {
        Lock dib(kind);
        if (dib.ptr)
          if (auto c = readClipboardImage({dib.ptr, dib.size}))
            return c;
      }
    }
    if (!(rights & ClipText) || !IsClipboardFormatAvailable(CF_UNICODETEXT))
      return {};
    Lock data(CF_UNICODETEXT);
    if (!data.ptr || data.size < 2 || data.size > 2 * maxTextBytes + 16)
      return {};
    auto p = reinterpret_cast<const wchar_t *>(data.ptr);
    auto len = wcsnlen(p, data.size / 2);
    if (!len || len == data.size / 2)
      return {};
    Clip c;
    c.text = winrt::to_string(std::wstring_view(p, len));
    size_t out = 0;
    for (size_t i = 0; i < c.text.size(); ++i) {
      if (c.text[i] == '\r' && i + 1 < c.text.size() && c.text[i + 1] == '\n')
        continue;
      c.text[out++] = c.text[i];
    }
    c.text.resize(out);
    if (rich) {
      if (html && IsClipboardFormatAvailable(html))
        c.html = htmlFragment(Lock(html).string());
      if (rtf && IsClipboardFormatAvailable(rtf)) {
        auto input = Lock(rtf).string();
        if (portableRtf(input))
          c.rtf = std::move(input);
      }
    }
    return c;
  } catch (...) {
    return {};
  }
  bool write(const Clip &c, uint64_t expected) override try {
    occupied = false;
    if (!expected || !marker || !local || !c.valid())
      return false;
    if (GetOpenClipboardWindow()) {
      occupied = true;
      return false;
    }
    if (sequence() != expected)
      return false;
    DWORD one = 1;
    Payload m(marker, &one, 4), protect(local, &one, 4);
    if (!m.data || !protect.data)
      return false;
    std::unique_ptr<Payload> primary, fragment, rt, legacy;
    if (c.right() == ClipText) {
      std::wstring text;
      for (auto ch : winrt::to_hstring(c.text)) {
        if (ch == L'\n' && !text.ends_with(L'\r'))
          text += L'\r';
        text += ch;
      }
      primary = std::make_unique<Payload>(CF_UNICODETEXT, text.c_str(),
                                          (text.size() + 1) * 2);
      if (!c.html.empty()) {
        auto s = windowsHtml(c.html);
        fragment = std::make_unique<Payload>(html, s.c_str(), s.size() + 1);
      }
      if (!c.rtf.empty())
        rt = std::make_unique<Payload>(rtf, c.rtf.c_str(), c.rtf.size() + 1);
    } else if (c.right() == ClipImage) {
      {
        auto dib = dibClipboardImage(c);
        primary = std::make_unique<Payload>(CF_DIBV5, dib.data(), dib.size());
      }
      auto fallback = legacyClipboardImage(c);
      legacy =
          std::make_unique<Payload>(CF_DIB, fallback.data(), fallback.size());
    } else
      return false;
    if (!primary->data)
      return false;
    // Do not hold the global clipboard lock during a potentially large DIB
    // conversion. Recheck the revision after obtaining the exclusive lock.
    Open access(owner);
    if (!access.ok) {
      occupied = true;
      return false;
    }
    if (sequence() != expected || !EmptyClipboard() || !m.send() ||
        !protect.send() || !primary->send())
      return false;
    if (legacy)
      legacy->send();
    if (fragment)
      fragment->send();
    if (rt)
      rt->send();
    return true;
  } catch (...) {
    return false;
  }
};
} // namespace
std::unique_ptr<ClipboardDevice>
windowsClipboard(HWND owner, const std::filesystem::path &folder) {
  return std::make_unique<Board>(owner, folder);
}
