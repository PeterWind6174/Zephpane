// Opt-in, two-process test. Only the generated sample is exposed. Each
// endpoint supplies the same random 32-byte test realm as hex on stdin.
#include "exchange.h"
#include "peer.h"
#include "policy.h"
#include "transfer_sample.h"
#include <chrono>
#include <iostream>
#include <thread>

namespace {
using namespace std::chrono_literals;
using namespace zeph;
using transfer_sample::require;
using Clock = std::chrono::steady_clock;
constexpr auto size = uint64_t{1} << 30, cut = uint64_t{397} << 20;
constexpr auto file = "roundtrip.bin";
// Also generated using Rust's independent gibibyte_resume test.
constexpr auto hash =
    "3cf98b7116fb7e80ae9440953378bea34ab7af64712274683d8328aec831f063";

struct Trial {
  bool host, download;
  const std::string address;
  const DeviceKey key;
  Bytes32 realm{};
  std::string remote;
  transfer_sample::Scratch scratch{true};

  Trial(bool host, bool download, std::string address)
      : host(host), download(download), address(std::move(address)) {
    std::string hex;
    require(std::getline(std::cin, hex) && hex.size() == 64 &&
                unhex(hex, realm.data(), realm.size()) && realm != Bytes32{},
            "missing random realm");
    if (host == download)
      transfer_sample::pattern(scratch.root / file, size, false);
    std::cout << "prepared=" << (host ? "host" : "viewer")
              << " direction=" << (download ? "download" : "upload")
              << std::endl;
  }
  void run(bool retry) {
    const auto begin = Clock::now();
    Peer peer(host, address, key, realm);
    std::unique_ptr<Exchange> exchange;
    uint64_t ticket = 0, progress = 0, checkpoint = 0;
    bool route = false, ready = false, complete = false;
    const std::string finish = retry ? R"({"verified":1})" : R"({"break":1})";
    while (Clock::now() - begin < 15min) {
      for (auto &event : peer.poll()) {
        if (event.kind == Event::Fault)
          throw std::runtime_error(event.text);
        if (event.kind == Event::Route) {
          std::cout << "pass=" << retry << " ice="
                    << event.text.substr(0, event.text.find(' ')) << std::endl;
          route = true;
        }
        if (event.kind == Event::Open) {
          require(!exchange && !peer.remoteKey().empty(), "identity");
          if (!retry)
            remote = peer.remoteKey();
          require(peer.remoteKey() == remote, "peer changed");
          exchange = std::make_unique<Exchange>(
              peer.port(Stream::Files), host, download ? FileSend : FileReceive,
              transfer_sample::utf8(scratch.root));
          require(peer.send(R"({"ready":1})"), "ready");
        }
        if (event.kind != Event::Control)
          continue;
        if (event.text == R"({"ready":1})") {
          require(exchange && !ready, "open order");
          ready = true;
          if (!host) {
            ticket = exchange->submit(
                {download ? FileOp::Download : FileOp::Upload, file, file});
            require(ticket, "submit");
          }
        } else if (host && event.text == finish) {
          require(route && ready && exchange, "missing first phase");
          exchange.reset();
          require(peer.finish(R"({"closed":1})"), "close");
          return;
        } else if (!host && complete && event.text == R"({"closed":1})") {
          require(route && ready, "unobserved path");
          return;
        } else {
          throw std::runtime_error("unexpected message");
        }
      }
      if (!host && exchange && ticket && !complete) {
        const auto p = exchange->progress();
        if (p.id == ticket && p.total) {
          require(p.bytes >= progress && p.total == size && p.bytes <= size,
                  "non-monotonic progress");
          progress = p.bytes;
          if (progress >= checkpoint) {
            std::cout << "pass=" << retry << " bytes=" << progress
                      << " resume=" << p.resumed << std::endl;
            checkpoint = progress + (uint64_t{128} << 20);
          }
        }
        for (const auto &r : exchange->results()) {
          std::cout << "result=" << r.status << " resume=" << r.progress.resumed
                    << " bytes=" << r.progress.bytes << std::endl;
          require(retry && r.id == ticket && !r.status && !r.conflict &&
                      r.progress.resumed >= cut && r.progress.resumed < size &&
                      r.progress.bytes == size && r.digest == hash,
                  "resume result");
          complete = true;
        }
        if (!retry && progress >= cut) {
          require(progress < size && !p.resumed, "cut point");
          std::cout << "interrupt=" << progress << std::endl;
          complete = true;
        }
        if (complete) {
          // Destroy all file and transport objects, keep the isolated folder.
          // Do not use FileOp cancellation (an explicit discard by the user).
          require(peer.send(finish), "notification");
          exchange.reset();
        }
      }
      std::this_thread::sleep_for(2ms);
    }
    throw std::runtime_error("transfer timeout");
  }
  void test() {
    run(false);
    if (host != download)
      require(!std::filesystem::exists(scratch.root / file), "partial published");
    std::this_thread::sleep_for(host ? 1500ms : 500ms);
    run(true);
    transfer_sample::pattern(scratch.root / file, size, true);
    std::cout << "verified=" << size << " sha256=" << hash << std::endl;
  }
};
} // namespace

int main(int argc, char **argv) try {
  const std::string side = argc == 4 ? argv[2] : "";
  const std::string direction = argc == 4 ? argv[3] : "";
  if ((side != "host" && side != "viewer") ||
      (direction != "download" && direction != "upload"))
    return 2;
  Trial(side == "host", direction == "download", argv[1]).test();
  return 0;
} catch (const std::exception &e) {
  std::cerr << "transfer fixture: " << e.what() << std::endl;
  return 1;
}
