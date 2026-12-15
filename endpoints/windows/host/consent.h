#pragma once
#include "tcp.h"
#include "agent-invitation.h"
#include <mutex>
#include <optional>
#include <string>

// The network worker owns the request and its absolute monotonic deadline.
// Only the local workspace can submit an answer, once, for the displayed
// generation. Never wait on the UI thread from the transport thread.
class ConsentChannel {
public:
  struct Request {
    uint64_t id{}, deadline{}, showAfter{};
    std::wstring codes, folder;
    uint32_t maximum{};
    bool offerTrust{}, confirmed{}, watch{}, returning{}, hd{}, documentRequest{};
  };
  struct Decision {
    uint32_t scope{};
    bool remember{}, writeback{}, documents{}, recycle{};
    zeph::Targets ports;
    int days = zeph::LocalGrant::defaultDays;
    uint32_t persist{};
  };

private:
  mutable std::mutex lock;
  uint64_t next{};
  Request request;
  std::optional<Decision> answer;

public:
  uint64_t begin(std::wstring codes, uint32_t ceiling, bool trust,
                 std::wstring folder, uint64_t now, bool known) {
    std::lock_guard guard(lock);
    if (request.id || codes.empty())
      return 0;
    if (!++next)
      ++next;
    request = {next, now + 90000, now + (known ? 1200 : 0), std::move(codes),
               std::move(folder), zeph::sanitize(ceiling), trust};
    answer.reset();
    return next;
  }
  std::optional<Request> visible(uint64_t now) const {
    std::lock_guard guard(lock);
    if (!request.id || answer || now < request.showAfter ||
        now >= request.deadline)
      return {};
    return request;
  }
  void confirm(uint64_t id, bool persistent, bool watch, uint64_t now,
               bool returning = false, bool hd = false,
               bool documents = false) {
    std::lock_guard guard(lock);
    if (id && request.id == id && !answer && !request.confirmed) {
      request.confirmed = true;
      request.offerTrust &= persistent;
      request.watch = watch;
      request.returning = returning && request.offerTrust;
      request.maximum = zeph::sessionScope(request.maximum, watch);
      // Display only. Requesting HD never grants Layout or changes defaults.
      request.hd = hd && !watch && zeph::granted(request.maximum, zeph::Layout);
      // A remote hint can explain the task, never grant a bit or suggest a
      // filename. Windows must independently select each requested capability.
      request.documentRequest =
          documents && !watch && !hd &&
          zeph::granted(request.maximum, zeph::Fusion | zeph::Launch |
                                            zeph::Input | zeph::FileReceive);
      request.showAfter = now;
    }
  }
  bool submit(uint64_t id, uint64_t now, Decision choice) {
    std::lock_guard guard(lock);
    if (!id || request.id != id || answer || now >= request.deadline)
      return false;
    using namespace zeph;
    const auto bits = choice.scope;
    if (!bits) {
      answer = Decision{}; // refusal also works before the peer confirms
      return true;
    }
    if (!request.confirmed || now < request.showAfter ||
        !(bits & viewingRights) || sanitize(bits & request.maximum) != bits ||
        ((bits & AgentConnect) &&
         (!granted(bits, agentMinimum) || !(choice.remember || request.returning) ||
          !request.offerTrust || !request.folder.empty())) ||
        (choice.remember &&
         (!request.offerTrust || !LocalGrant::period(choice.days))) ||
        (choice.persist && (!choice.remember ||
                           (choice.persist & ~(bits & optionalSavedRights)))) ||
        // A chosen personal directory is strictly limited to this session.
        (!request.folder.empty() && (choice.persist & (fileRights | ClipFile))) ||
        (choice.persist & ClipFile && !granted(choice.persist, fileRights)) ||
        ((choice.writeback || choice.recycle) && !granted(bits, fileRights)) ||
        (choice.documents &&
         !granted(bits, Fusion | Launch | Input | FileReceive)) ||
        (bool(bits & Forward) != !choice.ports.empty()))
      return false;
    answer = std::move(choice);
    return true;
  }
  std::optional<Decision> decision(uint64_t id) const {
    std::lock_guard guard(lock);
    return id && id == request.id ? answer : std::nullopt;
  }
  void close(uint64_t id) {
    std::lock_guard guard(lock);
    if (id && id == request.id) {
      request = {};
      answer.reset();
    }
  }
};
