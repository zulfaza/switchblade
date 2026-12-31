// macOS Keychain secret store backing `switchblade_mac_secret_op`.
// Stores device-only, non-synchronizable generic-password items; fails closed on locked/error.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Foundation/Foundation.h>
#import <Security/Security.h>
#include <string.h>
#include "switchblade_abi.h"
#include "switchblade_mac_util.h"
#include "clip_blob_mem.c"

#define SB_SECRET_MAX_NAME 256u
#define SB_SECRET_MAX_VAL  4096u

static NSString *sb_secret_ns(const uint8_t *p, uint64_t n) {
    if (!p || n == 0u || n > SB_SECRET_MAX_NAME) return nil;
    if (memchr(p, '\0', (size_t)n) != NULL) return nil;
    NSString *s = [[NSString alloc] initWithBytes:p length:(NSUInteger)n encoding:NSUTF8StringEncoding];
    return (s && s.length > 0) ? s : nil;
}

int64_t switchblade_mac_secret_op(
    uint64_t op,
    const uint8_t *service, uint64_t service_len,
    const uint8_t *account, uint64_t account_len,
    const uint8_t *val, uint64_t val_len,
    uint8_t *out, uint64_t out_cap
) {
    @autoreleasepool {
        NSString *svc = sb_secret_ns(service, service_len);
        NSString *acct = sb_secret_ns(account, account_len);
        if (!svc || !acct) return -1;

        if (op == SWITCHBLADE_SECRET_OP_GET) {
            NSDictionary *query = @{
                (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                (__bridge id)kSecAttrService: svc,
                (__bridge id)kSecAttrAccount: acct,
                (__bridge id)kSecAttrSynchronizable: @NO,
                (__bridge id)kSecReturnData: @YES,
                (__bridge id)kSecMatchLimit: (__bridge id)kSecMatchLimitOne,
            };
            CFTypeRef item = NULL;
            OSStatus st = SecItemCopyMatching((__bridge CFDictionaryRef)query, &item);
            if (st == errSecItemNotFound) return 0;
            if (st != errSecSuccess || !item) return -1;
            NSData *data = CFBridgingRelease(item);
            if (![data isKindOfClass:[NSData class]]) return -1;
            if (data.length == 0) return 0;
            if (!out || (uint64_t)data.length > out_cap) return -2;
            memcpy(out, data.bytes, data.length);
            return (int64_t)data.length;
        }

        if (op == SWITCHBLADE_SECRET_OP_SET) {
            if (!val || val_len == 0u || val_len > SB_SECRET_MAX_VAL) return -1;
            NSData *data = [NSData dataWithBytes:val length:(NSUInteger)val_len];
            NSDictionary *add = @{
                (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                (__bridge id)kSecAttrService: svc,
                (__bridge id)kSecAttrAccount: acct,
                (__bridge id)kSecAttrLabel: @"Switchblade Clipboard Encryption Key",
                (__bridge id)kSecAttrSynchronizable: @NO,
                (__bridge id)kSecAttrAccessible: (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
                (__bridge id)kSecValueData: data,
            };
            OSStatus st = SecItemAdd((__bridge CFDictionaryRef)add, NULL);
            if (st == errSecDuplicateItem) {
                NSDictionary *match = @{
                    (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
                    (__bridge id)kSecAttrService: svc,
                    (__bridge id)kSecAttrAccount: acct,
                    (__bridge id)kSecAttrSynchronizable: @NO,
                };
                NSDictionary *upd = @{
                    (__bridge id)kSecValueData: data,
                    (__bridge id)kSecAttrAccessible: (__bridge id)kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
                };
                st = SecItemUpdate((__bridge CFDictionaryRef)match, (__bridge CFDictionaryRef)upd);
            }
            return (st == errSecSuccess) ? 1 : -1;
        }

        return -1;
    }
}