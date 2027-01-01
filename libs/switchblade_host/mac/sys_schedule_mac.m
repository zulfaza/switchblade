// Native macOS EventKit schedule fetch (per-event DST offsets) & TCC permission helpers
// (libs/switchblade_host/mac/sys_schedule_mac.m).
#if !__has_feature(objc_arc)
#error "libs/switchblade_host/mac requires -fobjc-arc"
#endif
#import <Cocoa/Cocoa.h>
#import <ApplicationServices/ApplicationServices.h>
#import <AVFoundation/AVFoundation.h>
#import <EventKit/EventKit.h>
#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <time.h>
#include "switchblade_internal.h"
#include "switchblade_mac_util.h"

// -----------------------------------------------------------------------------
// Async Native macOS EventKit Schedule Fetch
// -----------------------------------------------------------------------------

#define SB_SCHED_MAX_EVENTS    800u
// Matches ctl_mac.m and stays inside g2_tsv_field_ns (4095) and switchblade_mac_open_url (< 4096).
#define SB_SCHED_URL_MAX_BYTES 2048u

static char g_sched_buf[524288];
static G2TsvSlot g_sched_slot = G2_TSV_SLOT_INIT(g_sched_buf, true);
// True while macOS shows the Calendar TCC dialog, so blur never hides the panel under it.
static _Atomic bool g_sched_perm_prompt_active = false;
// Set when that dialog closes, so the next schedule result can hand key focus back to the panel.
static _Atomic bool g_sched_perm_refocus = false;

bool gui2_sys_schedule_perm_prompt_active(void) {
    return atomic_load(&g_sched_perm_prompt_active);
}

bool gui2_sys_schedule_perm_take_refocus(void) {
    return atomic_exchange(&g_sched_perm_refocus, false);
}

static void store_schedule_tsv(NSString *tsv, uint64_t mySeq, uint64_t host) {
    if (g2_tsv_slot_store(&g_sched_slot, mySeq, tsv)) {
        switchblade_desktop_notify_host(host, SWITCHBLADE_MENU_SCHEDULE_READY);
    }
}

/// Gregorian calendar anchored to `tz` so civil draft components and search windows are never
/// shifted by the user's selected macOS display calendar (for example Buddhist or Japanese).
static NSCalendar *switchblade_schedule_gregorian_calendar(NSTimeZone *tz) {
    NSCalendar *cal = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    cal.timeZone = tz ?: [NSTimeZone localTimeZone];
    return cal;
}

/// Computes the `[start, end)` local-midnight EventKit search window for `days` calendar days
/// (default 90, clamped to 1460). Adds `NSCalendarUnitDay` instead of `days * 86400` seconds so
/// DST transitions neither drop the last hour on fall-back nor overshoot on spring-forward.
static void switchblade_schedule_search_window(NSDate *now, uint64_t days, NSTimeZone *tz,
    NSDate **out_start, NSDate **out_end) {
    NSCalendar *cal = switchblade_schedule_gregorian_calendar(tz);
    NSDate *start = [cal startOfDayForDate:(now ?: [NSDate date])];
    uint64_t span_days = days > 0 ? days : 90uLL;
    if (span_days > 1460uLL) span_days = 1460uLL; // EventKit predicate maximum is 4 years
    NSDate *end = [cal dateByAddingUnit:NSCalendarUnitDay value:(NSInteger)span_days toDate:start options:0];
    if (!end) end = [start dateByAddingTimeInterval:(NSTimeInterval)span_days * 86400.0];
    if (out_start) *out_start = start;
    if (out_end) *out_end = end;
}

static uint8_t sb_sched_ascii_lower(uint8_t c) {
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c + ('a' - 'A')) : c;
}

static bool sb_sched_is_ws(uint8_t c) {
    return c <= 0x20u || c == 0x7Fu;
}

static bool sb_sched_is_lead_trim(uint8_t c) {
    return c == '<' || c == '"' || c == '\'' || c == '(' || c == '[';
}

static bool sb_sched_is_trail_trim(uint8_t c) {
    return c == '>' || c == '"' || c == '\'' || c == ')' || c == ']' ||
           c == '.' || c == ',' || c == ';' || c == ':' || c == '!';
}

static bool sb_sched_has_scheme_target(const uint8_t *s, size_t n, const char *scheme) {
    size_t slen = strlen(scheme);
    if (n <= slen) return false;
    for (size_t i = 0; i < slen; i++) {
        if (sb_sched_ascii_lower(s[i]) != (uint8_t)scheme[i]) return false;
    }
    return true;
}

static bool sb_sched_has_room_after(const uint8_t *s, size_t n, const char *marker) {
    size_t mlen = strlen(marker);
    if (n <= mlen) return false;
    for (size_t i = 0; i + mlen <= n; i++) {
        size_t j = 0;
        while (j < mlen && sb_sched_ascii_lower(s[i + j]) == (uint8_t)marker[j]) j++;
        if (j == mlen) {
            size_t after = i + mlen;
            if (after >= n) return false;
            uint8_t b = s[after];
            return b != '/' && b != '?' && b != '#';
        }
    }
    return false;
}

// Mirrors `sched_classify_url` in src/calendar/schedule.blood so meeting links are extracted from
// untruncated location/notes before the 160/320-byte display previews clip a room code.
static bool sb_sched_token_is_meeting_url(const uint8_t *s, size_t n) {
    if (n < 8u) return false;
    static const char *const kSchemes[] = {
        "zoommtg://", "zoomus://", "msteams://", "facetime://", "facetime-audio://"
    };
    for (size_t i = 0; i < sizeof(kSchemes) / sizeof(kSchemes[0]); i++) {
        if (sb_sched_has_scheme_target(s, n, kSchemes[i])) return true;
    }
    static const char *const kMarkers[] = {
        "meet.google.com/", "g.co/meet/",
        "zoom.us/j/", "zoom.us/w/", "zoom.us/my/",
        "teams.microsoft.com/l/meetup-join/", "teams.microsoft.com/meet/",
        "teams.live.com/l/meetup-join/", "teams.live.com/meet/",
        "facetime.apple.com/"
    };
    for (size_t i = 0; i < sizeof(kMarkers) / sizeof(kMarkers[0]); i++) {
        if (sb_sched_has_room_after(s, n, kMarkers[i])) return true;
    }
    return false;
}

/// Returns the first trimmed meeting URL token in `text`, or nil when none has a room/target.
static NSString *switchblade_schedule_extract_meeting_url(NSString *text) {
    if (!text || text.length == 0) return nil;
    NSData *d = g2_utf8_data_lossy(text);
    const uint8_t *p = (const uint8_t *)d.bytes;
    size_t len = (size_t)d.length;
    size_t at = 0;
    while (at < len) {
        while (at < len && sb_sched_is_ws(p[at])) at++;
        size_t st = at;
        while (at < len && !sb_sched_is_ws(p[at])) at++;
        size_t end = at;
        while (st < end && sb_sched_is_lead_trim(p[st])) st++;
        while (end > st && sb_sched_is_trail_trim(p[end - 1u])) end--;
        if (end > st && sb_sched_token_is_meeting_url(p + st, end - st)) {
            return [[NSString alloc] initWithBytes:(p + st)
                                            length:(NSUInteger)(end - st)
                                          encoding:NSUTF8StringEncoding];
        }
    }
    return nil;
}

/// Key for collapsing mirrored copies of the same event across calendars while keeping simultaneous
/// same-title meetings with distinct links, rooms or notes. Callers pass `g2_tsv_field_ns` output so
/// `'\t'` cannot appear inside any field; URL, location and notes stay case-sensitive for link tokens.
static NSString *switchblade_schedule_dedupe_key(long long s_ep, long long e_ep, bool all_day,
    NSString *title, NSString *raw_url, NSString *url, NSString *loc, NSString *notes) {
    return [NSString stringWithFormat:@"%lld\t%lld\t%d\t%@\t%@\t%@\t%@\t%@",
        s_ep, e_ep, all_day ? 1 : 0, (title ?: @"").lowercaseString,
        raw_url ?: @"", url ?: @"", loc ?: @"", notes ?: @""];
}

/// Sanitizes, deduplicates and appends one `EV` TSV row when it fits in `max_bytes - 1` UTF-8 bytes
/// (matching `g2_tsv_slot_store`'s NUL-terminated buffer). Returns false only when the buffer cannot
/// fit the row; duplicates are skipped and return true.
static bool switchblade_schedule_append_row(NSMutableString *out, size_t *out_bytes, size_t max_bytes,
    NSMutableSet<NSString *> *seen, NSUInteger *count,
    long long s_ep, long long e_ep, bool all_day,
    int cr, int cg, int cb_c, NSString *cal_hex,
    NSString *raw_cal_name, NSString *raw_title, NSString *raw_loc,
    NSString *raw_url, NSString *raw_notes,
    long long s_tz, long long e_tz, bool is_birthday_cal) {
    NSString *title = g2_tsv_field_ns(raw_title ?: @"(Untitled)", 120);
    NSString *loc = g2_tsv_field_ns(raw_loc ?: @"", 160);
    NSString *rawUrlS = g2_tsv_field_ns(raw_url ?: @"", SB_SCHED_URL_MAX_BYTES);
    NSString *urlS = rawUrlS;
    // Promote the first complete meeting URL from untruncated location/notes when the event's own
    // URL field has none, so the 160/320-byte display caps never truncate or hide a room link.
    if (!switchblade_schedule_extract_meeting_url(raw_url)) {
        NSString *found = switchblade_schedule_extract_meeting_url(raw_loc)
            ?: switchblade_schedule_extract_meeting_url(raw_notes);
        if (found.length > 0) {
            urlS = g2_tsv_field_ns(found, SB_SCHED_URL_MAX_BYTES);
        }
    }
    NSString *notes = g2_tsv_field_ns(raw_notes ?: @"", 320);
    NSString *dedupeKey = switchblade_schedule_dedupe_key(s_ep, e_ep, all_day, title, rawUrlS, urlS, loc, notes);
    if ([seen containsObject:dedupeKey]) return true;
    NSString *calName = g2_tsv_field_ns(raw_cal_name ?: @"Calendar", 48);
    NSString *row = [NSString stringWithFormat:
        @"EV\t%lld\t%lld\t%d\t%d\t%d\t%d\t%@\t%@\t%@\t%@\t%@\t%@\t%lld\t%lld\t%d\n",
        s_ep, e_ep, all_day ? 1 : 0, cr, cg, cb_c, calName, title, loc, urlS, notes,
        cal_hex ?: @"", s_tz, e_tz, is_birthday_cal ? 1 : 0];
    NSUInteger rowBytes = [row lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    if (rowBytes == 0 || (size_t)rowBytes >= max_bytes || *out_bytes >= max_bytes - (size_t)rowBytes) {
        return false;
    }
    [seen addObject:dedupeKey];
    [out appendString:row];
    *out_bytes += (size_t)rowBytes;
    (*count)++;
    return true;
}

static bool switchblade_calendar_rgb(EKCalendar *cal, uint8_t *r, uint8_t *g, uint8_t *b) {
    return cal && cal.CGColor && g2_nscolor_to_srgb_u8([NSColor colorWithCGColor:cal.CGColor], r, g, b);
}

static long long switchblade_calendar_utc_offset(NSDate *date) {
    time_t t = (time_t)llround(date.timeIntervalSince1970);
    struct tm local;
    return localtime_r(&t, &local)
        ? (long long)local.tm_gmtoff
        : (long long)[[NSTimeZone localTimeZone] secondsFromGMTForDate:date];
}

static bool switchblade_event_declined_by_user(EKEvent *ev) {
    for (EKParticipant *p in ev.attendees) {
        if (p.isCurrentUser && p.participantStatus == EKParticipantStatusDeclined) {
            return true;
        }
    }
    return false;
}

static void fetch_eventkit_events(EKEventStore *store, uint64_t days, uint64_t mySeq, uint64_t host) {
    NSDate *start = nil;
    NSDate *end = nil;
    switchblade_schedule_search_window([NSDate date], days, nil, &start, &end);
    NSPredicate *pred = [store predicateForEventsWithStartDate:start endDate:end calendars:nil];
    NSArray<EKEvent *> *events = [[store eventsMatchingPredicate:pred] sortedArrayUsingComparator:^NSComparisonResult(EKEvent *a, EKEvent *b) {
        NSComparisonResult r = [a.startDate compare:b.startDate];
        if (r != NSOrderedSame) return r;
        if (a.isAllDay != b.isAllDay) return a.isAllDay ? NSOrderedAscending : NSOrderedDescending;
        return [(a.title ?: @"") localizedCaseInsensitiveCompare:(b.title ?: @"")];
    }];

    NSMutableString *out = [NSMutableString stringWithString:@"STATUS\tok\n"];
    size_t outBytes = (size_t)[out lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    NSMutableSet<NSString *> *seen = [NSMutableSet setWithCapacity:64];
    NSUInteger count = 0;
    for (EKEvent *ev in events) {
        if (count >= SB_SCHED_MAX_EVENTS) break;
        if (ev.status == EKEventStatusCanceled) continue;
        if (switchblade_event_declined_by_user(ev)) continue;
        long long s_ep = llround(ev.startDate.timeIntervalSince1970);
        long long e_ep = llround(ev.endDate.timeIntervalSince1970);
        // Columns 4-6 keep the decimal RGB row shape; column 12 is the calendar's real sRGB color as
        // `rrggbb`, empty when EventKit gives the calendar no color.
        int cr = 96, cg = 165, cb_c = 250;
        NSString *calHex = @"";
        uint8_t r8 = 0, g8 = 0, b8 = 0;
        if (switchblade_calendar_rgb(ev.calendar, &r8, &g8, &b8)) {
            cr = (int)r8; cg = (int)g8; cb_c = (int)b8;
            calHex = [NSString stringWithFormat:@"%02x%02x%02x", cr, cg, cb_c];
        }
        long long s_tz = switchblade_calendar_utc_offset(ev.startDate);
        long long e_tz = switchblade_calendar_utc_offset(ev.endDate ?: ev.startDate);
        bool isBirthdayCal = (ev.calendar && ev.calendar.type == EKCalendarTypeBirthday)
            || ev.birthdayContactIdentifier.length > 0;
        if (!switchblade_schedule_append_row(out, &outBytes, sizeof(g_sched_buf), seen, &count,
                s_ep, e_ep, ev.isAllDay, cr, cg, cb_c, calHex,
                ev.calendar.title, ev.title, ev.location,
                ev.URL ? ev.URL.absoluteString : nil, ev.notes, s_tz, e_tz, isBirthdayCal)) {
            break;
        }
    }
    store_schedule_tsv(out, mySeq, host);
}

// -----------------------------------------------------------------------------
// Shared EKEventStore, its serial queue, permission flow and change observer
// -----------------------------------------------------------------------------

// The horizon the app last asked for, reused by refreshes the host starts itself (a Calendar
// change, a saved event) so they never shrink the list the user has scrolled out to.
static _Atomic uint64_t g_sched_days = 90uLL;
// True while a change-triggered refresh is waiting out its debounce.
static _Atomic bool g_sched_change_pending = false;

/// One lazy serial queue for every EKEventStore read and write, so the single shared store is only
/// ever used from one thread at a time (EventKit stores are not safe to share across threads).
static dispatch_queue_t switchblade_calendar_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        q = g2_serial_queue("com.anomaly.switchblade.calendar", QOS_CLASS_USER_INITIATED);
    });
    return q;
}

/// One lazily-created EKEventStore shared by schedule reads, event writes and the permission ask.
static EKEventStore *switchblade_shared_store(void) {
    static EKEventStore *store;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        store = [[EKEventStore alloc] init];
    });
    return store;
}

/// Install the EKEventStoreChangedNotification observer once. Calendar edits made anywhere
/// (Calendar.app, another device, this app) then re-read the schedule after a short debounce, so
/// meeting notifications and the menu bar line stay right while Switchblade is hidden.
static void switchblade_install_store_observer(uint64_t h) {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        [[NSNotificationCenter defaultCenter] addObserverForName:EKEventStoreChangedNotification
                                                          object:switchblade_shared_store()
                                                           queue:nil
                                                      usingBlock:^(NSNotification *note) {
            (void)note;
            if (atomic_exchange(&g_sched_change_pending, true)) return;
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(NSEC_PER_SEC / 2)), switchblade_calendar_queue(), ^{
                atomic_store(&g_sched_change_pending, false);
                if ([EKEventStore authorizationStatusForEntityType:EKEntityTypeEvent] != EKAuthorizationStatusFullAccess) return;
                @autoreleasepool {
                    uint64_t mySeq = g2_tsv_slot_next_seq(&g_sched_slot);
                    fetch_eventkit_events(switchblade_shared_store(), atomic_load(&g_sched_days), mySeq, h);
                }
            });
        }];
    });
}

/// Calendar-queue only: the shared store, ready for use under full access. On its first authorized
/// use the store is reset, so one created before access was granted (for a prompt the user first
/// declined, or before a grant made in System Settings) re-reads its sources, and the change
/// observer is installed.
static EKEventStore *switchblade_authorized_store(uint64_t h) {
    static bool authorized = false;
    EKEventStore *store = switchblade_shared_store();
    if (!authorized) {
        authorized = true;
        [store reset];
        switchblade_install_store_observer(h);
    }
    return store;
}

/// Run `work` on the calendar queue with the authorized shared store. When access is undetermined
/// and `ask` is set, the system prompt is requested on that same store first (holding the panel's
/// blur-hide while it is up). Otherwise `refused` runs on the calendar queue, told whether access
/// is still undetermined (true) or denied (false).
static void switchblade_calendar_with_access(uint64_t h, bool ask, void (^work)(EKEventStore *store), void (^refused)(bool undetermined)) {
    dispatch_async(switchblade_calendar_queue(), ^{
        @autoreleasepool {
            EKAuthorizationStatus st = [EKEventStore authorizationStatusForEntityType:EKEntityTypeEvent];
            if (st == EKAuthorizationStatusFullAccess) {
                work(switchblade_authorized_store(h));
                return;
            }
            if (st != EKAuthorizationStatusNotDetermined || !ask) {
                refused(st == EKAuthorizationStatusNotDetermined);
                return;
            }
            EKEventStore *store = switchblade_shared_store();
            atomic_store(&g_sched_perm_prompt_active, true);
            dispatch_async(dispatch_get_main_queue(), ^{
                [NSApp activateIgnoringOtherApps:YES];
                [store requestFullAccessToEventsWithCompletion:^(BOOL granted, NSError *error) {
                    atomic_store(&g_sched_perm_prompt_active, false);
                    atomic_store(&g_sched_perm_refocus, true);
                    if (error) {
                        fprintf(stderr, "switchblade: calendar access error: %s\n", error.localizedDescription.UTF8String);
                    }
                    dispatch_async(switchblade_calendar_queue(), ^{
                        @autoreleasepool {
                            if (granted) {
                                work(switchblade_authorized_store(h));
                            } else {
                                refused(false);
                            }
                        }
                    });
                }];
            });
        }
    });
}

uint64_t switchblade_mac_schedule_request(uint64_t host, uint64_t days, uint64_t flags) {
    uint64_t h = switchblade_desktop_live_host(host);
    if (!h) return 0;
    uint64_t span_days = days > 0 ? days : 90uLL;
    atomic_store(&g_sched_days, span_days);
    uint64_t mySeq = g2_tsv_slot_next_seq(&g_sched_slot);
    // Bit 0 is the permission ask; bit 1 (may launch the provider) is Windows-only.
    switchblade_calendar_with_access(h, (flags & 1uLL) != 0uLL, ^(EKEventStore *store) {
        fetch_eventkit_events(store, span_days, mySeq, h);
    }, ^(bool undetermined) {
        store_schedule_tsv(undetermined ? @"STATUS\tprompt\n" : @"STATUS\tdenied\n", mySeq, h);
    });
    return 1;
}

uint64_t switchblade_mac_schedule_read(uint64_t host, uint8_t *buf, uint64_t cap) {
    (void)host;
    return g2_tsv_slot_read(&g_sched_slot, buf, cap, false);
}

// -----------------------------------------------------------------------------
// Plugin calendar reads: one answer per request id, taken once
// -----------------------------------------------------------------------------

#define SB_CAL_READ_MAX_BYTES 262144u

typedef struct {
    NSString *event_id, *cal_id, *title, *location, *url, *notes, *status, *response;
    long long start_s, end_s, start_offset_s, end_offset_s;
    bool all_day;
} SwitchbladeCalendarEventRow;

static NSMutableDictionary<NSNumber *, NSString *> *switchblade_calendar_answers(void) {
    static NSMutableDictionary<NSNumber *, NSString *> *answers;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        answers = [NSMutableDictionary dictionary];
    });
    return answers;
}

static void switchblade_calendar_answer(uint64_t h, uint32_t req_id, NSString *tsv) {
    NSMutableDictionary<NSNumber *, NSString *> *answers = switchblade_calendar_answers();
    @synchronized (answers) {
        answers[@(req_id)] = [tsv copy];
    }
    switchblade_desktop_notify_b(h, SWITCHBLADE_MENU_CALENDAR_READ_DONE, (int32_t)req_id);
}

/// Appends `row` when it fits; otherwise appends the `TRUNCATED` mark, for which room is reserved.
static bool switchblade_calendar_append(NSMutableString *out, NSString *row) {
    static NSString *const kMark = @"TRUNCATED\t1\n";
    NSUInteger used = [out lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    if (used + [row lengthOfBytesUsingEncoding:NSUTF8StringEncoding] + kMark.length >= SB_CAL_READ_MAX_BYTES) {
        [out appendString:kMark];
        return false;
    }
    [out appendString:row];
    return true;
}

static NSString *switchblade_calendar_status_name(EKEventStatus status) {
    switch (status) {
        case EKEventStatusConfirmed: return @"confirmed";
        case EKEventStatusTentative: return @"tentative";
        case EKEventStatusCanceled: return @"cancelled";
        case EKEventStatusNone: break;
    }
    return @"unset";
}

static NSString *switchblade_calendar_response_name(EKParticipantStatus status) {
    switch (status) {
        case EKParticipantStatusAccepted:
        case EKParticipantStatusCompleted:
        case EKParticipantStatusInProcess: return @"accepted";
        case EKParticipantStatusDeclined:
        case EKParticipantStatusDelegated: return @"declined";
        case EKParticipantStatusTentative: return @"tentative";
        case EKParticipantStatusUnknown:
        case EKParticipantStatusPending: break;
    }
    return @"pending";
}

static NSString *switchblade_calendar_my_response(EKEvent *ev) {
    for (EKParticipant *who in ev.attendees) {
        if (who.isCurrentUser) return switchblade_calendar_response_name(who.participantStatus);
    }
    return @"none";
}

static NSString *switchblade_calendar_event_row(SwitchbladeCalendarEventRow r) {
    NSString *link = switchblade_schedule_extract_meeting_url(r.url)
        ?: switchblade_schedule_extract_meeting_url(r.location)
        ?: switchblade_schedule_extract_meeting_url(r.notes);
    return [NSString stringWithFormat:@"EV\t%@\t%@\t%lld\t%lld\t%lld\t%lld\t%d\t%@\t%@\t%@\t%@\t%@\n",
        g2_tsv_field_ns(r.cal_id ?: @"", 256), g2_tsv_field_ns(r.title ?: @"", 512),
        r.start_s, r.end_s, r.start_offset_s, r.end_offset_s, r.all_day ? 1 : 0,
        g2_tsv_field_ns(r.location ?: @"", 512), g2_tsv_field_ns(link ?: @"", SB_SCHED_URL_MAX_BYTES),
        r.status, r.response, g2_tsv_field_ns(r.event_id ?: @"", 256)];
}

static NSString *switchblade_calendar_list_tsv(EKEventStore *store) {
    NSMutableString *out = [NSMutableString stringWithString:@"STATUS\tok\n"];
    for (EKCalendar *cal in [store calendarsForEntityType:EKEntityTypeEvent]) {
        uint8_t r = 0, g = 0, b = 0;
        NSString *hex = switchblade_calendar_rgb(cal, &r, &g, &b)
            ? [NSString stringWithFormat:@"%02x%02x%02x", r, g, b] : @"";
        NSString *row = [NSString stringWithFormat:@"CAL\t%@\t%@\t%@\t%@\n",
            g2_tsv_field_ns(cal.calendarIdentifier ?: @"", 256), g2_tsv_field_ns(cal.title ?: @"", 256),
            g2_tsv_field_ns(cal.source.title ?: @"", 256), hex];
        if (!switchblade_calendar_append(out, row)) break;
    }
    return out;
}

static NSString *switchblade_calendar_events_tsv(EKEventStore *store, NSDate *from, NSDate *to,
    uint64_t limit, NSArray<NSString *> *ids) {
    NSMutableString *out = [NSMutableString stringWithString:@"STATUS\tok\n"];
    NSMutableArray<EKCalendar *> *only = nil;
    if (ids.count > 0) {
        only = [NSMutableArray array];
        for (EKCalendar *cal in [store calendarsForEntityType:EKEntityTypeEvent]) {
            if ([ids containsObject:cal.calendarIdentifier]) [only addObject:cal];
        }
        if (only.count == 0) return out;
    }
    NSPredicate *pred = [store predicateForEventsWithStartDate:from endDate:to calendars:only];
    NSArray<EKEvent *> *events = [[store eventsMatchingPredicate:pred]
        sortedArrayUsingSelector:@selector(compareStartDateWithEvent:)];
    uint64_t count = 0;
    for (EKEvent *ev in events) {
        if (count >= limit) {
            [out appendString:@"TRUNCATED\t1\n"];
            break;
        }
        NSDate *end = ev.endDate ?: ev.startDate;
        NSString *row = switchblade_calendar_event_row((SwitchbladeCalendarEventRow){
            .event_id = ev.eventIdentifier, .cal_id = ev.calendar.calendarIdentifier, .title = ev.title, .location = ev.location,
            .url = ev.URL.absoluteString, .notes = ev.notes,
            .status = switchblade_calendar_status_name(ev.status),
            .response = switchblade_calendar_my_response(ev),
            .start_s = llround(ev.startDate.timeIntervalSince1970), .end_s = llround(end.timeIntervalSince1970),
            .start_offset_s = switchblade_calendar_utc_offset(ev.startDate),
            .end_offset_s = switchblade_calendar_utc_offset(end),
            .all_day = ev.isAllDay,
        });
        if (!switchblade_calendar_append(out, row)) break;
        count++;
    }
    return out;
}

static uint64_t switchblade_calendar_read(uint64_t host, uint32_t req_id, uint64_t ask, NSString *(^read)(EKEventStore *store)) {
    uint64_t h = switchblade_desktop_live_host(host);
    if (!h) return 0;
    switchblade_calendar_with_access(h, ask != 0uLL, ^(EKEventStore *store) {
        switchblade_calendar_answer(h, req_id, read(store));
    }, ^(bool undetermined) {
        switchblade_calendar_answer(h, req_id, undetermined ? @"STATUS\tprompt\n" : @"STATUS\tdenied\n");
    });
    return 1;
}

uint64_t switchblade_mac_calendar_list(uint64_t host, uint32_t req_id, uint64_t ask) {
    return switchblade_calendar_read(host, req_id, ask, ^(EKEventStore *store) {
        return switchblade_calendar_list_tsv(store);
    });
}

uint64_t switchblade_mac_calendar_events(uint64_t host, uint32_t req_id, uint64_t ask, int64_t from_s, int64_t to_s,
    uint64_t limit, const uint8_t *ids, uint64_t ids_len) {
    @autoreleasepool {
        NSArray<NSString *> *only = @[];
        if (ids && ids_len > 0) {
            NSString *joined = [[NSString alloc] initWithBytes:ids length:(NSUInteger)ids_len encoding:NSUTF8StringEncoding];
            if (!joined) return 0;
            only = [joined componentsSeparatedByString:@"\n"];
        }
        NSDate *from = [NSDate dateWithTimeIntervalSince1970:(NSTimeInterval)from_s];
        NSDate *to = [NSDate dateWithTimeIntervalSince1970:(NSTimeInterval)to_s];
        return switchblade_calendar_read(host, req_id, ask, ^(EKEventStore *store) {
            return switchblade_calendar_events_tsv(store, from, to, limit, only);
        });
    }
}

uint64_t switchblade_mac_calendar_take(uint32_t req_id, uint8_t *buf, uint64_t cap) {
    @autoreleasepool {
        NSMutableDictionary<NSNumber *, NSString *> *answers = switchblade_calendar_answers();
        NSString *tsv = nil;
        @synchronized (answers) {
            tsv = answers[@(req_id)];
            [answers removeObjectForKey:@(req_id)];
        }
        NSData *bytes = [tsv dataUsingEncoding:NSUTF8StringEncoding];
        if (!buf || bytes.length == 0 || bytes.length > cap) return 0;
        memcpy(buf, bytes.bytes, bytes.length);
        return bytes.length;
    }
}

uint64_t switchblade_mac_permissions_status(void) {
    @autoreleasepool {
        uint64_t ax = switchblade_mac_ax_is_trusted() ? 1uLL : 2uLL;
        AVAuthorizationStatus ca = [AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo];
        uint64_t cam = (ca == AVAuthorizationStatusAuthorized) ? 1uLL
                     : (ca == AVAuthorizationStatusNotDetermined) ? 0uLL : 2uLL;
        EKAuthorizationStatus ek = [EKEventStore authorizationStatusForEntityType:EKEntityTypeEvent];
        uint64_t cal = (ek == EKAuthorizationStatusFullAccess) ? 1uLL
                     : (ek == EKAuthorizationStatusNotDetermined) ? 0uLL : 2uLL;
        return ax | (cam << 2) | (cal << 4) | (gui2_contacts_perm_bits() << 6) | (gui2_media_perm_bits() << 9);
    }
}

bool gui2_sys_prompt_camera_access(uint64_t host) {
    uint64_t h = switchblade_desktop_live_host(host);
    if (!h) return false;
    @autoreleasepool {
        if ([AVCaptureDevice authorizationStatusForMediaType:AVMediaTypeVideo] != AVAuthorizationStatusNotDetermined) {
            return false;
        }
        atomic_store(&g_sched_perm_prompt_active, true);
        dispatch_async(dispatch_get_main_queue(), ^{
            [NSApp activateIgnoringOtherApps:YES];
            [AVCaptureDevice requestAccessForMediaType:AVMediaTypeVideo completionHandler:^(BOOL granted) {
                (void)granted;
                atomic_store(&g_sched_perm_prompt_active, false);
                atomic_store(&g_sched_perm_refocus, true);
                switchblade_desktop_notify_host(h, SWITCHBLADE_MENU_SCHEDULE_READY);
            }];
        });
        return true;
    }
}
// -----------------------------------------------------------------------------
// Async Native EventKit Create Event
// -----------------------------------------------------------------------------

/// Converts Gregorian civil draft components into an `NSDate` in `tz` (defaulting to local time).
static NSDate *switchblade_schedule_draft_start_date(int64_t year, uint64_t month, uint64_t day,
    uint64_t hour, uint64_t minute, NSTimeZone *tz) {
    NSTimeZone *localTz = tz ?: [NSTimeZone localTimeZone];
    NSCalendar *cal = switchblade_schedule_gregorian_calendar(localTz);
    NSDateComponents *dc = [[NSDateComponents alloc] init];
    dc.year = (NSInteger)year;
    dc.month = (NSInteger)month;
    dc.day = (NSInteger)day;
    dc.hour = (NSInteger)hour;
    dc.minute = (NSInteger)minute;
    dc.timeZone = localTz;
    return [cal dateFromComponents:dc];
}

/// Computes the end `NSDate` for a Gregorian civil draft in `tz`. All-day events advance one local
/// calendar day. Explicit wall-clock ranges (`wall_clock_end`, e.g. `01:30–03:30`) resolve the
/// target local clock reading in `tz` so DST transitions keep the requested end time; fixed
/// durations (e.g. `for 2h`) add elapsed seconds.
static NSDate *switchblade_schedule_draft_end_date(NSDate *startDate,
    int64_t year, uint64_t month, uint64_t day,
    uint64_t hour, uint64_t minute, uint64_t duration_min,
    bool all_day, bool wall_clock_end, NSTimeZone *tz) {
    NSTimeZone *localTz = tz ?: [NSTimeZone localTimeZone];
    NSCalendar *cal = switchblade_schedule_gregorian_calendar(localTz);
    if (all_day) {
        return [cal dateByAddingUnit:NSCalendarUnitDay value:1 toDate:startDate options:0];
    }
    if (wall_clock_end && hour < 24uLL && minute < 60uLL && duration_min <= 1440uLL * 366uLL) {
        uint64_t total_min = hour * 60uLL + minute + duration_min;
        uint64_t day_add = total_min / 1440uLL;
        uint64_t rem_min = total_min % 1440uLL;
        NSDateComponents *dc = [[NSDateComponents alloc] init];
        dc.year = (NSInteger)year;
        dc.month = (NSInteger)month;
        dc.day = (NSInteger)(day + day_add);
        dc.hour = (NSInteger)(rem_min / 60uLL);
        dc.minute = (NSInteger)(rem_min % 60uLL);
        dc.timeZone = localTz;
        NSDate *end = [cal dateFromComponents:dc];
        if (end && [end compare:startDate] == NSOrderedDescending) {
            return end;
        }
    }
    return [startDate dateByAddingTimeInterval:(NSTimeInterval)duration_min * 60.0];
}

/// Calendar-queue only. Build and save an EKEvent (optionally recurring) on the default calendar;
/// reports the result via SWITCHBLADE_MENU_SCHEDULE_CREATE_DONE with b = 0 created, 2 no default
/// calendar, 3 invalid date, 4 save error, then refreshes the schedule TSV on success.
static void switchblade_schedule_create_now(uint64_t h, NSString *titleStr, int64_t year,
    uint64_t month, uint64_t day, uint64_t hour, uint64_t minute, uint64_t duration_min,
    uint64_t all_day, bool wall_clock_end, uint64_t recur_code, uint64_t weekday_mask, EKEventStore *store) {
    NSTimeZone *localTz = [NSTimeZone localTimeZone];
    NSDate *startDate = switchblade_schedule_draft_start_date(year, month, day, hour, minute, localTz);
    if (!startDate) {
        switchblade_desktop_notify_b(h, SWITCHBLADE_MENU_SCHEDULE_CREATE_DONE, 3);
        return;
    }
    EKCalendar *calendar = store.defaultCalendarForNewEvents;
    if (!calendar || !calendar.allowsContentModifications) {
        switchblade_desktop_notify_b(h, SWITCHBLADE_MENU_SCHEDULE_CREATE_DONE, 2);
        return;
    }
    EKEvent *ev = [EKEvent eventWithEventStore:store];
    ev.title = titleStr;
    ev.calendar = calendar;
    ev.startDate = startDate;
    ev.allDay = (all_day != 0uLL);
    ev.timeZone = localTz;
    ev.endDate = switchblade_schedule_draft_end_date(startDate, year, month, day, hour, minute,
        duration_min, ev.allDay, wall_clock_end, localTz);
    if (recur_code >= 1uLL && recur_code <= 4uLL) {
        EKRecurrenceFrequency freq = (recur_code == 1uLL) ? EKRecurrenceFrequencyDaily
            : (recur_code == 2uLL) ? EKRecurrenceFrequencyWeekly
            : (recur_code == 3uLL) ? EKRecurrenceFrequencyMonthly
            : EKRecurrenceFrequencyYearly;
        EKRecurrenceRule *rule = nil;
        if (recur_code == 2uLL && weekday_mask != 0uLL) {
            NSMutableArray<EKRecurrenceDayOfWeek *> *days = [NSMutableArray array];
            for (uint64_t w = 0; w < 7uLL; w++) {
                if ((weekday_mask >> w) & 1uLL) {
                    [days addObject:[EKRecurrenceDayOfWeek dayOfWeek:(EKWeekday)(w + 1)]];
                }
            }
            rule = [[EKRecurrenceRule alloc] initRecurrenceWithFrequency:freq interval:1 daysOfTheWeek:days daysOfTheMonth:nil monthsOfTheYear:nil weeksOfTheYear:nil daysOfTheYear:nil setPositions:nil end:nil];
        } else {
            rule = [[EKRecurrenceRule alloc] initRecurrenceWithFrequency:freq interval:1 end:nil];
        }
        [ev addRecurrenceRule:rule];
    }
    NSError *err = nil;
    BOOL saved = NO;
    @try {
        saved = [store saveEvent:ev span:EKSpanThisEvent commit:YES error:&err];
    } @catch (NSException *e) {
        (void)e;
        saved = NO;
    }
    (void)err;
    if (!saved) {
        switchblade_desktop_notify_b(h, SWITCHBLADE_MENU_SCHEDULE_CREATE_DONE, 4);
        return;
    }
    switchblade_desktop_notify_b(h, SWITCHBLADE_MENU_SCHEDULE_CREATE_DONE, 0);
    uint64_t mySeq = g2_tsv_slot_next_seq(&g_sched_slot);
    fetch_eventkit_events(store, atomic_load(&g_sched_days), mySeq, h);
}

uint64_t switchblade_mac_schedule_create(uint64_t host, const uint8_t *title, uint64_t title_len,
    int64_t year, uint64_t month, uint64_t day, uint64_t hour, uint64_t minute,
    uint64_t duration_min, uint64_t recur_packed) {
    uint64_t h = switchblade_desktop_live_host(host);
    if (!h) return 0;
    if (!title || title_len == 0) return 0;
    NSString *titleStr = g2_ns_from_utf8(title, title_len);
    if (titleStr.length == 0) return 0;
    uint64_t all_day = (recur_packed >> 16) & 1uLL;
    bool wall_clock_end = ((recur_packed >> 17) & 1uLL) != 0uLL;
    uint64_t recur_code = recur_packed & 0xffuLL;
    uint64_t weekday_mask = (recur_packed >> 8) & 0x7fuLL;
    switchblade_calendar_with_access(h, true, ^(EKEventStore *store) {
        switchblade_schedule_create_now(h, titleStr, year, month, day, hour, minute, duration_min, all_day, wall_clock_end, recur_code, weekday_mask, store);
    }, ^(bool undetermined) {
        (void)undetermined;
        switchblade_desktop_notify_b(h, SWITCHBLADE_MENU_SCHEDULE_CREATE_DONE, 1);
    });
    return 1;
}

// Open Calendar.app through its ical:// handler, keeping the same host seam Windows uses to
// show Outlook's calendar folder.
uint64_t switchblade_mac_open_calendar_app(void) {
    @autoreleasepool {
        NSURL *url = [NSURL URLWithString:@"ical://"];
        if (!url) return 0;
        return [[NSWorkspace sharedWorkspace] openURL:url] ? 1u : 0u;
    }
}
