// Clean Keyboard: an event tap that swallows key presses until its deadline, Control-U or an unlock.
// It fails open: a disabled tap, a locked screen or another user session releases the keyboard.
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#include "desktop_internal.h"
#import <Carbon/Carbon.h>
#import <IOKit/hidsystem/ev_keymap.h>
#include <pthread.h>
#include <stdatomic.h>
#include <time.h>

// The session that owns the keyboard, or 0. A late thread can only end its own session.
static _Atomic uint64_t g_kl_session;
static _Atomic bool g_kl_ctrl;
static _Atomic uint64_t g_kl_deadline;

static CGEventFlags kl_modifier_flag(int64_t keycode) {
    switch (keycode) {
    case kVK_Shift: case kVK_RightShift: return kCGEventFlagMaskShift;
    case kVK_Control: case kVK_RightControl: return kCGEventFlagMaskControl;
    case kVK_Option: case kVK_RightOption: return kCGEventFlagMaskAlternate;
    case kVK_Command: case kVK_RightCommand: return kCGEventFlagMaskCommand;
    case kVK_Function: return kCGEventFlagMaskSecondaryFn;
    default: return 0;
    }
}

// Key and modifier releases pass, so a key held when the lock starts does not stay down.
static CGEventRef kl_tap_cb(CGEventTapProxy proxy, CGEventType type, CGEventRef event, void *refcon) {
    (void)proxy;
    (void)refcon;
    if (type == kCGEventTapDisabledByTimeout || type == kCGEventTapDisabledByUserInput ||
        !switchblade_session_on_console()) atomic_store(&g_kl_session, 0);
    if (!event || atomic_load(&g_kl_session) == 0) return event;
    int64_t keycode = CGEventGetIntegerValueField(event, kCGKeyboardEventKeycode);
    if (type == kCGEventFlagsChanged) {
        CGEventFlags flag = kl_modifier_flag(keycode);
        bool released = flag != 0 && (CGEventGetFlags(event) & flag) == 0;
        if (flag == kCGEventFlagMaskControl) atomic_store(&g_kl_ctrl, !released);
        return released ? event : NULL;
    }
    if (type == kCGEventKeyDown) {
        bool ctrl = atomic_load(&g_kl_ctrl) || (CGEventGetFlags(event) & kCGEventFlagMaskControl) != 0;
        if (keycode == kVK_ANSI_U && ctrl) atomic_store(&g_kl_session, 0);
        return NULL;
    }
    if (type == NX_SYSDEFINED) {
        @autoreleasepool {
            NSEvent *ev = [NSEvent eventWithCGEvent:event];
            return ev && ev.subtype == NX_SUBTYPE_AUX_CONTROL_BUTTONS ? NULL : event;
        }
    }
    return event;
}

typedef struct {
    CFMachPortRef tap;
    uint64_t session;
} KlStart;

// The lock screen needs the keyboard for the password.
static bool kl_screen_locked(void) {
    CFDictionaryRef info = CGSessionCopyCurrentDictionary();
    if (!info) return true;
    CFTypeRef locked = CFDictionaryGetValue(info, CFSTR("CGSSessionScreenIsLocked"));
    bool out = locked && CFGetTypeID(locked) == CFBooleanGetTypeID() && CFBooleanGetValue(locked);
    CFRelease(info);
    return out;
}

static void *kl_thread_main(void *arg) {
    KlStart start = *(KlStart *)arg;
    free(arg);
    CFMachPortRef tap = start.tap;
    uint64_t session = start.session;
    pthread_setname_np("switchblade.keyboard-lock");
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
    CFRunLoopSourceRef src = CFMachPortCreateRunLoopSource(kCFAllocatorDefault, tap, 0);
    if (src) CFRunLoopAddSource(CFRunLoopGetCurrent(), src, kCFRunLoopDefaultMode);
    while (src && atomic_load(&g_kl_session) == session && CFMachPortIsValid(tap) && !kl_screen_locked() &&
           clock_gettime_nsec_np(CLOCK_MONOTONIC) < atomic_load(&g_kl_deadline)) {
        @autoreleasepool {
            if (CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.1, false) == kCFRunLoopRunFinished) break;
        }
    }
    CGEventTapEnable(tap, false);
    if (src) {
        CFRunLoopRemoveSource(CFRunLoopGetCurrent(), src, kCFRunLoopDefaultMode);
        CFRelease(src);
    }
    CFMachPortInvalidate(tap);
    CFRelease(tap);
    atomic_compare_exchange_strong(&g_kl_session, &session, 0);
    return NULL;
}

static uint64_t kl_lock(uint64_t seconds) {
    if (!AXIsProcessTrusted()) return SWITCHBLADE_KEYBOARD_NEEDS_AX;
    if (!switchblade_session_on_console()) return SWITCHBLADE_KEYBOARD_FAILED;
    uint64_t now = clock_gettime_nsec_np(CLOCK_MONOTONIC);
    uint64_t deadline = seconds == 0 || seconds > 86400 ? UINT64_MAX : now + seconds * NSEC_PER_SEC;
    static uint64_t last_session;
    KlStart *start = malloc(sizeof *start);
    if (!start) return SWITCHBLADE_KEYBOARD_FAILED;
    atomic_store(&g_kl_deadline, deadline);
    atomic_store(&g_kl_ctrl, false);
    CGEventMask mask = CGEventMaskBit(kCGEventKeyDown) | CGEventMaskBit(kCGEventFlagsChanged) | CGEventMaskBit(NX_SYSDEFINED);
    CFMachPortRef tap = CGEventTapCreate(kCGHIDEventTap, kCGHeadInsertEventTap, kCGEventTapOptionDefault, mask, kl_tap_cb, NULL);
    *start = (KlStart){ .tap = tap, .session = ++last_session };
    atomic_store(&g_kl_session, start->session);
    pthread_t thread;
    if (!tap || pthread_create(&thread, NULL, kl_thread_main, start) != 0) {
        if (tap) {
            CFMachPortInvalidate(tap);
            CFRelease(tap);
        }
        free(start);
        atomic_store(&g_kl_session, 0);
        return SWITCHBLADE_KEYBOARD_FAILED;
    }
    pthread_detach(thread);
    return SWITCHBLADE_KEYBOARD_LOCKED;
}

// Main thread only.
uint64_t switchblade_mac_keyboard_lock(uint64_t op, uint64_t seconds) {
    if (switchblade_desktop_is_headless()) return SWITCHBLADE_KEYBOARD_UNLOCKED;
    if (op == SWITCHBLADE_KEYBOARD_OP_LOCK) return kl_lock(seconds);
    if (op == SWITCHBLADE_KEYBOARD_OP_UNLOCK) atomic_store(&g_kl_session, 0);
    return atomic_load(&g_kl_session) != 0 ? SWITCHBLADE_KEYBOARD_LOCKED : SWITCHBLADE_KEYBOARD_UNLOCKED;
}
