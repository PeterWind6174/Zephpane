#pragma once
#include <mutex>
#include <ostream>
#include <sstream>
#include <string_view>
#include <utility>

namespace zeph {
// The test service redirects stdout and stderr to the same file. They still
// have distinct stream buffers, so synchronize the final write across both.
// Keep formatting off the lock on the input and capture threads.
inline void writeHostRecord(std::ostream &out, std::string_view record) {
  static std::mutex mutex;
  std::lock_guard lock(mutex);
  out.write(record.data(), static_cast<std::streamsize>(record.size()));
}

template <class... Fields>
void hostTrace(std::ostream &out, const Fields &...fields) {
  std::ostringstream line;
  (line << ... << fields);
  line << '\n';
  writeHostRecord(out, std::move(line).str());
}
} // namespace zeph
