// Private in-memory thumbnail slots and key rules for thumb_mac.m.
#pragma once

// Contact keys occupy a disjoint range. One fixed raster per snapshot token
// serves list, detail and palette, with no path, disk cache or network fallback.
#define CONTACT_KEY (UINT64_C(1) << 63)
#define CONTACT_DEMO_TOKEN 1u

// Slots 241..256 are reserved for animated GIF playback (src/gif/gif_anim.blood).
#define THUMB_SLOT_CAP     240u
#define THUMB_READY_CAP    128u
#define THUMB_INFLIGHT_CAP 256u
#define THUMB_PREVIEW_MAX_PX 1536
#define THUMB_CACHE_MAX_BYTES (48uLL * 1024uLL * 1024uLL)
// Larger slots are full previews; rows and cards stay under it and survive a hide.
#define THUMB_KEEP_HIDDEN_BYTES (1024uLL * 1024uLL)

typedef struct {
    bool     used;
    uint64_t key;
    uint64_t path_hash;
    uint64_t lru_seq;
    uint16_t w;
    uint16_t h;
} ThumbSlot;

typedef struct {
    uint64_t key;
    uint64_t path_hash;
    uint16_t w;
    uint16_t h;
    uint8_t *rgba; // NULL marks a negative/failed load so we don't retry-loop every frame
} ReadyThumb;

typedef struct {
    uint64_t key;
    uint64_t path_hash;
} FailedThumb;

struct SwitchbladeThumbCache {
    uint64_t         host;
    bool             headless;
    bool             no_network;
    _Atomic bool     shutdown;
    dispatch_queue_t q;
    dispatch_queue_t preview_q; // files of any size and place, so icons never wait for one
    dispatch_group_t favicon_grp;
    NSURLSession    *favicon_sess;
    pthread_mutex_t  mu;
    uint64_t         lru_clock;
    uint64_t         contact_generation;
    ThumbSlot        slots[THUMB_SLOT_CAP]; // index i -> blood_ui_image id (i + 1)
    FailedThumb      failed[THUMB_INFLIGHT_CAP];
    uint32_t         failed_count;
    uint32_t         failed_next;
    uint64_t         inflight_keys[THUMB_INFLIGHT_CAP];
    uint64_t         inflight_phashes[THUMB_INFLIGHT_CAP];
    uint32_t         inflight_count;
    ReadyThumb       ready[THUMB_READY_CAP];
    uint32_t         ready_count;
};

static uint64_t thumb_cache_key(uint64_t kind, uint16_t pw, uint16_t ph, uint16_t rad_milli, const uint8_t *spec, size_t len) {
    uint64_t h = g2_fnv1a64_nonzero(spec, len);
    h = (h ^ kind) * G2_FNV1A64_PRIME;
    h = (h ^ pw) * G2_FNV1A64_PRIME;
    h = (h ^ ph) * G2_FNV1A64_PRIME;
    h = (h ^ rad_milli) * G2_FNV1A64_PRIME;
    h &= ~CONTACT_KEY;
    return h ? h : 1uLL;
}

static uint64_t thumb_slot_bytes(const ThumbSlot *s) {
    return s->used ? (uint64_t)s->w * (uint64_t)s->h * 4u : 0u;
}

static void release_slot(SwitchbladeThumbCache *tc, uint32_t ix) {
    if (!tc->slots[ix].used) return;
    if (tc->host != 0) (void)blood_ui_image_release(tc->host, (uint64_t)(ix + 1u));
    tc->slots[ix] = (ThumbSlot){ 0 };
}

static uint32_t alloc_or_evict_slot(SwitchbladeThumbCache *tc, uint64_t incoming) {
    for (;;) {
        uint32_t free_ix = THUMB_SLOT_CAP, oldest = THUMB_SLOT_CAP;
        uint64_t total = 0;
        for (uint32_t i = 0; i < THUMB_SLOT_CAP; i++) {
            const ThumbSlot *s = &tc->slots[i];
            if (!s->used) {
                if (free_ix == THUMB_SLOT_CAP) free_ix = i;
                continue;
            }
            total += thumb_slot_bytes(s);
            if (oldest == THUMB_SLOT_CAP || s->lru_seq < tc->slots[oldest].lru_seq) oldest = i;
        }
        bool fits = total + incoming <= THUMB_CACHE_MAX_BYTES;
        if (free_ix != THUMB_SLOT_CAP && (fits || oldest == THUMB_SLOT_CAP)) return free_ix;
        release_slot(tc, oldest);
    }
}

static uint32_t upload_into_cache(SwitchbladeThumbCache *tc, uint64_t key, uint64_t phash, uint16_t w, uint16_t h, const uint8_t *rgba) {
    uint64_t bytes = (uint64_t)w * (uint64_t)h * 4u;
    uint32_t ix = alloc_or_evict_slot(tc, bytes);
    uint64_t got = blood_ui_image(tc->host, (uint64_t)(ix + 1u), rgba, bytes, w, h);
    if (got == 0) return 0;
    tc->slots[ix] = (ThumbSlot){
        .used = true,
        .key = key,
        .path_hash = phash,
        .lru_seq = ++tc->lru_clock,
        .w = w,
        .h = h,
    };
    return (uint32_t)got;
}

static void mark_failed_locked(SwitchbladeThumbCache *tc, uint64_t key, uint64_t phash) {
    for (uint32_t i = 0; i < tc->failed_count; i++) {
        if (tc->failed[i].key == key) {
            tc->failed[i].path_hash = phash;
            return;
        }
    }
    if (tc->failed_count < THUMB_INFLIGHT_CAP) {
        tc->failed[tc->failed_count++] = (FailedThumb){ .key = key, .path_hash = phash };
    } else {
        uint32_t slot = tc->failed_next % THUMB_INFLIGHT_CAP;
        tc->failed[slot] = (FailedThumb){ .key = key, .path_hash = phash };
        tc->failed_next = (slot + 1u) % THUMB_INFLIGHT_CAP;
    }
}

static bool is_failed_locked(const SwitchbladeThumbCache *tc, uint64_t key) {
    for (uint32_t i = 0; i < tc->failed_count; i++) {
        if (tc->failed[i].key == key) return true;
    }
    return false;
}

static void evict_failed_path_locked(SwitchbladeThumbCache *tc, uint64_t phash) {
    uint32_t w = 0, next = 0;
    for (uint32_t i = 0; i < tc->failed_count; i++) {
        if (tc->failed[i].path_hash != phash) {
            if (i < tc->failed_next) next++;
            tc->failed[w++] = tc->failed[i];
        }
    }
    tc->failed_count = w;
    tc->failed_next = (w > 0u) ? (next % w) : 0u;
}

static bool mark_inflight_locked(SwitchbladeThumbCache *tc, uint64_t key, uint64_t phash) {
    for (uint32_t i = 0; i < tc->inflight_count; i++) {
        if (tc->inflight_keys[i] == key) return false;
    }
    if (tc->inflight_count >= THUMB_INFLIGHT_CAP) return false;
    tc->inflight_keys[tc->inflight_count] = key;
    tc->inflight_phashes[tc->inflight_count] = phash;
    tc->inflight_count++;
    return true;
}

static bool is_inflight_locked(const SwitchbladeThumbCache *tc, uint64_t key) {
    for (uint32_t i = 0; i < tc->inflight_count; i++) {
        if (tc->inflight_keys[i] == key) return true;
    }
    return false;
}

static void clear_inflight_locked(SwitchbladeThumbCache *tc, uint64_t key) {
    for (uint32_t i = 0; i < tc->inflight_count; i++) {
        if (tc->inflight_keys[i] == key) {
            tc->inflight_count--;
            tc->inflight_keys[i] = tc->inflight_keys[tc->inflight_count];
            tc->inflight_phashes[i] = tc->inflight_phashes[tc->inflight_count];
            return;
        }
    }
}

static ReadyThumb take_ready_locked(SwitchbladeThumbCache *tc, uint32_t ix) {
    ReadyThumb rt = tc->ready[ix];
    tc->ready_count--;
    memmove(&tc->ready[ix], &tc->ready[ix + 1u], (tc->ready_count - ix) * sizeof(ReadyThumb));
    tc->ready[tc->ready_count].rgba = NULL;
    clear_inflight_locked(tc, rt.key);
    return rt;
}

static void release_images_over(SwitchbladeThumbCache *tc, uint64_t bytes) {
    for (uint32_t i = 0; i < THUMB_SLOT_CAP; i++) {
        if (thumb_slot_bytes(&tc->slots[i]) > bytes) release_slot(tc, i);
    }
    pthread_mutex_lock(&tc->mu);
    for (uint32_t i = 0; i < tc->ready_count; ) {
        if ((uint64_t)tc->ready[i].w * tc->ready[i].h * 4u > bytes) {
            free(take_ready_locked(tc, i).rgba);
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&tc->mu);
}

static bool current_thumb(uint64_t key, uint64_t generation) {
    if (!(key & CONTACT_KEY)) return true;
    uint64_t token = key & ~CONTACT_KEY;
    return token == CONTACT_DEMO_TOKEN || (generation && token / CONTACTS_MAX_CARDS == generation);
}

static uint64_t contact_thumb_token(const uint8_t *spec, uint64_t spec_len, bool synthetic) {
    uint64_t token = 0;
    if (spec_len > 19) return 0;
    for (uint64_t i = 0; i < spec_len; i++) {
        if (spec[i] < '0' || spec[i] > '9') return 0;
        token = token * 10 + spec[i] - '0';
    }
    if (!token || token >= CONTACT_KEY || (synthetic != (token == CONTACT_DEMO_TOKEN)) ||
        !current_thumb(CONTACT_KEY | token, switchblade_contacts_generation())) return 0;
    return token;
}

static void discard_stale_contacts(SwitchbladeThumbCache *tc, uint64_t generation) {
    if (tc->contact_generation == generation) return;
    tc->contact_generation = generation;
    for (uint32_t i = 0; i < THUMB_SLOT_CAP; i++) {
        if (tc->slots[i].used && !current_thumb(tc->slots[i].key, generation)) {
            release_slot(tc, i);
        }
    }
    pthread_mutex_lock(&tc->mu);
    uint32_t w = 0, next = 0;
    for (uint32_t i = 0; i < tc->failed_count; i++) {
        if (current_thumb(tc->failed[i].key, generation)) {
            if (i < tc->failed_next) next++;
            tc->failed[w++] = tc->failed[i];
        }
    }
    tc->failed_count = w;
    tc->failed_next = (w > 0u) ? (next % w) : 0u;
    pthread_mutex_unlock(&tc->mu);
}

// Synthetic portrait for offscreen/demo mode. Exercise the same ImageIO
// decoder as real thumbnails without consulting Contacts or a filesystem.
static NSData *demo_contact_image(void) {
    NSImage *image = [NSImage imageWithSize:NSMakeSize(96, 96) flipped:NO drawingHandler:^BOOL(NSRect rect) {
        [NSColor.systemOrangeColor setFill];
        NSRectFill(rect);
        [@"👩🏽‍💻" drawAtPoint:NSMakePoint(6, 5) withAttributes:@{NSFontAttributeName:[NSFont systemFontOfSize:76]}];
        return YES;
    }];
    return image.TIFFRepresentation;
}

static CGImageSourceRef contact_image_source(NSData *data) {
    if (!data.length || data.length > 1024 * 1024) return NULL;
    CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)data,
        (__bridge CFDictionaryRef)@{ (__bridge NSString *)kCGImageSourceShouldCache: @NO });
    if (src && (CGImageSourceGetStatus(src) != kCGImageStatusComplete || !CGImageSourceGetCount(src))) {
        CFRelease(src);
        return NULL;
    }
    return src;
}

static CGImageSourceRef contact_thumb_source(const uint8_t *bytes, size_t len) {
    uint64_t token;
    if (len != sizeof(token)) return NULL;
    memcpy(&token, bytes, sizeof(token));
    return contact_image_source(token == CONTACT_DEMO_TOKEN ? demo_contact_image() : switchblade_contact_thumbnail(token));
}
