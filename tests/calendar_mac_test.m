// Synthetic regression tests for libs/switchblade_host/mac/sys_schedule_mac.m.
// Never instantiates EKEventStore or touches the user's calendars.
//
// Compile & run (also run with non-Gregorian -AppleLocale values to verify #548):
//   xcrun clang -std=c23 -fobjc-arc -O2 -Wall -Wextra -Werror \
//     -Ilibs/switchblade_host/mac -Ilibs/ui/mac \
//     -framework Cocoa -framework EventKit -framework AVFoundation \
//     tests/calendar_mac_test.m -o /tmp/sb_calendar_mac_test && \
//   /tmp/sb_calendar_mac_test -AppleLocale en_US@calendar=gregorian && \
//   /tmp/sb_calendar_mac_test -AppleLocale th_TH@calendar=buddhist && \
//   /tmp/sb_calendar_mac_test -AppleLocale ja_JP@calendar=japanese
#import "../libs/switchblade_host/mac/sys_schedule_mac.m"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int g_notify_count = 0;

uint64_t switchblade_mac_ax_is_trusted(void) { return 0; }
uint64_t gui2_contacts_perm_bits(void) { return 0; }
uint64_t switchblade_desktop_live_host(uint64_t host) { return host; }
void switchblade_desktop_notify_host(uint64_t host, int32_t menu_a) {
    (void)host;
    assert(menu_a == SWITCHBLADE_MENU_SCHEDULE_READY);
    g_notify_count++;
}
void switchblade_desktop_notify_b(uint64_t host, int32_t menu_a, int32_t b) {
    (void)host; (void)menu_a; (void)b;
}

static NSString *make_teams_url(NSUInteger total_len, NSString *suffix) {
    NSString *prefix = @"https://teams.microsoft.com/l/meetup-join/demo?context=";
    assert(total_len >= prefix.length + suffix.length);
    NSString *padded = [prefix stringByPaddingToLength:(total_len - suffix.length)
                                            withString:@"a"
                                       startingAtIndex:0];
    return [padded stringByAppendingString:suffix];
}

static NSArray<NSString *> *event_lines(NSString *tsv) {
    NSMutableArray<NSString *> *rows = [NSMutableArray array];
    for (NSString *line in [tsv componentsSeparatedByString:@"\n"]) {
        if ([line hasPrefix:@"EV\t"]) [rows addObject:line];
    }
    return rows;
}

static bool append_fixture(NSMutableString *out, size_t *out_bytes, size_t max_bytes,
    NSMutableSet<NSString *> *seen, NSUInteger *count,
    NSString *cal_name, NSString *title, NSString *loc, NSString *url, NSString *notes) {
    return switchblade_schedule_append_row(out, out_bytes, max_bytes, seen, count,
        1800000000LL, 1800001800LL, false, 96, 165, 250, @"60a5fa",
        cal_name, title, loc, url, notes, 0, 0);
}

// #548: Gregorian draft components stay in Gregorian year 2027 regardless of currentCalendar.
static void test_gregorian_draft_date(void) {
    NSTimeZone *tz = [NSTimeZone timeZoneWithName:@"Asia/Bangkok"];
    assert(tz != nil);
    NSDate *start = switchblade_schedule_draft_start_date(2027, 3, 16, 13, 0, tz);
    assert(start != nil);

    NSCalendar *greg = [NSCalendar calendarWithIdentifier:NSCalendarIdentifierGregorian];
    greg.timeZone = tz;
    assert([greg component:NSCalendarUnitYear fromDate:start] == 2027);
    assert([greg component:NSCalendarUnitMonth fromDate:start] == 3);
    assert([greg component:NSCalendarUnitDay fromDate:start] == 16);
    assert([greg component:NSCalendarUnitHour fromDate:start] == 13);
    assert([greg component:NSCalendarUnitMinute fromDate:start] == 0);

    // All-day +1 day calculation also uses the Gregorian calendar anchored to the same zone.
    NSCalendar *cal = switchblade_schedule_gregorian_calendar(tz);
    assert([cal.calendarIdentifier isEqualToString:NSCalendarIdentifierGregorian]);
    assert([cal.timeZone isEqualToTimeZone:tz]);
    NSDate *end = [cal dateByAddingUnit:NSCalendarUnitDay value:1 toDate:start options:0];
    assert([greg component:NSCalendarUnitYear fromDate:end] == 2027);
    assert([greg component:NSCalendarUnitMonth fromDate:end] == 3);
    assert([greg component:NSCalendarUnitDay fromDate:end] == 17);

    // Default (nil) time zone uses localTimeZone and still stays Gregorian.
    NSTimeZone *localTz = [NSTimeZone localTimeZone];
    NSDate *localStart = switchblade_schedule_draft_start_date(2027, 3, 16, 13, 0, nil);
    assert(localStart != nil);
    greg.timeZone = localTz;
    assert([greg component:NSCalendarUnitYear fromDate:localStart] == 2027);
    assert([greg component:NSCalendarUnitMonth fromDate:localStart] == 3);
    assert([greg component:NSCalendarUnitDay fromDate:localStart] == 16);
    assert([greg component:NSCalendarUnitHour fromDate:localStart] == 13);
    assert([greg component:NSCalendarUnitMinute fromDate:localStart] == 0);
}

// #549: simultaneous same-title events keep distinct rooms/links while collapsing mirrored copies.
static void test_simultaneous_same_title_dedupe(void) {
    NSMutableString *out = [NSMutableString stringWithString:@"STATUS\tok\n"];
    size_t out_bytes = (size_t)[out lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    NSMutableSet<NSString *> *seen = [NSMutableSet set];
    NSUInteger count = 0;

    // Two distinct Meet URLs with the same title and times: both kept.
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"", @"https://meet.google.com/aaa-bbbb-ccc", @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"", @"https://meet.google.com/xyz-abcd-efg", @""));
    assert(count == 2);

    // Mirrored copy on another calendar with different title case and same URL/room/notes: collapsed.
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Personal", @"standup", @"", @"https://meet.google.com/aaa-bbbb-ccc", @""));
    assert(count == 2);

    // Distinct links in location (empty URL): both kept.
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"https://meet.google.com/loc-one-room", @"", @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"https://meet.google.com/loc-two-room", @"", @""));
    assert(count == 4);

    // Distinct links in notes (empty URL and location): both kept.
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"", @"", @"Join https://zoom.us/j/111"));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"", @"", @"Join https://zoom.us/j/222"));
    assert(count == 6);

    // Case-sensitive query tokens in URL and 221-byte URLs differing only in the last byte.
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"", make_teams_url(221, @"A"), @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count,
        @"Work", @"Standup", @"", make_teams_url(221, @"a"), @""));
    assert(count == 8);
    assert(event_lines(out).count == 8);
}

// #550: meeting URLs longer than 220 bytes survive intact up to SB_SCHED_URL_MAX_BYTES,
// control characters are sanitized, and the TSV buffer cap stops on whole UTF-8 rows.
static void test_long_meeting_urls_and_buffer_cap(void) {
    NSMutableString *out = [NSMutableString stringWithString:@"STATUS\tok\n"];
    size_t out_bytes = (size_t)[out lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    NSMutableSet<NSString *> *seen = [NSMutableSet set];
    NSUInteger count = 0;

    NSString *u220 = make_teams_url(220, @"Z");
    NSString *u221 = make_teams_url(221, @"Z");
    NSString *u2048 = make_teams_url(SB_SCHED_URL_MAX_BYTES, @"Z");
    NSString *u2049 = make_teams_url(SB_SCHED_URL_MAX_BYTES + 1u, @"Z");
    NSString *uCtrl = @"https://teams.microsoft.com/l/meetup-join/demo?a=1\tb=2\nc=3\rd=4";

    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count, @"Work", @"T220", @"", u220, @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count, @"Work", @"T221", @"", u221, @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count, @"Work", @"T2048", @"", u2048, @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count, @"Work", @"T2049", @"", u2049, @""));
    assert(append_fixture(out, &out_bytes, sizeof(g_sched_buf), seen, &count, @"Work", @"TCtrl", @"", uCtrl, @""));
    assert(count == 5);

    // Round-trip through the real TSV slot read path.
    uint64_t seq = g2_tsv_slot_next_seq(&g_sched_slot);
    store_schedule_tsv(out, seq, 1);
    assert(g_notify_count == 1);
    static uint8_t read_buf[sizeof(g_sched_buf)];
    uint64_t n = switchblade_mac_schedule_read(1, read_buf, sizeof(read_buf));
    assert(n == out_bytes);
    NSString *got = [[NSString alloc] initWithBytes:read_buf length:(NSUInteger)n encoding:NSUTF8StringEncoding];
    NSArray<NSString *> *rows = event_lines(got);
    assert(rows.count == 5);

    NSArray<NSString *> *c0 = [rows[0] componentsSeparatedByString:@"\t"];
    NSArray<NSString *> *c1 = [rows[1] componentsSeparatedByString:@"\t"];
    NSArray<NSString *> *c2 = [rows[2] componentsSeparatedByString:@"\t"];
    NSArray<NSString *> *c3 = [rows[3] componentsSeparatedByString:@"\t"];
    NSArray<NSString *> *c4 = [rows[4] componentsSeparatedByString:@"\t"];
    assert(c0.count == 15 && [c0[10] isEqualToString:u220]);
    assert(c1.count == 15 && [c1[10] isEqualToString:u221]);
    assert(c2.count == 15 && [c2[10] isEqualToString:u2048]);
    assert(c3.count == 15 && [c3[10] lengthOfBytesUsingEncoding:NSUTF8StringEncoding] == SB_SCHED_URL_MAX_BYTES);
    assert([c3[10] hasSuffix:@"a"]);
    assert(c4.count == 15 && [c4[10] isEqualToString:@"https://teams.microsoft.com/l/meetup-join/demo?a=1 b=2 c=3 d=4"]);

    // Tight buffer cap: a 2048-byte URL row fits once, and the second is rejected cleanly.
    NSMutableString *tight = [NSMutableString stringWithString:@"STATUS\tok\n"];
    size_t tight_bytes = (size_t)[tight lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    NSMutableSet<NSString *> *tight_seen = [NSMutableSet set];
    NSUInteger tight_count = 0;
    const size_t tight_cap = 2500u;
    assert(append_fixture(tight, &tight_bytes, tight_cap, tight_seen, &tight_count, @"Work", @"One", @"", u2048, @""));
    assert(tight_count == 1 && tight_bytes < tight_cap);
    size_t before = tight_bytes;
    assert(!append_fixture(tight, &tight_bytes, tight_cap, tight_seen, &tight_count, @"Work", @"Two", @"", u2048, @""));
    assert(tight_count == 1 && tight_bytes == before);
    assert([tight hasSuffix:@"\n"]);
}

int main(void) {
    @autoreleasepool {
        test_gregorian_draft_date();
        test_simultaneous_same_title_dedupe();
        test_long_meeting_urls_and_buffer_cap();
        printf("calendar_mac_test (%s): OK\n",
            [NSCalendar currentCalendar].calendarIdentifier.UTF8String);
    }
    return 0;
}
