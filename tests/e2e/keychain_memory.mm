// Test the viewer's storage decisions with a deterministic, process-local
// store. No personal Keychain records, API calls, UI or persistent state.
#include "identity.h"
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <cstdio>
#include <cstdlib>

namespace {
void require(bool pass, const char *label) {
  if (!pass) {
    std::fprintf(stderr, "Key storage fixture failed: %s\n", label);
    std::abort();
  }
}

struct Store {
  NSMutableDictionary<NSArray *, NSData *> *items =
      [NSMutableDictionary dictionary];
  OSStatus readStatus = errSecSuccess;
  OSStatus addStatus = errSecSuccess;
  id malformed = nil;
  int reads = 0, adds = 0;

  NSArray *index(NSDictionary *query) {
    require([query[(__bridge id)kSecClass]
                isEqual:(__bridge id)kSecClassGenericPassword],
            "item class");
    NSString *service = query[(__bridge id)kSecAttrService];
    NSString *account = query[(__bridge id)kSecAttrAccount];
    require(service.length && account.length, "identifier");
    return @[ service, account ];
  }
};
Store *store;

OSStatus readTestItem(CFDictionaryRef q, CFTypeRef *out) {
  auto request = (__bridge NSDictionary *)q;
  auto key = store->index(request);
  require(out && !*out && request.count == 5 &&
              [request[(__bridge id)kSecMatchLimit]
                  isEqual:(__bridge id)kSecMatchLimitOne] &&
              [request[(__bridge id)kSecReturnData] boolValue],
          "single lookup");
  ++store->reads;
  if (store->readStatus != errSecSuccess)
    return store->readStatus;
  id result = store->malformed ?: store->items[key];
  if (!result)
    return errSecItemNotFound;
  *out = CFBridgingRetain(result);
  return errSecSuccess;
}
OSStatus addTestItem(CFDictionaryRef q, CFTypeRef *out) {
  auto item = (__bridge NSDictionary *)q;
  auto key = store->index(item);
  NSData *value = item[(__bridge id)kSecValueData];
  NSString *name = item[(__bridge id)kSecAttrLabel];
  require(!out && item.count == 5 && value.length == 32 && name.length,
          "add exactly one labelled device key");
  ++store->adds;
  if (store->addStatus != errSecSuccess)
    return store->addStatus;
  if (store->items[key])
    return errSecDuplicateItem;
  store->items[key] = [NSData dataWithBytes:value.bytes length:value.length];
  return errSecSuccess;
}
} // namespace

// Import the system declarations first. Restrict the aliases to this test
// translation unit and never link with the viewer or the real key generator.
#define SecItemCopyMatching readTestItem
#define SecItemAdd addTestItem
#include "../../endpoints/macos/viewer/Keychain.mm"
#undef SecItemAdd
#undef SecItemCopyMatching

extern "C" bool zp_device_seed(uint8_t *dst) {
  static uint8_t counter = 0;
  std::fill_n(dst, 32, ++counter);
  return true;
}
extern "C" void zp_erase_seed(uint8_t *dst) { std::fill_n(dst, 32, 0); }

int main() {
  @autoreleasepool {
    Store test;
    store = &test;
    using zeph::DeviceKey;
    int rejected = 0, reopened = 0;
    auto refuse = [&](bool add, const std::string &service) {
      DeviceKey key;
      const auto before = key.seed;
      require(!localDeviceKey(key, add, service) && before == key.seed,
              "refusal must keep key unchanged");
      ++rejected;
    };
    auto create = [](const std::string &service) {
      DeviceKey key;
      auto seed = key.seed;
      require(localDeviceKey(key, true, service) && seed == key.seed, "create");
      return seed;
    };
    auto reopen = [&](const std::string &service, const zeph::Bytes32 &expected,
                      bool allowAdd = false) {
      DeviceKey key;
      require(key.seed != expected && localDeviceKey(key, allowAdd, service) &&
                  key.seed == expected,
              "reopen without replacement");
      ++reopened;
    };

    refuse(false, {});
    require(test.adds == 0, "missing old identity");
    const auto lan = create({});
    const std::string first = "fixture-local-one", second = "fixture-local-two";
    const auto a = create(first);
    refuse(false, second);
    const auto b = create(second);
    require(
        lan != a && a != b && b != lan && test.items.count == 3 &&
            test.items[@[ @"org.zephpane.viewer.lan.v2", @"local-ed25519" ]] &&
            test.items[
                @[ @"org.zephpane.viewer.service.v1", @"fixture-local-one" ]] &&
            test.items[
                @[ @"org.zephpane.viewer.service.v1", @"fixture-local-two" ]],
        "independent, stable scopes");
    reopen(second, b);
    reopen({}, lan, true);
    reopen(first, a);

    for (OSStatus status : {errSecInteractionNotAllowed, errSecAuthFailed,
                            errSecUserCanceled, errSecNotAvailable}) {
      test.readStatus = status;
      refuse(true, {});
      refuse(false, first);
    }
    test.readStatus = errSecSuccess;
    for (id malformed in @[
           @"wrong type", [NSData data], [NSMutableData dataWithLength:31],
           [NSMutableData dataWithLength:33]
         ]) {
      test.malformed = malformed;
      refuse(true, {});
    }
    test.malformed = nil;
    require(test.adds == 3, "no creation on read errors or corrupt data");
    for (OSStatus status : {errSecDuplicateItem, errSecInteractionNotAllowed}) {
      test.addStatus = status;
      refuse(true, "fixture-local-third");
    }
    test.addStatus = errSecSuccess;
    reopen({}, lan);
    reopen(first, a);
    reopen(second, b);
    require(test.adds == 5 && test.items.count == 3, "no unintended storage");
    require(test.reads == 25 && rejected == 16 && reopened == 6,
            "lookup count");
    std::printf("memory-only scopes=3 reads=%d adds=%d stored=3 rejected=%d "
                "reopened=%d\n",
                test.reads, test.adds, rejected, reopened);
    store = nullptr;
  }
}
