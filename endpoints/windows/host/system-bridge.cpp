#include "system-bridge.h"

#include "input-pulse.h"
#include "key-input.h"
#include "lan-presence.h"
#include "mouse-input.h"
#include "peer.h"
#include "policy.h"
#include "service.h"
#include "trust-store.h"
#include "uia/uia.h"
#include "workspace.h"

#include <aclapi.h>
#include <algorithm>
#include <atomic>
#include <bcrypt.h>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <d3d11.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <queue>
#include <sddl.h>
#include <string>
#include <thread>
#include <vector>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wrl/client.h>

namespace zeph::bridge {
namespace {

using Microsoft::WRL::ComPtr;
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
using J = winrt::Windows::Data::Json::JsonObject;
using JV = winrt::Windows::Data::Json::JsonValue;
using JA = winrt::Windows::Data::Json::JsonArray;

enum class Op : uint32_t {
  Hello = 1,
  SendInput = 2,
  GrabFrame = 3,
  ActivateWindow = 4,
  ResizeWindow = 5,
  CloseWindow = 6,
  SendSas = 7,
  SyncState = 8,
  ReleaseKeys = 9,
  DesktopInfo = 10,
};

struct Header {
  uint32_t op{};
  uint32_t size{};
};

struct HelloReq {
  ULONG remoteTag{};
};

struct DesktopInfoResp {
  uint32_t ok{};
  uint32_t secureDesktop{};
};

struct SendInputReq {
  ULONG remoteTag{};
  uint32_t count{};
  // followed by INPUT[count]
};

struct SendInputResp {
  uint32_t sent{};
};

struct GrabFrameResp {
  uint32_t ok{};
  uint32_t secureDesktop{};
  uint32_t width{};
  uint32_t height{};
  uint32_t stride{};
  uint32_t dialogDpi{};
  uint64_t seq{};
  int32_t dialogX{};
  int32_t dialogY{};
  int32_t dialogW{};
  int32_t dialogH{};
};

struct WindowOpReq {
  uint64_t hwnd{};
  int32_t x{}, y{}, w{}, h{};
};

struct BoolResp {
  uint32_t ok{};
};

struct SyncStateHeader {
  uint32_t nameLen{};
  uint32_t dataLen{};
  uint32_t isPrivate{};
};

struct CloseHandleDeleter {
  void operator()(HANDLE h) const noexcept {
    if (h && h != INVALID_HANDLE_VALUE)
      CloseHandle(h);
  }
};
using UniqueHandle = std::unique_ptr<void, CloseHandleDeleter>;

bool writeAll(HANDLE h, const void *data, DWORD size) {
  auto p = static_cast<const uint8_t *>(data);
  DWORD done = 0;
  while (done < size) {
    DWORD n = 0;
    if (!WriteFile(h, p + done, size - done, &n, nullptr) || !n)
      return false;
    done += n;
  }
  return true;
}

bool readAll(HANDLE h, void *data, DWORD size) {
  auto p = static_cast<uint8_t *>(data);
  DWORD done = 0;
  while (done < size) {
    DWORD n = 0;
    if (!ReadFile(h, p + done, size - done, &n, nullptr) || !n)
      return false;
    done += n;
  }
  return true;
}

bool writeOverlapped(HANDLE h, HANDLE stopEvent, const void *data, DWORD size) {
  auto p = static_cast<const uint8_t *>(data);
  DWORD done = 0;
  UniqueHandle ioEv(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  if (!ioEv)
    return false;
  while (done < size) {
    ResetEvent(ioEv.get());
    OVERLAPPED ov{};
    ov.hEvent = ioEv.get();
    DWORD n = 0;
    if (!WriteFile(h, p + done, size - done, &n, &ov)) {
      if (GetLastError() != ERROR_IO_PENDING)
        return false;
      HANDLE waits[]{stopEvent, ioEv.get()};
      if (WaitForMultipleObjects(2, waits, FALSE, 10000) != WAIT_OBJECT_0 + 1) {
        CancelIo(h);
        return false;
      }
      if (!GetOverlappedResult(h, &ov, &n, FALSE) || !n)
        return false;
    } else if (!n) {
      return false;
    }
    done += n;
  }
  return true;
}

bool readOverlapped(HANDLE h, HANDLE stopEvent, void *data, DWORD size) {
  auto p = static_cast<uint8_t *>(data);
  DWORD done = 0;
  UniqueHandle ioEv(CreateEventW(nullptr, TRUE, FALSE, nullptr));
  if (!ioEv)
    return false;
  while (done < size) {
    ResetEvent(ioEv.get());
    OVERLAPPED ov{};
    ov.hEvent = ioEv.get();
    DWORD n = 0;
    if (!ReadFile(h, p + done, size - done, &n, &ov)) {
      if (GetLastError() != ERROR_IO_PENDING)
        return false;
      HANDLE waits[]{stopEvent, ioEv.get()};
      if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
        CancelIo(h);
        return false;
      }
      if (!GetOverlappedResult(h, &ov, &n, FALSE) || !n)
        return false;
    } else if (!n) {
      return false;
    }
    done += n;
  }
  return true;
}

bool verifySystemOwner(HANDLE h) {
  PSECURITY_DESCRIPTOR sd{};
  PSID owner{};
  if (GetSecurityInfo(h, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, &owner,
                      nullptr, nullptr, nullptr, &sd) != ERROR_SUCCESS)
    return false;
  const bool ok = owner && IsWellKnownSid(owner, WinLocalSystemSid);
  LocalFree(sd);
  return ok;
}

bool validSyncFileName(std::wstring_view name) {
  if (name == L"lan-device.dat" || name == L"lan-trust.dat" ||
      name == L"service-grants.dat" || name == L"account-login.dat" ||
      name == L"device-id.txt")
    return true;
  if (name.starts_with(L"service-") && name.ends_with(L".dat") &&
      name.size() == 8 + 64 + 4) {
    for (wchar_t c : name.substr(8, 64)) {
      if (!((c >= L'0' && c <= L'9') || (c >= L'A' && c <= L'F')))
        return false;
    }
    return true;
  }
  return false;
}

bool writePlainAtomic(const std::filesystem::path &file, std::string_view data) {
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  auto temp = file;
  temp += L".tmp";
  std::ofstream out(temp, std::ios::binary | std::ios::trunc);
  if (!out)
    return false;
  out.write(data.data(), std::streamsize(data.size()));
  out.flush();
  if (!out) {
    out.close();
    DeleteFileW(temp.c_str());
    return false;
  }
  out.close();
  if (MoveFileExW(temp.c_str(), file.c_str(),
                  MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
    return true;
  DeleteFileW(temp.c_str());
  return false;
}

// ---------------------------------------------------------------------------
// Dedicated window-free worker thread running as LocalSystem in Session 1.
// Because this thread creates NO HWNDs or hooks, SetThreadDesktop() cleanly
// switches between Default, Winlogon (UAC / Lock / Pre-Login), and Screen-saver.
// ---------------------------------------------------------------------------
class SecureDesktopEngine {
  std::mutex mu;
  std::condition_variable cv;
  std::queue<std::function<void()>> tasks;
  bool stopping{};
  std::thread worker;

  // Accessed ONLY on worker thread:
  HDESK attachedDesk{};
  std::wstring desktopName;
  bool secureDesktop{};
  uint64_t frameSeq{};

  ComPtr<ID3D11Device> d3dDevice;
  ComPtr<ID3D11DeviceContext> d3dContext;
  ComPtr<IDXGIOutputDuplication> duplication;
  ComPtr<ID3D11Texture2D> staging;
  uint32_t dupWidth{}, dupHeight{};
  bool haveValidFrame{};
  Clock::time_point retryDxgiAfter{};

  void releaseDxgi() {
    duplication.Reset();
    staging.Reset();
    d3dContext.Reset();
    d3dDevice.Reset();
    dupWidth = dupHeight = 0;
    haveValidFrame = false;
  }

  bool syncDesktop() {
    HDESK inputDesk = OpenInputDesktop(0, FALSE, MAXIMUM_ALLOWED);
    if (!inputDesk)
      inputDesk = OpenInputDesktop(0, FALSE,
                                   DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS |
                                       DESKTOP_SWITCHDESKTOP | GENERIC_READ);
    if (!inputDesk)
      return false;

    wchar_t name[128]{};
    DWORD needed = 0;
    GetUserObjectInformationW(inputDesk, UOI_NAME, name, sizeof(name), &needed);
    std::wstring current(name);

    const bool changed = !attachedDesk || _wcsicmp(current.c_str(), desktopName.c_str()) != 0;
    if (changed) {
      releaseDxgi();
      if (SetThreadDesktop(inputDesk)) {
        if (attachedDesk)
          CloseDesktop(attachedDesk);
        attachedDesk = inputDesk;
        desktopName = current;
        secureDesktop = (_wcsicmp(desktopName.c_str(), L"Winlogon") == 0 ||
                         _wcsicmp(desktopName.c_str(), L"Screen-saver") == 0);
        retryDxgiAfter = {};
      } else {
        CloseDesktop(inputDesk);
        return false;
      }
    } else {
      CloseDesktop(inputDesk);
    }
    return true;
  }

  bool initDxgi() {
    if (duplication)
      return true;
    if (Clock::now() < retryDxgiAfter)
      return false;
    releaseDxgi();

    D3D_FEATURE_LEVEL level{};
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        d3dDevice.GetAddressOf(), &level, d3dContext.GetAddressOf());
    if (FAILED(hr)) {
      retryDxgiAfter = Clock::now() + 2s;
      return false;
    }
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIOutput> output;
    ComPtr<IDXGIOutput1> output1;
    if (FAILED(d3dDevice.As(&dxgiDevice)) ||
        FAILED(dxgiDevice->GetParent(IID_PPV_ARGS(&adapter))) ||
        FAILED(adapter->EnumOutputs(0, &output)) ||
        FAILED(output.As(&output1)) ||
        FAILED(output1->DuplicateOutput(d3dDevice.Get(), &duplication))) {
      releaseDxgi();
      retryDxgiAfter = Clock::now() + 1s;
      return false;
    }
    DXGI_OUTDUPL_DESC desc{};
    duplication->GetDesc(&desc);
    dupWidth = desc.ModeDesc.Width;
    dupHeight = desc.ModeDesc.Height;
    return dupWidth > 0 && dupHeight > 0;
  }

  static void overlayCursor(HDC memDc, int originX, int originY) {
    CURSORINFO ci{};
    ci.cbSize = sizeof(ci);
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor)
      return;
    ICONINFO ii{};
    if (GetIconInfo(ci.hCursor, &ii)) {
      DrawIconEx(memDc, ci.ptScreenPos.x - int(ii.xHotspot) - originX,
                 ci.ptScreenPos.y - int(ii.yHotspot) - originY, ci.hCursor, 0,
                 0, 0, nullptr, DI_NORMAL);
      if (ii.hbmMask)
        DeleteObject(ii.hbmMask);
      if (ii.hbmColor)
        DeleteObject(ii.hbmColor);
    }
  }

  bool captureGdi(uint8_t *dest, size_t destCap, FrameInfo &out) {
    const int x = 0;
    const int y = 0;
    const int w = GetSystemMetrics(SM_CXSCREEN);
    const int h = GetSystemMetrics(SM_CYSCREEN);
    if (w <= 0 || h <= 0)
      return false;
    const uint32_t stride = uint32_t(w) * 4u;
    if (size_t(stride) * size_t(h) > destCap)
      return false;

    HDC screenDc = GetDC(nullptr);
    if (!screenDc)
      return false;
    HDC memDc = CreateCompatibleDC(screenDc);
    if (!memDc) {
      ReleaseDC(nullptr, screenDc);
      return false;
    }

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // top-down BGRA
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void *bits{};
    HBITMAP dib = CreateDIBSection(screenDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (dib && bits) {
      HGDIOBJ old = SelectObject(memDc, dib);
      if (BitBlt(memDc, 0, 0, w, h, screenDc, x, y, SRCCOPY | CAPTUREBLT)) {
        overlayCursor(memDc, x, y);
        std::memcpy(dest, bits, size_t(stride) * size_t(h));
        out.ok = true;
        out.secureDesktop = secureDesktop;
        out.width = uint32_t(w);
        out.height = uint32_t(h);
        out.stride = stride;
        out.seq = ++frameSeq;
        ok = true;
      }
      SelectObject(memDc, old);
      DeleteObject(dib);
    }
    DeleteDC(memDc);
    ReleaseDC(nullptr, screenDc);
    return ok;
  }

  bool copyStaging(uint8_t *dest, size_t destCap, FrameInfo &out) {
    if (!haveValidFrame || !staging || !dupWidth || !dupHeight)
      return false;
    const uint32_t stride = dupWidth * 4u;
    if (size_t(stride) * size_t(dupHeight) > destCap)
      return false;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(d3dContext->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
      return false;
    const uint8_t *src = static_cast<const uint8_t *>(mapped.pData);
    for (uint32_t row = 0; row < dupHeight; ++row)
      std::memcpy(dest + size_t(row) * stride,
                  src + size_t(row) * mapped.RowPitch, stride);
    d3dContext->Unmap(staging.Get(), 0);
    out.ok = true;
    out.secureDesktop = secureDesktop;
    out.width = dupWidth;
    out.height = dupHeight;
    out.stride = stride;
    out.seq = frameSeq ? frameSeq : ++frameSeq;
    return true;
  }

  bool captureDxgi(uint8_t *dest, size_t destCap, FrameInfo &out) {
    if (!initDxgi())
      return false;

    const int maxTries = haveValidFrame ? 1 : 3;
    for (int attempt = 0; attempt < maxTries; ++attempt) {
      DXGI_OUTDUPL_FRAME_INFO info{};
      ComPtr<IDXGIResource> resource;
      HRESULT hr = duplication->AcquireNextFrame(haveValidFrame ? 16 : 40, &info,
                                                 &resource);
      if (hr == DXGI_ERROR_WAIT_TIMEOUT)
        return copyStaging(dest, destCap, out);
      if (FAILED(hr)) {
        if (hr == DXGI_ERROR_ACCESS_LOST || hr == DXGI_ERROR_INVALID_CALL)
          releaseDxgi();
        return false;
      }

      struct ReleaseFrame {
        IDXGIOutputDuplication *d;
        ~ReleaseFrame() { d->ReleaseFrame(); }
      } guard{duplication.Get()};

      // On the initial AcquireNextFrame (or pointer-only metadata updates), DXGI
      // reports LastPresentTime == 0 and AccumulatedFrames == 0 with an empty
      // black surface. Skip it so we either wait for a real present or fall
      // back to GDI for an immediately valid frame.
      if (info.LastPresentTime.QuadPart == 0 && info.AccumulatedFrames == 0) {
        if (haveValidFrame)
          return copyStaging(dest, destCap, out);
        continue;
      }

      ComPtr<ID3D11Texture2D> tex;
      if (FAILED(resource.As(&tex)))
        return false;

      D3D11_TEXTURE2D_DESC desc{};
      tex->GetDesc(&desc);
      if (desc.Width == 0 || desc.Height == 0)
        return false;
      const uint32_t stride = desc.Width * 4u;
      if (size_t(stride) * size_t(desc.Height) > destCap)
        return false;

      if (!staging || dupWidth != desc.Width || dupHeight != desc.Height) {
        staging.Reset();
        haveValidFrame = false;
        D3D11_TEXTURE2D_DESC sdesc = desc;
        sdesc.Usage = D3D11_USAGE_STAGING;
        sdesc.BindFlags = 0;
        sdesc.MiscFlags = 0;
        sdesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(d3dDevice->CreateTexture2D(&sdesc, nullptr, &staging)))
          return false;
        dupWidth = desc.Width;
        dupHeight = desc.Height;
      }

      d3dContext->CopyResource(staging.Get(), tex.Get());
      D3D11_MAPPED_SUBRESOURCE mapped{};
      if (FAILED(d3dContext->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))
        return false;
      const uint8_t *src = static_cast<const uint8_t *>(mapped.pData);
      for (uint32_t row = 0; row < desc.Height; ++row)
        std::memcpy(dest + size_t(row) * stride,
                    src + size_t(row) * mapped.RowPitch, stride);
      d3dContext->Unmap(staging.Get(), 0);

      haveValidFrame = true;
      out.ok = true;
      out.secureDesktop = secureDesktop;
      out.width = desc.Width;
      out.height = desc.Height;
      out.stride = stride;
      out.seq = ++frameSeq;
      return true;
    }
    return false;
  }

  template <class Fn> auto runSync(Fn &&fn) {
    using Ret = decltype(fn());
    std::mutex doneMu;
    std::condition_variable doneCv;
    bool done = false;
    if constexpr (std::is_void_v<Ret>) {
      {
        std::lock_guard lock(mu);
        if (stopping)
          return;
        tasks.push([&] {
          fn();
          std::lock_guard dl(doneMu);
          done = true;
          doneCv.notify_one();
        });
      }
      cv.notify_one();
      std::unique_lock dl(doneMu);
      doneCv.wait(dl, [&] { return done; });
    } else {
      Ret result{};
      {
        std::lock_guard lock(mu);
        if (stopping)
          return result;
        tasks.push([&] {
          result = fn();
          std::lock_guard dl(doneMu);
          done = true;
          doneCv.notify_one();
        });
      }
      cv.notify_one();
      std::unique_lock dl(doneMu);
      doneCv.wait(dl, [&] { return done; });
      return result;
    }
  }

public:
  SecureDesktopEngine() {
    worker = std::thread([this] {
      for (;;) {
        std::function<void()> task;
        {
          std::unique_lock lock(mu);
          cv.wait(lock, [&] { return stopping || !tasks.empty(); });
          if (stopping && tasks.empty())
            break;
          task = std::move(tasks.front());
          tasks.pop();
        }
        try {
          task();
        } catch (...) {
        }
      }
      releaseDxgi();
      if (attachedDesk) {
        CloseDesktop(attachedDesk);
        attachedDesk = nullptr;
      }
    });
  }

  ~SecureDesktopEngine() {
    {
      std::lock_guard lock(mu);
      stopping = true;
    }
    cv.notify_all();
    if (worker.joinable())
      worker.join();
  }

  bool isSecureDesktop(bool &ok) {
    return runSync([&] {
      ok = syncDesktop();
      return secureDesktop;
    });
  }

  void detectSecureDialog(FrameInfo &out) {
    out.dialogX = out.dialogY = out.dialogW = out.dialogH = 0;
    out.dialogDpi = 0;
    if (!secureDesktop || !attachedDesk || !out.width || !out.height)
      return;
    const int fw = int(out.width);
    const int fh = int(out.height);
    struct Search {
      int fw{}, fh{};
      HWND fg{};
      HWND best{};
      RECT bestRect{};
      int bestScore{-1};
    } s{fw, fh, GetForegroundWindow(), nullptr, {}, -1};

    EnumDesktopWindows(
        attachedDesk,
        [](HWND h, LPARAM lp) -> BOOL {
          auto &st = *reinterpret_cast<Search *>(lp);
          if (!IsWindowVisible(h) || IsIconic(h))
            return TRUE;
          DWORD cloaked = 0;
          if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked,
                                              sizeof(cloaked))) &&
              cloaked)
            return TRUE;
          RECT r{};
          if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r,
                                           sizeof(r)))) {
            if (!GetWindowRect(h, &r))
              return TRUE;
          }
          const int w = r.right - r.left;
          const int hgt = r.bottom - r.top;
          if (w < 180 || hgt < 120)
            return TRUE;
          // Ignore full-screen backdrops / LogonUI lock screen.
          if (w >= st.fw * 9 / 10 && hgt >= st.fh * 9 / 10)
            return TRUE;
          // Must lie mostly inside primary display bounds.
          if (r.right <= 0 || r.bottom <= 0 || r.left >= st.fw || r.top >= st.fh)
            return TRUE;

          wchar_t cls[128]{};
          GetClassNameW(h, cls, 128);
          if (_wcsicmp(cls, L"IME") == 0 || _wcsicmp(cls, L"MSCTFIME UI") == 0)
            return TRUE;

          int score = 10;
          if (h == st.fg)
            score += 50;
          if (_wcsicmp(cls, L"Credential Dialog Xaml Host") == 0 ||
              _wcsicmp(cls, L"#32770") == 0 ||
              _wcsicmp(cls, L"ApplicationFrameWindow") == 0)
            score += 30;
          if (GetWindowTextLengthW(h) > 0)
            score += 10;
          if (score > st.bestScore) {
            st.bestScore = score;
            st.best = h;
            st.bestRect = r;
          }
          return TRUE;
        },
        reinterpret_cast<LPARAM>(&s));

    if (!s.best)
      return;
    const int x0 = std::clamp(int(s.bestRect.left), 0, fw - 2);
    const int y0 = std::clamp(int(s.bestRect.top), 0, fh - 2);
    const int x1 = std::clamp(int(s.bestRect.right), x0 + 2, fw);
    const int y1 = std::clamp(int(s.bestRect.bottom), y0 + 2, fh);
    const int cw = (x1 - x0) & ~1;
    const int ch = (y1 - y0) & ~1;
    if (cw < 180 || ch < 120)
      return;
    out.dialogX = x0;
    out.dialogY = y0;
    out.dialogW = cw;
    out.dialogH = ch;
    const UINT dpi = GetDpiForWindow(s.best);
    out.dialogDpi = dpi >= 72 && dpi <= 480 ? dpi : 96u;
  }

  FrameInfo grabFrame(uint8_t *dest, size_t destCap) {
    return runSync([&] {
      SetThreadExecutionState(ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED);
      FrameInfo out{};
      if (!syncDesktop())
        return out;
      if (!captureDxgi(dest, destCap, out))
        captureGdi(dest, destCap, out);
      if (out.ok)
        detectSecureDialog(out);
      return out;
    });
  }

  UINT sendInput(UINT count, const INPUT *items, ULONG tag) {
    return runSync([&]() -> UINT {
      if (!count || count > 64 || !syncDesktop())
        return 0;
      std::vector<INPUT> copy(items, items + count);
      for (auto &it : copy) {
        if (it.type == INPUT_MOUSE)
          it.mi.dwExtraInfo = tag;
        else if (it.type == INPUT_KEYBOARD)
          it.ki.dwExtraInfo = tag;
      }
      return SendInput(UINT(copy.size()), copy.data(), sizeof(INPUT));
    });
  }

  bool releaseAllKeys(ULONG tag) {
    return runSync([&] {
      if (!syncDesktop())
        return false;
      std::vector<INPUT> up;
      for (int vk : {VK_LSHIFT, VK_RSHIFT, VK_LCONTROL, VK_RCONTROL, VK_LMENU,
                     VK_RMENU, VK_LWIN, VK_RWIN}) {
        if (GetAsyncKeyState(vk) < 0) {
          INPUT i = zeph::keyInput(WORD(vk), false);
          i.ki.dwExtraInfo = tag;
          up.push_back(i);
        }
      }
      for (DWORD flag : {MOUSEEVENTF_LEFTUP, MOUSEEVENTF_RIGHTUP,
                         MOUSEEVENTF_MIDDLEUP}) {
        int vk = flag == MOUSEEVENTF_LEFTUP ? VK_LBUTTON
               : flag == MOUSEEVENTF_RIGHTUP ? VK_RBUTTON
                                             : VK_MBUTTON;
        if (GetAsyncKeyState(vk) < 0) {
          INPUT i{};
          i.type = INPUT_MOUSE;
          i.mi.dwFlags = flag;
          i.mi.dwExtraInfo = tag;
          up.push_back(i);
        }
      }
      if (!up.empty())
        SendInput(UINT(up.size()), up.data(), sizeof(INPUT));
      return true;
    });
  }

  bool activateWindow(HWND hwnd) {
    return runSync([&] {
      if (!hwnd || !syncDesktop() || secureDesktop || !IsWindow(hwnd))
        return false;
      if (IsIconic(hwnd))
        ShowWindowAsync(hwnd, SW_RESTORE);
      return SetForegroundWindow(hwnd) != FALSE || GetForegroundWindow() == hwnd;
    });
  }

  bool resizeWindow(HWND hwnd, int x, int y, int w, int h) {
    return runSync([&] {
      if (!hwnd || !syncDesktop() || secureDesktop || !IsWindow(hwnd) || w < 64 || h < 64)
        return false;
      return SetWindowPos(hwnd, nullptr, x, y, w, h,
                          SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
    });
  }

  bool closeWindow(HWND hwnd) {
    return runSync([&] {
      if (!hwnd || !syncDesktop() || secureDesktop || !IsWindow(hwnd))
        return false;
      return PostMessageW(hwnd, WM_CLOSE, 0, 0) != FALSE;
    });
  }
};

// ---------------------------------------------------------------------------
// Pre-Login / Boot-to-Login Standby Host (runs inside --system-helper when
// no unlocked user ZephpaneHost is running yet).
// Accepts ONLY already-saved personal devices, renders Winlogon screen,
// accepts mouse/keyboard/Ctrl+Alt+Del, and hands off seamlessly upon unlock.
// ---------------------------------------------------------------------------
std::wstring sha256HexUpper(const std::string &input) {
  BCRYPT_ALG_HANDLE alg{};
  BCRYPT_HASH_HANDLE hash{};
  if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
    return {};
  std::array<uint8_t, 32> digest{};
  bool ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
            BCryptHashData(hash,
                           reinterpret_cast<PUCHAR>(const_cast<char *>(input.data())),
                           ULONG(input.size()), 0) == 0 &&
            BCryptFinishHash(hash, digest.data(), ULONG(digest.size()), 0) == 0;
  if (hash)
    BCryptDestroyHash(hash);
  BCryptCloseAlgorithmProvider(alg, 0);
  if (!ok)
    return {};
  auto h = zeph::hex(digest.data(), digest.size());
  return {h.begin(), h.end()};
}

void announcePreLoginLan(const std::wstring &address, const zeph::DeviceKey &key) {
  const auto colon = address.find(L':');
  if (colon == address.npos)
    return;
  sockaddr_in local{};
  local.sin_family = AF_INET;
  if (InetPtonW(AF_INET, address.substr(0, colon).c_str(), &local.sin_addr) != 1)
    return;
  const uint32_t ipv4 = ntohl(local.sin_addr.s_addr);
  if ((ipv4 >> 24) != 10 && (ipv4 >> 20) != 0xac1 && (ipv4 >> 16) != 0xc0a8)
    return;
  const auto port = std::stoul(address.substr(colon + 1));
  if (port < 1024 || port > 65535)
    return;
  SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (sock == INVALID_SOCKET)
    return;
  BOOL yes = TRUE;
  int ttl = 1;
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_port = htons(48733);
  to.sin_addr.s_addr = INADDR_BROADCAST;
  if (bind(sock, reinterpret_cast<const sockaddr *>(&local), sizeof(local)) == 0 &&
      setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char *>(&yes), sizeof(yes)) == 0 &&
      setsockopt(sock, IPPROTO_IP, IP_TTL, reinterpret_cast<const char *>(&ttl), sizeof(ttl)) == 0) {
    const auto packet = zeph::lan::presence(key, ipv4, uint16_t(port), zeph::utcSeconds());
    sendto(sock, reinterpret_cast<const char *>(packet.data()), int(packet.size()),
           0, reinterpret_cast<const sockaddr *>(&to), sizeof(to));
  }
  closesocket(sock);
}

std::string loadOrCreateDeviceId(const std::filesystem::path &dir) {
  std::ifstream in(dir / L"device-id.txt");
  std::string id;
  std::getline(in, id);
  if (!id.empty())
    return id;
  GUID g{};
  if (SUCCEEDED(CoCreateGuid(&g))) {
    wchar_t buf[40]{};
    if (StringFromGUID2(g, buf, 40)) {
      id = winrt::to_string(buf);
      writePlainAtomic(dir / L"device-id.txt", id);
    }
  }
  return id;
}

bool hasPersonalGrant(const zeph::LocalTrust &trust) {
  const auto now = zeph::utcSeconds();
  for (const auto &[k, g] : trust.entries) {
    if (g.personal() && g.valid(now))
      return true;
  }
  return false;
}

struct PreLoginAccountConfig {
  std::wstring origin, pin, login, mode, node, device, receipt;
  bool valid() const {
    return !origin.empty() && !pin.empty() && !login.empty() &&
           !device.empty() && receipt.size() == 46;
  }
};

PreLoginAccountConfig loadPreLoginAccount(const std::filesystem::path &dir) {
  PreLoginAccountConfig cfg;
  try {
    auto raw = readPrivate(dir / L"account-login.dat");
    if (raw.empty())
      return {};
    J obj{nullptr};
    const bool parsed = J::TryParse(winrt::to_hstring(raw), obj);
    SecureZeroMemory(raw.data(), raw.size());
    if (!parsed || obj.GetNamedNumber(L"version", 0) != 1)
      return {};
    cfg.origin = obj.GetNamedString(L"origin", L"");
    cfg.pin = obj.GetNamedString(L"pin", L"");
    cfg.login = obj.GetNamedString(L"login", L"");
    cfg.mode = obj.GetNamedString(L"mode", L"automatic");
    cfg.node = obj.GetNamedString(L"node", L"");
    cfg.device = obj.GetNamedString(L"device", L"");
    cfg.receipt = obj.GetNamedString(L"receipt", L"");
    const auto until = int64_t(obj.GetNamedNumber(L"until", 0));
    if (until > 0 && until <= zeph::utcSeconds())
      return {};
    return cfg.valid() ? cfg : PreLoginAccountConfig{};
  } catch (...) {
    return {};
  }
}

void injectPreLoginInput(SecureDesktopEngine &engine, const J &j, int width,
                         int height, HANDLE sasEvent) {
  const auto action = std::wstring(j.GetNamedString(L"action", L""));
  if (action == L"sas") {
    if (sasEvent)
      SetEvent(sasEvent);
    return;
  }
  if (action == L"move" || action == L"down" || action == L"up" ||
      action == L"wheel" || action == L"zoom") {
    const double rx = j.GetNamedNumber(L"x", -1);
    const double ry = j.GetNamedNumber(L"y", -1);
    if (rx >= 0 && ry >= 0 && width > 0 && height > 0) {
      const LONG px = LONG(std::clamp(rx, 0.0, 1.0) * double(width - 1));
      const LONG py = LONG(std::clamp(ry, 0.0, 1.0) * double(height - 1));
      INPUT move{};
      if (zeph::pointerMove(POINT{px, py}, move))
        engine.sendInput(1, &move, 0);
    }
    if (action == L"down" || action == L"up") {
      const int which = int(j.GetNamedNumber(L"button", 0));
      INPUT btn{};
      if (zeph::buttonInput(action == L"down", which, btn))
        engine.sendInput(1, &btn, 0);
    } else if (action == L"wheel") {
      INPUT w{};
      w.type = INPUT_MOUSE;
      w.mi.dwFlags = j.GetNamedBoolean(L"horizontal", false)
                         ? MOUSEEVENTF_HWHEEL
                         : MOUSEEVENTF_WHEEL;
      const double delta = std::clamp(j.GetNamedNumber(L"delta", 0), -1200.0, 1200.0);
      w.mi.mouseData = DWORD(LONG(delta));
      engine.sendInput(1, &w, 0);
    }
    return;
  }
  if (action == L"key") {
    const auto vk = WORD(j.GetNamedNumber(L"vk", 0));
    const bool down = j.GetNamedBoolean(L"down", false);
    if (vk > 0 && vk < 256) {
      INPUT ki = zeph::keyInput(vk, down);
      engine.sendInput(1, &ki, 0);
    }
    return;
  }
  if (action == L"text") {
    const auto text = std::wstring(j.GetNamedString(L"text", L""));
    if (text.empty() || text.size() > 256)
      return;
    std::vector<INPUT> batch;
    batch.reserve(text.size() * 2);
    for (wchar_t ch : text) {
      INPUT d{};
      d.type = INPUT_KEYBOARD;
      d.ki.wScan = ch;
      d.ki.dwFlags = KEYEVENTF_UNICODE;
      INPUT u = d;
      u.ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
      batch.push_back(d);
      batch.push_back(u);
      if (batch.size() >= 60) {
        engine.sendInput(UINT(batch.size()), batch.data(), 0);
        batch.clear();
      }
    }
    if (!batch.empty())
      engine.sendInput(UINT(batch.size()), batch.data(), 0);
  }
}

void runPreLoginPeer(std::unique_ptr<zeph::Peer> peer,
                     std::shared_ptr<zeph::ServiceClient> account,
                     const std::filesystem::path &stateDir,
                     const zeph::LocalTrust &trust,
                     const std::string &deviceId,
                     const std::wstring &lanAddress,
                     const zeph::DeviceKey *lanKey,
                     SecureDesktopEngine &engine,
                     HANDLE stopEvent,
                     HANDLE userActiveEvent,
                     HANDLE sasEvent) {
  auto signaled = [](HANDLE h) {
    return h && WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
  };

  std::vector<uint8_t> frameBuf(maxFrameBytes);
  bool approved = false;
  bool published = false;
  uint64_t epoch = 1, revision = 0, geom = 1;
  int width = 1920, height = 1080;
  auto nextAnnounce = Clock::now();
  auto nextFrame = Clock::now();
  zeph::ControlGate preGate;
  zeph::InputPulse prePulse;

  auto sendJson = [&](const J &obj) {
    peer->send(winrt::to_string(obj.Stringify()));
  };

  while (!signaled(stopEvent)) {
    if (signaled(userActiveEvent)) {
      if (approved)
        peer->finish(R"({"type":"handoffToUser"})");
      engine.releaseAllKeys(0);
      return;
    }

    const auto now = Clock::now();
    if (!approved && !account && lanKey && !lanAddress.empty() && now >= nextAnnounce) {
      announcePreLoginLan(lanAddress, *lanKey);
      nextAnnounce = now + 1300ms;
    }

    auto events = account ? account->pump(*peer) : peer->poll();
    for (const auto &e : events) {
      if (e.kind == zeph::Event::Fault) {
        engine.releaseAllKeys(0);
        return;
      }
      if (e.kind == zeph::Event::Pair && !approved) {
        // Accept ONLY saved personal devices on pre-login/lock screen.
        const auto remoteKey = peer->remoteKey();
        const auto utc = zeph::utcSeconds();
        zeph::LocalGrant grant;
        if (account) {
          grant = trust.personalOffer(account->peerIdentity(), utc);
        } else {
          auto it = trust.entries.find(remoteKey);
          if (it != trust.entries.end() && it->second.valid(utc) && it->second.personal())
            grant = it->second;
        }
        if (!grant.personal() || !(grant.rights & zeph::Input)) {
          peer->finish(R"({"type":"pairRequired"})");
          return;
        }
        continue;
      }
      if (e.kind == zeph::Event::Control) {
        J j{nullptr};
        if (!J::TryParse(winrt::to_hstring(e.text), j))
          continue;
        if (!approved) {
          if (j.GetNamedString(L"action", L"") != L"confirm")
            continue;
          const bool watch = j.GetNamedBoolean(L"viewOnly", false);
          const bool quick = j.GetNamedBoolean(L"quick", false);
          const bool personal = j.GetNamedBoolean(L"personal", false);
          if (watch || !quick || !personal || j.HasKey(L"agentMask") || j.HasKey(L"agentNonce")) {
            peer->finish(R"({"type":"desktopUnavailable"})");
            return;
          }
          const auto utc = zeph::utcSeconds();
          zeph::LocalGrant grant;
          if (account) {
            grant = trust.personalOffer(account->peerIdentity(), utc);
          } else {
            auto it = trust.entries.find(peer->remoteKey());
            if (it != trust.entries.end() && it->second.valid(utc) && it->second.personal())
              grant = it->second;
          }
          if (!grant.personal() || !(grant.rights & zeph::Input)) {
            peer->finish(R"({"type":"pairRequired"})");
            return;
          }

          approved = true;
          auto firstFrame = engine.grabFrame(frameBuf.data(), frameBuf.size());
          if (firstFrame.ok && firstFrame.width > 0 && firstFrame.height > 0) {
            width = int(firstFrame.width);
            height = int(firstFrame.height);
          }

          J reset;
          reset.Insert(L"type", JV::CreateStringValue(L"reset"));
          reset.Insert(L"epoch", JV::CreateNumberValue(double(epoch)));
          reset.Insert(L"revision", JV::CreateNumberValue(double(++revision)));
          reset.Insert(L"device", JV::CreateStringValue(winrt::to_hstring(deviceId)));
          reset.Insert(L"mode", JV::CreateStringValue(L"desktop"));
          reset.Insert(L"remembered", JV::CreateBooleanValue(true));
          reset.Insert(L"retained", JV::CreateBooleanValue(false));
          reset.Insert(L"quickEntry", JV::CreateBooleanValue(true));
          reset.Insert(L"viewOnly", JV::CreateBooleanValue(false));
          reset.Insert(L"personal", JV::CreateBooleanValue(true));
          reset.Insert(L"secureDesktop", JV::CreateBooleanValue(true));
          reset.Insert(L"sas", JV::CreateBooleanValue(true));
          reset.Insert(L"trustDays", JV::CreateNumberValue(double(grant.days)));
          reset.Insert(L"trustScope", JV::CreateNumberValue(double(grant.rights)));
          reset.Insert(L"rights", JV::CreateNumberValue(double(zeph::Desktop | zeph::Input)));
          reset.Insert(L"pointerVersion", JV::CreateNumberValue(1));
          reset.Insert(L"mediaVersion", JV::CreateNumberValue(2));
          reset.Insert(L"inputVersion", JV::CreateNumberValue(1));
          reset.Insert(L"paused", JV::CreateBooleanValue(false));
          if (!account && !lanAddress.empty())
            reset.Insert(L"hostEndpoint", JV::CreateStringValue(lanAddress));
          sendJson(reset);

          J disp;
          disp.Insert(L"type", JV::CreateStringValue(L"display"));
          disp.Insert(L"epoch", JV::CreateNumberValue(double(epoch)));
          disp.Insert(L"revision", JV::CreateNumberValue(double(++revision)));
          disp.Insert(L"display", JV::CreateStringValue(L"\\\\.\\DISPLAY1"));
          disp.Insert(L"primary", JV::CreateBooleanValue(true));
          disp.Insert(L"x", JV::CreateNumberValue(0));
          disp.Insert(L"y", JV::CreateNumberValue(0));
          disp.Insert(L"width", JV::CreateNumberValue(double(width)));
          disp.Insert(L"height", JV::CreateNumberValue(double(height)));
          disp.Insert(L"dpi", JV::CreateNumberValue(96));
          sendJson(disp);

          J src;
          src.Insert(L"type", JV::CreateStringValue(L"source"));
          src.Insert(L"epoch", JV::CreateNumberValue(double(epoch)));
          src.Insert(L"revision", JV::CreateNumberValue(double(++revision)));
          src.Insert(L"id", JV::CreateNumberValue(1));
          src.Insert(L"track", JV::CreateNumberValue(1));
          src.Insert(L"avc", JV::CreateBooleanValue(false));
          src.Insert(L"geometry", JV::CreateNumberValue(1));
          src.Insert(L"app", JV::CreateStringValue(L""));
          src.Insert(L"display", JV::CreateStringValue(L"\\\\.\\DISPLAY1"));
          src.Insert(L"title", JV::CreateStringValue(L"Windows 安全桌面"));
          src.Insert(L"x", JV::CreateNumberValue(0));
          src.Insert(L"y", JV::CreateNumberValue(0));
          src.Insert(L"width", JV::CreateNumberValue(double(width)));
          src.Insert(L"height", JV::CreateNumberValue(double(height)));
          src.Insert(L"dpi", JV::CreateNumberValue(96));
          src.Insert(L"owner", JV::CreateNumberValue(0));
          sendJson(src);

          published = peer->publish(1, zeph::VideoCodec::VP8, true);
          if (published)
            peer->configureVideo(1, 30, 6000, false);
          if (published && firstFrame.ok)
            peer->push(1, width, height, frameBuf.data(), int(firstFrame.stride));
          prePulse.begin(!account, GetTickCount64());
          nextFrame = Clock::now() + 33ms;
          continue;
        }

        const auto action = std::wstring(j.GetNamedString(L"action", L""));
        if (action == L"goodbye") {
          engine.releaseAllKeys(0);
          return;
        }
        if (action == L"pulse") {
          prePulse.echo(preGate, uint64_t(j.GetNamedNumber(L"token", 0)),
                        GetTickCount64());
          continue;
        }
        if (action == L"interest" || action == L"video")
          continue;
        bool ok = true;
        if (action == L"blur") {
          engine.releaseAllKeys(0);
        } else if (action != L"activate" && action != L"followFocus") {
          injectPreLoginInput(engine, j, width, height, sasEvent);
        }
        if (j.HasKey(L"op")) {
          J ack;
          ack.Insert(L"type", JV::CreateStringValue(L"ack"));
          ack.Insert(L"epoch", JV::CreateNumberValue(double(epoch)));
          ack.Insert(L"revision", JV::CreateNumberValue(double(++revision)));
          ack.Insert(L"op", JV::CreateNumberValue(j.GetNamedNumber(L"op", 0)));
          ack.Insert(L"id", JV::CreateNumberValue(1));
          ack.Insert(L"action", JV::CreateStringValue(action));
          ack.Insert(L"ok", JV::CreateBooleanValue(ok));
          if (action == L"activate" || action == L"followFocus") {
            ack.Insert(L"target", JV::CreateNumberValue(1));
            ack.Insert(L"targetTrack", JV::CreateNumberValue(1));
            ack.Insert(L"targetGeometry", JV::CreateNumberValue(double(geom)));
          }
          sendJson(ack);
        }
      }
    }

    if (approved && published && now >= nextFrame) {
      auto fi = engine.grabFrame(frameBuf.data(), frameBuf.size());
      if (fi.ok && fi.width > 0 && fi.height > 0) {
        if (int(fi.width) != width || int(fi.height) != height) {
          width = int(fi.width);
          height = int(fi.height);
          J src;
          src.Insert(L"type", JV::CreateStringValue(L"source"));
          src.Insert(L"epoch", JV::CreateNumberValue(double(epoch)));
          src.Insert(L"revision", JV::CreateNumberValue(double(++revision)));
          src.Insert(L"id", JV::CreateNumberValue(1));
          src.Insert(L"track", JV::CreateNumberValue(1));
          src.Insert(L"avc", JV::CreateBooleanValue(false));
          src.Insert(L"geometry", JV::CreateNumberValue(double(++geom)));
          src.Insert(L"app", JV::CreateStringValue(L""));
          src.Insert(L"display", JV::CreateStringValue(L"\\\\.\\DISPLAY1"));
          src.Insert(L"title", JV::CreateStringValue(L"Windows 安全桌面"));
          src.Insert(L"x", JV::CreateNumberValue(0));
          src.Insert(L"y", JV::CreateNumberValue(0));
          src.Insert(L"width", JV::CreateNumberValue(double(width)));
          src.Insert(L"height", JV::CreateNumberValue(double(height)));
          src.Insert(L"dpi", JV::CreateNumberValue(96));
          src.Insert(L"owner", JV::CreateNumberValue(0));
          sendJson(src);
        }
        peer->push(1, width, height, frameBuf.data(), int(fi.stride));
      }
      nextFrame = now + 33ms;
    }

    if (approved) {
      if (auto tok = prePulse.poll(preGate, GetTickCount64())) {
        J p;
        p.Insert(L"type", JV::CreateStringValue(L"pulse"));
        p.Insert(L"epoch", JV::CreateNumberValue(double(epoch)));
        p.Insert(L"revision", JV::CreateNumberValue(double(++revision)));
        p.Insert(L"token", JV::CreateNumberValue(double(tok)));
        p.Insert(L"confirmed", JV::CreateNumberValue(double(prePulse.confirmed())));
        p.Insert(L"timeoutMs", JV::CreateNumberValue(double(prePulse.timeoutMs())));
        sendJson(p);
      }
    }

    std::this_thread::sleep_for(approved ? 10ms : 30ms);
  }
  engine.releaseAllKeys(0);
}

void runPreLoginLoop(const std::filesystem::path &machineDir,
                     SecureDesktopEngine &engine,
                     HANDLE stopEvent,
                     HANDLE userActiveEvent,
                     HANDLE preloginIdleEvent,
                     HANDLE sasEvent) {
  auto signaled = [](HANDLE h) {
    return h && WaitForSingleObject(h, 0) == WAIT_OBJECT_0;
  };
  WSADATA wsa{};
  const bool wsaStarted = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;

  while (!signaled(stopEvent)) {
    if (signaled(userActiveEvent)) {
      if (preloginIdleEvent)
        SetEvent(preloginIdleEvent);
      HANDLE waits[]{stopEvent, userActiveEvent};
      WaitForSingleObject(stopEvent, 250);
      continue;
    }

    // Load machine-scoped LAN trust & optional self-hosted account login.
    zeph::LocalTrust lanTrust, acctTrust;
    std::unique_ptr<zeph::DeviceKey> lanKey;
    PreLoginAccountConfig acctCfg;
    try {
      if (std::filesystem::exists(machineDir / L"lan-device.dat") &&
          std::filesystem::exists(machineDir / L"lan-trust.dat")) {
        lanTrust = loadTrust(machineDir, TrustDomain::Lan);
        if (hasPersonalGrant(lanTrust))
          lanKey = loadHostKey(machineDir, {}, false);
      }
    } catch (...) {
      lanKey.reset();
    }
    try {
      acctCfg = loadPreLoginAccount(machineDir);
      if (acctCfg.valid() && std::filesystem::exists(machineDir / L"service-grants.dat"))
        acctTrust = loadTrust(machineDir, TrustDomain::Account);
    } catch (...) {
      acctCfg = {};
    }

    const bool canLan = lanKey != nullptr;
    const bool canAcct = acctCfg.valid();
    if (!canLan && !canAcct) {
      if (preloginIdleEvent)
        SetEvent(preloginIdleEvent);
      WaitForSingleObject(stopEvent, 1000);
      continue;
    }

    if (preloginIdleEvent)
      ResetEvent(preloginIdleEvent);

    const std::string deviceId = loadOrCreateDeviceId(machineDir);
    const std::wstring lanEndpoint = Workspace::localEndpoint();

    // Start self-hosted account standby if configured (allows WAN boot-login!).
    std::shared_ptr<zeph::ServiceClient> accountClient;
    if (canAcct) {
      try {
        const auto prof = sha256HexUpper(
            winrt::to_string(acctCfg.pin) + "\n" + winrt::to_string(acctCfg.login));
        auto acctKey = loadHostKey(machineDir, prof, false);
        J cfg;
        cfg.Insert(L"origin", JV::CreateStringValue(acctCfg.origin));
        cfg.Insert(L"pin", JV::CreateStringValue(acctCfg.pin));
        cfg.Insert(L"login", JV::CreateStringValue(acctCfg.login));
        cfg.Insert(L"resume", JV::CreateStringValue(acctCfg.receipt));
        cfg.Insert(L"device", JV::CreateStringValue(acctCfg.device));
        cfg.Insert(L"mode", JV::CreateStringValue(acctCfg.mode));
        cfg.Insert(L"node", JV::CreateStringValue(acctCfg.node));
        cfg.Insert(L"rights", JV::CreateNumberValue(double(zeph::knownRights)));
        auto args = winrt::to_string(cfg.Stringify());
        accountClient = std::make_shared<zeph::ServiceClient>(
            true, std::move(acctKey), args, false, true);
        SecureZeroMemory(args.data(), args.size());
      } catch (...) {
        accountClient.reset();
      }
    }

    std::unique_ptr<zeph::Peer> lanPeer;
    if (canLan && !lanEndpoint.empty()) {
      try {
        lanPeer = std::make_unique<zeph::Peer>(
            true, winrt::to_string(lanEndpoint), *lanKey);
      } catch (...) {
        lanPeer.reset();
      }
    }

    if (!lanPeer && !accountClient) {
      if (preloginIdleEvent)
        SetEvent(preloginIdleEvent);
      WaitForSingleObject(stopEvent, 1500);
      continue;
    }

    auto nextAnnounce = Clock::now();
    bool handled = false;
    while (!signaled(stopEvent) && !signaled(userActiveEvent) && !handled) {
      const auto now = Clock::now();
      if (lanPeer && lanKey && !lanEndpoint.empty() && now >= nextAnnounce) {
        announcePreLoginLan(lanEndpoint, *lanKey);
        nextAnnounce = now + 1300ms;
      }

      if (lanPeer) {
        auto events = lanPeer->poll();
        bool fault = false, paired = false;
        for (const auto &e : events) {
          if (e.kind == zeph::Event::Fault)
            fault = true;
          else if (e.kind == zeph::Event::Pair)
            paired = true;
        }
        if (fault) {
          lanPeer.reset();
          break;
        }
        if (paired) {
          accountClient.reset();
          runPreLoginPeer(std::move(lanPeer), nullptr, machineDir, lanTrust,
                          deviceId, lanEndpoint, lanKey.get(), engine,
                          stopEvent, userActiveEvent, sasEvent);
          handled = true;
          break;
        }
      }

      if (accountClient) {
        auto statusText = accountClient->poll();
        if (accountClient->ready()) {
          lanPeer.reset();
          auto peer = accountClient->attach();
          if (peer) {
            runPreLoginPeer(std::move(peer), accountClient, machineDir,
                            acctTrust, deviceId, lanEndpoint, nullptr,
                            engine, stopEvent, userActiveEvent, sasEvent);
          }
          handled = true;
          break;
        }
        if (!accountClient->error().empty()) {
          accountClient.reset();
          if (!lanPeer)
            break;
        }
        if (!statusText.empty()) {
          J st{nullptr};
          if (J::TryParse(winrt::to_hstring(statusText), st) &&
              st.HasKey(L"incoming")) {
            auto inc = st.GetNamedObject(L"incoming", nullptr);
            if (inc) {
              const auto sess = std::wstring(inc.GetNamedString(L"id", L""));
              const auto binding = winrt::to_string(inc.GetNamedString(L"binding", L""));
              const bool personalReq = inc.GetNamedBoolean(L"personal", false);
              const bool tempReq = inc.GetNamedBoolean(L"temporary", false);
              const auto requested = uint32_t(inc.GetNamedNumber(L"requested", 0));
              const auto mask = uint32_t(inc.GetNamedNumber(L"mask", 0));
              if (!sess.empty()) {
                const auto utc = zeph::utcSeconds();
                const auto limit = (!tempReq && personalReq && !binding.empty())
                                       ? acctTrust.personalLimit(binding, utc, requested, mask)
                                       : 0u;
                J cmd;
                if (limit && (limit & zeph::Input)) {
                  cmd.Insert(L"op", JV::CreateStringValue(L"accept"));
                  cmd.Insert(L"session", JV::CreateStringValue(sess));
                  cmd.Insert(L"limit", JV::CreateNumberValue(double(limit)));
                } else {
                  cmd.Insert(L"op", JV::CreateStringValue(L"reject"));
                  cmd.Insert(L"session", JV::CreateStringValue(sess));
                }
                accountClient->command(winrt::to_string(cmd.Stringify()));
              }
            }
          }
        }
      }

      std::this_thread::sleep_for(35ms);
    }

    lanPeer.reset();
    accountClient.reset();
    if (preloginIdleEvent)
      SetEvent(preloginIdleEvent);
    if (!signaled(stopEvent) && !signaled(userActiveEvent))
      WaitForSingleObject(stopEvent, 400);
  }

  if (preloginIdleEvent)
    SetEvent(preloginIdleEvent);
  if (wsaStarted)
    WSACleanup();
}

std::mutex activeMutex;
std::unique_ptr<Client> activeBridge;
std::wstring activeNonce;
ULONG activeTag = 0;
std::filesystem::path activeStateDir;
Clock::time_point nextReconnectAttempt{};

} // namespace

// ---------------------------------------------------------------------------
// Bridge Client (used inside user-session ZephpaneHost.exe)
// ---------------------------------------------------------------------------
bool Client::connect(std::wstring_view bridgeNonce, ULONG remoteTag,
                     int maxAttempts) {
  std::lock_guard lock(mu);
  if (!validNonce(bridgeNonce))
    return false;
  if (pipe != INVALID_HANDLE_VALUE) {
    CloseHandle(pipe);
    pipe = INVALID_HANDLE_VALUE;
  }
  if (frameView) {
    UnmapViewOfFile(frameView);
    frameView = nullptr;
  }
  if (frameMap) {
    CloseHandle(frameMap);
    frameMap = nullptr;
  }

  const auto pName = pipeName(bridgeNonce);
  const int tries = maxAttempts > 0 ? maxAttempts : 1;
  HANDLE p = INVALID_HANDLE_VALUE;
  for (int attempt = 0; attempt < tries; ++attempt) {
    p = CreateFileW(pName.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                    OPEN_EXISTING, 0, nullptr);
    if (p != INVALID_HANDLE_VALUE)
      break;
    if (GetLastError() == ERROR_PIPE_BUSY)
      WaitNamedPipeW(pName.c_str(), 250);
    else
      std::this_thread::sleep_for(100ms);
  }
  if (p == INVALID_HANDLE_VALUE)
    return false;
  if (!verifySystemOwner(p)) {
    CloseHandle(p);
    return false;
  }

  const auto mName = frameMapName(bridgeNonce);
  HANDLE m = OpenFileMappingW(FILE_MAP_READ | READ_CONTROL, FALSE, mName.c_str());
  if (!m || !verifySystemOwner(m)) {
    if (m)
      CloseHandle(m);
    CloseHandle(p);
    return false;
  }
  auto *view = static_cast<uint8_t *>(
      MapViewOfFile(m, FILE_MAP_READ, 0, 0, maxFrameBytes));
  if (!view) {
    CloseHandle(m);
    CloseHandle(p);
    return false;
  }

  pipe = p;
  frameMap = m;
  frameView = view;
  nonce = std::wstring(bridgeNonce);
  tag = remoteTag;

  HelloReq req{remoteTag};
  BoolResp resp{};
  uint32_t outSize = 0;
  if (!transact(uint32_t(Op::Hello), &req, sizeof(req), &resp, sizeof(resp), outSize) ||
      outSize != sizeof(resp) || !resp.ok) {
    close();
    return false;
  }
  return true;
}

void Client::close() {
  std::lock_guard lock(mu);
  if (pipe != INVALID_HANDLE_VALUE) {
    CloseHandle(pipe);
    pipe = INVALID_HANDLE_VALUE;
  }
  if (frameView) {
    UnmapViewOfFile(frameView);
    frameView = nullptr;
  }
  if (frameMap) {
    CloseHandle(frameMap);
    frameMap = nullptr;
  }
  nonce.clear();
}

bool Client::connected() const {
  std::lock_guard lock(mu);
  return pipe != INVALID_HANDLE_VALUE && frameView != nullptr;
}

bool Client::transact(uint32_t op, const void *req, uint32_t reqSize,
                      void *resp, uint32_t respCap, uint32_t &respOut) {
  if (pipe == INVALID_HANDLE_VALUE)
    return false;
  Header h{op, reqSize};
  if (!writeAll(pipe, &h, sizeof(h)) ||
      (reqSize && !writeAll(pipe, req, reqSize))) {
    CloseHandle(pipe);
    pipe = INVALID_HANDLE_VALUE;
    return false;
  }
  Header rh{};
  if (!readAll(pipe, &rh, sizeof(rh)) || rh.op != op || rh.size > respCap ||
      (rh.size && !readAll(pipe, resp, rh.size))) {
    CloseHandle(pipe);
    pipe = INVALID_HANDLE_VALUE;
    return false;
  }
  respOut = rh.size;
  return true;
}

bool Client::querySecureDesktop(bool &isSecure) {
  std::lock_guard lock(mu);
  DesktopInfoResp resp{};
  uint32_t outSize = 0;
  if (!transact(uint32_t(Op::DesktopInfo), nullptr, 0, &resp, sizeof(resp), outSize) ||
      outSize != sizeof(resp) || !resp.ok)
    return false;
  isSecure = resp.secureDesktop != 0;
  return true;
}

UINT Client::sendInput(UINT count, const INPUT *items, ULONG remoteTag) {
  std::lock_guard lock(mu);
  if (!count || count > 64 || !items || pipe == INVALID_HANDLE_VALUE)
    return 0;
  std::vector<uint8_t> buf(sizeof(SendInputReq) + count * sizeof(INPUT));
  SendInputReq hdr{remoteTag ? remoteTag : tag, count};
  std::memcpy(buf.data(), &hdr, sizeof(hdr));
  std::memcpy(buf.data() + sizeof(hdr), items, count * sizeof(INPUT));
  SendInputResp resp{};
  uint32_t outSize = 0;
  if (!transact(uint32_t(Op::SendInput), buf.data(), uint32_t(buf.size()),
                &resp, sizeof(resp), outSize) ||
      outSize != sizeof(resp))
    return 0;
  return resp.sent;
}

bool Client::grabFrame(
    FrameInfo &info,
    const std::function<void(const uint8_t *, int, int, int)> &consume) {
  std::lock_guard lock(mu);
  info = {};
  if (pipe == INVALID_HANDLE_VALUE || !frameView)
    return false;
  GrabFrameResp resp{};
  uint32_t outSize = 0;
  if (!transact(uint32_t(Op::GrabFrame), nullptr, 0, &resp, sizeof(resp), outSize) ||
      outSize != sizeof(resp) || !resp.ok || !resp.width || !resp.height ||
      size_t(resp.stride) * size_t(resp.height) > maxFrameBytes)
    return false;
  info.ok = true;
  info.secureDesktop = resp.secureDesktop != 0;
  info.width = resp.width;
  info.height = resp.height;
  info.stride = resp.stride;
  info.seq = resp.seq;
  info.dialogX = resp.dialogX;
  info.dialogY = resp.dialogY;
  info.dialogW = resp.dialogW;
  info.dialogH = resp.dialogH;
  info.dialogDpi = resp.dialogDpi;
  if (consume)
    consume(frameView, int(resp.width), int(resp.height), int(resp.stride));
  return true;
}

bool Client::activateWindow(HWND hwnd) {
  std::lock_guard lock(mu);
  WindowOpReq req{reinterpret_cast<uint64_t>(hwnd), 0, 0, 0, 0};
  BoolResp resp{};
  uint32_t outSize = 0;
  return transact(uint32_t(Op::ActivateWindow), &req, sizeof(req), &resp,
                  sizeof(resp), outSize) &&
         outSize == sizeof(resp) && resp.ok != 0;
}

bool Client::resizeWindow(HWND hwnd, int x, int y, int w, int h) {
  std::lock_guard lock(mu);
  WindowOpReq req{reinterpret_cast<uint64_t>(hwnd), x, y, w, h};
  BoolResp resp{};
  uint32_t outSize = 0;
  return transact(uint32_t(Op::ResizeWindow), &req, sizeof(req), &resp,
                  sizeof(resp), outSize) &&
         outSize == sizeof(resp) && resp.ok != 0;
}

bool Client::closeWindow(HWND hwnd) {
  std::lock_guard lock(mu);
  WindowOpReq req{reinterpret_cast<uint64_t>(hwnd), 0, 0, 0, 0};
  BoolResp resp{};
  uint32_t outSize = 0;
  return transact(uint32_t(Op::CloseWindow), &req, sizeof(req), &resp,
                  sizeof(resp), outSize) &&
         outSize == sizeof(resp) && resp.ok != 0;
}

bool Client::sendSas() {
  std::lock_guard lock(mu);
  BoolResp resp{};
  uint32_t outSize = 0;
  return transact(uint32_t(Op::SendSas), nullptr, 0, &resp, sizeof(resp), outSize) &&
         outSize == sizeof(resp) && resp.ok != 0;
}

bool Client::releaseKeys() {
  std::lock_guard lock(mu);
  BoolResp resp{};
  uint32_t outSize = 0;
  return transact(uint32_t(Op::ReleaseKeys), nullptr, 0, &resp, sizeof(resp), outSize) &&
         outSize == sizeof(resp) && resp.ok != 0;
}

bool Client::syncStateFile(std::wstring_view fileName, std::string_view content,
                           bool isPrivate) {
  std::lock_guard lock(mu);
  if (pipe == INVALID_HANDLE_VALUE || !validSyncFileName(fileName) ||
      content.size() > 1024u * 1024u)
    return false;
  const uint32_t nameBytes = uint32_t(fileName.size() * sizeof(wchar_t));
  const uint32_t dataBytes = uint32_t(content.size());
  std::vector<uint8_t> buf(sizeof(SyncStateHeader) + nameBytes + dataBytes);
  SyncStateHeader hdr{nameBytes, dataBytes, isPrivate ? 1u : 0u};
  std::memcpy(buf.data(), &hdr, sizeof(hdr));
  std::memcpy(buf.data() + sizeof(hdr), fileName.data(), nameBytes);
  if (dataBytes)
    std::memcpy(buf.data() + sizeof(hdr) + nameBytes, content.data(), dataBytes);
  BoolResp resp{};
  uint32_t outSize = 0;
  const bool ok = transact(uint32_t(Op::SyncState), buf.data(), uint32_t(buf.size()),
                           &resp, sizeof(resp), outSize) &&
                  outSize == sizeof(resp) && resp.ok != 0;
  SecureZeroMemory(buf.data(), buf.size());
  return ok;
}

void Client::syncAllFrom(const std::filesystem::path &userStateDir) {
  if (!connected() || userStateDir.empty())
    return;
  std::error_code ec;
  for (const auto &entry : std::filesystem::directory_iterator(userStateDir, ec)) {
    if (!entry.is_regular_file(ec))
      continue;
    const auto name = entry.path().filename().wstring();
    if (!validSyncFileName(name))
      continue;
    try {
      if (name == L"device-id.txt") {
        std::ifstream in(entry.path(), std::ios::binary);
        std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
        if (!text.empty())
          syncStateFile(name, text, false);
      } else {
        auto clear = readPrivate(entry.path());
        if (!clear.empty()) {
          syncStateFile(name, clear, true);
          SecureZeroMemory(clear.data(), clear.size());
        }
      }
    } catch (...) {
    }
  }
}

Client *activeClient() {
  std::lock_guard lock(activeMutex);
  return activeBridge.get();
}

void configureActive(std::wstring_view bridgeNonce, ULONG remoteTag,
                     const std::filesystem::path &userStateDir) {
  {
    std::lock_guard lock(activeMutex);
    activeNonce = std::wstring(bridgeNonce);
    activeTag = remoteTag;
    activeStateDir = userStateDir;
    nextReconnectAttempt = {};
  }
  setMachineStateMirror([](std::wstring_view name, std::string_view data) {
    if (auto *b = ensureActiveConnected(false); b && b->connected())
      b->syncStateFile(name, data, true);
  });
}

Client *ensureActiveConnected(bool force) {
  std::wstring nonceCopy;
  ULONG tagCopy = 0;
  std::filesystem::path stateCopy;
  {
    std::lock_guard lock(activeMutex);
    if (activeBridge && activeBridge->connected())
      return activeBridge.get();
    if (activeNonce.empty())
      return nullptr;
    const auto now = Clock::now();
    if (!force && now < nextReconnectAttempt)
      return nullptr;
    nextReconnectAttempt = now + 1500ms;
    nonceCopy = activeNonce;
    tagCopy = activeTag;
    stateCopy = activeStateDir;
  }
  auto next = std::make_unique<Client>();
  if (!next->connect(nonceCopy, tagCopy, force ? 25 : 4))
    return nullptr;
  Client *raw = next.get();
  {
    std::lock_guard lock(activeMutex);
    activeBridge = std::move(next);
  }
  if (!stateCopy.empty())
    raw->syncAllFrom(stateCopy);
  return raw;
}

bool connectActive(std::wstring_view bridgeNonce, ULONG remoteTag) {
  auto next = std::make_unique<Client>();
  if (!next->connect(bridgeNonce, remoteTag, 80))
    return false;
  {
    std::lock_guard lock(activeMutex);
    activeNonce = std::wstring(bridgeNonce);
    activeTag = remoteTag;
    activeBridge = std::move(next);
  }
  setMachineStateMirror([](std::wstring_view name, std::string_view data) {
    if (auto *b = ensureActiveConnected(false); b && b->connected())
      b->syncStateFile(name, data, true);
  });
  return true;
}

void closeActive() {
  setMachineStateMirror({});
  std::lock_guard lock(activeMutex);
  if (activeBridge) {
    activeBridge->close();
    activeBridge.reset();
  }
  activeNonce.clear();
  activeStateDir.clear();
}

bool windowNeedsElevation(HWND hwnd) {
  if (!hwnd)
    return false;
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  if (!pid || pid == GetCurrentProcessId())
    return false;
  static std::mutex cacheMu;
  static DWORD cachedPid = 0;
  static bool cachedElevated = false;
  static ULONGLONG cachedAt = 0;
  const ULONGLONG now = GetTickCount64();
  {
    std::lock_guard lock(cacheMu);
    if (pid == cachedPid && now - cachedAt < 1000)
      return cachedElevated;
  }
  const bool elevated = zeph::uia::higherIntegrity(pid);
  {
    std::lock_guard lock(cacheMu);
    cachedPid = pid;
    cachedElevated = elevated;
    cachedAt = now;
  }
  return elevated;
}

bool cursorTargetNeedsElevation() {
  if (windowNeedsElevation(GetForegroundWindow()))
    return true;
  POINT pt{};
  if (GetCursorPos(&pt)) {
    HWND under = WindowFromPoint(pt);
    if (under) {
      if (windowNeedsElevation(under))
        return true;
      HWND root = GetAncestor(under, GA_ROOT);
      if (root && root != under && windowNeedsElevation(root))
        return true;
    }
  }
  return false;
}

// ---------------------------------------------------------------------------
// Server Entry Point (`--system-helper <nonce> <ownerSid> [test]`)
// ---------------------------------------------------------------------------
int runSystemHelper(const std::wstring &bridgeNonce,
                    const std::wstring &ownerSid, bool testInstance) {
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  if (!validNonce(bridgeNonce))
    return ERROR_INVALID_PARAMETER;

  UniqueHandle stopEvent(
      OpenEventW(SYNCHRONIZE, FALSE, stopEventName(bridgeNonce).c_str()));
  UniqueHandle userActiveEvent(
      OpenEventW(SYNCHRONIZE, FALSE, userActiveEventName(bridgeNonce).c_str()));
  UniqueHandle preloginIdleEvent(
      OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE,
                 preloginIdleEventName(bridgeNonce).c_str()));
  UniqueHandle sasEvent(
      OpenEventW(EVENT_MODIFY_STATE, FALSE, sasEventName(bridgeNonce).c_str()));
  if (!stopEvent || !userActiveEvent)
    return ERROR_FILE_NOT_FOUND;

  std::wstring sddl = L"O:SYD:P(A;;GA;;;SY)";
  if (!ownerSid.empty() && ownerSid.starts_with(L"S-1-5-21-"))
    sddl += L"(A;;GRGW;;;" + ownerSid + L")";

  PSECURITY_DESCRIPTOR sd{};
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(
          sddl.c_str(), SDDL_REVISION_1, &sd, nullptr))
    return int(GetLastError());
  struct FreeSd {
    PSECURITY_DESCRIPTOR p;
    ~FreeSd() { LocalFree(p); }
  } sdGuard{sd};

  SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), sd, FALSE};

  UniqueHandle frameMap(CreateFileMappingW(
      INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, DWORD(maxFrameBytes),
      frameMapName(bridgeNonce).c_str()));
  if (!frameMap)
    return int(GetLastError());
  auto *frameView = static_cast<uint8_t *>(
      MapViewOfFile(frameMap.get(), FILE_MAP_WRITE, 0, 0, maxFrameBytes));
  if (!frameView)
    return int(GetLastError());
  struct Unmap {
    uint8_t *p;
    ~Unmap() { UnmapViewOfFile(p); }
  } viewGuard{frameView};

  const auto machineDir = machineStateDirectory(testInstance);
  SecureDesktopEngine engine;

  // Start Pre-Login / Boot-to-Login standby thread.
  std::thread preloginThread([&] {
    runPreLoginLoop(machineDir, engine, stopEvent.get(), userActiveEvent.get(),
                    preloginIdleEvent.get(), sasEvent.get());
  });

  const auto pName = pipeName(bridgeNonce);
  ULONG currentTag = 0;

  while (WaitForSingleObject(stopEvent.get(), 0) != WAIT_OBJECT_0) {
    UniqueHandle pipe(CreateNamedPipeW(
        pName.c_str(),
        PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, &sa));
    if (pipe.get() == INVALID_HANDLE_VALUE) {
      // Retry without FIRST_PIPE_INSTANCE if re-creating after disconnect.
      pipe.reset(CreateNamedPipeW(
          pName.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
          PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, &sa));
    }
    if (pipe.get() == INVALID_HANDLE_VALUE) {
      WaitForSingleObject(stopEvent.get(), 200);
      continue;
    }

    UniqueHandle connectEv(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    OVERLAPPED ov{};
    ov.hEvent = connectEv.get();
    BOOL ok = ConnectNamedPipe(pipe.get(), &ov);
    if (!ok) {
      DWORD err = GetLastError();
      if (err == ERROR_IO_PENDING) {
        HANDLE waits[]{stopEvent.get(), connectEv.get()};
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (w != WAIT_OBJECT_0 + 1) {
          CancelIo(pipe.get());
          break;
        }
      } else if (err != ERROR_PIPE_CONNECTED) {
        continue;
      }
    }

    // Serve connected user ZephpaneHost until it disconnects or stopEvent fires.
    std::vector<uint8_t> reqBuf;
    while (WaitForSingleObject(stopEvent.get(), 0) != WAIT_OBJECT_0) {
      Header h{};
      if (!readOverlapped(pipe.get(), stopEvent.get(), &h, sizeof(h)))
        break;
      if (h.size > 2u * 1024u * 1024u)
        break;
      reqBuf.resize(h.size);
      if (h.size && !readOverlapped(pipe.get(), stopEvent.get(), reqBuf.data(), h.size))
        break;

      auto reply = [&](const void *body, uint32_t size) {
        Header rh{h.op, size};
        return writeOverlapped(pipe.get(), stopEvent.get(), &rh, sizeof(rh)) &&
               (!size || writeOverlapped(pipe.get(), stopEvent.get(), body, size));
      };

      bool sent = false;
      switch (Op(h.op)) {
      case Op::Hello: {
        BoolResp r{0};
        if (reqBuf.size() == sizeof(HelloReq)) {
          HelloReq q{};
          std::memcpy(&q, reqBuf.data(), sizeof(q));
          currentTag = q.remoteTag;
          r.ok = 1;
        }
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::DesktopInfo: {
        bool infoOk = false;
        const bool sec = engine.isSecureDesktop(infoOk);
        DesktopInfoResp r{infoOk ? 1u : 0u, sec ? 1u : 0u};
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::SendInput: {
        SendInputResp r{0};
        if (reqBuf.size() >= sizeof(SendInputReq)) {
          SendInputReq q{};
          std::memcpy(&q, reqBuf.data(), sizeof(q));
          if (q.count > 0 && q.count <= 64 &&
              reqBuf.size() == sizeof(SendInputReq) + q.count * sizeof(INPUT)) {
            const auto *items = reinterpret_cast<const INPUT *>(
                reqBuf.data() + sizeof(SendInputReq));
            r.sent = engine.sendInput(q.count, items,
                                      q.remoteTag ? q.remoteTag : currentTag);
          }
        }
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::GrabFrame: {
        auto fi = engine.grabFrame(frameView, maxFrameBytes);
        GrabFrameResp r{fi.ok ? 1u : 0u,
                        fi.secureDesktop ? 1u : 0u,
                        fi.width,
                        fi.height,
                        fi.stride,
                        fi.dialogDpi,
                        fi.seq,
                        fi.dialogX,
                        fi.dialogY,
                        fi.dialogW,
                        fi.dialogH};
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::ActivateWindow: {
        BoolResp r{0};
        if (reqBuf.size() == sizeof(WindowOpReq)) {
          WindowOpReq q{};
          std::memcpy(&q, reqBuf.data(), sizeof(q));
          r.ok = engine.activateWindow(reinterpret_cast<HWND>(q.hwnd)) ? 1u : 0u;
        }
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::ResizeWindow: {
        BoolResp r{0};
        if (reqBuf.size() == sizeof(WindowOpReq)) {
          WindowOpReq q{};
          std::memcpy(&q, reqBuf.data(), sizeof(q));
          r.ok = engine.resizeWindow(reinterpret_cast<HWND>(q.hwnd),
                                     q.x, q.y, q.w, q.h)
                     ? 1u
                     : 0u;
        }
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::CloseWindow: {
        BoolResp r{0};
        if (reqBuf.size() == sizeof(WindowOpReq)) {
          WindowOpReq q{};
          std::memcpy(&q, reqBuf.data(), sizeof(q));
          r.ok = engine.closeWindow(reinterpret_cast<HWND>(q.hwnd)) ? 1u : 0u;
        }
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::SendSas: {
        BoolResp r{0};
        if (sasEvent)
          r.ok = SetEvent(sasEvent.get()) ? 1u : 0u;
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::ReleaseKeys: {
        BoolResp r{engine.releaseAllKeys(currentTag) ? 1u : 0u};
        sent = reply(&r, sizeof(r));
        break;
      }
      case Op::SyncState: {
        BoolResp r{0};
        if (reqBuf.size() >= sizeof(SyncStateHeader)) {
          SyncStateHeader q{};
          std::memcpy(&q, reqBuf.data(), sizeof(q));
          if ((q.nameLen % sizeof(wchar_t)) == 0 &&
              reqBuf.size() == sizeof(SyncStateHeader) + q.nameLen + q.dataLen) {
            std::wstring name(
                reinterpret_cast<const wchar_t *>(reqBuf.data() + sizeof(SyncStateHeader)),
                q.nameLen / sizeof(wchar_t));
            std::string_view content(
                reinterpret_cast<const char *>(reqBuf.data() + sizeof(SyncStateHeader) + q.nameLen),
                q.dataLen);
            if (validSyncFileName(name) && !machineDir.empty()) {
              const auto target = machineDir / name;
              r.ok = (q.isPrivate ? writeMachinePrivate(target, content)
                                  : writePlainAtomic(target, content))
                         ? 1u
                         : 0u;
            }
          }
        }
        SecureZeroMemory(reqBuf.data(), reqBuf.size());
        sent = reply(&r, sizeof(r));
        break;
      }
      default:
        break;
      }
      if (!sent)
        break;
    }
    DisconnectNamedPipe(pipe.get());
  }

  if (preloginThread.joinable())
    preloginThread.join();
  return 0;
}

} // namespace zeph::bridge
