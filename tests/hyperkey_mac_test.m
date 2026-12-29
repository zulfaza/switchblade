// Real coordinator and marker files in a private temporary directory. All
// keyboards, permissions, tap transitions, process waits and signals are fake.
#import <Foundation/Foundation.h>
#import <ApplicationServices/ApplicationServices.h>
#import <IOKit/hidsystem/IOHIDEventSystemClient.h>
#import <IOKit/hidsystem/IOHIDServiceClient.h>
#import <IOKit/hidsystem/IOHIDLib.h>
#include "summon_keys_core.h"
#include "shortcut_mac.h"
#include <assert.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

static NSArray *current, *second;
static bool keyboard = true, acceptWrites = true, listening = true, trusted = true, tap = true, onConsole = true;
static bool armed, shiftOn, blockRead, stallChild, stallGuard, killed;
static int attempts, fallbacks, clients, guards;
static uint32_t quickPress;
static dispatch_semaphore_t blocked, resume;
static NSString *marker, *apply, *restore;

static IOHIDEventSystemClientRef fakeClient(void) {
    assert(!NSThread.isMainThread);
    clients++;
    return (IOHIDEventSystemClientRef)CFRetain(CFSTR("client"));
}

static CFTypeRef fakeRead(IOHIDServiceClientRef svc) {
    if (blockRead) {
        blockRead = false;
        dispatch_semaphore_signal(blocked);
        assert(dispatch_semaphore_wait(resume, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) == 0);
    }
    return CFBridgingRetain([(__bridge id)svc isEqual:@"second"] ? second : current);
}

static Boolean fakeWrite(IOHIDServiceClientRef svc, CFArrayRef value) {
    attempts++;
    if (acceptWrites) {
        if ([(__bridge id)svc isEqual:@"second"]) second = [(__bridge NSArray *)value copy];
        else current = [(__bridge NSArray *)value copy];
    }
    // Report success even if the actual service ignored the request.
    return true;
}

static int fakeSpawn(pid_t *pid, const char *path) {
    assert(!NSThread.isMainThread);
    if (strcmp(path, "/usr/bin/hidutil") == 0) {
        fallbacks++;
        if (stallChild) {
            *pid = 123;
            killed = false;
            return 0;
        }
    } else {
        assert(!strcmp(path, "/bin/sh"));
        guards++;
        if (stallGuard) {
            *pid = 456;
            killed = false;
            return 0;
        }
    }
    return EACCES;
}

static int fakeKill(pid_t pid, int sig) {
    if (sig == SIGTERM && (pid == -456 || pid == 456)) return -1;
    assert((pid == 123 || pid == 456) && sig == SIGKILL);
    killed = true;
    return 0;
}

static pid_t fakeWait(pid_t pid, int *status, int opts) {
    assert((pid == 123 || pid == 456) && opts == WNOHANG);
    if (status) *status = 0;
    return killed ? pid : 0;
}

// Drive deadlines deterministically without sleeping the test runner.
static uint64_t now = 10 * NSEC_PER_SEC;
#define clock_gettime_nsec_np(kind) now
#define usleep(us) ((void)(now += (us) * 1000ULL))
#define AXIsProcessTrusted() trusted
#define IOHIDEventSystemClientCreateSimpleClient(allocator) fakeClient()
#define IOHIDEventSystemClientCopyServices(client) ((void)(client), CFBridgingRetain(!keyboard ? @[] : second ? (@[@"first", @"second"]) : @[@"first"]))
#define IOHIDServiceClientConformsTo(svc, page, usage) ((void)(svc), true)
#define IOHIDServiceClientCopyProperty(svc, key) fakeRead(svc)
#define IOHIDServiceClientSetProperty(svc, key, value) fakeWrite(svc, value)
#define IOHIDCheckAccess(kind) (listening ? kIOHIDAccessTypeGranted : kIOHIDAccessTypeDenied)
#define posix_spawn(pid, path, actions, attr, args, env) ((void)(args), fakeSpawn(pid, path))
#define kill(pid, sig) fakeKill(pid, sig)
#define waitpid(pid, status, opts) fakeWait(pid, status, opts)
#include "hyperkey_mac.m"

bool switchblade_desktop_is_headless(void) { return false; }
bool switchblade_session_on_console(void) { return onConsole; }
void switchblade_summon_keys_request_hyper(bool on) {
    switchblade_hyperkey_on_tap(on && tap);
}
bool switchblade_summon_keys_set_hyper(bool on, bool shift, uint32_t quick) {
    armed = on && tap;
    shiftOn = shift;
    quickPress = quick;
    return armed;
}

static uint64_t request(uint64_t config, NSString *ap, NSString *rs) {
    return switchblade_mac_hyperkey_set(1, config,
        (const uint8_t *)ap.UTF8String, [ap lengthOfBytesUsingEncoding:NSUTF8StringEncoding],
        (const uint8_t *)rs.UTF8String, [rs lengthOfBytesUsingEncoding:NSUTF8StringEncoding],
        (const uint8_t *)marker.UTF8String, [marker lengthOfBytesUsingEncoding:NSUTF8StringEncoding]);
}

static void drain(void) {
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    dispatch_async(hk_queue(), ^{ dispatch_semaphore_signal(done); });
    assert(dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC)) == 0);
}

static uint64_t pollStatus(uint64_t config) {
    return request(config | SWITCHBLADE_HYPERKEY_POLL, nil, nil);
}

static uint64_t finish(uint64_t config, NSString *ap, NSString *rs) {
    assert(request(config, ap, rs) == SWITCHBLADE_HYPERKEY_PENDING);
    drain();
    return pollStatus(config);
}

static NSArray *baseline(void) {
    uint8_t buf[4096];
    uint64_t n = switchblade_mac_hyperkey_read_mapping(1, buf, sizeof(buf));
    assert(n > 0 && n < sizeof(buf));
    return [NSJSONSerialization JSONObjectWithData:[NSData dataWithBytes:buf length:n] options:0 error:nil];
}

static bool marked(void) { return [NSFileManager.defaultManager fileExistsAtPath:marker]; }

// In-memory events only. Exercise each real HID mapping and both tap representations
// of F18, through the exact panel conversion and the modifier bits registered on save.
static void test_recorder(void) {
    uint64_t usages[] = { 0x700000039, 0x7000000E7, 0x7000000E6, 0x7000000E4, 0x7000000E5,
                          0x7000000E3, 0x7000000E2, 0x7000000E0, 0x7000000E1 };
    for (unsigned key = 0; key < 9; key++) {
        NSArray *map = @[@{ @"HIDKeyboardModifierMappingSrc": @(usages[key]),
                             @"HIDKeyboardModifierMappingDst": @0x70000006D }];
        assert(hk_matches(map, @[], key));
        for (unsigned shift = 0; shift < 2; shift++) {
            SkCore c;
            sk_init(&c);
            sk_set_hyper(&c, true, shift, SK_QUICK_ESCAPE);
            SkInput trigger = { .kind = key ? SK_IN_FLAGS : SK_IN_KEY_DOWN, .keycode = SK_KEY_F18, .hyper_down = true };
            uint32_t fx, held;
            assert(sk_on_input(&c, &trigger, true, false, 0, &fx) == SK_SWALLOW);
            assert(sk_recorder_edge(&c, false, &trigger, &held) && held == (shift ? 15u : 13u));
            assert(sk_edge_host(&c, 7, 9) == 7 && sk_edge_host(&c, 0, 9) == 0);
            SkInput letter = { .kind = SK_IN_KEY_DOWN, .keycode = kVK_ANSI_O };
            assert(sk_on_input(&c, &letter, true, false, 0, &fx) == SK_PASS && (fx & SK_FX_HYPER_MODS));
            CGEventFlags translated = ui_shortcut_flags(sk_hyper_mods(&c));
            NSEvent *e = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
                modifierFlags:(NSEventModifierFlags)translated timestamp:0 windowNumber:0 context:nil
                characters:@"" charactersIgnoringModifiers:@"o" isARepeat:NO keyCode:letter.keycode];
            HostEvent recorded;
            assert(ui_shortcut_event(e, 0, 1, &recorded));
            assert(recorded.kind == SWITCHBLADE_EV_KEY && recorded.b == 31 && recorded.mods == held);
            assert(ui_shortcut_carbon(recorded.mods) == (UInt32)(cmdKey | optionKey | controlKey | (shift ? shiftKey : 0)));
            NSEvent *repeat = [NSEvent keyEventWithType:NSEventTypeKeyDown location:NSZeroPoint
                modifierFlags:0 timestamp:0 windowNumber:0 context:nil
                characters:@"\r" charactersIgnoringModifiers:@"\r" isARepeat:YES keyCode:kVK_Return];
            assert(!ui_shortcut_event(repeat, 13, 2, &recorded));
            trigger.kind = key ? SK_IN_FLAGS : SK_IN_KEY_UP;
            trigger.hyper_down = false;
            assert(sk_on_input(&c, &trigger, true, false, 0, &fx) == SK_SWALLOW);
            assert(sk_recorder_edge(&c, true, &trigger, &held) && !held && !(fx & SK_FX_HYPER_QUICK));
            assert(sk_edge_host(&c, 7, 9) == 7 && sk_edge_host(&c, 0, 9) == 9 && sk_edge_host(&c, 0, 0) == 0);
            assert(sk_on_input(&c, &letter, true, false, 0, &fx) == SK_PASS && !(fx & SK_FX_HYPER_MODS));
            // A later press matches the same keycode and mask while the panel is hidden.
            trigger.kind = SK_IN_KEY_DOWN;
            assert(sk_on_input(&c, &trigger, false, false, 0, &fx) == SK_SWALLOW);
            assert(sk_on_input(&c, &letter, false, false, 0, &fx) == SK_PASS && (fx & SK_FX_HYPER_MODS));
            assert(letter.keycode == recorded.b && sk_hyper_mods(&c) == recorded.mods);
        }
    }
}

static void test_options_and_hardware(void) {
    assert([current[0][@"HIDKeyboardModifierMappingDst"] unsignedLongLongValue] == 0x700000029ULL);
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_READY && [baseline() isEqual:current]);
    assert(!armed && !marked());
    stallGuard = true;
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE);
    assert(armed && attempts == 1 && fallbacks == 0 && clients >= 4 && guards == 1);
    assert([current isEqual:hk_decode(apply)]);
    struct stat st;
    assert(stat(marker.fileSystemRepresentation, &st) == 0 && (st.st_mode & 0777) == 0600);
    // Shift and quick press are tap settings only.
    assert(finish(7, nil, nil) == SWITCHBLADE_HYPERKEY_ACTIVE);
    assert(armed && shiftOn && quickPress == 1 && attempts == 1 && guards == 1);
    assert(finish(9, nil, nil) == SWITCHBLADE_HYPERKEY_ACTIVE);
    assert(armed && !shiftOn && quickPress == 2 && attempts == 1 && guards == 1);
    assert(finish(SWITCHBLADE_HYPERKEY_ON | SWITCHBLADE_HYPERKEY_QUICK_SUMMON, nil, nil) == SWITCHBLADE_HYPERKEY_ACTIVE);
    assert(armed && !shiftOn && quickPress == SK_QUICK_SUMMON && attempts == 1 && guards == 1);
    NSString *right = @"{\"UserKeyMapping\":[{\"HIDKeyboardModifierMappingSrc\":0x700000039,\"HIDKeyboardModifierMappingDst\":0x700000029},{\"HIDKeyboardModifierMappingSrc\":0x7000000E7,\"HIDKeyboardModifierMappingDst\":0x70000006D}]}";
    assert(finish(17, nil, nil) == SWITCHBLADE_HYPERKEY_READY);
    assert([baseline() isEqual:hk_decode(restore)]);
    assert(finish(17, right, restore) == SWITCHBLADE_HYPERKEY_ACTIVE && [current isEqual:hk_decode(right)]);
    assert(guards == 1);
    // The highest key index stays clear of the poll bit.
    NSString *left = [right stringByReplacingOccurrencesOfString:@"0x7000000E7" withString:@"0x7000000E1"];
    assert(finish(129, nil, nil) == SWITCHBLADE_HYPERKEY_READY);
    assert(finish(129, left, restore) == SWITCHBLADE_HYPERKEY_ACTIVE && [current isEqual:hk_decode(left)]);
    assert(finish(17, nil, nil) == SWITCHBLADE_HYPERKEY_READY);
    assert(finish(17, right, restore) == SWITCHBLADE_HYPERKEY_ACTIVE && guards == 1);
    // A fresh keyboard has no map; recheck must inspect it as well as the first.
    second = @[];
    g_hk_next_check = 0;
    (void)pollStatus(17);
    drain();
    assert(pollStatus(17) == SWITCHBLADE_HYPERKEY_ACTIVE && [second isEqual:current]);
    assert(finish(0, nil, nil) == 0 && [second isEqual:hk_decode(restore)] && !armed && !marked());
    assert(killed); // a guard that ignores both TERM signals cannot wedge disable
    stallGuard = false;
    second = nil;
    keyboard = false;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_NO_KEYBOARD && !armed);
    keyboard = true;
    g_hk_next_check = 0;
    (void)pollStatus(1);
    drain();
    assert(pollStatus(1) == SWITCHBLADE_HYPERKEY_READY);
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE);
    now += 2 * NSEC_PER_SEC;
    assert(pollStatus(1) != SWITCHBLADE_HYPERKEY_ACTIVE); // hung run loop
    switchblade_hyperkey_on_tap(false);
    assert(pollStatus(1) != SWITCHBLADE_HYPERKEY_ACTIVE);
    drain();
    assert(!armed && [current isEqual:hk_decode(restore)] && !marked());
}

static void test_failures_and_crash(void) {
    trusted = false;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_NEEDS_AX && !armed);
    trusted = true;
    tap = false;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED && !armed && !marked());
    tap = true;
    listening = false;
    acceptWrites = false;
    stallChild = true;
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_NEEDS_INPUT);
    assert(killed && !armed && [current isEqual:hk_decode(restore)] && fallbacks == 1 && !marked());
    stallChild = false;
    // A listening denial is a hint on failure, not a veto of a working tap and verified service.
    acceptWrites = true;
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE && marked());
    listening = true;
    acceptWrites = false;
    assert(finish(0, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED && !armed && marked());
    assert(fallbacks == 2);
    acceptWrites = true;
    assert(finish(0, nil, nil) == 0 && [current isEqual:hk_decode(restore)] && !marked());

    // Force quit with the preference saved on, no guard restore. Discard process
    // memory only, then drive the exact prepare/apply sequence of the next launch.
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE);
    dispatch_sync(hk_queue(), ^{
        g_hk_apply = g_hk_restore = nil;
        hk_release();
        armed = false;
        atomic_store(&g_hk_consuming, false);
    });
    int lease = open([marker stringByAppendingString:@".lock"].fileSystemRepresentation, O_RDWR);
    assert(lease >= 0 && flock(lease, LOCK_EX | LOCK_NB) == 0);
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED && marked()); // old guard still owns it
    close(lease);
    acceptWrites = false;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED && marked() && !armed);
    acceptWrites = true;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_READY && !marked());
    assert([baseline() isEqual:hk_decode(restore)] && [baseline() isEqual:current]);
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE);
    assert(finish(0, nil, nil) == 0 && [current isEqual:hk_decode(restore)] && !marked());
}

static void test_distinct_keyboard_maps(void) {
    NSArray *foreign = @[@{@"HIDKeyboardModifierMappingSrc": @0x7000000E7,
                           @"HIDKeyboardModifierMappingDst": @0x700000029}];
    int before = fallbacks;
    second = foreign;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED && !armed && !marked());
    second = nil;
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE);
    second = foreign;
    assert(finish(7, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED && !armed && marked());
    assert([second isEqual:foreign] && [current isEqual:hk_decode(restore)] && before == fallbacks);
    second = nil;
    assert(finish(0, nil, nil) == 0 && !marked());
}

static void test_bounded_and_latest(void) {
    blocked = dispatch_semaphore_create(0);
    resume = dispatch_semaphore_create(0);
    blockRead = true;
    assert(request(1, nil, nil) == SWITCHBLADE_HYPERKEY_PENDING);
    assert(dispatch_semaphore_wait(blocked, dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC)) == 0);
    // The HID driver is still inside its read. Settings can poll, time out,
    // change options and switch off without waiting or running the main loop.
    assert(pollStatus(1) == SWITCHBLADE_HYPERKEY_PENDING);
    hk_timeout(g_hk_generation);
    assert(pollStatus(1) == SWITCHBLADE_HYPERKEY_FAILED);
    int before = attempts;
    assert(request(7, apply, restore) == SWITCHBLADE_HYPERKEY_PENDING);
    assert(request(0, nil, nil) == SWITCHBLADE_HYPERKEY_PENDING);
    dispatch_semaphore_signal(resume);
    drain();
    assert(pollStatus(0) == 0 && attempts == before && !marked() && !armed);

    assert(!hk_decode(@"{\"UserKeyMapping\":[{}]}"));
    assert(!hk_decode(@"{\"UserKeyMapping\":[{\"HIDKeyboardModifierMappingSrc\":true,\"HIDKeyboardModifierMappingDst\":1}]}"));
    assert(finish(17, apply, restore) == SWITCHBLADE_HYPERKEY_FAILED && !armed);
    current = @[@{}];
    uint8_t buf[4096];
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_FAILED);
    assert(switchblade_mac_hyperkey_read_mapping(1, buf, sizeof(buf)) == 0);
    current = nil;
    assert(finish(1, nil, nil) == SWITCHBLADE_HYPERKEY_READY);
    assert(switchblade_mac_hyperkey_read_mapping(1, buf, sizeof(buf)) == 2 && !strcmp((char *)buf, "[]"));
    assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_FAILED && !marked()); // baseline drift
    assert(finish(0, nil, nil) == 0);
}

int main(void) {
    @autoreleasepool {
        NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString];
        marker = [dir stringByAppendingPathComponent:@"restore.json"];
        apply = @"{\"UserKeyMapping\":[{\"HIDKeyboardModifierMappingSrc\":0x700000039,\"HIDKeyboardModifierMappingDst\":0x70000006D}]}";
        restore = @"{\"UserKeyMapping\":[{\"HIDKeyboardModifierMappingSrc\":0x700000039,\"HIDKeyboardModifierMappingDst\":0x700000029}]}";
        current = hk_decode(restore);
        test_recorder();
        test_options_and_hardware();
        test_failures_and_crash();
        test_distinct_keyboard_maps();
        test_bounded_and_latest();
        // Fast user switching pauses Hyperkey, restores the keyboard map, and avoids re-arming until active.
        current = hk_decode(restore);
        assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE && armed && marked());
        onConsole = false;
        switchblade_hyperkey_on_console(false);
        drain();
        assert(!armed && !switchblade_hyperkey_consuming() && [current isEqual:hk_decode(restore)] && !marked());
        int writes_off = attempts;
        now += 10 * NSEC_PER_SEC;
        assert(pollStatus(1) == SWITCHBLADE_HYPERKEY_FAILED);
        drain();
        assert(attempts == writes_off && !armed);
        assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_FAILED && !armed && attempts == writes_off);
        onConsole = true;
        switchblade_hyperkey_on_console(true);
        (void)pollStatus(1);
        drain();
        assert(pollStatus(1) == SWITCHBLADE_HYPERKEY_READY);
        assert(finish(1, apply, restore) == SWITCHBLADE_HYPERKEY_ACTIVE && armed);
        assert(finish(0, nil, nil) == 0 && [current isEqual:hk_decode(restore)] && !marked());
        assert([NSFileManager.defaultManager removeItemAtPath:dir error:nil]);
        puts("hyperkey: simulated HID, tap, child timeout, hotplug and crash recovery passed");
    }
}
