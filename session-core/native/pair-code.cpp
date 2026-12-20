#include "pair-code.h"
#include "identity.h"
#include <openssl/curve25519.h>
#include <openssl/hmac.h>
#include <openssl/mem.h>
#include <openssl/rand.h>

namespace zeph {
namespace {
using Message = std::array<uint8_t, SPAKE2_MAX_MSG_SIZE>;
using Secret = std::array<uint8_t, SPAKE2_MAX_KEY_SIZE>;
using Tag = std::array<uint8_t, 32>;
using Context = std::unique_ptr<SPAKE2_CTX, decltype(&SPAKE2_CTX_free)>;
static_assert(SPAKE2_MAX_MSG_SIZE == 32);
const uint8_t *raw(std::string_view s) {
  return reinterpret_cast<const uint8_t *>(s.data());
}
bool start(Context &ctx, bool host, std::string_view binding,
           std::string_view digits, Message &message) {
  if (binding.size() != 49 || digits.size() != 6 ||
      digits.find_first_not_of("0123456789") != std::string_view::npos)
    return false;
  const auto a = std::string("org.zephpane.lan.v1.host/").append(binding);
  const auto b = std::string("org.zephpane.lan.v1.viewer/").append(binding);
  const auto &me = host ? a : b;
  const auto &them = host ? b : a;
  ctx.reset(SPAKE2_CTX_new(host ? spake2_role_alice : spake2_role_bob,
                           raw(me), me.size(), raw(them), them.size()));
  size_t size = 0;
  return ctx && SPAKE2_generate_msg(ctx.get(), message.data(), &size,
                                   message.size(), raw(digits), digits.size()) &&
         size == message.size();
}
bool finish(Context &ctx, const Message &remote, Tag &host, Tag &viewer) {
  size_t size = 0;
  Secret key{};
  const auto mac = [&](std::string_view role, Tag &tag) {
    unsigned count = 0;
    return HMAC(EVP_sha256(), key.data(), key.size(), raw(role), role.size(),
                tag.data(), &count) && count == tag.size();
  };
  const bool ok = ctx && SPAKE2_process_msg(ctx.get(), key.data(), &size,
      key.size(), remote.data(), remote.size()) && size == key.size() &&
      mac("org.zephpane.lan.v1.viewer.confirm", viewer) &&
      mac("org.zephpane.lan.v1.host.confirm", host);
  ctx.reset();
  OPENSSL_cleanse(key.data(), key.size());
  return ok;
}
} // namespace

struct PairCode::State {
  Context context{nullptr, &SPAKE2_CTX_free};
  Tag expected{};
  bool waiting{};
  ~State() { OPENSSL_cleanse(expected.data(), expected.size()); }
};
PairCode::PairCode() = default;
PairCode::~PairCode() = default;
void PairCode::clear() { state.reset(); }

std::string PairCode::offerMessage(std::string_view offer) {
  Message checked{};
  if (!unhex(offer, checked.data(), checked.size()))
    return {};
  return std::string(R"({"type":"pairOffer","challenge":")").append(offer) + R"("})";
}

std::string PairCode::receiptMessage(std::string_view receipt) {
  Tag checked{};
  if (!unhex(receipt, checked.data(), checked.size()))
    return {};
  return std::string(R"({"type":"pairReceipt","proof":")").append(receipt) + R"("})";
}

std::string PairCode::generate() {
  std::string digits;
  while (digits.size() < 6) {
    uint8_t byte{};
    if (RAND_bytes(&byte, 1) != 1)
      return {};
    if (byte < 250)
      digits.push_back(char('0' + byte % 10));
  }
  return digits;
}

std::string PairCode::offer(std::string_view binding, std::string_view digits) {
  auto next = std::make_unique<State>();
  Message message{};
  if (state || !start(next->context, true, binding, digits, message))
    return {};
  state = std::move(next);
  return hex(message.data(), message.size());
}

std::string PairCode::answer(std::string_view binding, std::string_view digits,
                             std::string_view offer) {
  auto next = std::make_unique<State>();
  Message remote{}, message{};
  Tag viewer{};
  if (state || !unhex(offer, remote.data(), remote.size()) ||
      !start(next->context, false, binding, digits, message) ||
      !finish(next->context, remote, next->expected, viewer))
    return {};
  next->waiting = true;
  state = std::move(next);
  return hex(message.data(), message.size()) + hex(viewer.data(), viewer.size());
}

std::string PairCode::accept(std::string_view answer) {
  auto current = std::move(state);
  Message remote{};
  Tag received{}, host{}, viewer{};
  if (!current || current->waiting ||
      answer.size() != 2 * (remote.size() + received.size()) ||
      !unhex(answer.substr(0, 2 * remote.size()), remote.data(), remote.size()) ||
      !unhex(answer.substr(2 * remote.size()), received.data(), received.size()) ||
      !finish(current->context, remote, host, viewer) ||
      CRYPTO_memcmp(viewer.data(), received.data(), viewer.size()))
    return {};
  return hex(host.data(), host.size());
}

bool PairCode::confirmed(std::string_view receipt) {
  auto current = std::move(state);
  Tag actual{};
  return current && current->waiting && unhex(receipt, actual.data(), actual.size()) &&
         !CRYPTO_memcmp(current->expected.data(), actual.data(), actual.size());
}
} // namespace zeph
