#include "identity.h"
#import <Foundation/Foundation.h>
#import <Security/Security.h>

// Called only after an explicit choice to use a persistent local identity.
// SecItem operations can wait for a user or the keychain, never run on the UI
// thread. A denied request must not generate a substitute identity.
bool localDeviceKey(zeph::DeviceKey &key, bool allowAdd,
                    const std::string &service) {
  @autoreleasepool {
    NSDictionary *scope = @{
      (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
      (__bridge id)kSecAttrService : service.empty()
          ? @"org.zephpane.viewer.lan.v2"
          : @"org.zephpane.viewer.service.v1",
      (__bridge id)kSecAttrAccount : service.empty()
          ? @"local-ed25519"
          : [NSString stringWithUTF8String:service.c_str()]
    };
    NSMutableDictionary *request = [scope mutableCopy];
    request[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
    request[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef copy = nullptr;
    auto status = SecItemCopyMatching((__bridge CFDictionaryRef)request, &copy);
    if (status == errSecSuccess && copy) {
      NSData *data = CFBridgingRelease(copy);
      if (![data isKindOfClass:[NSData class]] ||
          data.length != key.seed.size())
        return false;
      [data getBytes:key.seed.data() length:key.seed.size()];
      return true;
    }
    if (!allowAdd || status != errSecItemNotFound)
      return false;
    NSMutableDictionary *item = [scope mutableCopy];
    item[(__bridge id)kSecAttrLabel] =
        service.empty() ? @"Zephpane · LAN" : @"Zephpane · Self-hosted";
    item[(__bridge id)kSecValueData] =
        [NSData dataWithBytesNoCopy:key.seed.data()
                             length:key.seed.size()
                       freeWhenDone:NO];
    return SecItemAdd((__bridge CFDictionaryRef)item, nullptr) == errSecSuccess;
  }
}
