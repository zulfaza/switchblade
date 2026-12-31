// Snippet expansion rules for snippets_mac.m: the parsed keyword rules, what fires them and where they
// stay silent. No tap, clock or desktop state.
#pragma once
#import <Cocoa/Cocoa.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "switchblade_mac_util.h"

#define SNIP_RING_UTF16_CAP    64u
#define SNIP_KW_MAX_UTF16      32u
#define SNIP_MAX_TEMPLATE_UTF8 16384u
#define SNIP_MAX_PAYLOAD_UTF8  (SNIP_MAX_TEMPLATE_UTF8 + SNIP_KW_MAX_UTF16 * 3u + 1u)
#define SNIP_MAX_RULES         512u
#define SNIP_DELAY_MIN_MS      10uLL
#define SNIP_DELAY_MAX_MS      2000uLL

// Matches SnippetTrigger.ix in src/snippets/snippet_expansion.blood.
typedef enum {
    SNIP_TRIGGER_TYPED = 0,
    SNIP_TRIGGER_DELIMITER = 1,
    SNIP_TRIGGER_DELIMITER_REMOVED = 2,
} SnipTrigger;

static inline bool snip_is_word_char(UTF32Char c) {
    if (c < 0x80u) return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
    return CFCharacterSetIsLongCharacterMember(CFCharacterSetGetPredefined(kCFCharacterSetAlphaNumeric), c);
}

static inline bool snip_utf16_ends_word(const unichar *buf, uint32_t len) {
    if (len == 0u) return false;
    UTF32Char c = buf[len - 1u];
    if (len >= 2u && CFStringIsSurrogateLowCharacter((UniChar)c) &&
        CFStringIsSurrogateHighCharacter(buf[len - 2u])) {
        c = CFStringGetLongCharacterForSurrogatePair(buf[len - 2u], (UniChar)c);
    }
    return snip_is_word_char(c);
}

@interface SwitchbladeSnippetRule : NSObject
// "<keyword>\n<template>", what snippets_take hands to Blood.
@property (nonatomic, copy) NSData *payloadUtf8;
@property (nonatomic, assign) NSUInteger kwLen;
@property (nonatomic, assign) bool requiresWordBoundary;
- (const unichar *)kwChars;
@end

@implementation SwitchbladeSnippetRule {
    unichar _kwBuf[SNIP_KW_MAX_UTF16];
}

- (instancetype)initWithKeyword:(NSString *)kw template:(NSString *)tpl {
    self = [super init];
    if (self) {
        _payloadUtf8 = [[NSString stringWithFormat:@"%@\n%@", kw, tpl] dataUsingEncoding:NSUTF8StringEncoding];
        _kwLen = kw.length;
        [kw getCharacters:_kwBuf range:NSMakeRange(0, _kwLen)];
        UTF32Char c0 = _kwBuf[0];
        if (_kwLen >= 2u && CFStringIsSurrogateHighCharacter(_kwBuf[0]) &&
            CFStringIsSurrogateLowCharacter(_kwBuf[1])) {
            c0 = CFStringGetLongCharacterForSurrogatePair(_kwBuf[0], _kwBuf[1]);
        }
        _requiresWordBoundary = snip_is_word_char(c0);
    }
    return self;
}

- (const unichar *)kwChars {
    return _kwBuf;
}
@end

static NSString *snip_unescape_tsv(NSString *raw) {
    if (!raw || raw.length == 0) return @"";
    if ([raw rangeOfString:@"\\"].location == NSNotFound) return raw;
    NSUInteger n = raw.length;
    unichar *in = (unichar *)malloc(n * sizeof(unichar));
    unichar *out = (unichar *)malloc(n * sizeof(unichar));
    if (!in || !out) {
        free(in);
        free(out);
        return raw;
    }
    [raw getCharacters:in range:NSMakeRange(0, n)];
    NSUInteger o = 0;
    for (NSUInteger i = 0; i < n; i++) {
        if (in[i] == '\\' && i + 1u < n) {
            unichar nx = in[++i];
            if (nx == 't') out[o++] = '\t';
            else if (nx == 'n') out[o++] = '\n';
            else if (nx == 'r') out[o++] = '\r';
            else if (nx == '\\') out[o++] = '\\';
            else {
                out[o++] = '\\';
                out[o++] = nx;
            }
        } else {
            out[o++] = in[i];
        }
    }
    NSString *res = [[NSString alloc] initWithCharacters:out length:o];
    free(in);
    free(out);
    return res ?: @"";
}

static NSArray<SwitchbladeSnippetRule *> *snip_parse_tsv(const uint8_t *tsv, uint64_t tsv_len) {
    if (!tsv || tsv_len == 0) return @[];
    NSString *raw = g2_ns_from_utf8(tsv, tsv_len);
    if (!raw || raw.length == 0) return @[];

    NSMutableArray<SwitchbladeSnippetRule *> *rules = [NSMutableArray array];
    NSCharacterSet *ws = [NSCharacterSet whitespaceAndNewlineCharacterSet];
    for (NSString *rawLine in [raw componentsSeparatedByString:@"\n"]) {
        if (rules.count >= SNIP_MAX_RULES) break;
        NSString *line = [rawLine hasSuffix:@"\r"]
            ? [rawLine substringToIndex:(rawLine.length - 1u)]
            : rawLine;
        NSString *trimmed = [line stringByTrimmingCharactersInSet:ws];
        if (trimmed.length == 0 || [trimmed hasPrefix:@"#"]) continue;
        if ([trimmed isEqualToString:@"SWITCHBLADE_SNIPPETS_V1"] ||
            [trimmed isEqualToString:@"KNIFE_SNIPPETS_V1"]) {
            continue;
        }
        NSArray<NSString *> *cols = [line componentsSeparatedByString:@"\t"];
        if (cols.count < 2) continue;

        NSString *kw = [snip_unescape_tsv(cols[0]) stringByTrimmingCharactersInSet:ws];
        if (kw.length < 2u || kw.length > SNIP_KW_MAX_UTF16) continue;

        NSString *tpl = nil;
        if (cols.count == 2 || cols.count == 3) {
            tpl = snip_unescape_tsv(cols[1]);
        } else {
            NSMutableString *joined = [NSMutableString stringWithString:snip_unescape_tsv(cols[3])];
            for (NSUInteger k = 4; k < cols.count; k++) {
                [joined appendString:@"\t"];
                [joined appendString:snip_unescape_tsv(cols[k])];
            }
            tpl = joined;
        }
        if (!tpl || tpl.length == 0) continue;
        if ([tpl lengthOfBytesUsingEncoding:NSUTF8StringEncoding] > SNIP_MAX_TEMPLATE_UTF8) continue;
        SwitchbladeSnippetRule *rule = [[SwitchbladeSnippetRule alloc] initWithKeyword:kw template:tpl];
        if (rule.payloadUtf8) [rules addObject:rule];
    }

    [rules sortUsingComparator:^NSComparisonResult(SwitchbladeSnippetRule *a, SwitchbladeSnippetRule *b) {
        if (a.kwLen != b.kwLen) return (b.kwLen > a.kwLen) ? NSOrderedDescending : NSOrderedAscending;
        return NSOrderedSame;
    }];
    return rules;
}

// A space or a punctuation mark. Return and Tab never get here: the target app acts on them first.
static inline bool snip_is_delimiter(unichar c) {
    return c == ' ' || c == 0x00A0u ||
           [[NSCharacterSet punctuationCharacterSet] characterIsMember:c] ||
           [[NSCharacterSet symbolCharacterSet] characterIsMember:c];
}

// The longest rule whose keyword ends `buf`; `boundary_before` says whether a word starts at buf[0].
static SwitchbladeSnippetRule *snip_match_rule(NSArray<SwitchbladeSnippetRule *> *rules, const unichar *buf,
                                               uint32_t len, bool boundary_before) {
    for (SwitchbladeSnippetRule *rule in rules) {
        uint32_t klen = (uint32_t)rule.kwLen;
        if (klen < 2u || klen > len) continue;
        uint32_t start = len - klen;
        if (memcmp(buf + start, [rule kwChars], (size_t)klen * sizeof(unichar)) != 0) continue;
        if (rule.requiresWordBoundary) {
            bool at_boundary = (start == 0u) ? boundary_before : !snip_utf16_ends_word(buf, start);
            if (!at_boundary) continue;
        }
        return rule;
    }
    return nil;
}

// The delimiter-removed trigger takes away a space only: punctuation belongs to the sentence.
static inline bool snip_removes_delimiter(SnipTrigger trigger, unichar delimiter) {
    return trigger == SNIP_TRIGGER_DELIMITER_REMOVED && (delimiter == ' ' || delimiter == 0x00A0u);
}

static NSSet<NSString *> *snip_parse_apps(const uint8_t *apps, uint64_t apps_len) {
    NSString *raw = g2_ns_from_utf8(apps, apps_len);
    if (!raw) return [NSSet set];
    return [NSSet setWithArray:[raw componentsSeparatedByString:@"\n"]];
}

static inline bool snip_app_is_excluded(NSSet<NSString *> *apps, NSString *bundle, NSString *name) {
    if (apps.count == 0u) return false;
    return (bundle && [apps containsObject:bundle.lowercaseString]) ||
           (name && [apps containsObject:name.lowercaseString]);
}
