// Synthetic integration harness. Read one line from the private controller
// per tick, so no credentials appear on the command line or in the logs.
#include "service.h"
#include <algorithm>
#include <iostream>

using namespace zeph;
int main(int argc, char **argv) try {
  if (argc == 1) {
    bool rejected = false;
    try {
      ServiceClient test(true, std::make_unique<DeviceKey>(), "not-json");
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    return rejected ? 0 : 1;
  }
  bool host = std::string(argv[1]) == "host";
  // Forced TURN with loopback enabled deliberately ignores real interfaces.
  // Keep that isolation for local tests, opt in to production ICE for WAN QA.
  const bool wan = argc == 3 && std::string_view(argv[2]) == "--public-route";
  if ((!wan && argc != 2) || (!host && std::string(argv[1]) != "viewer"))
    return 1;
  std::string input;
  if (!std::getline(std::cin, input))
    return 1;
  ServiceClient service(host, std::make_unique<DeviceKey>(), input, !wan, true);
  std::fill(input.begin(), input.end(), 0);
  std::unique_ptr<Peer> peer;
  std::vector<uint8_t> pixels(160 * 90 * 4);
  for (size_t i = 1; i < pixels.size(); i += 4)
    pixels[i] = 224;
  bool publish = false, ack = false, verified = false, late = false;
  while (std::getline(std::cin, input)) {
    if (input == "quit")
      return 0;
    if (input == "next-session" && peer) {
      const bool guest = service.temporary();
      peer.reset();
      publish = ack = verified = late = false;
      std::fill(pixels.begin(), pixels.end(), 0);
      for (size_t i = 1; i < pixels.size(); i += 4)
        pixels[i] = 224;
      const bool resumed = service.returnToLobby();
      if (guest == resumed || service.ready() ||
          (resumed && (service.ceiling() || !service.peerIdentity().empty() ||
                       !service.binding().empty() || service.returnToLobby())))
        return 11;
      std::cout << (resumed ? "returning" : "one-time") << "\n.\n" << std::flush;
      continue;
    }
    if (input == "verify-route" && host && publish) {
      std::fill(pixels.begin(), pixels.end(), 0);
      for (size_t i = 0; i < pixels.size(); i += 4)
        pixels[i] = 228;
      std::cout << ".\n" << std::flush;
      continue;
    }
    if (input == "verify-late" && host && publish) {
      std::fill(pixels.begin(), pixels.end(), 0);
      for (size_t i = 2; i < pixels.size(); i += 4)
        pixels[i] = 230;
      std::cout << ".\n" << std::flush;
      continue;
    }
    if (!input.empty() && !service.command(input))
      return 2;
    if (!peer) {
      auto status = service.poll();
      if (!status.empty())
        std::cout << "json " << status << "\n";
      if (!service.error().empty()) {
        std::cout << "error " << service.error() << "\n.\n" << std::flush;
        return 0;
      }
      if (service.ready()) {
        if (service.binding().empty() != service.temporary())
          return 12;
        peer = service.attach();
        if (!service.temporary())
          std::cout << "binding " << service.binding() << "\n";
        std::cout << "grant " << service.ceiling() << " " << service.temporary()
                  << "\n";
      }
    }
    if (peer) {
      for (auto &ev : service.pump(*peer)) {
        switch (ev.kind) {
        case Event::Fault:
          std::cout << "stop " << ev.text << "\n.\n" << std::flush;
          return 0;
        case Event::Route:
          std::cout << "ice " << ev.text.substr(0, ev.text.find(' ')) << "\n";
          std::cerr << (host ? "host" : "viewer") << " selected "
                    << ev.text.substr(0, ev.text.find(' ')) << " loopback="
                    << (ev.text.find(" 127.") != std::string::npos ||
                        ev.text.find(" [::1]") != std::string::npos)
                    << "\n";
          break;
        case Event::ServiceStatus:
          if (ev.text.find(R"("state":"offline")") != std::string::npos)
            std::cout << "offline\n";
          break;
        case Event::Pair:
          if (peer->remoteKey().empty() ||
              service.peerIdentity() != peer->remoteKey())
            return 13;
          std::cout << "pair " << ev.text << "\n";
          break;
        case Event::Open:
          if (host) {
            publish = peer->publish(520);
            if (!publish)
              return 3;
          }
          break;
        case Event::Control:
          if (host && ev.text == R"({"green":520})") {
            if (!peer->send(R"({"reply":true})"))
              return 4;
            std::cout << "received\n";
          } else if (host && ev.text == R"({"late":520})") {
            if (!peer->send(R"({"late-reply":true})"))
              return 8;
            std::cout << "late-received\n";
          } else if (!host && ev.text == R"({"late-reply":true})")
            std::cout << "late-ack\n";
          else if (!host && ev.text == R"({"reply":true})")
            std::cout << "ack\n";
          else
            return 5;
          break;
        default:
          break;
        }
      }
      if (publish)
        peer->push(520, 160, 90, pixels.data(), 640);
      if (!host) {
        for (auto &frame : peer->frames()) {
          if (verified) {
            if (!late && frame.track == 520 && frame.width == 160 &&
                frame.height == 90 && frame.bgra.at(2) > 185 &&
                frame.bgra.at(0) < 35 && frame.bgra.at(1) < 35) {
              late = peer->send(R"({"late":520})");
              if (!late)
                return 9;
              std::cout << "late-video\n";
            }
            continue;
          }
          if (ack) {
            if (frame.track == 520 && frame.width == 160 &&
                frame.height == 90 && frame.bgra.at(0) > 185 &&
                frame.bgra.at(1) < 35) {
              verified = true;
              std::cout << "verified\n";
            }
            continue;
          }
          if (frame.track != 520 || frame.width != 160 || frame.height != 90 ||
              frame.bgra.at(1) < 179)
            return 6;
          ack = peer->send(R"({"green":520})");
          if (!ack)
            return 7;
          std::cout << "video\n";
          break;
        }
      }
    }
    std::cout << ".\n" << std::flush;
  }
  return 0;
} catch (...) {
  std::cerr << "fixture error\n";
  return 10;
}
