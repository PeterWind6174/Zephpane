#include "host-trace.h"
#include <atomic>
#include <iostream>
#include <mutex>
#include <streambuf>
#include <string>
#include <thread>
#include <vector>

namespace {
// Two distinct streams terminate at the same file in the installed test host.
// Preserve write boundaries. A single physical write must be a complete row.
struct Capture {
  std::mutex mutex;
  std::vector<std::string> rows;
  std::atomic<unsigned> writing{};
  std::atomic<bool> overlap{};
};
class Destination final : public std::streambuf {
  Capture &capture;
  std::streamsize xsputn(const char *data, std::streamsize size) override {
    if (capture.writing.fetch_add(1) != 0)
      capture.overlap = true;
    std::this_thread::yield();
    {
      std::lock_guard lock(capture.mutex);
      capture.rows.emplace_back(data, size_t(size));
    }
    --capture.writing;
    return size;
  }
  int_type overflow(int_type value) override {
    if (!traits_type::eq_int_type(value, traits_type::eof())) {
      char c = traits_type::to_char_type(value);
      xsputn(&c, 1);
    }
    return traits_type::not_eof(value);
  }
public:
  explicit Destination(Capture &sink) : capture(sink) {}
};
} // namespace

int main() {
  constexpr int count = 2000;
  Capture sink;
  Destination log(sink), timing(sink);
  std::ostream host(&log), codec(&timing);
  std::thread events([&] {
    for (int i = 1; i <= count; ++i)
      zeph::hostTrace(codec, "video_event=return t_us=", 1000 + i, " rtp=", i, " pending=", 0);
  });
  for (int i = 1; i <= count; ++i)
    zeph::hostTrace(host, "op=", i, " source=", 1, " geom=2 action=text ok=",
                    true, " target=1 epoch=", 405ULL);
  events.join();
  std::vector<std::string> expected;
  for (int i = 1; i <= count; ++i) {
    expected.push_back("op=" + std::to_string(i) +
                       " source=1 geom=2 action=text ok=1 target=1 epoch=405\n");
    expected.push_back("video_event=return t_us=" + std::to_string(1000 + i) +
                       " rtp=" + std::to_string(i) + " pending=0\n");
  }
  std::cout << "records=" << sink.rows.size() << " overlap=" << sink.overlap.load() << '\n';
  if (sink.overlap || sink.rows.size() != expected.size())
    return 1;
  // The two producers may alternate arbitrarily but each must preserve order.
  size_t op = 0, event = 1;
  for (const auto &row : sink.rows) {
    auto &next = row.starts_with("op=") ? op : event;
    if (next >= expected.size() || row != expected[next])
      return 2;
    next += 2;
  }
  return op != expected.size() || event != expected.size() + 1;
}
