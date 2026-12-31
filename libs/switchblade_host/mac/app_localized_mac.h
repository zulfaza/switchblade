// Alternate and localized app name collection for the macOS app catalog scanner.
// Reads Info.plist plus Contents/Resources/InfoPlist.loctable (or <loc>.lproj/InfoPlist.strings)
// for the user's preferred languages without LaunchServices IPC.
#pragma once
#import <Foundation/Foundation.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "switchblade_mac_util.h"

// Resolve Info.plist and the resources directory for a canonical macOS app package
// (Contents/Info.plist, Contents/Resources) or a wrapped iOS/iPadOS app from the App Store
// (WrappedBundle -> Wrapper/<Name>.app). Fails closed to the standard macOS paths on any
// symlink escape, traversal, or non-regular Info.plist.
static inline NSString *sb_app_info_paths(NSString *canon, NSString **out_res_dir) {
    NSString *mac_res = [canon stringByAppendingPathComponent:@"Contents/Resources"];
    NSString *mac_info = [canon stringByAppendingPathComponent:@"Contents/Info.plist"];
    if (out_res_dir) *out_res_dir = mac_res;
    if (!canon.length) return mac_info;

    struct stat st;
    NSString *contents = [canon stringByAppendingPathComponent:@"Contents"];
    if (lstat(contents.fileSystemRepresentation, &st) == 0 || errno != ENOENT) return mac_info;

    NSString *wrapper = [canon stringByAppendingPathComponent:@"Wrapper"];
    if (lstat(wrapper.fileSystemRepresentation, &st) != 0 || !S_ISDIR(st.st_mode)) return mac_info;

    NSString *link = [canon stringByAppendingPathComponent:@"WrappedBundle"];
    if (lstat(link.fileSystemRepresentation, &st) != 0 || !S_ISLNK(st.st_mode)) return mac_info;
    NSFileManager *fm = [NSFileManager defaultManager];
    NSString *dest = [fm destinationOfSymbolicLinkAtPath:link error:nil];
    if (!dest.length || [dest hasPrefix:@"/"] || [dest.pathComponents containsObject:@".."]) return mac_info;

    char wrap_real[PATH_MAX];
    char resolved[PATH_MAX];
    if (!realpath(wrapper.fileSystemRepresentation, wrap_real) ||
        !realpath(link.fileSystemRepresentation, resolved)) return mac_info;
    NSString *wrap_dir = [fm stringWithFileSystemRepresentation:wrap_real length:strlen(wrap_real)];
    NSString *target = [fm stringWithFileSystemRepresentation:resolved length:strlen(resolved)];
    NSString *wrap_prefix = [wrap_dir.decomposedStringWithCanonicalMapping stringByAppendingString:@"/"];
    NSString *target_norm = target.decomposedStringWithCanonicalMapping;
    if (!target_norm.length || ![target_norm hasPrefix:wrap_prefix]) return mac_info;
    NSString *rel = [target_norm substringFromIndex:wrap_prefix.length];
    if (!rel.length || [rel hasPrefix:@"."] || [rel containsString:@"/"]) return mac_info;
    if (![target.lowercaseString hasSuffix:@".app"] ||
        lstat(target.fileSystemRepresentation, &st) != 0 || !S_ISDIR(st.st_mode)) return mac_info;

    NSString *info = [target stringByAppendingPathComponent:@"Info.plist"];
    if (lstat(info.fileSystemRepresentation, &st) != 0 || !S_ISREG(st.st_mode)) return mac_info;
    if (out_res_dir) *out_res_dir = target;
    return info;
}

static inline uint64_t sb_app_lang_fingerprint(NSArray<NSString *> *preferred_langs) {
    NSString *joined = [preferred_langs componentsJoinedByString:@","] ?: @"";
    NSData *utf8 = [joined dataUsingEncoding:NSUTF8StringEncoding];
    return g2_fnv1a64_nonzero(utf8.bytes ?: "", (size_t)utf8.length);
}

static inline NSString *sb_app_lang_code(NSString *ident) {
    if (!ident || ident.length == 0) return @"";
    NSString *canon = [NSLocale canonicalLanguageIdentifierFromString:ident] ?: ident;
    NSString *code = [NSLocale componentsFromLocaleIdentifier:canon][NSLocaleLanguageCode];
    return (code.length > 0 ? code : canon).lowercaseString;
}

static inline NSArray<NSString *> *sb_app_pick_localizations(NSArray<NSString *> *avail,
                                                             NSArray<NSString *> *preferred_langs) {
    if (avail.count == 0 || preferred_langs.count == 0) return @[];
    NSMutableSet<NSString *> *wanted = [NSMutableSet setWithCapacity:preferred_langs.count];
    for (NSString *p in preferred_langs) {
        NSString *code = sb_app_lang_code(p);
        if (code.length > 0) [wanted addObject:code];
    }
    // NSBundle returns avail[0] when nothing matches; keep only languages the user asked for.
    NSArray<NSString *> *picked = [NSBundle preferredLocalizationsFromArray:avail
                                                             forPreferences:preferred_langs];
    NSMutableArray<NSString *> *matched = [NSMutableArray arrayWithCapacity:picked.count];
    for (NSString *loc in picked) {
        if ([wanted containsObject:sb_app_lang_code(loc)]) [matched addObject:loc];
    }
    return matched;
}

static inline void sb_app_add_alt(NSMutableArray<NSString *> *alts, id raw, NSString *stem, bool skip_stem) {
    if (![raw isKindOfClass:[NSString class]]) return;
    // Apple inserts soft hyphens (U+00AD) in long localized names such as Systemeinstellungen.
    NSString *cleaned = [(NSString *)raw stringByReplacingOccurrencesOfString:@"\u00AD" withString:@""];
    cleaned = [cleaned stringByReplacingOccurrencesOfString:@"|" withString:@" "];
    NSString *sv = g2_tsv_field_ns(cleaned, 100);
    if (sv.length == 0) return;
    if (skip_stem && stem.length > 0 && [sv caseInsensitiveCompare:stem] == NSOrderedSame) return;
    if (![alts containsObject:sv]) [alts addObject:sv];
}

static inline void sb_app_add_name_keys(NSMutableArray<NSString *> *alts, NSDictionary *dict, NSString *stem) {
    if (![dict isKindOfClass:[NSDictionary class]]) return;
    sb_app_add_alt(alts, dict[@"CFBundleDisplayName"], stem, true);
    sb_app_add_alt(alts, dict[@"CFBundleName"], stem, true);
}

static inline void sb_app_add_localized_names(NSString *app_path,
                                              NSArray<NSString *> *preferred_langs,
                                              NSString *stem,
                                              NSMutableArray<NSString *> *alts) {
    if (preferred_langs.count == 0) return;
    NSString *res = nil;
    (void)sb_app_info_paths(app_path, &res);
    if (!res || g2_path_is_dataless(res.fileSystemRepresentation)) return;
    NSString *lt_path = [res stringByAppendingPathComponent:@"InfoPlist.loctable"];
    if (!g2_path_is_dataless(lt_path.fileSystemRepresentation) && access(lt_path.fileSystemRepresentation, R_OK) == 0) {
        NSDictionary *lt = [NSDictionary dictionaryWithContentsOfFile:lt_path];
        if ([lt isKindOfClass:[NSDictionary class]]) {
            NSMutableArray<NSString *> *avail = [NSMutableArray arrayWithCapacity:lt.count];
            for (id k in lt) {
                if ([k isKindOfClass:[NSString class]] && [lt[k] isKindOfClass:[NSDictionary class]]) {
                    [avail addObject:(NSString *)k];
                }
            }
            NSArray<NSString *> *picked = sb_app_pick_localizations(avail, preferred_langs);
            if (picked.count > 0) {
                for (NSString *loc in picked) sb_app_add_name_keys(alts, lt[loc], stem);
                return;
            }
        }
    }

    DIR *d = opendir(res.fileSystemRepresentation);
    if (!d) return;
    NSMutableArray<NSString *> *lprojs = [NSMutableArray array];
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        NSString *nm = [NSString stringWithUTF8String:de->d_name];
        if (nm.length > 6 && [nm hasSuffix:@".lproj"]) {
            [lprojs addObject:[nm substringToIndex:nm.length - 6]];
        }
    }
    closedir(d);
    for (NSString *loc in sb_app_pick_localizations(lprojs, preferred_langs)) {
        NSString *sp = [res stringByAppendingPathComponent:
            [NSString stringWithFormat:@"%@.lproj/InfoPlist.strings", loc]];
        if (g2_path_is_dataless(sp.fileSystemRepresentation) || access(sp.fileSystemRepresentation, R_OK) != 0) continue;
        sb_app_add_name_keys(alts, [NSDictionary dictionaryWithContentsOfFile:sp], stem);
    }
}

static inline NSString *sb_app_collect_alts(NSString *app_path,
                                            NSDictionary *info,
                                            NSString *stem,
                                            NSArray<NSString *> *preferred_langs) {
    NSMutableArray<NSString *> *alts = [NSMutableArray array];
    sb_app_add_name_keys(alts, info, stem);
    sb_app_add_localized_names(app_path, preferred_langs, stem, alts);
    id alt_val = info[@"CFBundleAlternateNames"];
    if ([alt_val isKindOfClass:[NSArray class]]) {
        for (id x in (NSArray *)alt_val) sb_app_add_alt(alts, x, stem, false);
    } else if ([alt_val isKindOfClass:[NSString class]]) {
        sb_app_add_alt(alts, alt_val, stem, false);
    }
    return [[alts componentsJoinedByString:@"|"] stringByReplacingOccurrencesOfString:@"\t" withString:@" "];
}
