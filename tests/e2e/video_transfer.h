#pragma once
#include "exchange.h"
#include "peer.h"
#include "policy.h"
#include "transfer_sample.h"
#include <iostream>

namespace video_test {
enum class Copy { Off, Upload, Download };
struct CopyTest {
  Copy direction = Copy::Off;
  unsigned rate = 768;
};

// Run a single ordinary Exchange on the very same Peer as video. Only the
// viewer submits work. Each endpoint receives just the tested direction.
class VideoTransfer {
  static constexpr auto name = "load.bin";
  // Match the duration at the two lower UI presets and a fixed reference
  // rate. Known digests come from an independent little-endian generator.
  const char *hash() const {
    switch (rate) {
    case 512:
      return "df529354fadd4d57672bb298fc391f754c1e64c39bcac60ed4c0eec26f34bddd";
    case 768:
      return "fa80fbb423516b8bc109e1f92d7c3529f01a4809289e8d414d3a2c86b277d03d";
    case 2048:
      return "33199cc9fc6e1e80d1e4a2c382dfc7da873f81b860750eaeb6a6c65bee391e90";
    default:
      throw std::invalid_argument("unknown file limit");
    }
  }
  bool host;
  Copy copy;
  unsigned rate;
  uint64_t size;
  transfer_sample::Scratch sample;
  std::unique_ptr<zeph::Exchange> files;
  uint64_t ticket{}, first{}, last{};
  unsigned growing{}, probes{};
  double started{}, completed{};

public:
  VideoTransfer(bool isHost, CopyTest mode)
      : host(isHost), copy(mode.direction), rate(mode.rate),
        size(16ULL * rate * 1024), sample(copy != Copy::Off) {
    (void)hash();
    if (copy != Copy::Off && host == (copy == Copy::Download))
      transfer_sample::pattern(sample.root / name, size, false);
  }
  void open(zeph::Peer &peer) {
    if (copy == Copy::Off)
      return;
    transfer_sample::require(!files, "duplicate open");
    const auto grant =
        copy == Copy::Download ? zeph::FileSend : zeph::FileReceive;
    files = std::make_unique<zeph::Exchange>(
        peer.port(zeph::Stream::Files), host, grant,
        transfer_sample::utf8(sample.root));
    if (!host)
      files->limit(rate);
  }
  void tick(double ms) {
    if (host || copy == Copy::Off || completed || ms < 3000)
      return;
    using transfer_sample::require;
    require(files && files->active(), "file channel unavailable");
    if (!ticket) {
      started = ms;
      auto op = copy == Copy::Download ? zeph::FileOp::Download
                                       : zeph::FileOp::Upload;
      ticket = files->submit({op, name, name});
      require(ticket, "submit transfer");
    }
    for (const auto &r : files->results()) {
      require(!completed && r.id == ticket && !r.status && !r.conflict &&
                  !r.progress.resumed && r.progress.bytes == size &&
                  r.digest == hash(),
              "file receipt");
      completed = ms;
    }
  }
  // The baseline uses the identical interval. The copy must already be
  // underway and still incomplete at every probe in it.
  void probe() {
    ++probes;
    if (copy == Copy::Off)
      return;
    auto state = files->progress();
    transfer_sample::require(ticket && state.id == ticket && state.bytes > 0 &&
                                 state.bytes < size && state.bytes >= last,
                             "probe outside active transfer");
    if (!first)
      first = state.bytes;
    if (state.bytes > last)
      ++growing;
    last = state.bytes;
  }
  void verify() {
    using transfer_sample::require;
    if (copy == Copy::Off)
      return;
    // Exchange publishes at acknowledgement boundaries. At 512 KiB/s one
    // 325120-byte acknowledgement spans more than a single 397 ms probe.
    if (!host)
      require(completed > started && probes >= 30 && growing * 2 >= probes &&
                  last - first >= size / 2,
              "insufficient concurrent traffic");
    // Compare every byte, including on the host after an upload. Do this
    // after recording the media timings so the readback is not timed.
    files->revoke();
    transfer_sample::pattern(sample.root / name, size, true);
    std::cout << "copy=" << (copy == Copy::Download ? "download" : "upload")
              << " bytes=" << size << " limit_kib_s=" << rate << " verified=1";
    if (!host)
      std::cout << " begin_ms=" << started << " end_ms=" << completed
                << " probes=" << probes << " advanced=" << growing
                << " first=" << first << " last=" << last
                << " sha256=" << hash();
    std::cout << std::endl;
  }
};
} // namespace video_test
