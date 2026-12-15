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

// An opted-in login is stored separately from the long-lived signing key.
// Random references permit an in-flight write to be discarded after sign-out.
static NSDictionary *loginScope(const std::string &idString) {
  if (idString.size() != 36 ||
      idString.find_first_not_of("0123456789abcdef-") != std::string::npos)
    return nil;
  return @{
    (__bridge id)kSecClass : (__bridge id)kSecClassGenericPassword,
    (__bridge id)kSecAttrService : @"org.zephpane.viewer.login.v1",
    (__bridge id)kSecAttrAccount : [NSString stringWithUTF8String:idString.c_str()],
    (__bridge id)kSecAttrSynchronizable : @NO
  };
}

bool writeLoginReceipt(const std::string &name, const char *bytes, size_t size) {
  @autoreleasepool {
    NSMutableDictionary *item = [loginScope(name) mutableCopy];
    if (!item || !bytes || !size || size > 4096)
      return false;
    item[(__bridge id)kSecAttrLabel] = @"Zephpane · Saved login";
    item[(__bridge id)kSecValueData] =
        [NSData dataWithBytesNoCopy:const_cast<char *>(bytes)
                             length:size
                       freeWhenDone:NO];
    return SecItemAdd((__bridge CFDictionaryRef)item, nullptr) == errSecSuccess;
  }
}
bool readLoginReceipt(const std::string &name, std::string &out) {
  @autoreleasepool {
    NSMutableDictionary *request = [loginScope(name) mutableCopy];
    if (!request)
      return false;
    request[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;
    request[(__bridge id)kSecReturnData] = @YES;
    CFTypeRef copy = nullptr;
    if (SecItemCopyMatching((__bridge CFDictionaryRef)request, &copy) != errSecSuccess || !copy)
      return false;
    NSData *data = CFBridgingRelease(copy);
    if (![data isKindOfClass:[NSData class]] || !data.length || data.length > 4096)
      return false;
    out.assign(static_cast<const char *>(data.bytes), data.length);
    return true;
  }
}
bool deleteLoginReceipt(const std::string &name) {
  @autoreleasepool {
    NSDictionary *query = loginScope(name);
    if (!query)
      return false;
    const auto rc = SecItemDelete((__bridge CFDictionaryRef)query);
    return rc == errSecSuccess || rc == errSecItemNotFound;
  }
}
