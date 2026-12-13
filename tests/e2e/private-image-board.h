// Included only in native_image_link_test. The ordinary image_link_test
// remains memory-only. Neither binary may access the user's clipboard.
#ifdef _WIN32
namespace {
thread_local HWINSTA scratchStation{};
thread_local HDESK scratchDesktop{};
bool isolated() {
  USEROBJECTFLAGS flags{};
  DWORD size{};
  return scratchStation && scratchDesktop &&
         GetProcessWindowStation() == scratchStation &&
         GetThreadDesktop(GetCurrentThreadId()) == scratchDesktop &&
         GetUserObjectInformationW(scratchStation, UOI_FLAGS, &flags,
                                   sizeof(flags), &size) &&
         !(flags.dwFlags & WSF_VISIBLE);
}

template <class F> int withPrivateBoard(F run) {
  // A desktop alone would still share its station's clipboard. Never open
  // an existing station, switch the user's desktop or adjust access rights.
  const auto original = GetProcessWindowStation();
  if (!original)
    return 3;
  wchar_t name[120]{};
  swprintf_s(name, L"ZephpaneClipboardTest-%lu-%llu", GetCurrentProcessId(),
             GetTickCount64());
  auto station = CreateWindowStationW(
      name, CWF_CREATE_ONLY,
      WINSTA_ACCESSCLIPBOARD | WINSTA_CREATEDESKTOP | WINSTA_ACCESSGLOBALATOMS |
          WINSTA_READATTRIBUTES | WINSTA_ENUMDESKTOPS,
      nullptr);
  if (!station || station == original || !SetProcessWindowStation(station)) {
    std::cerr << "private window station unavailable\n";
    if (station && station != original)
      CloseWindowStation(station);
    return 3;
  }
  int result = 3;
  HDESK desktop{};
  std::exception_ptr error;
  std::thread worker([&] {
    try {
      desktop = CreateDesktopW(L"ZephpaneClipboard", nullptr, nullptr, 0,
                               DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS |
                                   DESKTOP_WRITEOBJECTS,
                               nullptr);
      if (!desktop || !SetThreadDesktop(desktop))
        throw std::runtime_error("private desktop unavailable");
      scratchStation = station;
      scratchDesktop = desktop;
      if (!isolated())
        throw std::runtime_error("station identity or visibility");
      result = run();
    } catch (...) {
      error = std::current_exception();
    }
  });
  worker.join();
  const bool closed = !desktop || CloseDesktop(desktop);
  if (!SetProcessWindowStation(original) || !CloseWindowStation(station) ||
      !closed)
    throw std::runtime_error("private station cleanup");
  if (error)
    std::rethrow_exception(error);
  return result;
}
struct PrivateOpen {
  explicit PrivateOpen(HWND owner) {
    if (!isolated() || !OpenClipboard(owner))
      throw std::runtime_error("open private clipboard");
  }
  ~PrivateOpen() { CloseClipboard(); }
};
struct PrivateDevice {
  HWND owner{};
  std::unique_ptr<zeph::ClipboardDevice> device;
  PrivateDevice() {
    if (!isolated())
      throw std::runtime_error("missing private clipboard");
    owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE,
                            nullptr, nullptr, nullptr);
    if (!owner)
      throw std::runtime_error("private clipboard owner");
    device = windowsClipboard(owner, {});
    auto baseline = GetClipboardSequenceNumber();
    if (!device->sequence() || GetClipboardSequenceNumber() != baseline ||
        GetClipboardOwner() || CountClipboardFormats() != 0)
      throw std::runtime_error("no private clipboard baseline");
    std::cout << "private=station initial_zero=" << !baseline << std::endl;
  }
  ~PrivateDevice() {
    device.reset();
    DestroyWindow(owner);
  }
  void check() const {
    if (!isolated())
      throw std::runtime_error("changed window station");
  }
  void copyImage(const zeph::Clip &value, unsigned turn) {
    const bool legacy = turn / 2 == 0 || turn / 2 == 2;
    auto bytes =
        legacy ? legacyClipboardImage(value) : dibClipboardImage(value);
    PrivateOpen clipboard(owner);
    if (bytes.empty() || !EmptyClipboard())
      throw std::runtime_error("private clipboard sample");
    auto blob = GlobalAlloc(GMEM_MOVEABLE, bytes.size());
    auto p = blob ? GlobalLock(blob) : nullptr;
    if (!p) {
      if (blob)
        GlobalFree(blob);
      throw std::runtime_error("image allocation");
    }
    std::memcpy(p, bytes.data(), bytes.size());
    GlobalUnlock(blob);
    if (!SetClipboardData(legacy ? CF_DIB : CF_DIBV5, blob)) {
      GlobalFree(blob);
      throw std::runtime_error("publish image");
    }
  }
  zeph::Clip pasted(bool legacy) {
    PrivateOpen clipboard(owner);
    auto blob = GetClipboardData(legacy ? CF_DIB : CF_DIBV5);
    if (!blob)
      throw std::runtime_error("missing native image");
    auto p = static_cast<const uint8_t *>(GlobalLock(blob));
    if (!p)
      throw std::runtime_error("read native image");
    auto value = readClipboardImage({p, GlobalSize(blob)});
    GlobalUnlock(blob);
    if (!value)
      throw std::runtime_error("invalid native image");
    return std::move(*value);
  }
};
} // namespace
#else
#import <AppKit/AppKit.h>
std::unique_ptr<zeph::ClipboardDevice> privateImageDevice(NSPasteboard **);
namespace {
template <class F> int withPrivateBoard(F run) {
  @autoreleasepool {
    [NSApplication sharedApplication];
    return run();
  }
}
struct PrivateDevice {
  NSPasteboard *__strong board;
  std::unique_ptr<zeph::ClipboardDevice> device;
  PrivateDevice() {
    NSPasteboard *scratch = nil;
    device = privateImageDevice(&scratch);
    board = scratch;
    check();
    std::cout << "private=pasteboard initial_zero=" << !device->sequence()
              << std::endl;
  }
  void check() const {
    if (!device || !board || [board.name isEqual:NSPasteboardNameGeneral])
      throw std::runtime_error("missing private pasteboard");
  }
  void copyImage(const zeph::Clip &value, unsigned) {
    @autoreleasepool {
      check();
      auto data = zeph::macImage::png(value);
      [board clearContents];
      if (!data || ![board setData:data forType:NSPasteboardTypePNG])
        throw std::runtime_error("publish PNG");
    }
  }
  zeph::Clip pasted(bool tiff) {
    @autoreleasepool {
      check();
      auto image = zeph::macImage::pixels([board
          dataForType:(tiff ? NSPasteboardTypeTIFF : NSPasteboardTypePNG)]);
      if (!image)
        throw std::runtime_error("missing native image");
      if (!tiff) {
        auto editor =
            [[NSTextView alloc] initWithFrame:NSMakeRect(0, 0, 200, 100)];
        editor.richText = YES;
        editor.importsGraphics = YES;
        if (![editor readSelectionFromPasteboard:board] ||
            editor.textStorage.length != 1 ||
            ![editor.textStorage attribute:NSAttachmentAttributeName
                                   atIndex:0
                            effectiveRange:nullptr])
          throw std::runtime_error("native rich text paste");
      }
      return std::move(*image);
    }
  }
};
} // namespace
#endif
