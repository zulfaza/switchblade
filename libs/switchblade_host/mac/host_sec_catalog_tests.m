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
