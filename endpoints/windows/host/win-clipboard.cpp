#include "win-clipboard.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <future>
#include <shellapi.h>
#include <shlobj.h>
#include <winrt/base.h>
using namespace zeph;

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
// Zero normally means unavailable. It is also the initial sequence of a
// newly-created window station. Recognize only a proven empty clipboard
// while holding it open. Never clear it just to create a baseline.
uint64_t lockedSequence() {
  if (auto revision = GetClipboardSequenceNumber())
    return revision;
  if (GetClipboardOwner())
    return 0;
  SetLastError(ERROR_SUCCESS);
  if (CountClipboardFormats() != 0 || GetLastError() != ERROR_SUCCESS)
    return 0;
  return uint64_t{1} << 32; // Distinct from every Win32 DWORD revision.
}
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
    allocate(len, [p, len](std::span<uint8_t> bytes) {
      std::memcpy(bytes.data(), p, len);
      return true;
    });
  }
  Payload(UINT fmt, const Clip &clip) : kind(fmt) {
    allocate(clipboardDibSize(clip, fmt), [&](std::span<uint8_t> bytes) {
      return writeClipboardDib(clip, fmt, bytes);
    });
  }
  template <typename Fill> void allocate(size_t len, Fill fill) {
    if (!kind || !len)
      return;
    auto handle = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, len);
    if (!handle)
      return;
    auto mem = GlobalLock(handle);
    if (!mem) {
      GlobalFree(handle);
      return;
    }
    const bool ok = fill({static_cast<uint8_t *>(mem), len});
    GlobalUnlock(handle);
    if (ok)
      data = handle;
    else
      GlobalFree(handle);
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
struct ImageJob {
  std::shared_ptr<const Clip> clip;
  std::shared_ptr<Payload> modern, legacy;
  bool started{};
  void build(const Clip &source) {
    modern = std::make_shared<Payload>(CF_DIBV5, source);
    if (modern->data)
      legacy = std::make_shared<Payload>(CF_DIB, source);
  }
};
class Board final : public ClipboardDevice {
  HWND owner;
  std::weak_ptr<ImageJob> prepared;
  std::future<void> encoding;
  bool occupied{};
  std::filesystem::path root;
  std::map<std::string, std::string> locations;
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
    auto prefix = root.wstring() + L"\\";
    for (UINT i = 0; i < count; ++i) {
      auto n = DragQueryFileW(handle, i, nullptr, 0);
      if (!n || n > 32766)
        return {};
      std::wstring path(n + 1, 0);
      if (n != DragQueryFileW(handle, i, path.data(), n + 1))
        return {};
      path.resize(n);
      auto relativeTo = [&](const std::wstring &dir) {
        return path.size() > dir.size() &&
            CompareStringOrdinal(path.c_str(), int(dir.size()), dir.c_str(),
                                 int(dir.size()), TRUE) == CSTR_EQUAL;
      };
      size_t matched = relativeTo(prefix) ? prefix.size() : 0;
      std::wstring alias;
      if (!matched) {
        for (const auto &[key, remote] : locations) {
          std::wstring dir(winrt::to_hstring(remote));
          if (!dir.ends_with(L'\\'))
            dir.push_back(L'\\');
          if (dir.size() > matched && relativeTo(dir)) {
            matched = dir.size();
            alias = std::wstring(winrt::to_hstring(key)) + L"/";
          }
        }
      }
      if (!matched)
        return {};
      auto relative = alias + path.substr(matched);
      std::replace(relative.begin(), relative.end(), L'\\', L'/');
      item.files.push_back(winrt::to_string(relative));
    }
    if (!item.valid())
      return {};
    return item;
  }

public:
  Board(HWND h, const std::filesystem::path &dir,
        const std::map<std::string, std::string> &places)
      : owner(h), root(dir), locations(places) {}
  uint64_t sequence() const override {
    if (auto revision = GetClipboardSequenceNumber())
      return revision;
    Open access(owner);
    return access.ok ? lockedSequence() : 0;
  }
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
  bool writePaths(const std::vector<std::string> &paths, uint64_t expected) override try {
    if (!expected || !marker || !local || paths.empty() || paths.size() > 32)
      return false;
    std::wstring names;
    for (auto &value : paths) {
      std::filesystem::path file{std::wstring(winrt::to_hstring(value))};
      if (!file.is_absolute() || file.native().find(L'\0') != std::wstring::npos ||
          file.native().size() > 32766)
        return false;
      names += file.native();
      names.push_back(L'\0');
    }
    names.push_back(L'\0');
    DROPFILES header{};
    header.pFiles = sizeof(header);
    header.fWide = TRUE;
    std::vector<uint8_t> data(sizeof(header) + names.size() * sizeof(wchar_t));
    std::memcpy(data.data(), &header, sizeof(header));
    std::memcpy(data.data() + sizeof(header), names.data(), data.size() - sizeof(header));
    DWORD one = 1;
    Payload files(CF_HDROP, data.data(), data.size());
    Payload tag(marker, &one, sizeof(one)), protect(local, &one, sizeof(one));
    if (!files.data || !tag.data || !protect.data)
      return false;
    Open access(owner);
    return access.ok && lockedSequence() == expected && EmptyClipboard() &&
           tag.send() && protect.send() && files.send();
  } catch (...) {
    return false;
  }
  ImageReady prepareImage(std::shared_ptr<const Clip> clip) override {
    if (!clip || clip->bgra.size() < 128 * 1024)
      return {};
    auto job = std::make_shared<ImageJob>();
    job->clip = std::move(clip);
    prepared = job;
    // One worker at a time. Only the pending write owns the result. Abandoning
    // it never touches the clipboard or waits for the previous conversion.
    return [this, job] {
      if (encoding.valid()) {
        if (encoding.wait_for(std::chrono::seconds(0)) !=
            std::future_status::ready)
          return false;
        try {
          encoding.get();
        } catch (...) {
          // A failed allocation leaves no primary payload to commit.
          if (job->started)
            job->modern.reset();
        }
      }
      if (job->started)
        return true;
      try {
        encoding = std::async(std::launch::async, [weak = std::weak_ptr{job}] {
          if (auto work = weak.lock())
            work->build(*work->clip);
        });
        job->started = true;
        return false;
      } catch (const std::exception &) {
        return true; // Normal synchronous path if no worker is available.
      }
    };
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
    std::shared_ptr<Payload> primary, legacy;
    std::unique_ptr<Payload> fragment, rt;
    if (c.right() == ClipText) {
      std::wstring text;
      for (auto ch : winrt::to_hstring(c.text)) {
        if (ch == L'\n' && !text.ends_with(L'\r'))
          text += L'\r';
        text += ch;
      }
      primary = std::make_shared<Payload>(CF_UNICODETEXT, text.c_str(),
                                          (text.size() + 1) * 2);
      if (!c.html.empty()) {
        auto s = windowsHtml(c.html);
        fragment = std::make_unique<Payload>(html, s.c_str(), s.size() + 1);
      }
      if (!c.rtf.empty())
        rt = std::make_unique<Payload>(rtf, c.rtf.c_str(), c.rtf.size() + 1);
    } else if (c.right() == ClipImage) {
      auto job = prepared.lock();
      if (job && job->clip.get() == &c && job->started) {
        if (encoding.valid())
          return false;
        primary = job->modern;
        legacy = job->legacy;
      } else {
        ImageJob localImage;
        localImage.build(c);
        primary = localImage.modern;
        legacy = localImage.legacy;
      }
    } else
      return false;
    if (!primary || !primary->data)
      return false;
    // Do not hold the global clipboard lock during a potentially large DIB
    // conversion. Recheck the revision after obtaining the exclusive lock.
    Open access(owner);
    if (!access.ok) {
      occupied = true;
      return false;
    }
    if (lockedSequence() != expected || !EmptyClipboard() || !m.send() ||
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
windowsClipboard(HWND owner, const std::filesystem::path &folder,
                 const std::map<std::string, std::string> &locations) {
  return std::make_unique<Board>(owner, folder, locations);
}
