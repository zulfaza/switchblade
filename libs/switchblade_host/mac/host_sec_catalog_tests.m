static void test_catalog_count_changed(void *ctx, const uint8_t *path, uint32_t len) {
    (void)path;
    (void)len;
    (*(uint32_t *)ctx)++;
}

// Exercise the production scanner without enumerating installed or running applications.
static void test_app_folders(void);

static void test_finder_catalog(NSString *tmp_root) {
    test_app_folders();
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *core = [tmp_root stringByAppendingPathComponent:@"CoreServices"];
    NSString *apps = [tmp_root stringByAppendingPathComponent:@"Applications"];
    NSString *finder = [core stringByAppendingPathComponent:@"Finder.app"];
    NSString *contents = [finder stringByAppendingPathComponent:@"Contents"];
    NSString *resources = [contents stringByAppendingPathComponent:@"Resources"];
    NSString *cache = [tmp_root stringByAppendingPathComponent:@"catalog.tsv"];
    const char *path = cache.fileSystemRepresentation;
    uint8_t buf[8192];

    SEC_CHECK([fm createDirectoryAtPath:[core stringByAppendingPathComponent:@"Dock.app"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK(scan_app_roots(core, @[], nil, NO, YES, NULL, 0, 0, buf, sizeof(buf), NULL, NULL) == 0);
    SEC_CHECK([fm createDirectoryAtPath:resources withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *info = @{@"CFBundleIdentifier": @"com.apple.finder", @"CFBundleIconFile": @"Finder.icns"};
    SEC_CHECK([info writeToFile:[contents stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    SEC_CHECK([fm createFileAtPath:[resources stringByAppendingPathComponent:@"Finder.icns"] contents:nil attributes:nil]);
    SEC_CHECK([fm createDirectoryAtPath:apps withIntermediateDirectories:YES attributes:nil error:nil]);

    // Cold start with no Applications roots, then a cached refresh and a manual reload with a link.
    char canonical[PATH_MAX];
    SEC_CHECK(realpath(finder.fileSystemRepresentation, canonical) != NULL);
    NSString *prefix = [NSString stringWithFormat:@"%@\t%s\t%@\tcom.apple.finder\tFinder\t\t\t1\t1\t0\t",
                        finder, canonical, core];
    for (int pass = 0; pass < 3; pass++) {
        if (pass == 1) {
            SEC_CHECK([fm fileExistsAtPath:cache]);
            SEC_CHECK([fm createSymbolicLinkAtPath:[apps stringByAppendingPathComponent:@"Alias.app"]
                               withDestinationPath:finder error:nil]);
        }
        NSArray *roots = pass == 0 ? @[] : @[@[apps, @3]];
        uint64_t n = scan_app_roots(core, roots, nil, NO, YES, (const uint8_t *)path, strlen(path), pass == 2,
                                    buf, sizeof(buf), NULL, NULL);
        NSString *rows = [[NSString alloc] initWithBytes:buf length:n encoding:NSUTF8StringEncoding];
        SEC_CHECK([rows hasPrefix:prefix]);
        SEC_CHECK([rows componentsSeparatedByString:@"\n"].count == 2 && [rows hasSuffix:@"\n"]);
    }

    // Running foreground .app outside standard roots is included at priority 0, while
    // non-.app, /System/Library/, and /.Trash/ paths are ignored, and it drops once quit.
    NSString *proj = [tmp_root stringByAppendingPathComponent:@"project"];
    NSString *tool = [proj stringByAppendingPathComponent:@"Demo Tool.app"];
    NSString *toolContents = [tool stringByAppendingPathComponent:@"Contents"];
    SEC_CHECK([fm createDirectoryAtPath:toolContents withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *toolInfo = @{@"CFBundleIdentifier": @"com.example.demo-tool", @"CFBundleName": @"Demo Tool"};
    SEC_CHECK([toolInfo writeToFile:[toolContents stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    char toolCanon[PATH_MAX];
    SEC_CHECK(realpath(tool.fileSystemRepresentation, toolCanon) != NULL);
    NSString *toolCanonStr = [NSString stringWithUTF8String:toolCanon];
    NSSet<NSString *> *extras = [NSSet setWithArray:@[
        toolCanonStr,
        [NSString stringWithUTF8String:canonical],
        @"/System/Library/CoreServices/Dock.app",
        [tmp_root stringByAppendingPathComponent:@".Trash/Gone.app"],
        [proj stringByAppendingPathComponent:@"not-an-app"],
    ]];
    uint64_t en = scan_app_roots(core, @[@[apps, @3]], extras, NO, YES, (const uint8_t *)path, strlen(path), 0,
                                 buf, sizeof(buf), NULL, NULL);
    NSString *erows = [[NSString alloc] initWithBytes:buf length:en encoding:NSUTF8StringEncoding];
    SEC_CHECK([erows componentsSeparatedByString:@"\n"].count == 3 && [erows hasSuffix:@"\n"]);
    SEC_CHECK([erows containsString:@"\tcom.example.demo-tool\tDemo Tool\t\t\t0\t0\t0\t"]);
    // Once it quits (no longer in extras), the next scan omits it.
    uint64_t qn = scan_app_roots(core, @[@[apps, @3]], nil, NO, YES, (const uint8_t *)path, strlen(path), 0,
                                 buf, sizeof(buf), NULL, NULL);
    NSString *qrows = [[NSString alloc] initWithBytes:buf length:qn encoding:NSUTF8StringEncoding];
    SEC_CHECK([qrows componentsSeparatedByString:@"\n"].count == 2);
    SEC_CHECK(![qrows containsString:@"com.example.demo-tool"]);

    // Finder's Go destinations in Finder.app/Contents/Applications are discovered (including
    // against an existing warm cache) without recursing into subdirectories or other apps.
    NSString *finderApps = [contents stringByAppendingPathComponent:@"Applications"];
    NSString *airdrop = [finderApps stringByAppendingPathComponent:@"AirDrop.app"];
    NSString *airdropRes = [airdrop stringByAppendingPathComponent:@"Contents/Resources"];
    SEC_CHECK([fm createDirectoryAtPath:airdropRes withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *airdropInfo = @{
        @"CFBundleIdentifier": @"com.apple.finder.Open-AirDrop",
        @"CFBundleDisplayName": @"AirDrop",
        @"CFBundleName": @"AirDrop",
        @"CFBundleIconFile": @"OpenAirDropAppIcon",
        @"LSUIElement": @YES,
    };
    SEC_CHECK([airdropInfo writeToFile:[airdrop stringByAppendingPathComponent:@"Contents/Info.plist"] atomically:YES]);
    SEC_CHECK([fm createFileAtPath:[airdropRes stringByAppendingPathComponent:@"OpenAirDropAppIcon.icns"]
                          contents:nil attributes:nil]);

    NSString *icloud = [finderApps stringByAppendingPathComponent:@"iCloud Drive.app"];
    NSString *icloudRes = [icloud stringByAppendingPathComponent:@"Contents/Resources"];
    SEC_CHECK([fm createDirectoryAtPath:icloudRes withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *icloudInfo = @{
        @"CFBundleIdentifier": @"com.apple.finder.Open-iCloudDrive",
        @"CFBundleDisplayName": @"iCloud Drive",
        @"CFBundleName": @"iCloud Drive",
        @"CFBundleIconName": @"OpenICloudDriveAppIcon",
        @"LSUIElement": @YES,
    };
    SEC_CHECK([icloudInfo writeToFile:[icloud stringByAppendingPathComponent:@"Contents/Info.plist"] atomically:YES]);
    SEC_CHECK([fm createFileAtPath:[icloudRes stringByAppendingPathComponent:@"Assets.car"]
                          contents:nil attributes:nil]);

    // Ignored: dot-hidden entry, nested subdirectory, and another app's Contents/Applications.
    SEC_CHECK([fm createDirectoryAtPath:[finderApps stringByAppendingPathComponent:@".Hidden.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:[finderApps stringByAppendingPathComponent:@"Sub/Nested.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:[core stringByAppendingPathComponent:@"Dock.app/Contents/Applications/DockHelper.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    NSString *other = [apps stringByAppendingPathComponent:@"Other.app"];
    SEC_CHECK([fm createDirectoryAtPath:[other stringByAppendingPathComponent:@"Contents/Applications/Helper.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *otherInfo = @{@"CFBundleIdentifier": @"com.example.other", @"CFBundleName": @"Other"};
    SEC_CHECK([otherInfo writeToFile:[other stringByAppendingPathComponent:@"Contents/Info.plist"] atomically:YES]);

    // A symlink in Applications must not displace the canonical Finder destination path.
    SEC_CHECK([fm createSymbolicLinkAtPath:[apps stringByAppendingPathComponent:@"AirDrop Link.app"]
                       withDestinationPath:airdrop error:nil]);

    char airdropCanon[PATH_MAX];
    char icloudCanon[PATH_MAX];
    SEC_CHECK(realpath(airdrop.fileSystemRepresentation, airdropCanon) != NULL);
    SEC_CHECK(realpath(icloud.fileSystemRepresentation, icloudCanon) != NULL);
    NSString *airdropPrefix = [NSString stringWithFormat:@"%@\t%s\t%@\tcom.apple.finder.Open-AirDrop\tAirDrop\t\t\t1\t1\t0\t",
                               airdrop, airdropCanon, finderApps];
    NSString *icloudPrefix = [NSString stringWithFormat:@"%@\t%s\t%@\tcom.apple.finder.Open-iCloudDrive\tiCloud Drive\t\t\t1\t1\t0\t",
                              icloud, icloudCanon, finderApps];

    // Pass 0: warm cache from before Finder destinations existed; pass 1: cached hit; pass 2: forced reload.
    for (int pass = 0; pass < 3; pass++) {
        uint32_t changedCount = 0;
        uint64_t fn = scan_app_roots(core, @[@[apps, @3]], nil, NO, YES, (const uint8_t *)path, strlen(path),
                                     pass == 2, buf, sizeof(buf), test_catalog_count_changed, &changedCount);
        NSString *frows = [[NSString alloc] initWithBytes:buf length:fn encoding:NSUTF8StringEncoding];
        SEC_CHECK([frows componentsSeparatedByString:@"\n"].count == 5 && [frows hasSuffix:@"\n"]);
        SEC_CHECK([frows hasPrefix:prefix]);
        SEC_CHECK([frows containsString:airdropPrefix]);
        SEC_CHECK([frows containsString:icloudPrefix]);
        SEC_CHECK([frows containsString:@"\tcom.example.other\tOther\t\t\t3\t0\t0\t"]);
        SEC_CHECK(![frows containsString:@"AirDrop Link"]);
        SEC_CHECK(![frows containsString:@".Hidden"]);
        SEC_CHECK(![frows containsString:@"Nested"]);
        SEC_CHECK(![frows containsString:@"DockHelper"]);
        SEC_CHECK(![frows containsString:@"Helper"]);
        if (pass == 0) SEC_CHECK(changedCount == 3u);
        else SEC_CHECK(changedCount == 0u);
    }

    NSData *kept = [NSData dataWithContentsOfFile:cache];
    SEC_CHECK(kept.length > 0);
    (void)scan_app_roots(core, @[], nil, NO, NO, (const uint8_t *)path, strlen(path), 0, buf, sizeof(buf), NULL, NULL);
    SEC_CHECK([kept isEqualToData:[NSData dataWithContentsOfFile:cache]]);
    (void)scan_app_roots(core, @[], nil, NO, YES, (const uint8_t *)path, strlen(path), 0, buf, sizeof(buf), NULL, NULL);
    SEC_CHECK(![kept isEqualToData:[NSData dataWithContentsOfFile:cache]]);

    // Xcode's direct nested tools in Contents/Applications and Contents/Developer/Applications
    // are discovered (including renamed Xcode-beta.app installs and warm-cache upgrades), while
    // other apps, dot-hidden entries, deeper subdirectories, and nested Xcode copies are ignored.
    void (^makeApp)(NSString *, NSDictionary *) = ^(NSString *appPath, NSDictionary *plist) {
        NSString *c = [appPath stringByAppendingPathComponent:@"Contents"];
        SEC_CHECK([fm createDirectoryAtPath:c withIntermediateDirectories:YES attributes:nil error:nil]);
        SEC_CHECK([plist writeToFile:[c stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    };

    NSString *xcode = [apps stringByAppendingPathComponent:@"Xcode.app"];
    makeApp(xcode, @{@"CFBundleIdentifier": @"com.apple.dt.Xcode", @"CFBundleName": @"Xcode"});
    NSString *homeApps = [tmp_root stringByAppendingPathComponent:@"HomeApplications"];
    NSString *xcodeBeta = [homeApps stringByAppendingPathComponent:@"Xcode-beta.app"];
    makeApp(xcodeBeta, @{@"CFBundleIdentifier": @"com.apple.dt.Xcode", @"CFBundleName": @"Xcode"});

    // Seed the cache with Xcode.app and Xcode-beta.app before their nested tools exist.
    uint8_t xbuf[16384];
    NSArray *xroots = @[@[apps, @3], @[homeApps, @1]];
    uint64_t seedN = scan_app_roots(core, xroots, nil, NO, YES, (const uint8_t *)path, strlen(path),
                                    0, xbuf, sizeof(xbuf), NULL, NULL);
    NSString *seedRows = [[NSString alloc] initWithBytes:xbuf length:seedN encoding:NSUTF8StringEncoding];
    SEC_CHECK([seedRows componentsSeparatedByString:@"\n"].count == 7 && [seedRows hasSuffix:@"\n"]);

    NSString *xcodeApps = [xcode stringByAppendingPathComponent:@"Contents/Applications"];
    NSString *xcodeDevApps = [xcode stringByAppendingPathComponent:@"Contents/Developer/Applications"];
    NSString *deviceHub = [xcodeApps stringByAppendingPathComponent:@"DeviceHub.app"];
    NSString *instruments = [xcodeApps stringByAppendingPathComponent:@"Instruments.app"];
    NSString *simulator = [xcodeDevApps stringByAppendingPathComponent:@"Simulator.app"];
    NSString *fileMerge = [xcodeBeta stringByAppendingPathComponent:@"Contents/Applications/FileMerge.app"];
    makeApp(deviceHub, @{
        @"CFBundleIdentifier": @"com.apple.dt.Devices",
        @"CFBundleDisplayName": @"Device Hub",
        @"CFBundleName": @"DeviceHub",
    });
    makeApp(instruments, @{@"CFBundleIdentifier": @"com.apple.dt.Instruments", @"CFBundleName": @"Instruments"});
    makeApp(simulator, @{@"CFBundleIdentifier": @"com.apple.iphonesimulator", @"CFBundleName": @"Simulator"});
    makeApp(fileMerge, @{@"CFBundleIdentifier": @"com.apple.FileMerge", @"CFBundleName": @"FileMerge"});

    // Direct child claiming com.apple.dt.Xcode must not trigger a second level of descent.
    NSString *innerXcode = [xcodeApps stringByAppendingPathComponent:@"InnerXcode.app"];
    makeApp(innerXcode, @{@"CFBundleIdentifier": @"com.apple.dt.Xcode", @"CFBundleName": @"InnerXcode"});
    makeApp([innerXcode stringByAppendingPathComponent:@"Contents/Applications/TooDeep.app"],
            @{@"CFBundleIdentifier": @"com.example.too-deep", @"CFBundleName": @"TooDeep"});

    // Ignored: dot-hidden entries, deeper subdirectories, and non-Xcode Contents/Developer/Applications.
    SEC_CHECK([fm createDirectoryAtPath:[xcodeApps stringByAppendingPathComponent:@".HiddenTool.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:[xcodeApps stringByAppendingPathComponent:@"Sub/DeepTool.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:[xcodeDevApps stringByAppendingPathComponent:@".HiddenDev.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:[xcodeDevApps stringByAppendingPathComponent:@"Sub/DeepDev.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createDirectoryAtPath:[other stringByAppendingPathComponent:@"Contents/Developer/Applications/DevHelper.app/Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);

    // Symlink in a lower-priority root must deduplicate against the canonical nested tool.
    SEC_CHECK([fm createSymbolicLinkAtPath:[homeApps stringByAppendingPathComponent:@"Instruments Link.app"]
                       withDestinationPath:instruments error:nil]);

    char devHubCanon[PATH_MAX], instCanon[PATH_MAX], simCanon[PATH_MAX], mergeCanon[PATH_MAX];
    SEC_CHECK(realpath(deviceHub.fileSystemRepresentation, devHubCanon) != NULL);
    SEC_CHECK(realpath(instruments.fileSystemRepresentation, instCanon) != NULL);
    SEC_CHECK(realpath(simulator.fileSystemRepresentation, simCanon) != NULL);
    SEC_CHECK(realpath(fileMerge.fileSystemRepresentation, mergeCanon) != NULL);
    NSString *devHubRow = [NSString stringWithFormat:@"%s\t%s\t%@\tcom.apple.dt.Devices\tDeviceHub\tDevice Hub\t\t3\t0\t0\t",
                           devHubCanon, devHubCanon, [[NSString stringWithUTF8String:devHubCanon] stringByDeletingLastPathComponent]];
    NSString *instRow = [NSString stringWithFormat:@"%s\t%s\t%@\tcom.apple.dt.Instruments\tInstruments\t\t\t3\t0\t0\t",
                         instCanon, instCanon, [[NSString stringWithUTF8String:instCanon] stringByDeletingLastPathComponent]];
    NSString *simRow = [NSString stringWithFormat:@"%s\t%s\t%@\tcom.apple.iphonesimulator\tSimulator\t\t\t3\t0\t0\t",
                        simCanon, simCanon, [[NSString stringWithUTF8String:simCanon] stringByDeletingLastPathComponent]];
    NSString *mergeRow = [NSString stringWithFormat:@"%s\t%s\t%@\tcom.apple.FileMerge\tFileMerge\t\t\t1\t0\t0\t",
                          mergeCanon, mergeCanon, [[NSString stringWithUTF8String:mergeCanon] stringByDeletingLastPathComponent]];

    // Pass 0: warm cache upgrade (5 new nested apps); pass 1: cached hit; pass 2: forced reload.
    for (int pass = 0; pass < 3; pass++) {
        uint32_t changedCount = 0;
        uint64_t xn = scan_app_roots(core, xroots, nil, NO, YES, (const uint8_t *)path, strlen(path),
                                     pass == 2, xbuf, sizeof(xbuf), test_catalog_count_changed, &changedCount);
        NSString *xrows = [[NSString alloc] initWithBytes:xbuf length:xn encoding:NSUTF8StringEncoding];
        SEC_CHECK([xrows componentsSeparatedByString:@"\n"].count == 12 && [xrows hasSuffix:@"\n"]);
        SEC_CHECK([xrows containsString:devHubRow]);
        SEC_CHECK([xrows containsString:instRow]);
        SEC_CHECK([xrows containsString:simRow]);
        SEC_CHECK([xrows containsString:mergeRow]);
        SEC_CHECK([xrows containsString:@"\tcom.apple.dt.Xcode\tInnerXcode\t\t\t3\t0\t0\t"]);
        SEC_CHECK(![xrows containsString:@"TooDeep"]);
        SEC_CHECK(![xrows containsString:@".HiddenTool"]);
        SEC_CHECK(![xrows containsString:@"DeepTool"]);
        SEC_CHECK(![xrows containsString:@".HiddenDev"]);
        SEC_CHECK(![xrows containsString:@"DeepDev"]);
        SEC_CHECK(![xrows containsString:@"DevHelper"]);
        SEC_CHECK(![xrows containsString:@"DockHelper"]);
        SEC_CHECK(![xrows containsString:@"Helper"]);
        SEC_CHECK(![xrows containsString:@"Instruments Link"]);
        if (pass == 0) SEC_CHECK(changedCount == 5u);
        else SEC_CHECK(changedCount == 0u);
    }

    // #1285: localized app names from InfoPlist.loctable and <loc>.lproj/InfoPlist.strings
    // are added to alternate names (with soft hyphens stripped) without picking unmatched locales.
    NSString *locRoot = [tmp_root stringByAppendingPathComponent:@"LocalizedApps"];
    NSString *calc = [locRoot stringByAppendingPathComponent:@"Calculator.app"];
    NSString *calcRes = [calc stringByAppendingPathComponent:@"Contents/Resources"];
    SEC_CHECK([fm createDirectoryAtPath:calcRes withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *calcInfo = @{@"CFBundleIdentifier": @"com.example.calc", @"CFBundleName": @"Calculator"};
    NSDictionary *calcLt = @{
        @"LocProvenance": @1,
        @"de": @{@"CFBundleDisplayName": @"Rechner", @"CFBundleName": @"Rechner"},
        @"fr": @{@"CFBundleDisplayName": @"Calculette"},
    };
    SEC_CHECK([calcLt writeToFile:[calcRes stringByAppendingPathComponent:@"InfoPlist.loctable"] atomically:YES]);
    SEC_CHECK([sb_app_collect_alts(calc, calcInfo, @"Calculator", @[@"de-DE", @"en-US"])
               isEqualToString:@"Rechner"]);
    SEC_CHECK([sb_app_collect_alts(calc, calcInfo, @"Calculator", @[@"fr-FR"])
               isEqualToString:@"Calculette"]);
    SEC_CHECK([sb_app_collect_alts(calc, calcInfo, @"Calculator", @[@"en-US"])
               isEqualToString:@""]);

    // Soft hyphen (U+00AD) in localized names is stripped, and CFBundleAlternateNames stay intact.
    NSString *prefs = [locRoot stringByAppendingPathComponent:@"System Settings.app"];
    NSString *prefsRes = [prefs stringByAppendingPathComponent:@"Contents/Resources"];
    SEC_CHECK([fm createDirectoryAtPath:prefsRes withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *prefsInfo = @{
        @"CFBundleIdentifier": @"com.example.prefs",
        @"CFBundleName": @"System Settings",
        @"CFBundleAlternateNames": @[@"System Preferences", @"Settings"],
    };
    NSDictionary *prefsLt = @{@"de": @{@"CFBundleDisplayName": @"System\u00ADeinstellungen"}};
    SEC_CHECK([prefsLt writeToFile:[prefsRes stringByAppendingPathComponent:@"InfoPlist.loctable"] atomically:YES]);
    SEC_CHECK([sb_app_collect_alts(prefs, prefsInfo, @"System Settings", @[@"de"])
               isEqualToString:@"Systemeinstellungen|System Preferences|Settings"]);

    // Legacy <loc>.lproj/InfoPlist.strings fallback for apps without InfoPlist.loctable.
    NSString *notes = [locRoot stringByAppendingPathComponent:@"Notes.app"];
    NSString *notesDe = [notes stringByAppendingPathComponent:@"Contents/Resources/de.lproj"];
    SEC_CHECK([fm createDirectoryAtPath:notesDe withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([@"\"CFBundleDisplayName\" = \"Notizen\";\n"
               writeToFile:[notesDe stringByAppendingPathComponent:@"InfoPlist.strings"]
                atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    NSDictionary *notesInfo = @{@"CFBundleIdentifier": @"com.example.notes", @"CFBundleName": @"Notes"};
    SEC_CHECK([sb_app_collect_alts(notes, notesInfo, @"Notes", @[@"de-AT"]) isEqualToString:@"Notizen"]);
    SEC_CHECK([sb_app_collect_alts(notes, notesInfo, @"Notes", @[@"ja-JP"]) isEqualToString:@""]);

    // Preferred-language changes invalidate cached catalog fingerprints.
    SEC_CHECK(sb_app_lang_fingerprint(@[@"de", @"en"]) != sb_app_lang_fingerprint(@[@"en", @"de"]));
    SEC_CHECK(sb_app_lang_fingerprint(@[@"de"]) == sb_app_lang_fingerprint(@[@"de"]));

    // #1391: wrapped iOS/iPadOS apps (WrappedBundle -> Wrapper/<Name>.app/Info.plist) expose
    // their CFBundleIdentifier, CFBundleDisplayName, localized names, and running state, while
    // symlink escapes and non-regular Info.plist files fail closed.
    NSString *iosRoot = [tmp_root stringByAppendingPathComponent:@"WrappedApps"];
    NSString *macApp = [iosRoot stringByAppendingPathComponent:@"Mac Reader.app"];
    NSString *iosApp = [iosRoot stringByAppendingPathComponent:@"iPad Reader.app"];
    NSString *iosInner = [iosApp stringByAppendingPathComponent:@"Wrapper/Runner.app"];
    SEC_CHECK([fm createDirectoryAtPath:[macApp stringByAppendingPathComponent:@"Contents"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([(@{@"CFBundleIdentifier": @"com.example.macreader", @"CFBundleDisplayName": @"Journal Mac"})
               writeToFile:[macApp stringByAppendingPathComponent:@"Contents/Info.plist"] atomically:YES]);
    SEC_CHECK([fm createDirectoryAtPath:[iosInner stringByAppendingPathComponent:@"de.lproj"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    NSDictionary *iosInfo = @{@"CFBundleIdentifier": @"com.example.ipadreader", @"CFBundleDisplayName": @"Journal iPad"};
    SEC_CHECK([iosInfo writeToFile:[iosInner stringByAppendingPathComponent:@"Info.plist"] atomically:YES]);
    SEC_CHECK([@"\"CFBundleDisplayName\" = \"Tagebuch\";\n"
               writeToFile:[iosInner stringByAppendingPathComponent:@"de.lproj/InfoPlist.strings"]
                atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    SEC_CHECK([fm createSymbolicLinkAtPath:[iosApp stringByAppendingPathComponent:@"WrappedBundle"]
                       withDestinationPath:@"Wrapper/Runner.app" error:nil]);

    // Adversarial wrapped layouts: traversal, absolute target, and symlinked Info.plist.
    NSString *outside = [tmp_root stringByAppendingPathComponent:@"Outside.app"];
    SEC_CHECK([fm createDirectoryAtPath:outside withIntermediateDirectories:YES attributes:nil error:nil]);
    NSString *outsidePlist = [outside stringByAppendingPathComponent:@"Info.plist"];
    SEC_CHECK([(@{@"CFBundleIdentifier": @"com.example.escaped", @"CFBundleDisplayName": @"Escaped"})
               writeToFile:outsidePlist atomically:YES]);

    NSString *escRel = [iosRoot stringByAppendingPathComponent:@"EscapeRel.app"];
    SEC_CHECK([fm createDirectoryAtPath:[escRel stringByAppendingPathComponent:@"Wrapper"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createSymbolicLinkAtPath:[escRel stringByAppendingPathComponent:@"WrappedBundle"]
                       withDestinationPath:@"../../Outside.app" error:nil]);

    NSString *escAbs = [iosRoot stringByAppendingPathComponent:@"EscapeAbs.app"];
    SEC_CHECK([fm createDirectoryAtPath:[escAbs stringByAppendingPathComponent:@"Wrapper"]
            withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createSymbolicLinkAtPath:[escAbs stringByAppendingPathComponent:@"WrappedBundle"]
                       withDestinationPath:outside error:nil]);

    NSString *escPlist = [iosRoot stringByAppendingPathComponent:@"EscapePlist.app"];
    NSString *escPlistInner = [escPlist stringByAppendingPathComponent:@"Wrapper/Bad.app"];
    SEC_CHECK([fm createDirectoryAtPath:escPlistInner withIntermediateDirectories:YES attributes:nil error:nil]);
    SEC_CHECK([fm createSymbolicLinkAtPath:[escPlistInner stringByAppendingPathComponent:@"Info.plist"]
                       withDestinationPath:outsidePlist error:nil]);
    SEC_CHECK([fm createSymbolicLinkAtPath:[escPlist stringByAppendingPathComponent:@"WrappedBundle"]
                       withDestinationPath:@"Wrapper/Bad.app" error:nil]);

    NSString *iosCache = [tmp_root stringByAppendingPathComponent:@"wrapped.cache"];
    const char *iosCacheC = iosCache.fileSystemRepresentation;
    NSSet<NSString *> *prevBids = nil;
    if (!running_apps_lock) running_apps_lock = [NSObject new];
    @synchronized (running_apps_lock) {
        prevBids = g_run_bids;
        g_run_bids = [NSSet setWithArray:@[@"com.example.macreader", @"com.example.ipadreader"]];
    }
    for (int pass = 0; pass < 2; pass++) {
        uint8_t ibuf[8192];
        uint32_t ichanged = 0;
        uint64_t in = scan_app_roots(iosRoot, @[@[iosRoot, @3]], nil, NO, YES,
                                     (const uint8_t *)iosCacheC, strlen(iosCacheC), 0,
                                     ibuf, sizeof(ibuf), test_catalog_count_changed, &ichanged);
        NSString *irows = [[NSString alloc] initWithBytes:ibuf length:in encoding:NSUTF8StringEncoding];
        SEC_CHECK([irows containsString:@"\tcom.example.macreader\tMac Reader\tJournal Mac\t\t3\t0\t1\t"]);
        SEC_CHECK([irows containsString:@"\tcom.example.ipadreader\tiPad Reader\tJournal iPad"]);
        SEC_CHECK([irows containsString:@"\t3\t0\t1\t"]);
        BOOL iosRunning = NO;
        for (NSString *row in [irows componentsSeparatedByString:@"\n"]) {
            NSArray<NSString *> *cols = [row componentsSeparatedByString:@"\t"];
            if (cols.count > 9 && [cols[4] isEqualToString:@"iPad Reader"]) {
                iosRunning = [cols[3] isEqualToString:@"com.example.ipadreader"] &&
                             [cols[5] hasPrefix:@"Journal iPad"] &&
                             [cols[9] isEqualToString:@"1"];
            }
        }
        SEC_CHECK(iosRunning);
        SEC_CHECK(![irows containsString:@"com.example.escaped"]);
        SEC_CHECK(![irows containsString:@"Escaped"]);
        if (pass == 1) SEC_CHECK(ichanged == 0u);
    }
    @synchronized (running_apps_lock) { g_run_bids = prevBids; }

    SEC_CHECK([sb_app_collect_alts(iosApp, iosInfo, @"iPad Reader", @[@"de-DE"])
               isEqualToString:@"Journal iPad|Tagebuch"]);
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
