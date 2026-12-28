// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
//
// Engine-private: AppleStore's Keychain half. It uses only Foundation and the
// four SecItem calls, so tools/IapKeychainTest.mm runs it on macOS against a
// fake Keychain.

#pragma once

#import <Foundation/Foundation.h>
#import <Security/Security.h>

#include <spdlog/spdlog.h>

#include <string>
#include <unordered_set>

namespace ge::iap::detail {

// ── Keychain entitlement cache (🎯T65.5) ─────────────────────────────
//
// StoreKit 2's currentEntitlements walk is async and takes ~1 s after
// process launch. Until it completes, owned() returns false even for
// entitled products — long enough for a paywall-gated screen to render
// the wrong state. The Keychain cache fills that gap: every confirmed
// entitlement is mirrored to Keychain (read instantly on next launch),
// and the StoreKit walk reconciles when it finishes (correcting
// revocations, refunds, family-sharing changes).
//
// Storage: one Keychain generic-password item per process bundle,
// payload is the newline-separated set of currently-owned local IDs.
// Accessibility: kSecAttrAccessibleAfterFirstUnlock — survives reboot
// once the user has unlocked once; not synced to iCloud Keychain
// (entitlements are per-device).

inline NSString* keychainService() {
    NSString* bundleId = [[NSBundle mainBundle] bundleIdentifier];
    return [NSString stringWithFormat:@"%@.ge.iap.entitlements",
            bundleId ?: @"unknown"];
}

inline NSMutableDictionary* keychainBaseQuery() {
    NSMutableDictionary* q = [NSMutableDictionary dictionary];
    q[(__bridge id)kSecClass]       = (__bridge id)kSecClassGenericPassword;
    q[(__bridge id)kSecAttrService] = keychainService();
    q[(__bridge id)kSecAttrAccount] = @"entitlements";
    return q;
}

// Only errSecItemNotFound means "nothing saved". A failed call (the device not
// yet unlocked since boot, say) leaves the contents unknown. Content that was
// read and is damaged is moved aside instead, since waiting cannot mend it.
struct KeychainRead {
    std::unordered_set<std::string> ids;
    OSStatus                        status = errSecSuccess;
    bool unreadable() const { return status != errSecSuccess && status != errSecItemNotFound; }
};

// Keep a damaged item under another account, so the next save starts fresh.
inline bool moveKeychainItemAside() {
    NSString* aside = @"entitlements.damaged";
    NSMutableDictionary* old = keychainBaseQuery();
    old[(__bridge id)kSecAttrAccount] = aside;
    SecItemDelete((__bridge CFDictionaryRef)old);   // an earlier damaged item
    NSDictionary* rename = @{(__bridge id)kSecAttrAccount: aside};
    const OSStatus s = SecItemUpdate((__bridge CFDictionaryRef)keychainBaseQuery(),
                                     (__bridge CFDictionaryRef)rename);
    if (s != errSecSuccess) SPDLOG_WARN("AppleStore Keychain move aside failed: OSStatus {}", (int)s);
    return s == errSecSuccess;
}

inline KeychainRead loadKeychainEntitlements() {
    NSMutableDictionary* q = keychainBaseQuery();
    q[(__bridge id)kSecReturnData] = @YES;
    q[(__bridge id)kSecMatchLimit] = (__bridge id)kSecMatchLimitOne;

    CFTypeRef result = nullptr;
    KeychainRead out;
    out.status = SecItemCopyMatching((__bridge CFDictionaryRef)q, &result);
    if (out.status == errSecItemNotFound) return out;
    if (out.status != errSecSuccess) {
        SPDLOG_WARN("AppleStore Keychain read failed: OSStatus {}", (int)out.status);
        return out;
    }
    NSData* data = (__bridge_transfer NSData*)result;
    NSString* blob = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    if (!blob) {
        SPDLOG_ERROR("AppleStore Keychain item is not UTF-8; moving it aside");
        out.status = moveKeychainItemAside() ? errSecItemNotFound : errSecDecode;
        return out;
    }

    NSArray<NSString*>* lines = [blob componentsSeparatedByString:@"\n"];
    for (NSString* line in lines) {
        if (line.length == 0) continue;
        out.ids.insert(std::string([line UTF8String]));
    }
    return out;
}

inline void saveKeychainEntitlements(const std::unordered_set<std::string>& entitled) {
    NSMutableString* joined = [NSMutableString string];
    bool first = true;
    for (const auto& id : entitled) {
        if (!first) [joined appendString:@"\n"];
        [joined appendString:[NSString stringWithUTF8String:id.c_str()]];
        first = false;
    }
    NSData* payload = [joined dataUsingEncoding:NSUTF8StringEncoding];

    NSMutableDictionary* q = keychainBaseQuery();
    OSStatus existing = SecItemCopyMatching((__bridge CFDictionaryRef)q, nullptr);
    if (existing == errSecSuccess) {
        NSDictionary* update = @{(__bridge id)kSecValueData: payload};
        OSStatus s = SecItemUpdate((__bridge CFDictionaryRef)q,
                                   (__bridge CFDictionaryRef)update);
        if (s != errSecSuccess) {
            SPDLOG_WARN("AppleStore Keychain update failed: OSStatus {}", (int)s);
        }
    } else {
        q[(__bridge id)kSecValueData]      = payload;
        q[(__bridge id)kSecAttrAccessible] = (__bridge id)kSecAttrAccessibleAfterFirstUnlock;
        OSStatus s = SecItemAdd((__bridge CFDictionaryRef)q, nullptr);
        if (s != errSecSuccess) {
            SPDLOG_WARN("AppleStore Keychain add failed: OSStatus {}", (int)s);
        }
    }
}

} // namespace ge::iap::detail
