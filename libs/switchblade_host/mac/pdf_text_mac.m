// Text of a PDF for clipboard search (libs/switchblade_host/mac/pdf_text_mac.m). Runs in the short-lived
// `--ocr-worker` process, so a broken file cannot harm the app.
#import <Quartz/Quartz.h>
#include <sys/stat.h>
#include "switchblade_internal.h"

#define CLIP_SCAN_FILE_MAX (64ll * 1024 * 1024)
#define PDF_TEXT_PAGES_MAX 50u

bool switchblade_file_can_scan(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= CLIP_SCAN_FILE_MAX &&
           switchblade_file_is_local(path);
}

bool switchblade_path_is_pdf(NSString *path) {
    return [path.pathExtension caseInsensitiveCompare:@"pdf"] == NSOrderedSame;
}

NSString *switchblade_pdf_text(NSString *path) {
    PDFDocument *doc = [[PDFDocument alloc] initWithURL:[NSURL fileURLWithPath:path isDirectory:NO]];
    if (!doc || doc.isLocked || !doc.allowsCopying) return @"";
    NSMutableString *out = [NSMutableString string];
    NSUInteger pages = MIN(doc.pageCount, PDF_TEXT_PAGES_MAX);
    for (NSUInteger i = 0; i < pages && out.length < SWITCHBLADE_PDF_TEXT_MAX; i++) {
        @autoreleasepool {
            NSString *page = [doc pageAtIndex:i].string;
            if (page.length > 0) [out appendFormat:@"%@\n", page];
        }
    }
    return out;
}
