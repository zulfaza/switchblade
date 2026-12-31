// Standalone test for Eject All Disks in libs/switchblade_host/mac/system_mac.m:
// verifies that unmountAndEjectDeviceAtURL:error: receives a non-NULL error pointer,
// refused ejects post SWITCHBLADE_MENU_EJECT_FAILED with the failure count, and
// clean ejects (or no ejectable volumes) post no failure event.
#include "desktop_internal.h"
#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>

@interface FakeEjectVolume : NSObject
@property(nonatomic) BOOL ejectable;
@property(nonatomic) BOOL removable;
@property(nonatomic) BOOL internal;
@property(nonatomic) BOOL shouldFail;
@end
@implementation FakeEjectVolume
- (BOOL)getResourceValue:(id *)value forKey:(NSURLResourceKey)key error:(NSError **)error {
    (void)error;
    if ([key isEqualToString:NSURLVolumeIsEjectableKey]) *value = @(self.ejectable);
    else if ([key isEqualToString:NSURLVolumeIsRemovableKey]) *value = @(self.removable);
    else if ([key isEqualToString:NSURLVolumeIsInternalKey]) *value = @(self.internal);
    else *value = @NO;
    return YES;
}
@end

static NSArray<FakeEjectVolume *> *g_fake_vols = nil;
static _Atomic int g_eject_calls = 0;
static _Atomic int g_null_err_ptrs = 0;
static _Atomic int g_post_count = 0;
static _Atomic int64_t g_last_menu_a = 0;
static _Atomic int64_t g_last_menu_b = 0;

@interface FakeEjectFileManager : NSObject
+ (instancetype)defaultManager;
- (NSArray *)mountedVolumeURLsIncludingResourceValuesForKeys:(NSArray *)keys options:(NSUInteger)options;
@end
@implementation FakeEjectFileManager
+ (instancetype)defaultManager { return [self new]; }
- (NSArray *)mountedVolumeURLsIncludingResourceValuesForKeys:(NSArray *)keys options:(NSUInteger)options {
    (void)keys; (void)options;
    return g_fake_vols ?: @[];
}
@end

@interface FakeEjectWorkspace : NSObject
@property(nonatomic, readonly) NSNotificationCenter *notificationCenter;
+ (instancetype)sharedWorkspace;
- (BOOL)unmountAndEjectDeviceAtURL:(NSURL *)url error:(NSError **)error;
@end
@implementation FakeEjectWorkspace
+ (instancetype)sharedWorkspace { return [self new]; }
- (NSNotificationCenter *)notificationCenter { return NSNotificationCenter.defaultCenter; }
- (BOOL)unmountAndEjectDeviceAtURL:(NSURL *)url error:(NSError **)error {
    atomic_fetch_add(&g_eject_calls, 1);
    if (!error) atomic_fetch_add(&g_null_err_ptrs, 1);
    FakeEjectVolume *v = (FakeEjectVolume *)url;
    if (v.shouldFail) {
        if (error) *error = [NSError errorWithDomain:NSPOSIXErrorDomain code:EBUSY userInfo:nil];
        return NO;
    }
    return YES;
}
@end

#define NSFileManager FakeEjectFileManager
#define NSWorkspace FakeEjectWorkspace
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wnullability-completeness"
#include "system_mac.m"
#pragma clang diagnostic pop
#undef NSFileManager
#undef NSWorkspace

_Atomic(SwitchbladeDesktop *) g_desktop = NULL;

uint64_t switchblade_desktop_live_host(uint64_t host) {
    (void)host;
    return 77uLL;
}

void switchblade_desktop_notify_host(uint64_t host, int32_t menu_a) { (void)host; (void)menu_a; }

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)mods;
    assert(host == 77uLL);
    assert(kind == SWITCHBLADE_EV_MENU);
    atomic_store(&g_last_menu_a, a);
    atomic_store(&g_last_menu_b, b);
    atomic_fetch_add(&g_post_count, 1);
    return 1uLL;
}

static FakeEjectVolume *make_vol(BOOL ejectable, BOOL internal, BOOL shouldFail) {
    FakeEjectVolume *v = [FakeEjectVolume new];
    v.ejectable = ejectable;
    v.internal = internal;
    v.shouldFail = shouldFail;
    return v;
}

static void reset_counts(void) {
    atomic_store(&g_eject_calls, 0);
    atomic_store(&g_null_err_ptrs, 0);
    atomic_store(&g_post_count, 0);
    atomic_store(&g_last_menu_a, 0);
    atomic_store(&g_last_menu_b, 0);
}

int main(void) {
    @autoreleasepool {
        // 1. No ejectable external volumes: returns 1 and posts nothing.
        reset_counts();
        g_fake_vols = @[ make_vol(YES, YES, YES), make_vol(NO, NO, YES) ];
        assert(system_eject_all_disks() == 1uLL);
        dispatch_sync(system_eject_queue(), ^{});
        assert(atomic_load(&g_eject_calls) == 0);
        assert(atomic_load(&g_post_count) == 0);

        // 2. One busy external volume: returns 2 (1 disk) and posts EJECT_FAILED with b == 1.
        reset_counts();
        g_fake_vols = @[ make_vol(YES, NO, YES) ];
        assert(system_eject_all_disks() == 2uLL);
        dispatch_sync(system_eject_queue(), ^{});
        assert(atomic_load(&g_eject_calls) == 1);
        assert(atomic_load(&g_null_err_ptrs) == 0);
        assert(atomic_load(&g_post_count) == 1);
        assert(atomic_load(&g_last_menu_a) == SWITCHBLADE_MENU_EJECT_FAILED);
        assert(atomic_load(&g_last_menu_b) == 1);

        // 3. Mixed batch (2 of 3 fail): posts EJECT_FAILED with b == 2.
        reset_counts();
        g_fake_vols = @[ make_vol(YES, NO, YES), make_vol(YES, NO, NO), make_vol(YES, NO, YES) ];
        assert(system_eject_all_disks() == 4uLL);
        dispatch_sync(system_eject_queue(), ^{});
        assert(atomic_load(&g_eject_calls) == 3);
        assert(atomic_load(&g_null_err_ptrs) == 0);
        assert(atomic_load(&g_post_count) == 1);
        assert(atomic_load(&g_last_menu_a) == SWITCHBLADE_MENU_EJECT_FAILED);
        assert(atomic_load(&g_last_menu_b) == 2);

        // 4. All succeed: no failure event posted.
        reset_counts();
        g_fake_vols = @[ make_vol(YES, NO, NO), make_vol(YES, NO, NO) ];
        assert(system_eject_all_disks() == 3uLL);
        dispatch_sync(system_eject_queue(), ^{});
        assert(atomic_load(&g_eject_calls) == 2);
        assert(atomic_load(&g_post_count) == 0);

        printf("eject_mac_test: OK\n");
    }
    return 0;
}
