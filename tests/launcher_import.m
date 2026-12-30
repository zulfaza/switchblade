// Native test harness for launcher_import.{h,m}: panel guard and O_NOFOLLOW bounded reader.
// JSON and Alfred ZIP parsing are covered in src/migration/launcher_import_tests.blood.
#if !__has_feature(objc_arc)
#error "tests/launcher_import.m requires -fobjc-arc"
#endif
#import <Foundation/Foundation.h>
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "launcher_import.h"

static void test_guard_state(void) {
    assert(!launcher_import_panel_active());
    assert(launcher_import_begin());
    assert(launcher_import_panel_active());
    assert(!launcher_import_begin());
    launcher_import_end();
    assert(!launcher_import_panel_active());
    assert(launcher_import_begin());
    launcher_import_end();
}

static void assert_prefixed(const char *path, char tag, const void *want, size_t want_len,
                            uint8_t *buf, size_t cap) {
    int64_t n = launcher_import_read_path(path, buf, cap);
    assert(n == (int64_t)(want_len + LAUNCHER_IMPORT_PREFIX_BYTES));
    assert(buf[0] == (uint8_t)tag && buf[1] == (uint8_t)'\n');
    assert(memcmp(buf + LAUNCHER_IMPORT_PREFIX_BYTES, want, want_len) == 0);
}

static void test_file_paths(uint8_t *buf, size_t cap) {
    char tmpl[] = "/tmp/sb-import-test.XXXXXX";
    char *dir = mkdtemp(tmpl);
    assert(dir != NULL);
    NSString *base = [NSString stringWithUTF8String:dir];
    NSString *jsonPath = [base stringByAppendingPathComponent:@"Raycast.JSON"];
    NSString *rayPath = [base stringByAppendingPathComponent:@"Export.rayconfig"];
    NSString *alfPath = [base stringByAppendingPathComponent:@"Pack.alfredsnippets"];
    NSString *zipPath = [base stringByAppendingPathComponent:@"Pack.ZIP"];
    NSString *emptyPath = [base stringByAppendingPathComponent:@"empty.json"];
    NSString *txtPath = [base stringByAppendingPathComponent:@"notes.txt"];
    NSString *linkPath = [base stringByAppendingPathComponent:@"link.json"];
    NSString *dirPath = [base stringByAppendingPathComponent:@"folder.json"];
    NSString *fifoPath = [base stringByAppendingPathComponent:@"pipe.json"];

    const char *payload = "[{\"name\":\"Hi\",\"text\":\"Hello\"}]";
    size_t plen = strlen(payload);
    const uint8_t bin[] = { 0x50u, 0x4bu, 0x03u, 0x04u, 0x00u, 0xffu, 0x14u, 0x00u };
    assert([[NSData dataWithBytes:payload length:plen] writeToFile:jsonPath atomically:YES]);
    assert([[NSData dataWithBytes:payload length:plen] writeToFile:rayPath atomically:YES]);
    assert([[NSData dataWithBytes:bin length:sizeof(bin)] writeToFile:alfPath atomically:YES]);
    assert([[NSData dataWithBytes:bin length:sizeof(bin)] writeToFile:zipPath atomically:YES]);
    assert([[NSData data] writeToFile:emptyPath atomically:YES]);
    assert([[NSData dataWithBytes:payload length:plen] writeToFile:txtPath atomically:YES]);
    assert(symlink(jsonPath.fileSystemRepresentation, linkPath.fileSystemRepresentation) == 0);
    assert(mkdir(dirPath.fileSystemRepresentation, 0700) == 0);
    assert(mkfifo(fifoPath.fileSystemRepresentation, 0600) == 0);

    assert_prefixed(jsonPath.fileSystemRepresentation, 'J', payload, plen, buf, cap);
    assert_prefixed(rayPath.fileSystemRepresentation, 'R', payload, plen, buf, cap);

    // Binary .rayconfig bytes (including NUL and 0xff) are preserved verbatim under "R\n".
    NSString *rayBinPath = [base stringByAppendingPathComponent:@"Backup.RAYCONFIG"];
    const uint8_t rayBin[] = { 'R', 'A', 'Y', 'C', 'F', 'G', '3', '\n', 0x02u, 0x00u, 0x00u, 0x00u, 0xffu, 0x00u };
    assert([[NSData dataWithBytes:rayBin length:sizeof(rayBin)] writeToFile:rayBinPath atomically:YES]);
    assert_prefixed(rayBinPath.fileSystemRepresentation, 'R', rayBin, sizeof(rayBin), buf, cap);
    unlink(rayBinPath.fileSystemRepresentation);

    // .rayconfig allows up to LAUNCHER_IMPORT_MAX_INPUT_BYTES (8 MiB) and returns a distinct error above it.
    size_t rayCap = (size_t)LAUNCHER_IMPORT_MAX_INPUT_BYTES + LAUNCHER_IMPORT_PREFIX_BYTES + 16u;
    uint8_t *rayBuf = (uint8_t *)malloc(rayCap);
    uint8_t *rayData = (uint8_t *)malloc((size_t)LAUNCHER_IMPORT_MAX_INPUT_BYTES + 1u);
    assert(rayBuf != NULL && rayData != NULL);
    memset(rayData, 0x42, (size_t)LAUNCHER_IMPORT_MAX_INPUT_BYTES + 1u);
    NSString *midRay = [base stringByAppendingPathComponent:@"mid.rayconfig"];
    NSString *exactRay = [base stringByAppendingPathComponent:@"exact.rayconfig"];
    NSString *overRay = [base stringByAppendingPathComponent:@"over.rayconfig"];
    size_t midLen = (size_t)LAUNCHER_IMPORT_MAX_OUT_BYTES + 16u;
    assert([[NSData dataWithBytesNoCopy:rayData length:midLen freeWhenDone:NO] writeToFile:midRay atomically:YES]);
    assert([[NSData dataWithBytesNoCopy:rayData length:LAUNCHER_IMPORT_MAX_INPUT_BYTES freeWhenDone:NO] writeToFile:exactRay atomically:YES]);
    assert([[NSData dataWithBytesNoCopy:rayData length:(size_t)LAUNCHER_IMPORT_MAX_INPUT_BYTES + 1u freeWhenDone:NO] writeToFile:overRay atomically:YES]);
    assert_prefixed(midRay.fileSystemRepresentation, 'R', rayData, midLen, rayBuf, rayCap);
    assert_prefixed(exactRay.fileSystemRepresentation, 'R', rayData, LAUNCHER_IMPORT_MAX_INPUT_BYTES, rayBuf, rayCap);
    assert(launcher_import_read_path(overRay.fileSystemRepresentation, rayBuf, rayCap) == LAUNCHER_IMPORT_ERR_RAYCONFIG_TOO_LARGE);
    // Caller buffer smaller than the format cap still reports -1.
    assert(launcher_import_read_path(midRay.fileSystemRepresentation, buf, cap) == -1);
    unlink(midRay.fileSystemRepresentation);
    unlink(exactRay.fileSystemRepresentation);
    unlink(overRay.fileSystemRepresentation);
    free(rayData);
    free(rayBuf);
    assert_prefixed(alfPath.fileSystemRepresentation, 'A', bin, sizeof(bin), buf, cap);
    assert_prefixed(zipPath.fileSystemRepresentation, 'A', bin, sizeof(bin), buf, cap);

    // CSV/TSV emit "C\n"/"V\n" so headerless files keep their extension hint; other text exports emit "T\n".
    const char *textPayload = "keyword,text\n;hi,Hello\n";
    size_t tlen = strlen(textPayload);
    NSArray<NSString *> *textNames = @[
        @"base.yml", @"matches.YAML", @"replacements.plist", @"group.textexpander"
    ];
    for (NSString *name in textNames) {
        NSString *tp = [base stringByAppendingPathComponent:name];
        assert([[NSData dataWithBytes:textPayload length:tlen] writeToFile:tp atomically:YES]);
        assert_prefixed(tp.fileSystemRepresentation, 'T', textPayload, tlen, buf, cap);
        unlink(tp.fileSystemRepresentation);
    }
    const char *csvPayload = ";hi,Hello\n";
    const char *tsvPayload = ";hi\tHello\n";
    for (NSString *name in @[@"snippets.csv", @"HELLO.CSV"]) {
        NSString *cp = [base stringByAppendingPathComponent:name];
        assert([[NSData dataWithBytes:csvPayload length:strlen(csvPayload)] writeToFile:cp atomically:YES]);
        assert_prefixed(cp.fileSystemRepresentation, 'C', csvPayload, strlen(csvPayload), buf, cap);
        unlink(cp.fileSystemRepresentation);
    }
    for (NSString *name in @[@"snippets.tsv", @"HELLO.TSV"]) {
        NSString *vp = [base stringByAppendingPathComponent:name];
        assert([[NSData dataWithBytes:tsvPayload length:strlen(tsvPayload)] writeToFile:vp atomically:YES]);
        assert_prefixed(vp.fileSystemRepresentation, 'V', tsvPayload, strlen(tsvPayload), buf, cap);
        unlink(vp.fileSystemRepresentation);
    }
    NSString *emptyYml = [base stringByAppendingPathComponent:@"empty.yml"];
    assert([[NSData data] writeToFile:emptyYml atomically:YES]);
    assert(launcher_import_read_path(emptyYml.fileSystemRepresentation, buf, cap) == -1);
    unlink(emptyYml.fileSystemRepresentation);

    NSString *linkCsv = [base stringByAppendingPathComponent:@"link.csv"];
    assert(symlink(jsonPath.fileSystemRepresentation, linkCsv.fileSystemRepresentation) == 0);
    assert(launcher_import_read_path(linkCsv.fileSystemRepresentation, buf, cap) == -1);
    unlink(linkCsv.fileSystemRepresentation);

    size_t bigCap = (size_t)LAUNCHER_IMPORT_MAX_TEXT_BYTES + LAUNCHER_IMPORT_PREFIX_BYTES + 16u;
    uint8_t *bigBuf = (uint8_t *)malloc(bigCap);
    uint8_t *bigData = (uint8_t *)malloc((size_t)LAUNCHER_IMPORT_MAX_TEXT_BYTES + 1u);
    assert(bigBuf != NULL && bigData != NULL);
    memset(bigData, 'a', (size_t)LAUNCHER_IMPORT_MAX_TEXT_BYTES + 1u);
    NSString *exactCsv = [base stringByAppendingPathComponent:@"exact.csv"];
    NSString *overCsv = [base stringByAppendingPathComponent:@"over.csv"];
    assert([[NSData dataWithBytesNoCopy:bigData length:LAUNCHER_IMPORT_MAX_TEXT_BYTES freeWhenDone:NO]
            writeToFile:exactCsv atomically:YES]);
    assert([[NSData dataWithBytesNoCopy:bigData length:(size_t)LAUNCHER_IMPORT_MAX_TEXT_BYTES + 1u freeWhenDone:NO]
            writeToFile:overCsv atomically:YES]);
    assert_prefixed(exactCsv.fileSystemRepresentation, 'C', bigData, LAUNCHER_IMPORT_MAX_TEXT_BYTES, bigBuf, bigCap);
    assert(launcher_import_read_path(overCsv.fileSystemRepresentation, bigBuf, bigCap) == -1);
    unlink(exactCsv.fileSystemRepresentation);
    unlink(overCsv.fileSystemRepresentation);
    free(bigData);
    free(bigBuf);

    // Exact boundary caps: prefix + len succeeds, prefix + len - 1 and prefix-only caps fail.
    assert_prefixed(jsonPath.fileSystemRepresentation, 'J', payload, plen,
                    buf, plen + LAUNCHER_IMPORT_PREFIX_BYTES);
    assert(launcher_import_read_path(jsonPath.fileSystemRepresentation, buf,
                                     plen + LAUNCHER_IMPORT_PREFIX_BYTES - 1u) == -1);
    assert(launcher_import_read_path(jsonPath.fileSystemRepresentation, buf, 0u) == -1);
    assert(launcher_import_read_path(jsonPath.fileSystemRepresentation, buf, 1u) == -1);
    assert(launcher_import_read_path(jsonPath.fileSystemRepresentation, buf, 2u) == -1);

    assert(launcher_import_read_path(emptyPath.fileSystemRepresentation, buf, cap) == -1);
    assert(launcher_import_read_path(txtPath.fileSystemRepresentation, buf, cap) == -1);
    assert(launcher_import_read_path(linkPath.fileSystemRepresentation, buf, cap) == -1);
    assert(launcher_import_read_path(dirPath.fileSystemRepresentation, buf, cap) == -1);
    assert(launcher_import_read_path(fifoPath.fileSystemRepresentation, buf, cap) == -1);
    assert(launcher_import_read_path("/tmp/definitely-missing-sb-import.json", buf, cap) == -1);
    assert(launcher_import_read_path(NULL, buf, cap) == -1);
    assert(launcher_import_read_path("", buf, cap) == -1);
    assert(launcher_import_read_path(jsonPath.fileSystemRepresentation, NULL, cap) == -1);

    unlink(jsonPath.fileSystemRepresentation);
    unlink(rayPath.fileSystemRepresentation);
    unlink(alfPath.fileSystemRepresentation);
    unlink(zipPath.fileSystemRepresentation);
    unlink(emptyPath.fileSystemRepresentation);
    unlink(txtPath.fileSystemRepresentation);
    unlink(linkPath.fileSystemRepresentation);
    unlink(fifoPath.fileSystemRepresentation);
    rmdir(dirPath.fileSystemRepresentation);
    rmdir(dir);
}

int main(void) {
    size_t cap = 64u * 1024u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    assert(buf != NULL);
    test_guard_state();
    test_file_paths(buf, cap);
    free(buf);
    printf("launcher_import tests passed\n");
    return 0;
}
