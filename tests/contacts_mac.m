// Synthetic cards + in-memory image slots only. Never instantiate CNContactStore.
// clang -fobjc-arc -Wall -Wextra -Werror -Ilibs/ui/mac -framework Cocoa -framework Contacts -framework ImageIO -framework AVFoundation -framework CoreMedia -framework CoreVideo -framework UniformTypeIdentifiers tests/contacts_mac.m -o .build/test-contacts && .build/test-contacts
#import "../libs/switchblade_host/mac/contacts_mac.m"
#import "../libs/switchblade_host/mac/thumb_mac.m"
#import "../libs/switchblade_host/mac/file_preview_mac.m"
#include <assert.h>

uint64_t switchblade_desktop_live_host(uint64_t host) { (void)host; assert(false); }
void switchblade_desktop_notify_host(uint64_t host, int32_t menu) { assert(!host && menu == SWITCHBLADE_MENU_CONTACTS_READY); }
uint64_t desktop_open_pref_pane(NSString *spec) { (void)spec; assert(false); }
uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    return 1;
}

static int uploads, releases;
uint64_t blood_ui_image(uint64_t host, uint64_t image, const uint8_t *rgba, uint64_t len, uint64_t w, uint64_t h) {
    assert(host && rgba && len == w * h * 4);
    uploads++;
    return image;
}
uint64_t blood_ui_image_release(uint64_t host, uint64_t image) {
    assert(host && image);
    releases++;
    return 1;
}

static void finish_inflight_thumb(SwitchbladeThumbCache *tc, uint64_t key) {
    pthread_mutex_lock(&tc->mu);
    bool queued = mark_inflight_locked(tc, key, 0);
    pthread_mutex_unlock(&tc->mu);
    assert(queued);
    commit_ready_thumb(tc, key, 0, 1, 1, calloc(1, 4));
}

static void cards(void) {
    NSArray *keys = g2_contact_fetch_keys();
    assert([keys containsObject:CNContactImageDataAvailableKey]);
    assert(![keys containsObject:CNContactImageDataKey] && ![keys containsObject:CNContactThumbnailImageDataKey]);
    CNMutableContact *c = [CNMutableContact new];
    NSString *uuid = @"410FE041-5C4E-48DA-B4DE-04C15EA3DBAC";
    for (NSString *bad in @[@"", @" \n\u3000", @"Unnamed Contact", c.identifier, uuid, @"0123456789abcdef0123456789abcdef",
                            @"8B7C1000-0000-4000-8000-000000000005:ABPerson", @"a2k9m1j7p6l8e5k9b4rn5tqg@example.org"]) {
        c.givenName = bad;
        assert(!g2_contact_block(c, 1));
    }
    c.emailAddresses = @[[CNLabeledValue labeledValueWithLabel:nil value:[uuid stringByAppendingString:@"@example.org"]]];
    assert(!g2_contact_block(c, 1));
    c.nickname = @"  小美  ";
    NSString *block = g2_contact_block(c, 1);
    assert([block containsString:@"\t小美\t"] && ![block containsString:@"@"]);
    c.nickname = @"";
    c.organizationName = @"  Studio 54  ";
    assert([g2_contact_block(c, 1) containsString:@"\tStudio 54\t"]);
    c.organizationName = @"";
    c.familyName = @"  李 ";
    assert([g2_contact_block(c, 1) containsString:@"\t李\t"]);
    c.familyName = @"";
    c.phoneNumbers = @[[CNLabeledValue labeledValueWithLabel:nil value:[CNPhoneNumber phoneNumberWithStringValue:@" +1 (555) 010-0148 "]]];
    assert([g2_contact_block(c, 1) containsString:@"P\t\t+1 (555) 010-0148\n"]);
    c.phoneNumbers = @[];
    c.givenName = @"Ada+news@example.org";
    c.emailAddresses = @[[CNLabeledValue labeledValueWithLabel:nil value:@"  ada+news@example.org  "]];
    block = g2_contact_block(c, 1);
    assert([block hasSuffix:@"E\t\tada+news@example.org\n"]);
    assert([block componentsSeparatedByString:@"@"].count == 2);
    c.givenName = @"";
    assert([g2_contact_block(c, 1) hasSuffix:@"E\t\tada+news@example.org\n"]);
    c.emailAddresses = @[];
    c.givenName = @"  Zoë ";
    c.imageData = demo_contact_image();
    assert([g2_contact_block(c, 4096) hasSuffix:@"\t\t4096\n"]);
}

static void snapshots(void) {
    assert(!contact_image_source(nil));
    assert(!contact_image_source([@"not a photo" dataUsingEncoding:NSUTF8StringEncoding]));
    assert(!contact_image_source([NSMutableData dataWithLength:1024 * 1024 + 1]));
    SwitchbladeThumbCache *tc = switchblade_thumbs_create(1, true);
    ContactsAccess access;
    uint64_t a = contacts_begin_snapshot();
    store_contacts_tsv(@"STATUS\tok\n", a, 0, @[@"first", @"second"], ContactsGranted);
    uint64_t old = a * CONTACTS_MAX_CARDS;
    assert([contact_photo_identifier(old, &access) isEqual:@"first"] && access == ContactsGranted);
    uint64_t key = CONTACT_KEY | old;
    finish_inflight_thumb(tc, key);
    switchblade_thumbs_sync(tc);
    assert(uploads == 1 && !releases);
    finish_inflight_thumb(tc, key + 1);
    assert(tc->ready_count == 1);
    uint64_t b = contacts_begin_snapshot();
    store_contacts_tsv(@"STATUS\tlimited\n", b, 0, @[@"second"], ContactsLimited);
    store_contacts_tsv(@"STATUS\tok\n", a, 0, @[@"first"], ContactsGranted);
    assert(!contact_photo_identifier(old, &access));
    assert([contact_photo_identifier(b * CONTACTS_MAX_CARDS, &access) isEqual:@"second"] && access == ContactsLimited);
    assert(!contact_photo_identifier(b * CONTACTS_MAX_CARDS + 1, &access));
    finish_inflight_thumb(tc, key);
    switchblade_thumbs_sync(tc);
    assert(!tc->ready_count && !tc->inflight_count && releases == 1 && uploads == 1);
    store_contacts_tsv(@"STATUS\tdenied\n", contacts_begin_snapshot(), 0, nil, ContactsDenied);
    assert(!contact_photo_identifier(b * CONTACTS_MAX_CARDS, &access));
    assert(!switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_CONTACT, (const uint8_t *)"bad", 3, 336, 336, 0, 2));
    uint64_t row = switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_CONTACT, (const uint8_t *)"1", 1, 336, 336, 0, 2);
    uint64_t detail = switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_CONTACT, (const uint8_t *)"1", 1, 576, 576, 0, 2);
    assert(row && row == detail && uploads == 2);
    switchblade_thumbs_destroy(tc);
    assert(releases == 2);
}

static NSString *temp_file(NSString *name) {
    return [NSTemporaryDirectory() stringByAppendingPathComponent:[NSString stringWithFormat:@"switchblade-preview-%d-%@", getpid(), name]];
}

static void write_pdf(NSString *path, NSString *password) {
    CGRect box = CGRectMake(0, 0, 200, 400);
    NSDictionary *opts = password ? @{ (__bridge id)kCGPDFContextUserPassword: password, (__bridge id)kCGPDFContextOwnerPassword: password } : @{};
    CGContextRef ctx = CGPDFContextCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], &box, (__bridge CFDictionaryRef)opts);
    CGPDFContextBeginPage(ctx, NULL);
    CGContextSetRGBFillColor(ctx, 1, 0, 0, 1);
    CGContextFillRect(ctx, CGRectMake(0, 0, 200, 200));
    CGPDFContextEndPage(ctx);
    CGPDFContextClose(ctx);
    CGContextRelease(ctx);
}

static void write_movie(NSString *path) {
    AVAssetWriter *w = [AVAssetWriter assetWriterWithURL:[NSURL fileURLWithPath:path] fileType:AVFileTypeQuickTimeMovie error:nil];
    AVAssetWriterInput *in = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:@{
        AVVideoCodecKey: AVVideoCodecTypeJPEG, AVVideoWidthKey: @320, AVVideoHeightKey: @160,
    }];
    AVAssetWriterInputPixelBufferAdaptor *ad = [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:in sourcePixelBufferAttributes:nil];
    [w addInput:in];
    assert([w startWriting]);
    [w startSessionAtSourceTime:kCMTimeZero];
    CVPixelBufferRef px = NULL;
    assert(CVPixelBufferCreate(NULL, 320, 160, kCVPixelFormatType_32BGRA, NULL, &px) == kCVReturnSuccess);
    assert([ad appendPixelBuffer:px withPresentationTime:kCMTimeZero]);
    CVPixelBufferRelease(px);
    [in markAsFinished];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    [w finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
    assert(w.status == AVAssetWriterStatusCompleted);
}

static uint64_t preview(SwitchbladeThumbCache *tc, NSString *path) {
    const char *raw = path.fileSystemRepresentation;
    return switchblade_thumbs_resolve(tc, SWITCHBLADE_THUMB_PREVIEW, (const uint8_t *)raw, strlen(raw), 320 * 16, 180 * 16, 0, 2);
}

static void file_previews(void) {
    SwitchbladeThumbCache *tc = switchblade_thumbs_create(1, true);
    NSString *pdf = temp_file(@"page.pdf"), *locked = temp_file(@"locked.pdf"), *movie = temp_file(@"clip.mov"), *broken = temp_file(@"broken.mov");
    write_pdf(pdf, nil);
    write_pdf(locked, @"secret");
    write_movie(movie);
    assert([@"not a movie" writeToFile:broken atomically:YES encoding:NSUTF8StringEncoding error:nil]);
    uint64_t page = preview(tc, pdf);
    assert(((page >> 32) & 0xffff) == 768 && (page >> 48) == 1536);
    uint64_t frame = preview(tc, movie);
    assert(((frame >> 32) & 0xffff) == 320 && (frame >> 48) == 160);
    assert(!preview(tc, locked) && !preview(tc, broken) && !preview(tc, temp_file(@"gone.pdf")));
    for (NSString *p in @[pdf, locked, movie, broken]) assert([[NSFileManager defaultManager] removeItemAtPath:p error:nil]);
    switchblade_thumbs_destroy(tc);
}

int main(void) {
    @autoreleasepool {
        cards();
        snapshots();
        file_previews();
        puts("Contacts: synthetic filtering, identity, thumbnail reuse, revocation and late uploads PASS");
        puts("File previews: PDF page, movie frame, locked, broken and missing files PASS");
    }
}
