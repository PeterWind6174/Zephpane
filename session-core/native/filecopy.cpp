#include "filecopy.h"
#include <array>
#include <string_view>

namespace zeph {
namespace {
using File = std::unique_ptr<ZpTransfer, decltype(&zp_file_free)>;
bool validName(const std::string &s) {
  return s.find('\0') == s.npos && zp_file_valid(s.c_str());
}
bool hash(std::string_view h, size_t n) {
  return h.size() == n && h.find_first_not_of("0123456789abcdef") == h.npos;
}
} // namespace
bool validRestore(const FileJob &job) {
  if (job.directory || !validName(job.source) || !validName(job.target) ||
      !hash(job.expected, 64) || !hash(job.base, 64) ||
      job.source == job.target)
    return false;
  auto a = std::string_view(job.source), b = std::string_view(job.target);
  auto split = a.find_last_of('/') + 1;
  if (a.substr(0, split) != b.substr(0, b.find_last_of('/') + 1))
    return false;
  a.remove_prefix(split);
  b.remove_prefix(split);
  constexpr std::string_view marker = " (backup ";
  auto pos = a.rfind(marker);
  if (pos == a.npos)
    return false;
  auto label = a.substr(pos + marker.size());
  if (label.size() < 33 || label[32] != ')' || !hash(label.substr(0, 32), 32))
    return false;
  auto dot = b.find_last_of('.');
  auto ext = dot != b.npos && dot && b.size() - dot <= 32 ? b.substr(dot)
                                                          : std::string_view{};
  const auto stem = b.substr(0, b.size() - ext.size());
  // Generated backups may truncate the stem to fit a 255-byte component.
  if (label.substr(33) != ext || !stem.starts_with(a.substr(0, pos)))
    return false;
  if (pos < stem.size()) {
    const auto lead = static_cast<unsigned char>(stem[pos]);
    const size_t width = lead < 128 ? 1 : lead < 224 ? 2 : lead < 240 ? 3 : 4;
    if (a.size() + width <= 255)
      return false;
  }
  return true;
}

int copyVersion(const ZpFiles *source, const ZpFiles *target,
                FileResult &result, const FileStep &step) {
  auto &job = result.job;
  if (!source || !target || job.directory || !validName(job.source) ||
      !validName(job.target) ||
      (!job.expected.empty() && !hash(job.expected, 64)) ||
      (!job.base.empty() && !hash(job.base, 64)))
    return ZP_FILE_UNSAFE;
  auto &progress = result.progress;
  progress.name = job.source;
  if (step && !step(progress, false))
    return ZP_FILE_STOPPED;
  ZpTransfer *input = nullptr;
  int status = zp_file_send(source, job.source.c_str(), &input);
  if (status)
    return status;
  File reader(input, zp_file_free);
  progress.total = zp_file_size(input);
  if (progress.total > (uint64_t{1} << 42))
    return ZP_FILE_LIMIT;
  result.digest = zp_file_sha256(input);
  if (!job.expected.empty() && result.digest != job.expected)
    return ZP_FILE_CHANGED;
  ZpTransfer *output = nullptr;
  status = zp_file_receive(
      target, job.target.c_str(), progress.total, result.digest.c_str(),
      job.base.empty() || job.asCopy ? nullptr : job.base.c_str(), &output);
  if (status)
    return status;
  File writer(output, zp_file_free);
  progress.resumed = progress.bytes = zp_file_offset(output);
  std::array<uint8_t, ZP_FILE_CHUNK> bytes{};
  char blockHash[ZP_FILE_DIGEST]{};
  for (;;) {
    if (step && !step(progress, false))
      return ZP_FILE_STOPPED;
    int n = zp_file_read(input, progress.bytes, bytes.data(), bytes.size(),
                         blockHash);
    if (n < 0)
      return n;
    if (!n)
      break;
    status = zp_file_write(output, progress.bytes, bytes.data(), size_t(n),
                           blockHash);
    if (status)
      return status;
    progress.bytes += n;
  }
  status = zp_file_finish(input);
  if (status)
    return status;
  if (step && !step(progress, true))
    return ZP_FILE_STOPPED;
  status = zp_file_finish(output);
  if (status)
    return status;
  result.actual = zp_file_path(output);
  result.backup = zp_file_backup(output);
  result.conflict = zp_file_conflict(output);
  progress.files = 1;
  return ZP_FILE_OK;
}
} // namespace zeph
