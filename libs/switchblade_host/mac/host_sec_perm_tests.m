// Included by host_sec_tests.m. Pure unit tests for Automation (Apple Events) preflight decision
// policy, browser ordering, and single-prompt-per-pass gating without triggering real TCC dialogs.

typedef struct {
    OSStatus statuses[MEDIA_PERM_TARGET_COUNT];
    size_t   calls;
    bool     saw_ask_user;
} TestMediaAeProbeCtx;

static OSStatus test_media_ae_probe(NSString *target_id, bool ask_user, void *raw) {
    TestMediaAeProbeCtx *ctx = (TestMediaAeProbeCtx *)raw;
    if (ask_user) ctx->saw_ask_user = true;
    size_t i = ctx->calls++;
    if (i >= MEDIA_PERM_TARGET_COUNT || ![target_id isEqualToString:kMediaPermTargets[i]]) {
        return paramErr;
    }
    return ctx->statuses[i];
}

static void test_ae_permission_policy(void) {
    // Already granted runs silently whether or not prompting is allowed.
    SEC_CHECK(g2_ae_decide(noErr, false) == G2AeRun);
    SEC_CHECK(g2_ae_decide(noErr, true) == G2AeRun);

    // Undetermined only asks when the caller explicitly permits prompting.
    SEC_CHECK(g2_ae_decide(errAEEventWouldRequireUserConsent, false) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(errAEEventWouldRequireUserConsent, true) == G2AeAsk);

    // Denied, stopped, and malformed targets are always skipped.
    SEC_CHECK(g2_ae_decide(errAEEventNotPermitted, false) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(errAEEventNotPermitted, true) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(procNotFound, false) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(procNotFound, true) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(paramErr, false) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(paramErr, true) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(errAETimeout, false) == G2AeSkip);
    SEC_CHECK(g2_ae_decide(errAETimeout, true) == G2AeSkip);

    // Empty or non-running targets return procNotFound before consulting TCC.
    SEC_CHECK(g2_ae_permission(nil, false) == procNotFound);
    SEC_CHECK(g2_ae_permission(@"", true) == procNotFound);
    SEC_CHECK(g2_ae_permission(@"com.anomaly.switchblade.nonexistent.test", true) == procNotFound);

    // Browser ordering keeps table order for nil/unknown and promotes a recognized frontmost browser.
    size_t order[G2_BROWSER_COUNT];
    tabs_build_order(nil, order);
    for (size_t i = 0; i < G2_BROWSER_COUNT; i++) SEC_CHECK(order[i] == i);

    tabs_build_order(@"com.example.unknown", order);
    for (size_t i = 0; i < G2_BROWSER_COUNT; i++) SEC_CHECK(order[i] == i);

    const G2BrowserSpec *table = g2_browsers();
    size_t brave = G2_BROWSER_COUNT, chrome = G2_BROWSER_COUNT, safari = G2_BROWSER_COUNT, arc = G2_BROWSER_COUNT;
    for (size_t i = 0; i < G2_BROWSER_COUNT; i++) {
        if (strcmp(table[i].bundle_id, "com.brave.Browser") == 0) brave = i;
        if (strcmp(table[i].bundle_id, "com.google.Chrome") == 0) chrome = i;
        if (strcmp(table[i].bundle_id, "com.apple.Safari") == 0) safari = i;
        if (strcmp(table[i].bundle_id, "company.thebrowser.Browser") == 0) arc = i;
    }
    SEC_CHECK(brave < G2_BROWSER_COUNT && chrome < G2_BROWSER_COUNT &&
              safari < G2_BROWSER_COUNT && arc < G2_BROWSER_COUNT);

    tabs_build_order(@"com.apple.Safari", order);
    SEC_CHECK(order[0] == safari);
    bool seen[G2_BROWSER_COUNT] = { false };
    for (size_t i = 0; i < G2_BROWSER_COUNT; i++) {
        SEC_CHECK(order[i] < G2_BROWSER_COUNT && !seen[order[i]]);
        seen[order[i]] = true;
    }

    // Three undetermined running browsers: only the preferred one is asked in a single pass.
    OSStatus perms[G2_BROWSER_COUNT];
    for (size_t i = 0; i < G2_BROWSER_COUNT; i++) perms[i] = procNotFound;
    perms[brave] = errAEEventWouldRequireUserConsent;
    perms[chrome] = errAEEventWouldRequireUserConsent;
    perms[safari] = errAEEventWouldRequireUserConsent;

    G2AeDecision plan[G2_BROWSER_COUNT];
    tabs_plan_pass(perms, order, plan);
    SEC_CHECK(plan[safari] == G2AeAsk);
    SEC_CHECK(plan[brave] == G2AeSkip);
    SEC_CHECK(plan[chrome] == G2AeSkip);
    SEC_CHECK(plan[arc] == G2AeSkip);

    // Mixed state: granted runs, denied skips, and only the first undetermined browser asks.
    perms[brave] = noErr;
    perms[chrome] = errAEEventNotPermitted;
    perms[safari] = errAEEventWouldRequireUserConsent;
    perms[arc] = errAEEventWouldRequireUserConsent;
    tabs_plan_pass(perms, order, plan);
    SEC_CHECK(plan[brave] == G2AeRun);
    SEC_CHECK(plan[chrome] == G2AeSkip);
    SEC_CHECK(plan[safari] == G2AeAsk);
    SEC_CHECK(plan[arc] == G2AeSkip);

    // All denied or stopped: nothing runs and nothing asks.
    perms[brave] = errAEEventNotPermitted;
    perms[safari] = errAEEventNotPermitted;
    perms[arc] = procNotFound;
    tabs_plan_pass(perms, order, plan);
    for (size_t i = 0; i < G2_BROWSER_COUNT; i++) SEC_CHECK(plan[i] == G2AeSkip);

    // Blur suppression starts inactive, expires after 60 s, and ignores stale flags on a fresh show.
    SEC_CHECK(!gui2_tabs_perm_prompt_active());
    SEC_CHECK(!gui2_media_perm_prompt_active());
    SEC_CHECK(!gui2_media_perm_take_refocus());
    SEC_CHECK(gui2_media_perm_bits() == (uint64_t)MediaPermNoRunningApp);
    SEC_CHECK(gui2_media_manage_access(0uLL) == 0uLL);

    // MediaRemote metadata reads are skipped on macOS 15.4+ (denied with Code=3 without entitlement),
    // while pre-15.4 remains enabled.
    SEC_CHECK(media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 14, 7, 0 }));
    SEC_CHECK(media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 15, 0, 0 }));
    SEC_CHECK(media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 15, 3, 2 }));
    SEC_CHECK(!media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 15, 4, 0 }));
    SEC_CHECK(!media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 15, 5, 0 }));
    SEC_CHECK(!media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 26, 0, 0 }));
    SEC_CHECK(!media_mr_reads_allowed_for_version((NSOperatingSystemVersion){ 27, 3, 1 }));

    // Now Playing Automation permission aggregation and action mapping (#1607).
    OSStatus mp_none[MEDIA_PERM_TARGET_COUNT] = {
        procNotFound, procNotFound, procNotFound, procNotFound, procNotFound,
    };
    SEC_CHECK(media_perm_aggregate(mp_none, MEDIA_PERM_TARGET_COUNT) == MediaPermNoRunningApp);
    OSStatus mp_timeout[MEDIA_PERM_TARGET_COUNT] = {
        errAETimeout, procNotFound, paramErr, procNotFound, procNotFound,
    };
    SEC_CHECK(media_perm_aggregate(mp_timeout, MEDIA_PERM_TARGET_COUNT) == MediaPermNoRunningApp);
    OSStatus mp_granted[MEDIA_PERM_TARGET_COUNT] = {
        noErr, procNotFound, noErr, procNotFound, errAETimeout,
    };
    SEC_CHECK(media_perm_aggregate(mp_granted, MEDIA_PERM_TARGET_COUNT) == MediaPermGranted);
    OSStatus mp_ask_only[MEDIA_PERM_TARGET_COUNT] = {
        errAEEventWouldRequireUserConsent, procNotFound, procNotFound, procNotFound, procNotFound,
    };
    SEC_CHECK(media_perm_aggregate(mp_ask_only, MEDIA_PERM_TARGET_COUNT) == MediaPermAsk);
    OSStatus mp_ask_mixed[MEDIA_PERM_TARGET_COUNT] = {
        noErr, errAEEventNotPermitted, errAEEventWouldRequireUserConsent, procNotFound, procNotFound,
    };
    SEC_CHECK(media_perm_aggregate(mp_ask_mixed, MEDIA_PERM_TARGET_COUNT) == MediaPermAsk);
    OSStatus mp_denied[MEDIA_PERM_TARGET_COUNT] = {
        errAEEventNotPermitted, procNotFound, procNotFound, procNotFound, procNotFound,
    };
    SEC_CHECK(media_perm_aggregate(mp_denied, MEDIA_PERM_TARGET_COUNT) == MediaPermDenied);
    OSStatus mp_granted_and_denied[MEDIA_PERM_TARGET_COUNT] = {
        noErr, procNotFound, errAEEventNotPermitted, procNotFound, procNotFound,
    };
    SEC_CHECK(media_perm_aggregate(mp_granted_and_denied, MEDIA_PERM_TARGET_COUNT) == MediaPermDenied);
    SEC_CHECK(media_perm_action(MediaPermAsk) == MediaPermActPrompt);
    SEC_CHECK(media_perm_action(MediaPermDenied) == MediaPermActOpenPane);
    SEC_CHECK(media_perm_action(MediaPermGranted) == MediaPermActOpenPane);
    SEC_CHECK(media_perm_action(MediaPermNoRunningApp) == MediaPermActNoPlayer);

    // Background Now Playing preflight never sets ask_user = true and covers native players first.
    SEC_CHECK([kMediaPermTargets[0] isEqualToString:@"com.apple.Music"]);
    SEC_CHECK([kMediaPermTargets[1] isEqualToString:@"com.spotify.client"]);
    SEC_CHECK([kMediaPermTargets[2] isEqualToString:@"com.brave.Browser"]);
    SEC_CHECK([kMediaPermTargets[3] isEqualToString:@"com.google.Chrome"]);
    SEC_CHECK([kMediaPermTargets[4] isEqualToString:@"com.apple.Safari"]);
    TestMediaAeProbeCtx probe_ctx = {
        .statuses = { noErr, procNotFound, errAEEventWouldRequireUserConsent, procNotFound, procNotFound },
        .calls = 0,
        .saw_ask_user = false,
    };
    OSStatus mp_out[MEDIA_PERM_TARGET_COUNT];
    SEC_CHECK(media_perm_collect_with(mp_out, test_media_ae_probe, &probe_ctx) == MediaPermAsk);
    SEC_CHECK(probe_ctx.calls == MEDIA_PERM_TARGET_COUNT && !probe_ctx.saw_ask_user);
    SEC_CHECK(mp_out[0] == noErr && mp_out[2] == errAEEventWouldRequireUserConsent);
    SEC_CHECK(g2_ae_decide(mp_out[2], false) == G2AeSkip);
    DesktopPermGuard pg = { 0u, 0u, 0uLL };
    SEC_CHECK(!desktop_perm_prompt_suppresses(&pg, 0u, 100uLL));
    SEC_CHECK(desktop_perm_prompt_suppresses(&pg, 1u << 2, 100uLL));
    SEC_CHECK(desktop_perm_prompt_suppresses(&pg, 1u << 2, 100uLL + DESKTOP_PERM_SUPPRESS_MAX_NS - 1uLL));
    SEC_CHECK(!desktop_perm_prompt_suppresses(&pg, 1u << 2, 100uLL + DESKTOP_PERM_SUPPRESS_MAX_NS));
    SEC_CHECK(!desktop_perm_prompt_suppresses(&pg, 1u << 2, 100uLL + 2uLL * DESKTOP_PERM_SUPPRESS_MAX_NS));
    // A distinct newly raised prompt still gets its own window while the old one stays ignored.
    SEC_CHECK(desktop_perm_prompt_suppresses(&pg, (1u << 2) | (1u << 4), 200uLL + 2uLL * DESKTOP_PERM_SUPPRESS_MAX_NS));
    // Fresh show ignores prompts left stuck from an earlier summon; clearing re-arms them.
    desktop_perm_prompt_reset_on_show(&pg, (1u << 2) | (1u << 4));
    SEC_CHECK(!desktop_perm_prompt_suppresses(&pg, (1u << 2) | (1u << 4), 300uLL + 2uLL * DESKTOP_PERM_SUPPRESS_MAX_NS));
    SEC_CHECK(!desktop_perm_prompt_suppresses(&pg, 0u, 400uLL + 2uLL * DESKTOP_PERM_SUPPRESS_MAX_NS));
    SEC_CHECK(desktop_perm_prompt_suppresses(&pg, 1u << 2, 500uLL + 2uLL * DESKTOP_PERM_SUPPRESS_MAX_NS));

    // Media fallbacks address targets by bundle id to match the preflight check.
    SEC_CHECK([media_music_source(@"com.spotify.client") containsString:@"tell application id \"com.spotify.client\""]);
    // Compile-check the AppleScript against installed players without executing it. Music ships
    // with macOS; guard Spotify so missing-app dictionary lookup cannot prompt in headless runs.
    NSWorkspace *ws = [NSWorkspace sharedWorkspace];
    SEC_CHECK([ws URLForApplicationWithBundleIdentifier:@"com.apple.Music"] != nil);
    for (NSString *app_id in @[@"com.apple.Music", @"com.spotify.client"]) {
        if (![ws URLForApplicationWithBundleIdentifier:app_id]) continue;
        NSAppleScript *script = [[NSAppleScript alloc] initWithSource:media_music_source(app_id)];
        NSDictionary *err = nil;
        SEC_CHECK(script != nil && [script compileAndReturnError:&err] && err == nil);
    }
    for (NSString *bundle in @[@"com.brave.Browser", @"com.google.Chrome", @"com.apple.Safari"]) {
        bool is_safari = [bundle isEqualToString:@"com.apple.Safari"];
        NSAppleEventDescriptor *event = media_tab_event(bundle, false);
        NSAppleEventDescriptor *target = [event attributeDescriptorForKeyword:keyAddressAttr];
        SEC_CHECK(target.descriptorType == typeApplicationBundleID);
        SEC_CHECK([target.data isEqualToData:[bundle dataUsingEncoding:NSUTF8StringEncoding]]);
        NSAppleEventDescriptor *url = [event paramDescriptorForKeyword:keyDirectObject];
        SEC_CHECK([url descriptorForKeyword:keyAEKeyData].typeCodeValue == (is_safari ? 'pURL' : 'URL '));
        NSAppleEventDescriptor *tab = [url descriptorForKeyword:keyAEContainer];
        SEC_CHECK([tab descriptorForKeyword:keyAEKeyData].typeCodeValue == (is_safari ? 'cTab' : 'acTa'));
        NSAppleEventDescriptor *name = [media_tab_event(bundle, true) paramDescriptorForKeyword:keyDirectObject];
        SEC_CHECK([name descriptorForKeyword:keyAEKeyData].typeCodeValue == pName);
    }

    // Native Now Playing fallback prefers playing > paused > stopped (#830).
    SEC_CHECK(media_status_rank("playing") > media_status_rank("paused"));
    SEC_CHECK(media_status_rank("paused") > media_status_rank("stopped"));
    struct {
        const char *spotify;
        const char *music;
        const char *want_app;
        const char *want_status;
        bool want_early_stop;
    } cases[] = {
        { "playing", "paused",  "Spotify", "playing", true },
        { "paused",  NULL,      "Spotify", "paused",  false },
        { NULL,      "playing", "Music",   "playing", false },
        { "paused",  "playing", "Music",   "playing", false },
        { "paused",  "paused",  "Spotify", "paused",  false },
        { "stopped", "paused",  "Music",   "paused",  false },
        { NULL,      NULL,      NULL,      NULL,      false },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        MediaSnap snap;
        media_snap_reset(&snap);
        int best_rank = -1;
        bool early = false;
        const char *states[2] = { cases[i].spotify, cases[i].music };
        NSString *names[2] = { @"Spotify", @"Music" };
        NSString *bundles[2] = { @"com.spotify.client", @"com.apple.Music" };
        for (int p = 0; p < 2; p++) {
            ScriptMedia sm;
            memset(&sm, 0, sizeof(sm));
            if (states[p]) {
                snprintf(sm.status, sizeof(sm.status), "%s", states[p]);
                snprintf(sm.title, sizeof(sm.title), "%s song", p == 0 ? "Spotify" : "Music");
                snprintf(sm.artist, sizeof(sm.artist), "%s artist", p == 0 ? "Spotify" : "Music");
                snprintf(sm.album, sizeof(sm.album), "%s album", p == 0 ? "Spotify" : "Music");
                sm.pos_ms = p == 0 ? 1000 : 2000;
                sm.dur_ms = p == 0 ? 10000 : 20000;
                sm.ok = true;
            }
            if (media_consider_native(&snap, &best_rank, names[p], bundles[p], &sm)) {
                if (p == 0) early = true;
                break;
            }
        }
        SEC_CHECK(early == cases[i].want_early_stop);
        if (!cases[i].want_app) {
            SEC_CHECK(best_rank < 0);
        } else {
            SEC_CHECK(best_rank >= 0);
            SEC_CHECK(strcmp(snap.app, cases[i].want_app) == 0);
            SEC_CHECK(strcmp(snap.status, cases[i].want_status) == 0);
            bool is_music = strcmp(cases[i].want_app, "Music") == 0;
            SEC_CHECK(strcmp(snap.bundle, is_music ? "com.apple.Music" : "com.spotify.client") == 0);
            SEC_CHECK(strcmp(snap.title, is_music ? "Music song" : "Spotify song") == 0);
            SEC_CHECK(strcmp(snap.artist, is_music ? "Music artist" : "Spotify artist") == 0);
            SEC_CHECK(strcmp(snap.album, is_music ? "Music album" : "Spotify album") == 0);
            SEC_CHECK(snap.pos_ms == (is_music ? 2000 : 1000));
            SEC_CHECK(snap.dur_ms == (is_music ? 20000 : 10000));
        }
    }

    // Password-manager app ID guard covers all Deadbolt IDs and major managers without false positives.
    NSArray<NSString *> *blocked_ids = @[
        @"anomaly.deadbolt",
        @"anomaly.deadbolt.helper",
        @"ly.anoma.deadbolt",
        @"ly.anoma.deadbolt.helper",
        @"com.anomaly.deadbolt",
        @"com.kitlangton.deadbolt",
        @"com.1password",
        @"com.1password.1password",
        @"com.agilebits.onepassword7",
        @"com.bitwarden.desktop",
        @"com.apple.Passwords",
        @"com.apple.passwords",
        @"com.apple.keychainaccess",
        @"org.keepassxc.keepassxc",
        @"me.proton.pass.electron",
        @"in.sinew.Enpass-Desktop.App",
        @"com.dashlane.Dashlane",
        @"com.lastpass.lastpassmacdesktop",
        @"com.keepersecurity.passwordmanager",
        @"com.nordpass.macos.NordPass",
        @"com.nordsec.nordpass",
        @"com.SiberSystems.RoboForm",
        @"pw.buttercup.desktop",
    ];
    for (NSString *app_id in blocked_ids) {
        SEC_CHECK(g2_is_password_manager_app_id(app_id));
    }
    SEC_CHECK(!g2_is_password_manager_app_id(nil));
    for (NSString *app_id in @[
        @"",
        @"com.apple.Safari",
        @"com.anomaly.switchblade",
        @"com.1passwordfake",
        @"com.bitwardenfake",
        @"com.example.compass",
        @"com.example.passport",
    ]) {
        SEC_CHECK(!g2_is_password_manager_app_id(app_id));
    }
}

// Browser tab Apple Event worker concurrency cap (TABS_MAX_INFLIGHT == 4).
static void test_tabs_inflight_cap(void) {
    for (uint32_t i = 0; i < TABS_MAX_INFLIGHT; i++) {
        SEC_CHECK(tabs_try_acquire_inflight() == true);
    }
    SEC_CHECK(tabs_try_acquire_inflight() == false);
    for (uint32_t i = 0; i < TABS_MAX_INFLIGHT; i++) {
        atomic_fetch_sub(&g_tabs_total_inflight, 1u);
    }
    SEC_CHECK(atomic_load(&g_tabs_total_inflight) == 0u);
}

static void test_app_folders(void) {
    const char *root = "/Users/alex/Work";
    const char *scanned[] = {
        "/Users/alex/Work", "/Users/alex/Work/", "/Users/alex/Work/Tools/", "/users/alex/work/Tools",
        "/Users/alex/Work/Orbit.app/Contents/MacOS/", "/Users/alex/Work/Tools/Orbit.app/Contents/",
    };
    const char *below[] = { "/Users/alex/Work/repo/src/", "/Users/alex/Work/repo/build/Orbit.app/", "/Users/alex/Work/.git/" };
    const char *outside[] = { "/Users/alex/Workshop/", "/Users/alex/", "/" };
    for (size_t i = 0; i < 6; i++) SEC_CHECK(gui2_sys_apps_path(root, scanned[i]) == Gui2AppsPathScanned);
    for (size_t i = 0; i < 3; i++) SEC_CHECK(gui2_sys_apps_path(root, below[i]) == Gui2AppsPathBelowScan);
    for (size_t i = 0; i < 3; i++) SEC_CHECK(gui2_sys_apps_path(root, outside[i]) == Gui2AppsPathOutside);
    SEC_CHECK(gui2_sys_apps_path("/", root) != Gui2AppsPathOutside);

    uint64_t gen = gui2_sys_app_folders_gen();
    const char list[] = "/Users/alex/Work\0relative\0/Volumes/Apps";
    SEC_CHECK(switchblade_mac_set_app_folders((const uint8_t *)list, sizeof(list) - 1u) == 1uLL);
    SEC_CHECK(gui2_sys_app_folders().count == 2 && gui2_sys_app_folders_gen() != gen);
    SEC_CHECK(switchblade_mac_set_app_folders(NULL, 0) == 1uLL && gui2_sys_app_folders().count == 0);

    NSString *a = @"/Applications/Orbit.app", *b = @"/Volumes/Apps/Orbit.app";
    NSString *moved = @"/private/var/folders/xx/AppTranslocation/11/d/Orbit.app";
    NSSet *listed = [NSSet setWithObjects:a, b, nil];
    SEC_CHECK(app_needs_new_instance(a, @[b], listed));
    SEC_CHECK(!app_needs_new_instance(a, @[], listed) && !app_needs_new_instance(a, @[a, b], listed));
    SEC_CHECK(!app_needs_new_instance(a, @[moved], listed) && !app_needs_new_instance(a, @[b, moved], listed));
    SEC_CHECK(!app_needs_new_instance(a, @[b], [NSSet setWithObject:a]));
}

// #2155: cached scans keep renamed app titles longer than 120 UTF-8 bytes and upgrade truncated v4 rows.
static void test_catalog_long_renamed_title(NSString *tmp_root) {
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *root = [tmp_root stringByAppendingPathComponent:@"LongTitles"];
    NSString *emptyCore = [root stringByAppendingPathComponent:@"CoreServices"];
    NSString *apps = [root stringByAppendingPathComponent:@"Applications"];
    NSString *cache = [root stringByAppendingPathComponent:@"catalog.tsv"];
    const char *cacheC = cache.fileSystemRepresentation;
    SEC_CHECK([fm createDirectoryAtPath:emptyCore withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:apps withIntermediateDirectories:YES attributes:nil error:nil]);
    NSString *stem120 = [[@"" stringByPaddingToLength:38 withString:@"日" startingAtIndex:0] stringByAppendingString:@"Suffix"];
    NSString *stem132 = [[@"" stringByPaddingToLength:42 withString:@"日" startingAtIndex:0] stringByAppendingString:@"Suffix"];
    SEC_CHECK([stem120 lengthOfBytesUsingEncoding:NSUTF8StringEncoding] == 120u &&
              [stem132 lengthOfBytesUsingEncoding:NSUTF8StringEncoding] == 132u);
    NSString *app120 = [apps stringByAppendingPathComponent:[stem120 stringByAppendingString:@".app"]];
    NSString *app132 = [apps stringByAppendingPathComponent:[stem132 stringByAppendingString:@".app"]];
    for (NSArray<NSString *> *spec in @[@[app120, @"com.example.long120"], @[app132, @"com.example.long132"]]) {
        NSString *contents = [spec[0] stringByAppendingPathComponent:@"Contents"];
        SEC_CHECK([fm createDirectoryAtPath:contents withIntermediateDirectories:YES attributes:nil error:nil]);
        NSDictionary *pl = @{@"CFBundleIdentifier": spec[1], @"CFBundleName": @"Helper"};
        SEC_CHECK([pl writeToFile:[contents stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    }

    NSString *(^scan)(uint64_t, uint32_t *) = ^(uint64_t force, uint32_t *changed) {
        uint8_t buf[16384];
        *changed = 0;
        uint64_t n = scan_app_roots_for_langs(emptyCore, @[@[apps, @3]], nil, NO, YES, @[@"en"],
                                              (const uint8_t *)cacheC, strlen(cacheC), force,
                                              buf, sizeof(buf), test_catalog_count_changed, changed);
        return [[NSString alloc] initWithBytes:buf length:n encoding:NSUTF8StringEncoding];
    };
    const uint64_t forces[4] = {0, 0, 1, 0};
    for (int pass = 0; pass < 4; pass++) {
        uint32_t changed = 0;
        NSString *tsv = scan(forces[pass], &changed);
        SEC_CHECK(changed == (pass == 0 ? 2u : 0u));
        SEC_CHECK([test_catalog_find_row(tsv, app120)[4] isEqualToString:stem120]);
        SEC_CHECK([test_catalog_find_row(tsv, app132)[4] isEqualToString:stem132]);
    }
    // A stale v4 cache holding a 120-byte truncated title upgrades to v5 and restores the full stem.
    NSString *stale = [[NSString stringWithContentsOfFile:cache encoding:NSUTF8StringEncoding error:nil]
        stringByReplacingOccurrencesOfString:@"# switchblade-catalog v5\n" withString:@"# switchblade-catalog v4\n"];
    stale = [stale stringByReplacingOccurrencesOfString:[NSString stringWithFormat:@"\t%@\t", stem132]
        withString:[NSString stringWithFormat:@"\t%@\t", g2_tsv_field_ns(stem132, 120)]];
    SEC_CHECK([stale writeToFile:cache atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    for (int pass = 0; pass < 2; pass++) {
        uint32_t changed = 0;
        NSString *tsv = scan(0, &changed);
        SEC_CHECK(changed == (pass == 0 ? 2u : 0u));
        SEC_CHECK([test_catalog_find_row(tsv, app132)[4] isEqualToString:stem132]);
    }
}
