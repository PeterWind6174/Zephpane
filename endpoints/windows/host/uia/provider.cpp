#include <windows.h>
#include <ole2.h>
// The generated COM headers still use the interface macro. C++/WinRT
// undefines it, so finish including the native UIA interfaces first.
#include <UIAutomation.h>
#include <bcrypt.h>
#include "detail.h"
#include <vector>

namespace zeph::uia::detail {
namespace {
using winrt::com_ptr;
using Element = com_ptr<IUIAutomationElement>;

std::wstring_view roleName(CONTROLTYPEID type) {
  // UIA's standard control type IDs are contiguous from Button to AppBar.
  static constexpr std::wstring_view names[] = {
      L"Button", L"Calendar", L"CheckBox", L"ComboBox", L"Edit", L"Hyperlink",
      L"Image", L"ListItem", L"List", L"Menu", L"MenuBar", L"MenuItem",
      L"ProgressBar", L"RadioButton", L"ScrollBar", L"Slider", L"Spinner",
      L"StatusBar", L"Tab", L"TabItem", L"Text", L"ToolBar", L"ToolTip",
      L"Tree", L"TreeItem", L"Custom", L"Group", L"Thumb", L"DataGrid",
      L"DataItem", L"Document", L"SplitButton", L"Window", L"Pane", L"Header",
      L"HeaderItem", L"Table", L"TitleBar", L"Separator", L"SemanticZoom",
      L"AppBar"};
  static_assert(UIA_AppBarControlTypeId - UIA_ButtonControlTypeId + 1 ==
                std::size(names));
  if (type < UIA_ButtonControlTypeId || type > UIA_AppBarControlTypeId)
    return L"Unknown";
  return names[type - UIA_ButtonControlTypeId];
}

struct Affinity {
  bool known{}, blocked{}, uncertain{};
};
Affinity affinity(HWND h) {
  DWORD value{};
  bool known = GetWindowDisplayAffinity(h, &value) != FALSE;
  bool layered = (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_LAYERED) != 0;
  return {known, known && value != WDA_NONE, !known && layered};
}
Json protection(const wchar_t *state, bool truncated, bool known) {
  auto j = success();
  str(j, L"protection", state);
  flag(j, L"affinityKnown", known);
  flag(j, L"truncated", truncated);
  // Even an entirely enumerated UIA tree says nothing about pixels from
  // owner-drawn controls or about changes between this query and a frame.
  flag(j, L"captureSafe", false);
  return j;
}

struct Array {
  SAFEARRAY *p{};
  ~Array() {
    if (p)
      SafeArrayDestroy(p);
  }
  template <typename T> std::vector<T> read(size_t max) const {
    LONG first{}, last{};
    if (!p || SafeArrayGetDim(p) != 1 || SafeArrayGetElemsize(p) != sizeof(T) ||
        FAILED(SafeArrayGetLBound(p, 1, &first)) ||
        FAILED(SafeArrayGetUBound(p, 1, &last)) || last < first ||
        static_cast<uint64_t>(int64_t(last) - first + 1) > max)
      return {};
    std::vector<T> result(static_cast<size_t>(int64_t(last) - first + 1));
    void *data{};
    if (FAILED(SafeArrayAccessData(p, &data)))
      return {};
    if (data)
      memcpy(result.data(), data, result.size() * sizeof(T));
    SafeArrayUnaccessData(p);
    return data ? result : std::vector<T>{};
  }
};
struct String {
  BSTR value{};
  ~String() { SysFreeString(value); }
  std::wstring read(size_t limit, bool &shortened) const {
    auto size = SysStringLen(value);
    if (!size)
      return {};
    size_t n = std::min<size_t>(size, limit);
    if (value[n - 1] >= 0xd800 && value[n - 1] <= 0xdbff)
      --n;
    shortened |= n != size;
    std::wstring text(value, n);
    for (auto &c : text)
      if (c < 0x20 || c == 0x7f)
        c = L' ';
    if (!plain(text)) {
      shortened = true;
      return {};
    }
    return text;
  }
};

struct Meta {
  CONTROLTYPEID type{};
  HWND native{};
  RECT box{};
  BOOL enabled{}, focused{}, focusable{};
  bool visible{}, password{}, editClass{};
};
struct Node {
  Element element;
  Meta meta;
  std::wstring token, name, id;
  bool shortened{};
};
template <typename T>
com_ptr<T> pattern(const Element &e, PATTERNID id) {
  com_ptr<T> ptr;
  if (FAILED(e->GetCurrentPatternAs(id, IID_PPV_ARGS(ptr.put()))))
    ptr = nullptr;
  return ptr;
}
bool supports(const Element &e, PROPERTYID id) {
  VARIANT value{};
  bool yes = SUCCEEDED(e->GetCachedPropertyValue(id, &value)) &&
             value.vt == VT_BOOL && value.boolVal == VARIANT_TRUE;
  VariantClear(&value);
  return yes;
}
bool belongs(HWND h, const Job &job) {
  DWORD pid{};
  return h && GetWindowThreadProcessId(h, &pid) && pid == job.providerPid() &&
         (h == job.provider() || IsChild(job.provider(), h)) &&
         GetAncestor(h, GA_ROOT) == job.root;
}

// Never fetch a label, value, selection text or descendant of a password
// field. Legacy edit controls can be masked dynamically with EM_SETPASSWORDCHAR.
bool legacyEdit(HWND h) {
  wchar_t cls[128]{};
  if (!h || !GetClassNameW(h, cls, static_cast<int>(std::size(cls))))
    return false;
  return !_wcsicmp(cls, L"Edit") || !_wcsnicmp(cls, L"RichEdit", 8);
}
bool masked(HWND h) {
  DWORD_PTR mask{};
  auto style = GetWindowLongPtrW(h, GWL_STYLE);
  return !style || (style & ES_PASSWORD) ||
         !SendMessageTimeoutW(h, EM_GETPASSWORDCHAR, 0, 0,
                              SMTO_ABORTIFHUNG | SMTO_BLOCK, 120, &mask) || mask;
}

bool metadata(const Element &e, const Job &job, bool root, Meta &m) {
  int pid{};
  UIA_HWND native{};
  BOOL password{}, offscreen{};
  RECT bounds{};
  if (FAILED(e->get_CachedProcessId(&pid)) || DWORD(pid) != job.providerPid() ||
      FAILED(e->get_CachedNativeWindowHandle(&native)))
    return false;
  m.native = reinterpret_cast<HWND>(native);
  if ((root && m.native != job.provider()) ||
      (m.native && !belongs(m.native, job)) ||
      FAILED(e->get_CachedControlType(&m.type)) ||
      (!root && m.type == UIA_WindowControlTypeId) ||
      FAILED(e->get_CachedIsPassword(&password)))
    return false;
  m.editClass = legacyEdit(m.native);
  m.password = password || (m.editClass && masked(m.native));
  if (m.password)
    return true;
  if (FAILED(e->get_CachedIsOffscreen(&offscreen)) ||
      FAILED(e->get_CachedBoundingRectangle(&bounds)) ||
      FAILED(e->get_CachedIsEnabled(&m.enabled)) ||
      FAILED(e->get_CachedHasKeyboardFocus(&m.focused)) ||
      FAILED(e->get_CachedIsKeyboardFocusable(&m.focusable)))
    return false;
  m.visible = !offscreen && (!m.native || IsWindowVisible(m.native)) &&
              IntersectRect(&m.box, &bounds, &job.scope.frame) &&
              MonitorFromRect(&m.box, MONITOR_DEFAULTTONULL);
  return true;
}

void plainControl(const Node &node) {
  BOOL password = TRUE;
  require(SUCCEEDED(node.element->get_CurrentIsPassword(&password)) &&
          !password && (!node.meta.editClass || !masked(node.meta.native)),
          L"protected");
  if (node.meta.type == UIA_EditControlTypeId && !node.meta.editClass) {
    // The ordinary getter can substitute a default false for a missing
    // property. With a virtual edit there is no independent Win32 style.
    VARIANT flag{};
    bool reported = SUCCEEDED(node.element->GetCurrentPropertyValueEx(
        UIA_IsPasswordPropertyId, TRUE, &flag)) && flag.vt == VT_BOOL &&
        flag.boolVal == VARIANT_FALSE;
    VariantClear(&flag);
    require(reported, L"protected");
  }
}

void coordinates(Json &j, const RECT &r, const RECT &frame) {
  num(j, L"x", double(r.left) - frame.left);
  num(j, L"y", double(r.top) - frame.top);
  num(j, L"width", double(r.right) - r.left);
  num(j, L"height", double(r.bottom) - r.top);
}

struct Signer {
  BCRYPT_ALG_HANDLE alg{};
  ULONG issued{}, mask{};
  const Job &job;
  explicit Signer(const Job &j, const Request &r) : job(j) {
    memcpy(&mask, job.key.data() + 32, sizeof(mask));
    auto now = static_cast<ULONG>(GetTickCount64() / 1000);
    issued = now;
    if (!r.element.empty()) {
      issued = std::stoul(r.element.substr(0, 8), nullptr, 16) ^ mask;
      require(now - issued <= tokenSeconds, L"stale-element");
    }
    require(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr,
             BCRYPT_ALG_HANDLE_HMAC_FLAG) == 0, L"worker-unavailable");
  }
  ~Signer() {
    if (alg)
      BCryptCloseAlgorithmProvider(alg, 0);
  }

  // UIA runtime IDs alone can be reused. Include the process birth, live
  // catalog generation, parent identity, current geometry and semantics.
  std::wstring sign(const Node &n, std::wstring_view parent) const {
    Array runtime;
    if (FAILED(n.element->GetRuntimeId(&runtime.p)))
      return {};
    auto id = runtime.read<int>(64);
    if (id.empty())
      return {};
    std::vector<UCHAR> data;
    auto add = [&](const auto &v) {
      auto bytes = reinterpret_cast<const UCHAR *>(&v);
      data.insert(data.end(), bytes, bytes + sizeof(v));
    };
    auto label = [&](std::wstring_view s) {
      add(s.size());
      for (auto c : s)
        add(c);
    };
    add(issued);
    add(job.scope.epoch);
    add(job.scope.sourceId);
    add(job.scope.geometry);
    add(job.scope.frame);
    add(job.scope.dpi);
    add(job.root);
    add(job.pid);
    add(job.thread);
    add(job.birth);
    add(job.scope.content.window);
    add(job.scope.content.pid);
    add(job.contentBirth);
    label(parent);
    add(n.meta.type);
    add(n.meta.native);
    add(n.meta.box);
    label(n.id);
    label(n.name);
    for (int v : id)
      add(v);
    std::array<UCHAR, 32> digest{};
    require(BCryptHash(alg, const_cast<UCHAR *>(job.key.data()), 32, data.data(),
                       static_cast<ULONG>(data.size()), digest.data(),
                       static_cast<ULONG>(digest.size())) == 0, L"worker-unavailable");
    std::wstring result;
    auto hex = [&](ULONG value, int digits) {
      for (int i = digits - 1; i >= 0; --i)
        result += L"0123456789abcdef"[(value >> (i * 4)) & 15];
    };
    hex(issued ^ mask, 8);
    for (unsigned i = 0; i < 28; ++i)
      hex(digest[i], 2);
    return result;
  }
};

void identity(Node &n, const Signer &signer, std::wstring_view parent,
              bool readLabels) {
  plainControl(n);
  if (readLabels) {
    String name, id;
    require(SUCCEEDED(n.element->get_CurrentName(&name.value)) &&
            SUCCEEDED(n.element->get_CurrentAutomationId(&id.value)),
            L"provider-error");
    n.name = name.read(maxLabel, n.shortened);
    n.id = id.read(maxLabel, n.shortened);
  }
  n.token = signer.sign(n, parent);
  plainControl(n);
  require(!n.token.empty(), L"provider-error");
}

void describePatterns(Json &j, const Node &n, bool input, bool state) {
  auto &e = n.element;
  JsonArray actions;
  auto advertise = [&](const wchar_t *name, bool available) {
    if (input && n.meta.enabled && !n.shortened && available)
      actions.Append(JsonValue::CreateStringValue(name));
  };
  advertise(L"focus", n.meta.focusable);
  advertise(L"invoke", supports(e, UIA_IsInvokePatternAvailablePropertyId));
  if (supports(e, UIA_IsTogglePatternAvailablePropertyId)) {
    advertise(L"toggle", true);
    {
      auto p = pattern<IUIAutomationTogglePattern>(e, UIA_TogglePatternId);
      ToggleState value{};
      if (p && SUCCEEDED(p->get_CurrentToggleState(&value)))
        num(j, L"toggleState", value);
    }
  }
  if (supports(e, UIA_IsSelectionItemPatternAvailablePropertyId)) {
    advertise(L"select", true);
    {
      auto p = pattern<IUIAutomationSelectionItemPattern>(e, UIA_SelectionItemPatternId);
      BOOL value{};
      if (p && SUCCEEDED(p->get_CurrentIsSelected(&value)))
        flag(j, L"selected", value);
    }
  }
  if (supports(e, UIA_IsExpandCollapsePatternAvailablePropertyId)) {
    auto p = pattern<IUIAutomationExpandCollapsePattern>(e, UIA_ExpandCollapsePatternId);
    ExpandCollapseState value{};
    if (p && SUCCEEDED(p->get_CurrentExpandCollapseState(&value))) {
      num(j, L"expandState", value);
      advertise(L"expand", value == ExpandCollapseState_Collapsed ||
                           value == ExpandCollapseState_PartiallyExpanded);
      advertise(L"collapse", value == ExpandCollapseState_Expanded ||
                             value == ExpandCollapseState_PartiallyExpanded);
    }
  }
  if (n.meta.type == UIA_EditControlTypeId &&
      supports(e, UIA_IsValuePatternAvailablePropertyId)) {
    auto p = pattern<IUIAutomationValuePattern>(e, UIA_ValuePatternId);
    BOOL readOnly = TRUE;
    if (p && SUCCEEDED(p->get_CurrentIsReadOnly(&readOnly))) {
      flag(j, L"readOnly", readOnly);
      advertise(L"setValue", !readOnly);
      if (state) {
        plainControl(n);
        String value;
        if (SUCCEEDED(p->get_CurrentValue(&value.value))) {
          plainControl(n);
          bool clipped = false;
          str(j, L"value", value.read(maxText, clipped));
          flag(j, L"valueTruncated", clipped);
        }
      }
    }
  }
  j.Insert(L"actions", actions);
}

Json describe(const Job &job, const Node &n, unsigned depth,
              std::wstring_view parent, bool state) {
  Json j;
  str(j, L"element", n.token);
  str(j, L"parent", parent);
  num(j, L"depth", depth);
  str(j, L"role", roleName(n.meta.type));
  str(j, L"name", n.name);
  str(j, L"automationId", n.id);
  flag(j, L"enabled", n.meta.enabled);
  flag(j, L"focused", n.meta.focused);
  if (n.shortened)
    flag(j, L"labelTruncated", true);
  coordinates(j, n.meta.box, job.scope.frame);
  describePatterns(j, n, job.scope.input, state);
  return j;
}

GUITHREADINFO focused(const Job &job, const Node &n) {
  GUITHREADINFO info{sizeof(info)};
  BOOL focus{};
  require(SUCCEEDED(n.element->get_CurrentHasKeyboardFocus(&focus)) && focus &&
          GetForegroundWindow() == job.root &&
          GetGUIThreadInfo(job.thread, &info) && info.hwndActive == job.root &&
          belongs(info.hwndFocus, job) &&
          (!n.meta.native || n.meta.native == info.hwndFocus ||
           IsChild(n.meta.native, info.hwndFocus)),
          L"not-focused");
  return info;
}

RECT caretBox(const Job &job, const Node &n) {
  require(n.meta.type == UIA_EditControlTypeId ||
          n.meta.type == UIA_DocumentControlTypeId, L"unsupported");
  auto info = focused(job, n);
  auto text = pattern<IUIAutomationTextPattern2>(n.element, UIA_TextPattern2Id);
  com_ptr<IUIAutomationTextRange> range;
  BOOL active{};
  Array boxes;
  if (text && SUCCEEDED(text->GetCaretRange(&active, range.put())) && active &&
      range && SUCCEEDED(range->GetBoundingRectangles(&boxes.p))) {
    auto box = boxes.read<double>(4);
    if (box.size() == 4 && std::all_of(box.begin(), box.end(), [](double d) {
          return std::isfinite(d) && std::abs(d) <= 10000000;
        }) && box[2] >= 0 && box[3] > 0) {
      RECT r{LONG(floor(box[0])), LONG(floor(box[1])),
             LONG(ceil(box[0] + std::max(1., box[2]))),
             LONG(ceil(box[1] + box[3]))};
      RECT clipped{};
      if (IntersectRect(&clipped, &r, &n.meta.box))
        return clipped;
    }
  }
  // Some legacy Win32 Edits return no rectangles for a zero-length range.
  // Only accept the OS caret of this very edit, never estimate from its center.
  require(n.meta.editClass && info.hwndCaret == n.meta.native &&
          info.hwndFocus == n.meta.native, L"caret-unavailable");
  RECT r = info.rcCaret, clipped{};
  SetLastError(ERROR_SUCCESS);
  require(MapWindowPoints(info.hwndCaret, nullptr,
          reinterpret_cast<POINT *>(&r), 2) || GetLastError() == ERROR_SUCCESS,
          L"caret-unavailable");
  if (r.left == r.right && r.left < LONG_MAX)
    ++r.right;
  require(IntersectRect(&clipped, &r, &n.meta.box), L"caret-unavailable");
  return clipped;
}

class Inspector {
  const Job &job;
  const Request &request;
  Signer signer;
  com_ptr<IUIAutomation> api;
  com_ptr<IUIAutomationTreeWalker> walker;
  com_ptr<IUIAutomationCacheRequest> cache;
  std::vector<Node> path;
  JsonArray nodes;
  Json result{nullptr};
  size_t bytes = 192;
  unsigned visited{}, visibleChildren{};
  bool password{};
  const wchar_t *truncatedBy{};

  // Report one actionable cause. A hard stop supersedes a skipped branch.
  // Never include provider details, skipped node labels or window handles.
  void partial(const wchar_t *reason, bool stop = false) {
    if (!truncatedBy || stop)
      truncatedBy = reason;
  }

  bool needLabels() const {
    return request.op != Op::caret || !request.element.empty();
  }

  void verify() {
    checkTarget(job);
    // Recheck every ancestor from our original root down. A matching PID
    // alone cannot distinguish two top-level windows of one application.
    for (size_t i = 0; i < path.size(); ++i) {
      Node &n = path[i];
      if (i) {
        Element parent;
        BOOL equal{};
        require(SUCCEEDED(walker->GetParentElement(n.element.get(), parent.put())) &&
                parent && SUCCEEDED(api->CompareElements(parent.get(),
                    path[i - 1].element.get(), &equal)) && equal, L"stale-element");
      }
      Node fresh;
      require(SUCCEEDED(n.element->BuildUpdatedCache(cache.get(),
                  fresh.element.put())) && fresh.element &&
              metadata(fresh.element, job, i == 0, fresh.meta) &&
              fresh.meta.visible && !fresh.meta.password, L"stale-element");
      identity(fresh, signer, i ? path[i - 1].token : std::wstring{}, needLabels());
      require(n.token == fresh.token && n.shortened == fresh.shortened,
              L"stale-element");
      n.meta = fresh.meta;
    }
    auto status = affinity(job.root);
    require(!status.blocked && !status.uncertain, L"protected");
    checkTarget(job);
  }

  void beforeWrite() {
    require(job.scope.query && job.scope.input && writes(request.op), L"denied");
    verify();
    const auto &n = path.back();
    require(!n.shortened && n.meta.enabled && IsWindowEnabled(job.root) &&
            (!n.meta.native || IsWindowEnabled(n.meta.native)), L"not-enabled");
    require(GetForegroundWindow() == job.root, L"not-foreground");
    auto b = n.meta.box;
    POINT center{LONG((int64_t(b.left) + b.right) / 2),
                 LONG((int64_t(b.top) + b.bottom) / 2)};
    auto hit = WindowFromPoint(center);
    bool unobstructed = belongs(hit, job) &&
        (!n.meta.native || n.meta.native == hit || IsChild(n.meta.native, hit));
    if (!unobstructed && job.scope.content.window) {
      // UWP has a transparent input sink owned by the already validated
      // system frame. Never accept a foreign overlay or a sibling app.
      DWORD sinkPid{};
      RECT content{};
      unobstructed = hasClass(hit, L"ApplicationFrameInputSinkWindow") &&
          GetWindowThreadProcessId(hit, &sinkPid) && sinkPid == job.pid &&
          GetAncestor(hit, GA_ROOT) == job.root &&
          GetWindowRect(job.provider(), &content) && PtInRect(&content, center) &&
          (!n.meta.native || n.meta.native == job.provider());
    }
    require(unobstructed, L"occluded");
    if (request.op == Op::focus)
      require(n.meta.focusable, L"unsupported");
    plainControl(n);
    if (request.op == Op::setValue)
      focused(job, n);
    require(GetForegroundWindow() == job.root, L"not-foreground");
    require(static_cast<ULONG>(GetTickCount64() / 1000) - signer.issued <=
            tokenSeconds, L"stale-element");
    checkTime(job);
  }

  Json act() {
    const auto &n = path.back();
    const auto &e = n.element;
    // Acquire a pattern first. Recheck ownership, freshness and revocation
    // immediately before the one semantic call. Never synthesize global input.
    auto dispatch = [&](const auto &p, auto action) {
      require(bool(p), L"unsupported");
      beforeWrite();
      if (FAILED(action(p.get())))
        return failure(L"action-failed", true);
      auto j = success();
      flag(j, L"dispatched", true);
      return j;
    };
    switch (request.op) {
    case Op::focus:
      return dispatch(e, [](auto p) { return p->SetFocus(); });
    case Op::invoke:
      return dispatch(pattern<IUIAutomationInvokePattern>(e, UIA_InvokePatternId),
                      [](auto p) { return p->Invoke(); });
    case Op::toggle:
      return dispatch(pattern<IUIAutomationTogglePattern>(e, UIA_TogglePatternId),
                      [](auto p) { return p->Toggle(); });
    case Op::select:
      return dispatch(pattern<IUIAutomationSelectionItemPattern>(
                          e, UIA_SelectionItemPatternId),
                      [](auto p) { return p->Select(); });
    case Op::expand:
    case Op::collapse: {
      auto p = pattern<IUIAutomationExpandCollapsePattern>(
          e, UIA_ExpandCollapsePatternId);
      ExpandCollapseState current{};
      require(p && SUCCEEDED(p->get_CurrentExpandCollapseState(&current)) &&
              current != ExpandCollapseState_LeafNode, L"unsupported");
      bool expand = request.op == Op::expand;
      require(current == ExpandCollapseState_PartiallyExpanded ||
              current == (expand ? ExpandCollapseState_Collapsed :
                                   ExpandCollapseState_Expanded), L"state-changed");
      return dispatch(p, [expand](auto target) {
        return expand ? target->Expand() : target->Collapse();
      });
    }
    case Op::setValue: {
      require(n.meta.type == UIA_EditControlTypeId, L"unsupported");
      auto p = pattern<IUIAutomationValuePattern>(e, UIA_ValuePatternId);
      BOOL readOnly = TRUE;
      require(p && SUCCEEDED(p->get_CurrentIsReadOnly(&readOnly)), L"unsupported");
      require(!readOnly, L"read-only");
      String replacement;
      replacement.value = SysAllocStringLen(request.text.data(),
                                            UINT(request.text.size()));
      require(replacement.value != nullptr, L"out-of-memory");
      return dispatch(p, [&](auto target) {
        return target->SetValue(replacement.value);
      });
    }
    default:
      throw Failure{L"invalid-request"};
    }
  }

  bool collect(Node &n, unsigned depth, const std::wstring &parent) {
    if (request.op == Op::tree || request.op == Op::find) {
      if (!request.matches(roleName(n.meta.type), n.name, n.id,
                           n.meta.focused != FALSE))
        return true;
      auto row = describe(job, n, depth, parent, false);
      size_t size = winrt::to_string(row.Stringify()).size() + 1;
      if (bytes + size > maxResult || nodes.Size() >= request.limit) {
        partial(bytes + size > maxResult ? L"bytes" : L"limit", true);
        return false;
      }
      bytes += size;
      nodes.Append(row);
      return true;
    }
    bool target = request.element.empty() ?
        (request.op == Op::caret && n.meta.focused &&
         (n.meta.type == UIA_EditControlTypeId ||
          n.meta.type == UIA_DocumentControlTypeId)) : n.token == request.element;
    if (!target)
      return true;
    if (writes(request.op)) {
      result = act();
    } else {
      verify();
      result = success();
      if (request.op == Op::state)
        result.Insert(L"node", describe(job, n, depth, parent, true));
      else {
        auto box = caretBox(job, n);
        Json caret;
        coordinates(caret, box, job.scope.frame);
        result.Insert(L"caret", caret);
        focused(job, n);
      }
      verify();
    }
    return false;
  }

  bool walk(const Element &e, unsigned depth) {
    checkTime(job);
    if (visited && GetTickCount64() + 400 >= job.deadline &&
        (request.op == Op::tree || request.op == Op::find ||
         request.op == Op::protection)) {
      // Reserve time for target revalidation and the bounded JSON reply.
      partial(L"time", true);
      return false;
    }
    if (++visited > maxVisited ||
        ((request.op == Op::tree || request.op == Op::find) &&
         nodes.Size() >= request.limit)) {
      partial(visited > maxVisited ? L"visited" : L"limit", true);
      return false;
    }
    Node n;
    n.element = e;
    if (!metadata(e, job, depth == 0, n.meta)) {
      partial(L"provider");
      return true;
    }
    if (n.meta.password) {
      password = true;
      return request.op != Op::protection;
    }
    if (request.op == Op::protection && n.meta.type == UIA_EditControlTypeId) {
      try {
        plainControl(n);
      } catch (const Failure &) {
        partial(L"provider");
        return true;
      }
    }
    if (depth && n.meta.visible && request.op == Op::protection &&
        supports(e, UIA_IsContentElementPropertyId))
      ++visibleChildren;
    if (request.op != Op::protection) {
      if (!n.meta.visible)
        return true;
      std::wstring parent = path.empty() ? std::wstring{} : path.back().token;
      try {
        identity(n, signer, parent, needLabels());
      } catch (const Failure &failure) {
        if (failure.code != std::wstring_view(L"protected") &&
            failure.code != std::wstring_view(L"provider-error"))
          throw;
        partial(L"provider");
        return true;
      }
      path.push_back(std::move(n));
      if (!collect(path.back(), depth, parent))
        return false;
    }
    Element child;
    if (FAILED(walker->GetFirstChildElementBuildCache(e.get(), cache.get(),
                                                      child.put()))) {
      partial(L"provider");
    } else if (depth >= request.depth) {
      if (child)
        partial(L"depth");
    } else {
      while (child) {
        if (!walk(child, depth + 1))
          return false;
        Element next;
        if (FAILED(walker->GetNextSiblingElementBuildCache(
                child.get(), cache.get(), next.put()))) {
          partial(L"provider");
          break;
        }
        child = std::move(next);
      }
    }
    if (request.op != Op::protection)
      path.pop_back();
    return true;
  }

public:
  Inspector(const Job &j, const Request &r) : job(j), request(r), signer(j, r) {}
  Json run() {
    path.reserve(maxDepth + 1);
    com_ptr<IUIAutomationCondition> raw;
    require(SUCCEEDED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr,
                            CLSCTX_INPROC_SERVER, IID_PPV_ARGS(api.put()))) &&
            SUCCEEDED(api->get_RawViewWalker(walker.put())) &&
            SUCCEEDED(api->get_RawViewCondition(raw.put())) &&
            SUCCEEDED(api->CreateCacheRequest(cache.put())) &&
            SUCCEEDED(cache->put_TreeFilter(raw.get())) &&
            SUCCEEDED(cache->put_TreeScope(TreeScope_Element)), L"provider-error");
    // Only non-content metadata is prefetched, one element at a time. In
    // particular, do not request Name, Value, Text, or a whole descendant cache.
    for (PROPERTYID id : {UIA_ProcessIdPropertyId, UIA_NativeWindowHandlePropertyId,
         UIA_ControlTypePropertyId, UIA_IsPasswordPropertyId, UIA_IsContentElementPropertyId,
         UIA_IsOffscreenPropertyId, UIA_BoundingRectanglePropertyId,
         UIA_IsEnabledPropertyId, UIA_HasKeyboardFocusPropertyId,
         UIA_IsKeyboardFocusablePropertyId, UIA_IsInvokePatternAvailablePropertyId,
         UIA_IsTogglePatternAvailablePropertyId, UIA_IsValuePatternAvailablePropertyId,
         UIA_IsExpandCollapsePatternAvailablePropertyId,
         UIA_IsSelectionItemPatternAvailablePropertyId})
      require(SUCCEEDED(cache->AddProperty(id)), L"provider-error");
    Element root;
    require(SUCCEEDED(api->ElementFromHandleBuildCache(job.provider(), cache.get(),
                root.put())) && root, L"provider-error");
    walk(root, 0);
    if (result && writes(request.op))
      return result;
    checkTarget(job);
    auto status = affinity(job.root);
    if (request.op == Op::protection) {
      const wchar_t *state = status.blocked ? L"protected" :
          password ? L"password" :
          (status.uncertain || truncatedBy || !visibleChildren) ? L"unknown" :
          L"clear";
      return protection(state, truncatedBy != nullptr, status.known);
    }
    require(!status.blocked && !status.uncertain, L"protected");
    if (result)
      return result;
    if (request.op == Op::tree || request.op == Op::find) {
      require(request.op != Op::tree || nodes.Size(), L"provider-error");
      auto j = success();
      flag(j, L"truncated", truncatedBy != nullptr);
      if (truncatedBy)
        str(j, L"truncatedBy", truncatedBy);
      j.Insert(L"nodes", nodes);
      return j;
    }
    throw Failure{request.element.empty() ? L"caret-unavailable" : L"stale-element"};
  }
};
} // namespace

Json inspect(const Job &job, const Request &request) {
  checkTarget(job);
  auto status = affinity(job.root);
  if (status.blocked || status.uncertain) {
    if (request.op == Op::protection)
      return protection(status.blocked ? L"protected" : L"unknown", true, status.known);
    throw Failure{L"protected"};
  }
  return Inspector(job, request).run();
}
} // namespace zeph::uia::detail
