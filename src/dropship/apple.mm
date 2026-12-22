// Copyright 2026 Marcelo Cantos
// SPDX-License-Identifier: Apache-2.0
#include "internal.h"
#import <CommonCrypto/CommonDigest.h>
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#import <TargetConditionals.h>

namespace ge::dropship::detail {
namespace {
NSData* data(const string& s) { return [NSData dataWithBytes:s.data() length:s.size()]; }
string bytes(NSData* d) {
    if (!d) throw std::runtime_error("Dropship key or storage unavailable");
    return string(static_cast<const char*>(d.bytes), d.length);
}
// id-ecPublicKey, prime256v1, BIT STRING with an uncompressed X9.63 point.
const string prefix("\x30\x59\x30\x13\x06\x07\x2a\x86\x48\xce\x3d\x02\x01\x06\x08\x2a\x86\x48\xce\x3d"
                    "\x03\x01\x07\x03\x42\x00",
                    26);
} // namespace
string sha256(const string& s) {
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(s.data(), CC_LONG(s.size()), digest);
    return string(reinterpret_cast<char*>(digest), sizeof digest);
}
bool verifyDer(const string& spki, const string& msg, const string& sig) {
    @autoreleasepool {
        if (spki.size() != prefix.size() + 65 || !spki.starts_with(prefix) || spki[prefix.size()] != 4)
            return false;
        NSDictionary* attrs = @{
            (__bridge id)kSecAttrKeyType : (__bridge id)kSecAttrKeyTypeECSECPrimeRandom,
            (__bridge id)kSecAttrKeyClass : (__bridge id)kSecAttrKeyClassPublic,
            (__bridge id)kSecAttrKeySizeInBits : @256
        };
        SecKeyRef key = SecKeyCreateWithData((__bridge CFDataRef)data(spki.substr(prefix.size())),
                                             (__bridge CFDictionaryRef)attrs, nullptr);
        if (!key) return false;
        bool ok =
            SecKeyVerifySignature(key, kSecKeyAlgorithmECDSASignatureMessageX962SHA256,
                                  (__bridge CFDataRef)data(msg), (__bridge CFDataRef)data(sig), nullptr);
        CFRelease(key);
        return ok;
    }
}
Device openDevice(const string& app, const string& tenant) {
    @autoreleasepool {
        auto unavailable = std::runtime_error("Dropship installation unavailable");
        NSFileManager* fm = NSFileManager.defaultManager;
        NSURL* support = [fm URLForDirectory:NSApplicationSupportDirectory
                                    inDomain:NSUserDomainMask
                           appropriateForURL:nil
                                      create:YES
                                       error:nil];
        NSString* scope = [NSString stringWithUTF8String:("ge.dropship." + app + "." + tenant).c_str()];
        NSURL* dir = [support URLByAppendingPathComponent:scope isDirectory:YES];
        if (!dir ||
            ![fm createDirectoryAtURL:dir
                withIntermediateDirectories:YES
                                 attributes:@{
                                     NSFilePosixPermissions : @0700
                                 }
                                      error:nil] ||
            ![dir setResourceValue:@YES forKey:NSURLIsExcludedFromBackupKey error:nil])
            throw unavailable;
        NSURL* marker = [dir URLByAppendingPathComponent:@"installation"];
        NSURL* state = [dir URLByAppendingPathComponent:@"state"];
        NSError* error = nil;
        NSData* tag = [NSData dataWithContentsOfURL:marker options:0 error:&error];
        SecKeyRef key = nullptr;
        if (tag) {
            if (tag.length != 32) throw unavailable;
            NSDictionary* query = @{
                (__bridge id)kSecClass : (__bridge id)kSecClassKey,
                (__bridge id)kSecAttrKeyType : (__bridge id)kSecAttrKeyTypeECSECPrimeRandom,
                (__bridge id)kSecAttrKeyClass : (__bridge id)kSecAttrKeyClassPrivate,
                (__bridge id)kSecAttrApplicationTag : tag,
                (__bridge id)kSecReturnRef : @YES
            };
            if (SecItemCopyMatching((__bridge CFDictionaryRef)query, (CFTypeRef*)&key) != errSecSuccess)
                throw unavailable;
        } else {
            if (![error.domain isEqualToString:NSCocoaErrorDomain] ||
                error.code != NSFileReadNoSuchFileError || [fm fileExistsAtPath:state.path])
                throw unavailable;
            NSMutableData* random = [NSMutableData dataWithLength:32];
            if (SecRandomCopyBytes(kSecRandomDefault, random.length, (uint8_t*)random.mutableBytes) !=
                errSecSuccess)
                throw unavailable;
            tag = random;
            NSMutableDictionary* priv =
                [@{(__bridge id)kSecAttrIsPermanent : @YES,
                   (__bridge id)kSecAttrApplicationTag : tag} mutableCopy];
            NSMutableDictionary* attrs = [@{
                (__bridge id)kSecAttrKeyType : (__bridge id)kSecAttrKeyTypeECSECPrimeRandom,
                (__bridge id)kSecAttrKeySizeInBits : @256,
                (__bridge id)kSecPrivateKeyAttrs : priv
            } mutableCopy];
#if TARGET_OS_IOS && !TARGET_OS_SIMULATOR
            id access = CFBridgingRelease(
                SecAccessControlCreateWithFlags(nullptr, kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
                                                kSecAccessControlPrivateKeyUsage, nullptr));
            if (!access) throw unavailable;
            attrs[(__bridge id)kSecAttrTokenID] = (__bridge id)kSecAttrTokenIDSecureEnclave;
            priv[(__bridge id)kSecAttrAccessControl] = access;
#else
            priv[(__bridge id)kSecAttrAccessible] =
                (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly;
#if TARGET_OS_OSX
            priv[(__bridge id)kSecAttrIsExtractable] = @NO;
#endif
#endif
            key = SecKeyCreateRandomKey((__bridge CFDictionaryRef)attrs, nullptr);
            if (!key) throw unavailable;
            if (![tag writeToURL:marker options:NSDataWritingWithoutOverwriting error:nil]) {
                CFRelease(key);
                throw unavailable;
            }
        }
        id owner = CFBridgingRelease(key);
        SecKeyRef pub = SecKeyCopyPublicKey(key);
        if (!pub) throw unavailable;
        NSData* point = CFBridgingRelease(SecKeyCopyExternalRepresentation(pub, nullptr));
        CFRelease(pub);
        Device d;
        d.spki = prefix + bytes(point);
#if TARGET_OS_IOS
        d.platform = "ios";
#else
        d.platform = "macos";
#endif
#if GE_DS_DEVELOPMENT
        d.environment = "development";
#elif TARGET_OS_IOS
        d.environment =
            [NSBundle.mainBundle.appStoreReceiptURL.lastPathComponent isEqualToString:@"sandboxReceipt"]
                ? "beta"
                : "production";
#else
        d.environment = "production";
#endif
        d.signDer = [owner](const string& msg) {
            @autoreleasepool {
                return bytes(CFBridgingRelease(SecKeyCreateSignature(
                    (__bridge SecKeyRef)owner, kSecKeyAlgorithmECDSASignatureMessageX962SHA256,
                    (__bridge CFDataRef)data(msg), nullptr)));
            }
        };
        d.read = [state] {
            NSError* e = nil;
            NSData* blob = [NSData dataWithContentsOfURL:state options:0 error:&e];
            if (!blob && [e.domain isEqualToString:NSCocoaErrorDomain] &&
                e.code == NSFileReadNoSuchFileError)
                return string{};
            return bytes(blob);
        };
        d.write = [state](const string& value) {
            if (![data(value) writeToURL:state options:NSDataWritingAtomic error:nil])
                throw std::runtime_error("Dropship state write failed");
        };
        return d;
    }
}
} // namespace ge::dropship::detail

namespace ge::dropship {
// iOS and macOS deliver URLs through SDL (SDL_EVENT_DROP_FILE from the app
// delegate). Nothing is queued here.
std::optional<std::string> takeIncomingLink() { return std::nullopt; }
} // namespace ge::dropship
