#pragma once
#include <memory>
#include <string>
#include <string_view>

namespace zeph {
// One short-lived proof per signed LAN handshake. The host displays a
// random number; neither the number nor a password verifier goes on wire.
// The resulting key is used solely for confirmation, never for media.
class PairCode {
  struct State;
  std::unique_ptr<State> state;

public:
  PairCode();
  ~PairCode();
  PairCode(const PairCode &) = delete;
  PairCode &operator=(const PairCode &) = delete;
  static std::string generate();
  // Pre-authorization messages never carry a display epoch or consume a
  // revision. Both the real host and the loopback fixture use this wire format.
  static std::string offerMessage(std::string_view offer);
  static std::string receiptMessage(std::string_view receipt);
  static constexpr auto localConfirmation = R"({"type":"localConfirmation"})";
  // binding is the existing transcript comparison from Handshake::pairCode().
  std::string offer(std::string_view binding, std::string_view digits);
  std::string answer(std::string_view binding, std::string_view digits,
                     std::string_view offer);
  std::string accept(std::string_view answer);
  bool confirmed(std::string_view receipt);
  void clear();
};
} // namespace zeph
