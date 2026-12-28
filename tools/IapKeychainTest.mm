// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Runs src/iap_keychain.h, AppleStore's shipped Keychain code, against a fake
// Keychain. The four SecItem calls are renamed before the header is included,
// so no real Keychain is read or written.

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <cstdio>
#include <cstdlib>

static NSMutableDictionary<NSString*, NSData*>* gItems;   // account -> value
static OSStatus gReadStatus = errSecSuccess;              // forced read failure
static OSStatus gUpdateStatus = errSecSuccess;            // forced update failure

static NSString* accountOf(CFDictionaryRef q) {
    return ((__bridge NSDictionary*)q)[(__bridge id)kSecAttrAccount];
}
static OSStatus FakeCopyMatching(CFDictionaryRef q, CFTypeRef* out) {
    if (gReadStatus != errSecSuccess) return gReadStatus;
    NSData* v = gItems[accountOf(q)];
    if (!v) return errSecItemNotFound;
    if (out) *out = CFBridgingRetain(v);
    return errSecSuccess;
}
static OSStatus FakeAdd(CFDictionaryRef q, CFTypeRef*) {
    if (gItems[accountOf(q)]) return errSecDuplicateItem;
    gItems[accountOf(q)] = ((__bridge NSDictionary*)q)[(__bridge id)kSecValueData];
    return errSecSuccess;
}
static OSStatus FakeUpdate(CFDictionaryRef q, CFDictionaryRef changes) {
    if (gUpdateStatus != errSecSuccess) return gUpdateStatus;
    NSData* v = gItems[accountOf(q)];
    if (!v) return errSecItemNotFound;
    NSDictionary* c = (__bridge NSDictionary*)changes;
    NSString* to = c[(__bridge id)kSecAttrAccount] ?: accountOf(q);
    NSData* value = c[(__bridge id)kSecValueData] ?: v;
    if (![to isEqualToString:accountOf(q)] && gItems[to]) return errSecDuplicateItem;
    [gItems removeObjectForKey:accountOf(q)];
    gItems[to] = value;
    return errSecSuccess;
}
static OSStatus FakeDelete(CFDictionaryRef q) {
    if (!gItems[accountOf(q)]) return errSecItemNotFound;
    [gItems removeObjectForKey:accountOf(q)];
    return errSecSuccess;
}

#define SecItemCopyMatching FakeCopyMatching
#define SecItemAdd          FakeAdd
#define SecItemUpdate       FakeUpdate
#define SecItemDelete       FakeDelete
#include "iap_keychain.h"

using namespace ge::iap::detail;
using Ids = std::unordered_set<std::string>;

#define CHECK(x) do { if (!(x)) { std::printf("FAIL %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    @autoreleasepool {
        gItems = [NSMutableDictionary dictionary];
        CHECK(!loadKeychainEntitlements().unreadable());
        saveKeychainEntitlements({"pro"});
        CHECK(loadKeychainEntitlements().ids == Ids{"pro"});

        // Cannot read now: unreadable, and nothing is touched.
        gReadStatus = errSecInteractionNotAllowed;
        CHECK(loadKeychainEntitlements().unreadable());
        CHECK(gItems.count == 1);
        gReadStatus = errSecSuccess;

        // Damaged: moved aside (byte for byte), and the store works again.
        const unsigned char bad[] = {0xff, 0xfe, 0x80};
        NSData* damaged = [NSData dataWithBytes:bad length:sizeof bad];
        gItems[@"entitlements"] = damaged;
        gItems[@"entitlements.damaged"] = [NSData data];     // an earlier one is replaced
        auto read = loadKeychainEntitlements();
        CHECK(!read.unreadable());
        CHECK(read.ids.empty());
        CHECK([gItems[@"entitlements.damaged"] isEqualToData:damaged]);
        saveKeychainEntitlements({"gold"});
        CHECK(loadKeychainEntitlements().ids == Ids{"gold"});

        // It cannot be moved: keep it, and try again next time.
        gItems[@"entitlements"] = damaged;
        gUpdateStatus = errSecInteractionNotAllowed;
        CHECK(loadKeychainEntitlements().unreadable());
        CHECK([gItems[@"entitlements"] isEqualToData:damaged]);
        std::puts("PASS Keychain: damaged content is moved aside, an unreadable Keychain is left alone");
    }
}
