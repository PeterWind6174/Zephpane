#include "clipboard.h"
#include "packet.h"
#include "transfer.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <deque>
#include <functional>
#include <stdexcept>

namespace zeph {
namespace {
using namespace wire;
constexpr size_t maximum = 4 * maxImagePixels + 64;
enum Msg : uint8_t { Config = 1, Accept, First, Next, Receipt };
bool utf8(const std::string &s) {
  size_t i = 0;
  while (i < s.size()) {
    auto c = uint8_t(s[i++]);
    if (!c)
      return false;
    if (c < 0x80)
      continue;
    if (c < 0xC2 || c > 0xF4)
      return false;
    unsigned n = c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
    if (s.size() - i < n)
      return false;
    auto b = uint8_t(s[i]);
    if ((c == 0xE0 && b < 0xA0) || (c == 0xED && b >= 0xA0) ||
        (c == 0xF0 && b < 0x90) || (c == 0xF4 && b >= 0x90))
      return false;
    while (n--)
      if ((uint8_t(s[i++]) & 0xC0) != 0x80)
        return false;
  }
  return true;
}
std::string lower(std::string s) {
  for (char &c : s)
    if (c >= 'A' && c <= 'Z')
      c += 32;
  return s;
}
void append(Bytes &b, std::string_view value) {
  for (unsigned i = 0; i < 4; i++)
    b.push_back(uint8_t(value.size() >> (8 * i)));
  b.insert(b.end(), value.begin(), value.end());
}
Bytes encode(const Clip &c) {
  Bytes out;
  if (c.right() == ClipText) {
    append(out, c.text);
    append(out, c.html);
    append(out, c.rtf);
  } else if (c.right() == ClipImage) {
    for (auto n : {c.width, c.height}) {
      out.push_back(uint8_t(n));
      out.push_back(uint8_t(n >> 8));
    }
    out.insert(out.end(), c.bgra.begin(), c.bgra.end());
  } else
    for (auto &path : c.files)
      append(out, path);
  return out;
}
Clip decode(uint32_t right, Bytes b) {
  std::span<const uint8_t> data = b;
  auto number = [&](unsigned n) {
    expect(data.size() >= n);
    uint32_t v = 0;
    for (unsigned i = 0; i < n; i++)
      v |= uint32_t(data[i]) << (8 * i);
    data = data.subspan(n);
    return v;
  };
  auto read = [&](size_t limit) {
    auto n = number(4);
    expect(n <= limit && n <= data.size());
    std::string s(reinterpret_cast<const char *>(data.data()), n);
    data = data.subspan(n);
    return s;
  };
  Clip c;
  if (right == ClipText) {
    c.text = read(maxTextBytes);
    c.html = read(maxTextBytes);
    c.rtf = read(maxTextBytes);
    expect(data.empty());
  } else if (right == ClipFile) {
    while (!data.empty()) {
      expect(c.files.size() < 256);
      c.files.push_back(read(4096));
    }
  } else {
    expect(right == ClipImage);
    c.width = number(2);
    c.height = number(2);
    c.bgra.assign(data.begin(), data.end());
  }
  expect(c.right() == right && c.valid());
  return c;
}
} // namespace
uint32_t Clip::right() const {
  if (!files.empty())
    return ClipFile;
  if (!bgra.empty())
    return ClipImage;
  if (!text.empty())
    return ClipText;
  return 0;
}
bool Clip::valid() const {
  auto r = right();
  if (!r)
    return false;
  if (r != ClipText && (!text.empty() || !html.empty() || !rtf.empty()))
    return false;
  if (r != ClipImage && (!bgra.empty() || width || height))
    return false;
  if (r == ClipImage)
    return width && height && width <= 8192 && height <= 8192 &&
           uint64_t(width) * height <= maxImagePixels &&
           bgra.size() == uint64_t(width) * height * 4;
  if (r == ClipFile) {
    if (files.size() > 256)
      return false;
    for (auto &p : files)
      if (p.size() > 4096 || p.find('\0') != p.npos ||
          !zp_file_valid(p.c_str()))
        return false;
    return true;
  }
  return text.size() <= maxTextBytes && utf8(text) &&
         (html.empty() || portableHtml(html)) &&
         (rtf.empty() || portableRtf(rtf));
}
bool portableHtml(const std::string &s) {
  if (s.empty() || s.size() > maxTextBytes || !utf8(s))
    return false;
  // A deliberately small subset for office text. No remote resources
  // or attributes are copied into other applications.
  constexpr std::string_view names[] = {
      "b",     "strong", "i",   "em",   "u",     "p",    "br",
      "ul",    "li",     "ol",  "span", "div",   "s",    "pre",
      "code",  "sub",    "sup", "h1",   "h2",    "h3",   "blockquote",
      "table", "tr",     "td",  "th",   "tbody", "thead"};
  for (size_t i = 0; (i = s.find('<', i)) != s.npos;) {
    auto end = s.find('>', ++i);
    if (end == s.npos || end - i > 24)
      return false;
    auto tag = lower(s.substr(i, end - i));
    if (tag.starts_with('/'))
      tag.erase(0, 1);
    if (tag.ends_with('/'))
      tag.pop_back();
    while (tag.ends_with(' '))
      tag.pop_back();
    if (std::ranges::find(names, tag) == std::end(names))
      return false;
    i = end + 1;
  }
  return true;
}
bool portableRtf(const std::string &s) {
  if (!s.starts_with("{\\rtf1") || s.size() > maxTextBytes ||
      s.find('\0') != s.npos)
    return false;
  constexpr std::string_view allowed[] = {"rtf",
                                          "ansi",
                                          "ansicpg",
                                          "deff",
                                          "deflang",
                                          "uc",
                                          "u",
                                          "fonttbl",
                                          "colortbl",
                                          "f",
                                          "fnil",
                                          "fswiss",
                                          "froman",
                                          "fmodern",
                                          "fcharset",
                                          "red",
                                          "green",
                                          "blue",
                                          "b",
                                          "i",
                                          "ul",
                                          "ulnone",
                                          "strike",
                                          "tab",
                                          "line",
                                          "par",
                                          "pard",
                                          "plain",
                                          "fs",
                                          "cf",
                                          "highlight",
                                          "lang",
                                          "viewkind",
                                          "sa",
                                          "sb",
                                          "sl",
                                          "slmult",
                                          "ql",
                                          "qr",
                                          "qc",
                                          "qj",
                                          "li",
                                          "ri",
                                          "fi",
                                          "super",
                                          "sub",
                                          "nosupersub",
                                          "cocoartf",
                                          "cocoatextscaling",
                                          "cocoaplatform",
                                          "expandedcolortbl",
                                          "csgenericrgb",
                                          "cocoaRGB",
                                          "paperw",
                                          "paperh",
                                          "margl",
                                          "margr",
                                          "margt",
                                          "margb",
                                          "vieww",
                                          "viewh",
                                          "pardirnatural",
                                          "partightenfactor",
                                          "kerning",
                                          "kerningpart",
                                          "outl",
                                          "strokewidth",
                                          "strokec",
                                          "expnd",
                                          "expndtw",
                                          "up",
                                          "dn"};
  int depth = 0;
  for (size_t i = 0; i < s.size();) {
    auto c = s[i++];
    if (c == '{') {
      if (++depth > 64)
        return false;
    } else if (c == '}') {
      if (--depth < 0)
        return false;
    } else if (c == '\\') {
      if (i == s.size())
        return false;
      auto pos = i;
      while (i < s.size() &&
             ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z')))
        ++i;
      if (pos == i) {
        if (std::string_view("\\{}*'~-_\r\n").find(s[i++]) == s.npos)
          return false;
      } else if (i - pos > 32 ||
                 std::ranges::find(allowed,
                                   std::string_view(s).substr(pos, i - pos)) ==
                     std::end(allowed))
        return false;
    } else if (!depth && c != '\n' && c != '\r')
      return false;
  }
  return depth == 0;
}
std::string windowsHtml(const std::string &fragment) {
  if (!portableHtml(fragment))
    return {};
  auto header = [](unsigned h, unsigned e, unsigned f, unsigned last) {
    char buf[180]{};
    std::snprintf(buf, sizeof(buf),
                  "Version:1.0\r\nStartHTML:%010u\r\nEndHTML:%"
                  "010u\r\nStartFragment:%010u\r\nEndFragment:%010u\r\n",
                  h, e, f, last);
    return std::string(buf);
  };
  const std::string prefix = "<html><body><!--StartFragment-->",
                    suffix = "<!--EndFragment--></body></html>";
  unsigned start = unsigned(header(0, 0, 0, 0).size()),
           first = start + unsigned(prefix.size());
  unsigned last = first + unsigned(fragment.size());
  return header(start, last + unsigned(suffix.size()), first, last) + prefix +
         fragment + suffix;
}
std::string htmlFragment(std::string_view html) {
  auto offset = [&](std::string_view key) {
    auto pos = html.substr(0, 2048).find(key);
    if (pos == html.npos)
      return html.npos;
    pos += key.size();
    while (pos < html.size() && html[pos] == ' ')
      ++pos;
    size_t n = 0;
    return std::from_chars(html.data() + pos, html.data() + html.size(), n)
                       .ec == std::errc{}
               ? n
               : html.npos;
  };
  auto start = offset("StartFragment:"), end = offset("EndFragment:");
  if (start >= end || end > html.size() || end - start > maxTextBytes)
    return {};
  std::string fragment(html.substr(start, end - start));
  return portableHtml(fragment) ? fragment : std::string{};
}

struct ClipboardLink::Impl {
  DataPort &port;
  const bool host;
  const uint32_t maximumRights;
  ClipboardStatus info;
  bool active = false;
  std::optional<Clip> delivered;
  std::deque<Bytes> headers;
  struct Flow {
    Bytes bytes;
    uint32_t kind{}, number{}, length{}, pos{}, credit{};
  } in, out;
  uint32_t seq = 0;
  Impl(DataPort &port, bool isHost, uint32_t rights)
      : port(port), host(isHost),
        maximumRights(sanitize(rights) & clipboardRights) {
    if (!maximumRights || !port.begin())
      throw std::invalid_argument("clipboard unavailable");
    active = true;
  }
  void reset() {
    delivered.reset();
    headers.clear();
    in = out = {};
    info.ready = false;
    info.rights = info.mode = 0;
    info.rich = false;
  }
  void shutdown() {
    reset();
    if (active)
      port.end();
    active = false;
  }
  ~Impl() { shutdown(); }
  bool sending() const {
    return active && info.ready && (info.mode & (host ? ToViewer : ToHost));
  }
  bool receiving() const {
    return active && info.ready && (info.mode & (host ? ToHost : ToViewer));
  }
  void add(Packet p) {
    expect(headers.size() < 128);
    headers.emplace_back(std::move(p.data));
  }
  void config(Msg kind) {
    add(Packet(kind)
            .number(info.epoch, 4)
            .number(info.mode, 1)
            .number(info.rights, 4)
            .number(info.rich, 1));
  }
  void consume(Cursor c) {
    auto type = c.tag();
    auto version = uint32_t(c.number(4));
    if (type == Config || type == Accept) {
      expect(host == (type == Config));
      auto mode = c.tag();
      auto mask = uint32_t(c.number(4));
      auto rich = c.flag();
      c.done();
      expect(mode <= 3u && ((mask & ~maximumRights) == 0) &&
             bool(mode) == bool(mask) && (!rich || (mask & ClipText)));
      if (host) {
        expect(version > info.epoch);
        reset();
        info.epoch = version;
        info.mode = mode;
        info.rights = mask;
        info.rich = rich;
        config(Accept);
      } else {
        if (version < info.epoch)
          return;
        expect(version == info.epoch && mode == info.mode &&
               mask == info.rights && rich == info.rich && !info.ready);
      }
      info.ready = true;
      return;
    }
    if (version < info.epoch)
      return;
    expect(version == info.epoch && info.ready);
    auto id = uint32_t(c.number(4));
    expect(id > 0);
    if (type == Receipt) {
      expect(sending());
      auto n = uint32_t(c.number(4));
      c.done();
      if (id < out.number)
        return;
      expect(id == out.number && n <= out.pos && n > out.credit);
      out.credit = n;
      if (out.credit == out.length) {
        out.bytes = {};
        ++info.sent;
      }
      return;
    }
    expect(receiving() && (type == First || type == Next));
    if (type == First) {
      auto format = uint32_t(c.number(4)), len = uint32_t(c.number(4));
      expect(id > in.number && (info.rights & format) && len > 0 &&
             ((format == ClipText && len <= 3 * maxTextBytes + 12) ||
              (format == ClipImage && len <= maximum) ||
              (format == ClipFile && len <= 256 * (4096 + 4))));
      if (delivered) {
        ++info.skipped;
        delivered.reset();
      }
      in = {};
      in.number = id;
      in.length = len;
      in.kind = format;
    } else
      expect(id == in.number && in.pos && in.pos < in.length);
    auto offset = c.number(4);
    auto part = c.tail();
    expect(offset == in.pos && !part.empty() &&
           part.size() <= in.length - offset);
    in.bytes.insert(in.bytes.end(), part.begin(), part.end());
    in.pos += uint32_t(part.size());
    if (in.pos == in.length) {
      auto clip = decode(in.kind, std::move(in.bytes));
      expect(info.rich || (clip.html.empty() && clip.rtf.empty()));
      delivered = std::move(clip);
      ++info.received;
    }
    add(Packet(Receipt).number(version, 4).number(id, 4).number(in.pos, 4));
  }
  bool pump() {
    if (!active)
      return false;
    try {
      for (int i = 0; i < 40; ++i) {
        auto b = port.take();
        if (b.empty())
          break;
        consume(Cursor(std::move(b)));
      }
      for (int i = 0; i < 64; ++i) {
        bool control = !headers.empty();
        if (!control && (out.bytes.empty() || out.pos >= out.length ||
                         out.pos - out.credit >= 512 * 1024))
          break;
        Packet pkt(out.pos ? Next : First);
        size_t count = 0;
        if (!control) {
          pkt.number(info.epoch, 4).number(out.number, 4);
          if (!out.pos)
            pkt.number(out.kind, 4).number(out.length, 4);
          pkt.number(out.pos, 4);
          count = std::min<size_t>(DataPort::maxPacket - pkt.data.size(),
                                   out.length - out.pos);
          pkt.bytes(
              std::span<const uint8_t>(out.bytes).subspan(out.pos, count));
        }
        auto result = port.send(control ? headers.front() : pkt.data);
        if (result == Delivery::Busy)
          break;
        expect(result == Delivery::Queued);
        if (control)
          headers.pop_front();
        else
          out.pos += uint32_t(count);
      }
      return true;
    } catch (...) {
      shutdown();
      return false;
    }
  }
};
ClipboardLink::ClipboardLink(DataPort &port, bool host, uint32_t rights)
    : p(std::make_unique<Impl>(port, host, rights)) {}
ClipboardLink::~ClipboardLink() = default;
void ClipboardLink::revoke() { p->shutdown(); }
bool ClipboardLink::configure(unsigned direction, uint32_t formats, bool rich) {
  if (!p->active || p->host || direction > 3 || p->info.epoch == UINT32_MAX)
    return false;
  if (!direction)
    formats = 0;
  if ((formats & ~p->maximumRights) || (direction && !formats))
    return false;
  p->reset();
  p->info.mode = direction;
  p->info.rights = formats;
  p->info.rich = rich && (formats & ClipText);
  ++p->info.epoch;
  p->config(Config);
  return true;
}
bool ClipboardLink::publish(Clip clip) {
  if (!p->info.rich) {
    clip.html.clear();
    clip.rtf.clear();
  }
  if (!p->sending() || !(clip.right() & p->info.rights) || !clip.valid() ||
      p->seq == UINT32_MAX) {
    skip();
    return false;
  }
  p->out = {};
  p->out.number = ++p->seq;
  p->out.kind = clip.right();
  p->out.bytes = encode(clip);
  p->out.length = uint32_t(p->out.bytes.size());
  return true;
}
bool ClipboardLink::poll() { return p->pump(); }
bool ClipboardLink::sends() const { return p->sending(); }
bool ClipboardLink::receives() const { return p->receiving(); }
ClipboardStatus ClipboardLink::status() const { return p->info; }
uint32_t ClipboardLink::incomingId() const { return p->in.number; }
void ClipboardLink::skip() { ++p->info.skipped; }
std::optional<Clip> ClipboardLink::take() {
  auto clip = std::move(p->delivered);
  p->delivered.reset();
  return clip;
}
ClipboardSync::Stamp ClipboardSync::Stamp::of(const Clip &clip, bool rich) {
  Stamp stamp;
  stamp.kind = clip.right();
  if (stamp.kind != ClipText && stamp.kind != ClipImage)
    return {};
  std::hash<std::string_view> hash;
  if (stamp.kind == ClipImage) {
    stamp.width = clip.width;
    stamp.height = clip.height;
    stamp.length = clip.bgra.size();
    stamp.content = hash(std::string_view(
        reinterpret_cast<const char *>(clip.bgra.data()), stamp.length));
  } else {
    stamp.length = clip.text.size();
    stamp.content = hash(clip.text);
    if (rich) {
      if (!clip.html.empty())
        stamp.html = hash(clip.html);
      if (!clip.rtf.empty())
        stamp.rtf = hash(clip.rtf);
    }
  }
  stamp.until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  return stamp;
}
bool ClipboardSync::Stamp::matches(const Stamp &next) const {
  // A text-only mirror must not replace formatting, but an explicit new rich
  // format with the same plain text should be sent.
  return kind && kind == next.kind && width == next.width &&
         height == next.height && length == next.length &&
         content == next.content && (!next.html || next.html == html) &&
         (!next.rtf || next.rtf == rtf);
}
void ClipboardSync::clearPending() {
  reading = writing = {};
  incoming.reset();
  delivery = ClipboardDelivery::None;
}
bool ClipboardSync::configure(unsigned mode, uint32_t formats, bool rich) {
  if (!channel.configure(mode, formats, rich))
    return false;
  clearPending();
  recent = {};
  offered.clear();
  delivered = 0;
  return true;
}
bool ClipboardSync::submitDrop(ClipboardDevice &device, Clip clip,
                               uint32_t expectedEpoch) {
  // Explicit user action, never overwrite the source clipboard. In
  // particular, changing direction after review invalidates this offer.
  const auto s = channel.status();
  if (host || !channel.sends() || !expectedEpoch || epoch != expectedEpoch ||
      s.epoch != epoch || !seen || device.sequence() != seen ||
      (clip.right() != ClipText && clip.right() != ClipImage) ||
      !(clip.right() & s.rights) || !clip.valid())
    return false;
  auto stamp = Stamp::of(clip, s.rich);
  if (!channel.publish(std::move(clip)))
    return false;
  recent = stamp;
  offered.clear();
  return true;
}
bool ClipboardSync::hasDelivery(const ClipboardDevice &device) const {
  return !host && delivered && delivered == seen &&
         epoch == channel.status().epoch && channel.receives() &&
         device.sequence() == delivered;
}
std::optional<Clip> ClipboardSync::dragDelivery(ClipboardDevice &device) {
  if (!hasDelivery(device))
    return {};
  auto c = device.readDelivery();
  if (!c || !hasDelivery(device) || !c->valid() ||
      !(c->right() & channel.status().rights) ||
      (c->right() != ClipText && c->right() != ClipImage))
    return {};
  return c;
}
bool ClipboardSync::poll(ClipboardDevice &device, Clock::time_point now) {
  if (!channel.poll()) {
    recent = {};
    clearPending();
    return false;
  }
  auto info = channel.status();
  if (!info.ready || !info.mode || epoch != info.epoch) {
    currentTransfer = 0;
    clearPending();
    recent = {};
    delivered = 0;
    offered.clear();
    if (!info.ready || !info.mode)
      return true;
  }
  if (now >= recent.until)
    recent = {};
  auto current = device.sequence();
  if (channel.incomingId() != currentTransfer) {
    currentTransfer = channel.incomingId();
    originalRevision = current;
    if (incoming) {
      channel.skip();
      writing = {};
      incoming.reset();
      delivery = ClipboardDelivery::None;
    }
  }
  if (!current) {
    if (channel.take() || incoming)
      channel.skip();
    clearPending();
    delivered = 0;
    return true;
  }
  if (info.epoch != epoch) {
    seen = current; // never import content copied before enabling
    epoch = info.epoch;
    delivered = 0;
    offered.clear();
  }
  const bool changed = current != seen;
  if (changed) {
    // Another local program (or the user) took ownership. Do not write an
    // older, locked delivery on top of its new content, even in one-way mode.
    if (incoming)
      channel.skip();
    const bool replaced = incoming || (delivered && now < recent.until);
    clearPending();
    if (replaced)
      delivery = ClipboardDelivery::Replaced;
    delivered = 0;
    seen = current;
    offered.clear();
  }
  if (channel.sends() && (changed || reading.waiting())) {
    if (reading.expired(now)) {
      channel.skip();
      reading = {};
    } else if (now >= reading.next) {
      auto local = device.read(info.rights, info.rich);
      if (!local && device.busy() && device.sequence() == current) {
        reading.retry(now);
      } else {
        reading = {};
        if (!local || device.sequence() != current || !local->valid() ||
            !(local->right() & info.rights))
          channel.skip();
        else if (!host && local->right() == ClipFile) {
          offered = std::move(local->files);
          remote = false;
          recent = {};
        } else {
          auto stamp = Stamp::of(*local, info.rich);
          if (recent.matches(stamp))
            channel.skip();
          else if (channel.publish(std::move(*local)))
            recent = stamp;
        }
      }
    }
  }
  if (auto received = channel.take()) {
    writing = {};
    delivery = ClipboardDelivery::None;
    delivered = 0;
    if (!channel.receives() || ((changed || reading.waiting()) && host) ||
        device.sequence() != seen || seen != originalRevision) {
      channel.skip();
      delivery = ClipboardDelivery::Replaced;
    } else if (received->right() == ClipFile) {
      if (host)
        channel.skip();
      else {
        recent = {};
        offered = std::move(received->files);
        remote = true;
      }
    } else {
      offered.clear();
      incoming = std::move(received);
    }
  }
  if (!incoming || now < writing.next)
    return true;
  if (writing.expired(now) || device.sequence() != seen) {
    channel.skip();
    delivery = writing.expired(now) ? ClipboardDelivery::Failed
                                    : ClipboardDelivery::Replaced;
  } else if (device.write(*incoming, seen)) {
    reading = {};
    delivered = seen = device.sequence();
    recent = Stamp::of(*incoming, info.rich);
    ++written;
    delivery = ClipboardDelivery::Written;
  } else if (device.busy() && device.sequence() == seen) {
    writing.retry(now);
    delivery = ClipboardDelivery::Waiting;
    return true;
  } else {
    channel.skip();
    delivery = device.sequence() == seen ? ClipboardDelivery::Failed
                                         : ClipboardDelivery::Replaced;
  }
  incoming.reset();
  writing = {};
  return true;
}
} // namespace zeph
