// xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//   -Ilibs/switchblade_host/mac -framework Cocoa -framework ApplicationServices \
//   tests/running_app_pid_mac_test.m -o /tmp/test-running-app-pid-mac && /tmp/test-running-app-pid-mac
//
// Unit tests for resolving NSRunningApplication instances whose processIdentifier is -1
// (for example, apps whose CFBundleExecutable is a shell script that execs the real binary).
// Uses synthetic mocks only; never queries WindowServer, LaunchServices, or real windows.
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "running_app_pid_mac.h"
#define SB_WIN_ACTIONS_MAC_IMPL
#include "window_actions.h"

@interface FakeRunningApp : NSObject
@property (nonatomic, assign) pid_t processIdentifier;
@property (nonatomic, assign) NSApplicationActivationPolicy activationPolicy;
@property (nonatomic, assign, getter=isTerminated) BOOL terminated;
@property (nonatomic, assign, getter=isHidden) BOOL hidden;
@property (nonatomic, assign, getter=isActive) BOOL active;
@property (nonatomic, copy) NSString *bundleIdentifier;
@property (nonatomic, strong) NSURL *bundleURL;
@property (nonatomic, strong) NSURL *executableURL;
@property (nonatomic, assign) NSInteger asnTag;
@end

@implementation FakeRunningApp
- (BOOL)isEqual:(id)object {
    if (self == object) return YES;
    if (![object isKindOfClass:[FakeRunningApp class]]) return NO;
    FakeRunningApp *other = (FakeRunningApp *)object;
    return self.asnTag != 0 && self.asnTag == other.asnTag;
}
- (NSUInteger)hash {
    return self.asnTag != 0 ? (NSUInteger)self.asnTag : [super hash];
}
@end

static NSRunningApplication *make_app(pid_t pid, NSApplicationActivationPolicy policy,
                                      BOOL terminated, NSString *app_id,
                                      NSString *app_path, NSString *exe_path,
                                      NSInteger asn_tag) {
    FakeRunningApp *a = [[FakeRunningApp alloc] init];
    a.processIdentifier = pid;
    a.activationPolicy = policy;
    a.terminated = terminated;
    a.bundleIdentifier = app_id;
    a.bundleURL = app_path ? [NSURL fileURLWithPath:app_path isDirectory:YES] : nil;
    a.executableURL = exe_path ? [NSURL fileURLWithPath:exe_path isDirectory:NO] : nil;
    a.asnTag = asn_tag;
    return (NSRunningApplication *)a;
}

static NSDictionary *win_entry(pid_t owner_pid) {
    return @{ (NSString *)kCGWindowOwnerPID: @(owner_pid) };
}

@interface FakePidEnv : NSObject
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, NSRunningApplication *> *byPid;
@property (nonatomic, strong) NSArray *onScreenWins;
@property (nonatomic, strong) NSArray *allWins;
@property (nonatomic, strong) NSArray<NSNumber *> *userPids;
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, NSString *> *paths;
@property (nonatomic, strong) NSMutableDictionary<NSNumber *, NSNumber *> *lookupCounts;
@property (nonatomic, assign) int totalLookups;
@property (nonatomic, assign) int onScreenCalls;
@property (nonatomic, assign) int allWinCalls;
@property (nonatomic, assign) int userPidCalls;
@property (nonatomic, assign) int pidPathCalls;
@end

@implementation FakePidEnv
- (instancetype)init {
    self = [super init];
    if (self) {
        _byPid = [NSMutableDictionary dictionary];
        _paths = [NSMutableDictionary dictionary];
        _lookupCounts = [NSMutableDictionary dictionary];
    }
    return self;
}
@end

static NSRunningApplication *fake_app_for_pid(void *ctx, pid_t pid) {
    FakePidEnv *env = (__bridge FakePidEnv *)ctx;
    env.totalLookups++;
    NSNumber *k = @(pid);
    env.lookupCounts[k] = @(env.lookupCounts[k].intValue + 1);
    return env.byPid[k];
}

static NSArray *fake_copy_windows(void *ctx, bool on_screen_only) {
    FakePidEnv *env = (__bridge FakePidEnv *)ctx;
    if (on_screen_only) {
        env.onScreenCalls++;
        return env.onScreenWins;
    }
    env.allWinCalls++;
    return env.allWins;
}

static NSArray<NSNumber *> *fake_copy_user_pids(void *ctx) {
    FakePidEnv *env = (__bridge FakePidEnv *)ctx;
    env.userPidCalls++;
    return env.userPids;
}

static bool fake_pid_path(void *ctx, pid_t pid, char *buf, size_t cap) {
    FakePidEnv *env = (__bridge FakePidEnv *)ctx;
    env.pidPathCalls++;
    NSString *p = env.paths[@(pid)];
    if (!p) return false;
    return [p getCString:buf maxLength:cap encoding:NSUTF8StringEncoding] == YES;
}

static SbRunningAppPidIo make_io(FakePidEnv *env) {
    return (SbRunningAppPidIo){
        .ctx = (__bridge void *)env,
        .app_for_pid = fake_app_for_pid,
        .copy_window_info = fake_copy_windows,
        .copy_user_pids = fake_copy_user_pids,
        .pid_path = fake_pid_path,
    };
}

static void test_fast_path_zero_lookups(void) {
    FakePidEnv *env = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io = make_io(env);
    pid_t self_pid = 100;

    NSRunningApplication *normal = make_app(200, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.normal", @"/Applications/Normal.app", nil, 1);
    NSRunningApplication *self_app = make_app(self_pid, NSApplicationActivationPolicyRegular, NO,
                                              @"com.example.self", @"/Applications/Self.app", nil, 2);
    NSRunningApplication *term = make_app(300, NSApplicationActivationPolicyRegular, YES,
                                          @"com.example.term", @"/Applications/Term.app", nil, 3);
    NSRunningApplication *acc_pidless = make_app(-1, NSApplicationActivationPolicyAccessory, NO,
                                                 @"com.example.acc", @"/Applications/Acc.app", nil, 4);
    NSRunningApplication *proh_pidless = make_app(-1, NSApplicationActivationPolicyProhibited, NO,
                                                  @"com.example.proh", @"/Applications/Proh.app", nil, 5);
    NSRunningApplication *term_pidless = make_app(-1, NSApplicationActivationPolicyRegular, YES,
                                                  @"com.example.dead", @"/Applications/Dead.app", nil, 6);

    assert(sb_running_app_resolve_pid_io(&io, normal, self_pid) == 200);
    assert(sb_running_app_resolve_pid_io(&io, self_app, self_pid) == 0);
    assert(sb_running_app_resolve_pid_io(&io, term, self_pid) == 0);
    assert(sb_running_app_resolve_pid_io(&io, acc_pidless, self_pid) == 0);
    assert(sb_running_app_resolve_pid_io(&io, proh_pidless, self_pid) == 0);
    assert(sb_running_app_resolve_pid_io(&io, term_pidless, self_pid) == 0);
    assert(sb_running_app_resolve_pid_io(&io, nil, self_pid) == 0);

    NSMutableDictionary *map = [NSMutableDictionary dictionary];
    NSMutableArray *unresolved = [NSMutableArray array];
    sb_running_apps_seed(@[normal, self_app, term, acc_pidless, proh_pidless, term_pidless],
                         self_pid, map, unresolved);
    assert(map.count == 1 && map[@200] == normal);
    assert(unresolved.count == 0);

    sb_running_apps_resolve_pidless_io(&io, map, unresolved, @[win_entry(999)], self_pid);
    assert(env.totalLookups == 0);
    assert(env.onScreenCalls == 0);
    assert(env.allWinCalls == 0);
    assert(env.userPidCalls == 0);
    assert(env.pidPathCalls == 0);
}

static void test_on_screen_resolution_and_dedup(void) {
    FakePidEnv *env = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io = make_io(env);
    pid_t self_pid = 100;

    NSRunningApplication *normal = make_app(200, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.normal", @"/Applications/Normal.app", nil, 1);
    NSRunningApplication *ws_app = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.wrapped", @"/Applications/Wrapped.app",
                                            @"/Applications/Wrapped.app/Contents/MacOS/real", 10);
    // Lookup returns a distinct wrapper object whose processIdentifier is still -1.
    NSRunningApplication *by_pid = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.wrapped", @"/Applications/Wrapped.app",
                                            @"/Applications/Wrapped.app/Contents/MacOS/real", 10);
    NSRunningApplication *helper = make_app(500, NSApplicationActivationPolicyAccessory, NO,
                                            @"com.example.helper", @"/Applications/Helper.app", nil, 11);
    NSRunningApplication *daemon = make_app(501, NSApplicationActivationPolicyProhibited, NO,
                                            @"com.example.daemon", nil, nil, 12);
    NSRunningApplication *dead = make_app(-1, NSApplicationActivationPolicyRegular, YES,
                                          @"com.example.wrapped", @"/Applications/Wrapped.app", nil, 10);
    NSRunningApplication *wrong_pid = make_app(777, NSApplicationActivationPolicyRegular, NO,
                                               @"com.example.wrapped", @"/Applications/Wrapped.app", nil, 10);

    env.byPid[@500] = helper;
    env.byPid[@501] = daemon;
    env.byPid[@502] = dead;
    env.byPid[@503] = wrong_pid;
    env.byPid[@4321] = by_pid;

    NSMutableDictionary *map = [NSMutableDictionary dictionary];
    NSMutableArray *unresolved = [NSMutableArray array];
    sb_running_apps_seed(@[normal, ws_app], self_pid, map, unresolved);
    assert(unresolved.count == 1);

    NSArray *on_screen = @[
        win_entry(-1), win_entry(0), win_entry(self_pid), win_entry(200),
        win_entry(500), win_entry(500), win_entry(501), win_entry(502),
        win_entry(503), win_entry(4321), win_entry(8888),
    ];
    sb_running_apps_resolve_pidless_io(&io, map, unresolved, on_screen, self_pid);

    assert(unresolved.count == 0);
    assert(map.count == 2);
    assert(map[@4321] == by_pid);
    assert(map[@(-1)] == nil && map[@0] == nil && map[@(self_pid)] == nil);
    assert(map[@500] == nil && map[@501] == nil && map[@502] == nil && map[@503] == nil);
    // Duplicate 500 queried once; already-seeded 200, self, <= 0, and trailing 8888 skipped.
    assert(env.lookupCounts[@500].intValue == 1);
    assert(env.lookupCounts[@200].intValue == 0);
    assert(env.lookupCounts[@(self_pid)].intValue == 0);
    assert(env.lookupCounts[@(-1)].intValue == 0);
    assert(env.lookupCounts[@8888].intValue == 0);
    assert(env.allWinCalls == 0);
    assert(env.userPidCalls == 0);
    // Frontmost lookup reuses the resolved map with zero extra IPC.
    assert(sb_running_app_pid_in_map(map, ws_app, self_pid) == 4321);
}

static void test_off_screen_all_windows_fallback(void) {
    FakePidEnv *env = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io = make_io(env);
    pid_t self_pid = 100;

    NSRunningApplication *hidden_ws = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                               @"com.example.hidden", @"/Applications/Hidden.app", nil, 20);
    NSRunningApplication *hidden_ra = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                               @"com.example.hidden", @"/Applications/Hidden.app", nil, 20);
    NSRunningApplication *helper = make_app(600, NSApplicationActivationPolicyAccessory, NO,
                                            @"com.example.helper", @"/Applications/Helper.app", nil, 21);
    env.byPid[@600] = helper;
    env.byPid[@7001] = hidden_ra;
    env.allWins = @[win_entry(600), win_entry(7001)];

    NSMutableDictionary *map = [NSMutableDictionary dictionary];
    NSMutableArray *unresolved = [NSMutableArray array];
    sb_running_apps_seed(@[hidden_ws], self_pid, map, unresolved);

    sb_running_apps_resolve_pidless_io(&io, map, unresolved, @[win_entry(600)], self_pid);
    assert(unresolved.count == 0);
    assert(map[@7001] == hidden_ra);
    // 600 was already checked during on-screen scan and must not be queried again.
    assert(env.lookupCounts[@600].intValue == 1);
    assert(env.allWinCalls == 1);
    assert(env.userPidCalls == 0);
}

static void test_windowless_proc_path_fallback_and_symlinks(void) {
    FakePidEnv *env = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io = make_io(env);
    pid_t self_pid = 100;

    // Create a real directory under /tmp (symlink to /private/tmp) so realpath keeps
    // /private/tmp just like proc_pidpath (unlike URLByResolvingSymlinksInPath).
    char tmpl[] = "/tmp/sb-pid-test-XXXXXX";
    assert(mkdtemp(tmpl) != NULL);
    NSString *base = [NSString stringWithUTF8String:tmpl];
    NSString *app_dir = [base stringByAppendingPathComponent:@"Foo.app"];
    NSString *macos_dir = [app_dir stringByAppendingPathComponent:@"Contents/MacOS"];
    NSString *exe_file = [macos_dir stringByAppendingPathComponent:@"foo-bin"];
    NSFileManager *fm = [NSFileManager defaultManager];
    assert([fm createDirectoryAtPath:macos_dir withIntermediateDirectories:YES attributes:nil error:nil]);
    assert([fm createFileAtPath:exe_file contents:[NSData data] attributes:nil]);
    char rpbuf[PATH_MAX];
    assert(realpath(exe_file.fileSystemRepresentation, rpbuf) != NULL);
    NSString *real_exe = [NSString stringWithUTF8String:rpbuf];
    assert(realpath(base.fileSystemRepresentation, rpbuf) != NULL);
    NSString *real_base = [NSString stringWithUTF8String:rpbuf];

    NSRunningApplication *ws_app = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.nowin", app_dir, real_exe, 30);
    NSRunningApplication *by_pid = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.nowin", app_dir, real_exe, 30);
    env.byPid[@9002] = by_pid;
    env.userPids = @[@9000, @9001, @9002];
    env.paths[@9000] = @"/usr/bin/other";
    // Prefix-boundary trap: Foo.app2 must not match Foo.app.
    env.paths[@9001] = [real_base stringByAppendingPathComponent:@"Foo.app2/Contents/MacOS/foo-bin"];
    env.paths[@9002] = real_exe;

    NSMutableDictionary *map = [NSMutableDictionary dictionary];
    NSMutableArray *unresolved = [NSMutableArray array];
    sb_running_apps_seed(@[ws_app], self_pid, map, unresolved);

    sb_running_apps_resolve_pidless_io(&io, map, unresolved, @[], self_pid);
    [fm removeItemAtPath:base error:nil];
    assert(unresolved.count == 0);
    assert(map[@9002] == by_pid);
    // Only the path-matching PID triggers app_for_pid.
    assert(env.totalLookups == 1);
    assert(env.lookupCounts[@9002].intValue == 1);
    assert(env.allWinCalls == 1);
    assert(env.userPidCalls == 1);
}

static void test_single_resolve_exact_and_path_matching(void) {
    pid_t self_pid = 100;

    // Two instances of the same app: exact isEqual: in allWins beats path-only match on screen.
    FakePidEnv *env = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io = make_io(env);
    NSRunningApplication *inst1 = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                           @"com.example.multi", @"/Applications/Multi.app", nil, 41);
    NSRunningApplication *inst2_target = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                                  @"com.example.multi", @"/Applications/Multi.app", nil, 42);
    NSRunningApplication *inst2_lookup = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                                  @"com.example.multi", @"/Applications/Multi.app", nil, 42);
    env.byPid[@1111] = inst1;
    env.byPid[@2222] = inst2_lookup;
    env.onScreenWins = @[win_entry(1111)];
    env.allWins = @[win_entry(1111), win_entry(2222)];

    assert(sb_running_app_resolve_pid_io(&io, inst2_target, self_pid) == 2222);
    assert(env.lookupCounts[@1111].intValue == 1);

    // Path + bundleIdentifier fallback when isEqual: returns NO (asnTag == 0).
    FakePidEnv *env2 = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io2 = make_io(env2);
    NSRunningApplication *target = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                            @"com.example.same", @"/Applications/Same.app", nil, 0);
    NSRunningApplication *diff_url = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                              @"com.example.same", @"/Applications/Other.app", nil, 0);
    NSRunningApplication *diff_id = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                             @"com.example.other", @"/Applications/Same.app", nil, 0);
    NSRunningApplication *pos_pid = make_app(3333, NSApplicationActivationPolicyRegular, NO,
                                             @"com.example.same", @"/Applications/Same.app", nil, 0);
    NSRunningApplication *same_url = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                              @"com.example.same", @"/Applications/Same.app", nil, 0);
    env2.byPid[@3331] = diff_url;
    env2.byPid[@3332] = diff_id;
    env2.byPid[@3333] = pos_pid;
    env2.onScreenWins = @[win_entry(3331), win_entry(3332), win_entry(3333)];
    assert(sb_running_app_resolve_pid_io(&io2, target, self_pid) == 0);

    env2.byPid[@3334] = same_url;
    env2.onScreenWins = @[win_entry(3331), win_entry(3332), win_entry(3333), win_entry(3334)];
    assert(sb_running_app_resolve_pid_io(&io2, target, self_pid) == 3334);

    // Windowless single-app resolution via proc path.
    FakePidEnv *env3 = [[FakePidEnv alloc] init];
    SbRunningAppPidIo io3 = make_io(env3);
    NSRunningApplication *nw_target = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                               @"com.example.nw", @"/Applications/NoWin.app", nil, 55);
    NSRunningApplication *nw_lookup = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                               @"com.example.nw", @"/Applications/NoWin.app", nil, 55);
    env3.userPids = @[@4444];
    env3.paths[@4444] = @"/Applications/NoWin.app/Contents/MacOS/nowin";
    env3.byPid[@4444] = nw_lookup;
    assert(sb_running_app_resolve_pid_io(&io3, nw_target, self_pid) == 4444);
}

static pid_t g_seen_find_pid = 0;
static pid_t g_seen_activate_pid = 0;
static int g_unhide_calls = 0;

static AXUIElementRef fake_find_exact(pid_t pid, uint32_t wid) {
    (void)wid;
    g_seen_find_pid = pid;
    return NULL;
}
static bool fake_is_bool_true(AXUIElementRef el, CFStringRef attr) {
    (void)el; (void)attr;
    return false;
}
static void fake_unhide(NSRunningApplication *app) {
    if (app.isHidden) g_unhide_calls++;
}
static void fake_raise(AXUIElementRef win) { (void)win; }
static bool fake_activate(NSRunningApplication *app, pid_t pid) {
    assert(app.processIdentifier == -1);
    g_seen_activate_pid = pid;
    return true;
}

static void test_focus_path_uses_real_owner_pid(void) {
    g_seen_find_pid = 0;
    g_seen_activate_pid = 0;
    g_unhide_calls = 0;

    NSRunningApplication *app = make_app(-1, NSApplicationActivationPolicyRegular, NO,
                                         @"com.example.wrapped", @"/Applications/Wrapped.app", nil, 77);
    ((FakeRunningApp *)app).hidden = YES;

    pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
    SbWinMru mru = {0};
    SbWinFocusMacCtx fctx = {
        .app = app,
        .pid = 4321,
        .mru_mu = &mu,
        .mru = &mru,
        .find_exact = fake_find_exact,
        .is_bool_true = fake_is_bool_true,
        .unhide = fake_unhide,
        .raise = fake_raise,
        .activate = fake_activate,
    };
    sb_win_mac_run_focus(&fctx, 99u, true);

    assert(g_unhide_calls == 1);
    assert(g_seen_find_pid == 4321);
    assert(g_seen_activate_pid == 4321);
    assert(sb_win_mru_pid_stamp(&mru, 4321) > 0u);
    assert(sb_win_mru_pid_stamp(&mru, -1) == 0u);
}

int main(void) {
    @autoreleasepool {
        test_fast_path_zero_lookups();
        test_on_screen_resolution_and_dedup();
        test_off_screen_all_windows_fallback();
        test_windowless_proc_path_fallback_and_symlinks();
        test_single_resolve_exact_and_path_matching();
        test_focus_path_uses_real_owner_pid();
    }
    printf("running_app_pid_mac_test: all passed\n");
    return 0;
}