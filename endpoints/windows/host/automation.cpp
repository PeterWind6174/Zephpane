#include "automation.h"
#include "capture.h"
#include "uia/request.h"
#include <chrono>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace winrt;
using namespace Windows::Data::Json;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
namespace {
using J = JsonObject;
using namespace zeph::uia::detail;
void str(J &j, const wchar_t *key, std::wstring_view s) {
  j.Insert(key, JsonValue::CreateStringValue(s));
}
void num(J &j, const wchar_t *key, double n) {
  j.Insert(key, JsonValue::CreateNumberValue(n));
}
J packet(const wchar_t *type, uint64_t op) {
  J j;
  str(j, L"type", type);
  num(j, L"op", double(op));
  return j;
}
RECT area(J obj, LONG width, LONG height) {
  LONG x = bounded(obj.GetNamedNumber(L"x", -1), 0, width - 1);
  LONG y = bounded(obj.GetNamedNumber(L"y", -1), 0, height - 1);
  LONG w = bounded(obj.GetNamedNumber(L"width", -1), 1, width - x);
  LONG h = bounded(obj.GetNamedNumber(L"height", -1), 1, height - y);
  return {x, y, x + w, y + h};
}
std::wstring encode(std::vector<uint8_t> pixels, unsigned w, unsigned h,
                    UINT dpi) {
  init_apartment(apartment_type::multi_threaded);
  struct Apartment {
    ~Apartment() { uninit_apartment(); }
  } apartment;
  using namespace Windows::Graphics::Imaging;
  using namespace Windows::Storage::Streams;
  InMemoryRandomAccessStream stream;
  auto encoder =
      BitmapEncoder::CreateAsync(BitmapEncoder::PngEncoderId(), stream).get();
  encoder.SetPixelData(BitmapPixelFormat::Bgra8, BitmapAlphaMode::Ignore, w, h,
                       dpi, dpi, pixels);
  encoder.FlushAsync().get();
  if (!stream.Size() || stream.Size() > 8 * 1024 * 1024)
    return {};
  stream.Seek(0);
  auto size = static_cast<uint32_t>(stream.Size());
  auto data =
      stream.ReadAsync(Buffer(size), size, InputStreamOptions::None).get();
  if (data.Length() != size)
    return {};
  return std::wstring(Windows::Security::Cryptography::CryptographicBuffer::
                          EncodeToBase64String(data));
}
} // namespace
struct Automation::Task {
  Target window;
  uint64_t op{};
  bool write{}, screenshot{};
  handle cancelEvent{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
  Clock::time_point deadline{Clock::now() + 17s};
  std::future<J> response;
  std::future<std::wstring> encoded;
  std::unique_ptr<Capture> frame;
  std::wstring base64, element;
  size_t offset{};
  RECT area{};
  J description;
  enum State {
    normal,
    region,
    before,
    capture,
    after,
    checkRegion,
    publish
  } state = normal;
  ~Task() {
    if (cancelEvent)
      SetEvent(cancelEvent.get());
  }
  void submit(J request) {
    auto &s = window.source;
    response =
        zeph::uia::submit(s.window, s.pid, request,
                          {true, window.canWrite, window.epoch, window.id,
                           window.geometry, s.rect, s.dpi, window.content},
                          cancelEvent.get());
  }
  void check(State phase) {
    state = phase;
    J request;
    if (state == region || state == checkRegion) {
      str(request, L"action", L"state");
      str(request, L"element", element);
    } else
      str(request, L"action", L"protection");
    submit(request);
  }
  bool valid(const Target *now) const {
    return now && now->epoch == window.epoch && now->id == window.id &&
           now->geometry == window.geometry &&
           now->source.window == window.source.window &&
           now->source.pid == window.source.pid &&
           now->source.app == window.source.app &&
           now->content == window.content && (!screenshot || now->capture) &&
           (!write || now->canWrite) &&
           WaitForSingleObject(cancelEvent.get(), 0) == WAIT_TIMEOUT;
  }
  bool step(const Reply &reply) {
    auto &s = window.source;
    LONG w = s.rect.right - s.rect.left, h = s.rect.bottom - s.rect.top;
    LONG rw = area.right - area.left, rh = area.bottom - area.top;
    if (state == capture) {
      if (!frame->frame(w, h, [&](const uint8_t *p, int stride) {
            std::vector<uint8_t> pixels(size_t(rw) * rh * 4);
            for (LONG y = 0; y < rh; ++y)
              memcpy(pixels.data() + size_t(y) * rw * 4,
                     p + size_t(y + area.top) * stride + area.left * 4, rw * 4);
            auto time = std::chrono::system_clock::now().time_since_epoch();
            num(description, L"capturedAtMs",
                double(
                    std::chrono::duration_cast<std::chrono::milliseconds>(time)
                        .count()));
            encoded = std::async(std::launch::async, encode, std::move(pixels),
                                 rw, rh, s.dpi);
          }))
        return false;
      frame.reset();
      check(after);
      return false;
    }
    if (state != publish) {
      if (response.wait_for(0ms) != std::future_status::ready)
        return false;
      J value = response.get();
      if (!value.GetNamedBoolean(L"ok", false) || state == normal) {
        // Never echo UIA values or text from an internal screenshot check.
        if (state != normal)
          reply(failure(op, L"capture-unavailable"));
        else {
          num(value, L"id", double(window.id));
          num(value, L"geometry", double(window.geometry));
          if (window.refreshActionsAt && value.GetNamedBoolean(L"ok", false)) {
            const auto now = GetTickCount64();
            num(value, L"refreshActionsMs",
                window.refreshActionsAt > now
                    ? double(window.refreshActionsAt - now)
                    : 1.);
          }
          reply(result(op, value));
        }
        return true;
      }
      if (state == region || state == checkRegion) {
        auto box = ::area(value.GetNamedObject(L"node"), w, h);
        if (state == region) {
          area = box;
          check(before);
          return false;
        }
        require(EqualRect(&box, &area), L"stale-element");
        state = publish;
      } else {
        auto protection = value.GetNamedString(L"protection", L"unknown");
        require(protection == L"clear", L"capture-protected-or-uncertain");
        if (state == before) {
          frame = std::make_unique<Capture>(s.window, nullptr, false);
          state = capture;
          return false;
        }
        if (!element.empty()) {
          check(checkRegion);
          return false;
        }
        state = publish;
      }
    }
    if (encoded.valid()) {
      if (encoded.wait_for(0ms) != std::future_status::ready)
        return false;
      base64 = encoded.get();
      require(!base64.empty(), L"capture-too-large");
    }
    // A separate final result releases the in-memory image to the requester.
    // Recheck the target and grants for every bounded group of chunks.
    for (unsigned i = 0; offset < base64.size() && i < 3; ++i) {
      auto part = packet(L"agentChunk", op);
      auto slice = std::wstring_view(base64).substr(offset, 32 * 1024);
      num(part, L"offset", double(offset));
      str(part, L"data", slice);
      reply(part);
      offset += slice.size();
    }
    if (offset < base64.size())
      return false;
    description.Insert(L"ok", JsonValue::CreateBooleanValue(true));
    str(description, L"mimeType", L"image/png");
    str(description, L"source", L"window-wgc");
    str(description, L"coordinates", L"window-physical-px");
    num(description, L"id", double(window.id));
    num(description, L"geometry", double(window.geometry));
    num(description, L"x", area.left);
    num(description, L"y", area.top);
    num(description, L"width", rw);
    num(description, L"height", rh);
    num(description, L"dpi", s.dpi);
    num(description, L"bytesBase64", double(offset));
    reply(result(op, description));
    return true;
  }
};
Automation::Automation() = default;
Automation::~Automation() = default;
uint64_t Automation::sourceId() const { return task ? task->window.id : 0; }
bool Automation::writing() const { return task && task->write; }
bool Automation::capturing() const { return task && task->screenshot; }
void Automation::cancel() {
  if (task)
    SetEvent(task->cancelEvent.get());
}
Automation::Json Automation::result(uint64_t op, J value) {
  J obj = packet(L"agentResult", op);
  obj.Insert(L"result", value);
  return obj;
}
Automation::Json Automation::failure(uint64_t op, const wchar_t *reason,
                                     bool uncertain) {
  J j;
  j.Insert(L"ok", JsonValue::CreateBooleanValue(false));
  if (uncertain)
    j.Insert(L"uncertain", JsonValue::CreateBooleanValue(true));
  str(j, L"error", reason);
  return result(op, j);
}
void Automation::begin(uint64_t op, const Target &target, J request,
                       const Reply &reply) {
  if (task) {
    reply(failure(op, L"busy"));
    return;
  }
  try {
    auto t = std::make_unique<Task>();
    require(bool(t->cancelEvent), L"worker-unavailable");
    t->op = op;
    t->window = target;
    auto action = request.GetNamedString(L"action", L"");
    if (action == L"screenshot") {
      require(target.capture, L"denied");
      auto r = target.source.rect;
      LONG w = r.right - r.left, h = r.bottom - r.top;
      require(w > 0 && h > 0 && int64_t(w) * h <= 16777216,
              L"capture-too-large");
      t->area = {0, 0, w, h};
      t->screenshot = true;
      t->element = request.GetNamedString(L"element", L"");
      if (request.HasKey(L"region")) {
        require(t->element.empty());
        t->area = area(request.GetNamedObject(L"region"), w, h);
      }
      t->check(t->element.empty() ? Task::before : Task::region);
    } else {
      auto opCode = operation(action);
      t->write = writes(opCode);
      require(!t->write || target.canWrite, L"input-denied-or-busy");
      t->submit(request);
    }
    task = std::move(t);
  } catch (const Failure &e) {
    reply(failure(op, e.code));
  } catch (...) {
    reply(failure(op, L"invalid-request"));
  }
}
void Automation::poll(const Target *current, const Reply &reply) {
  if (!task)
    return;
  try {
    require(task->valid(current), L"cancelled-or-stale");
    require(Clock::now() < task->deadline, L"timeout");
    if (!task->step(reply))
      return;
  } catch (const Failure &e) {
    reply(failure(task->op, e.code, task->write));
  } catch (...) {
    reply(failure(task->op, L"unavailable", task->write));
  }
  task.reset();
}
