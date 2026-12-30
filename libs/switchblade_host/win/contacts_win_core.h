// Pure Windows Contacts card parsers (.contact XML and vCard 2.1/3.0) and bounded TSV output.
// No Win32 headers or filesystem access, so tests/contacts_win_core_test.c compiles and runs
// headlessly on any C23 host.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SB_CONTACTS_MAX_BYTES (1024u * 1024u)
#define SB_CONTACTS_MAX_FILES 4096u
#define SB_CONTACTS_MAX_FIELDS 24u
#define SB_CONTACTS_FIELD_MAX 1024u
#define SB_CONTACTS_PATH_MAX 2048u

// ---------------------------------------------------------------------------------------------
// ASCII helpers & bounded UTF-8 output with TSV escaping.
// ---------------------------------------------------------------------------------------------

static inline bool sb_is_ascii_space(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

static inline char sb_ascii_lower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static inline bool sb_ascii_ieq_n(const char *a, size_t n, const char *b) {
    if (!a || !b) return false;
    for (size_t i = 0u; i < n; i++) {
        if (!b[i] || sb_ascii_lower_ch(a[i]) != sb_ascii_lower_ch(b[i])) return false;
    }
    return b[n] == 0;
}

static inline bool sb_ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    return sb_ascii_ieq_n(a, strlen(a), b);
}

static inline int sb_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

typedef struct {
    char  *p;
    size_t n;
    size_t cap;
    bool   overflow;
} SbOut;

static inline void sb_out_init(SbOut *o) {
    o->p = NULL;
    o->n = 0u;
    o->cap = 0u;
    o->overflow = false;
}

static inline void sb_out_reserve(SbOut *o, size_t add) {
    if (o->overflow) return;
    if (add > SB_CONTACTS_MAX_BYTES - 1u || o->n > SB_CONTACTS_MAX_BYTES - 1u - add) {
        o->overflow = true;
        return;
    }
    size_t need = o->n + add + 1u;
    if (need <= o->cap) return;
    size_t cap = o->cap ? o->cap : 4096u;
    while (cap < need) cap *= 2u;
    char *q = (char *)realloc(o->p, cap);
    if (!q) {
        o->overflow = true;
        return;
    }
    o->p = q;
    o->cap = cap;
}

static inline void sb_out_bytes(SbOut *o, const char *s, size_t n) {
    if (!s || n == 0u) return;
    sb_out_reserve(o, n);
    if (o->overflow) return;
    memcpy(o->p + o->n, s, n);
    o->n += n;
    o->p[o->n] = 0;
}

static inline void sb_out_cstr(SbOut *o, const char *s) {
    if (s) sb_out_bytes(o, s, strlen(s));
}

static inline void sb_out_byte(SbOut *o, char c) {
    sb_out_bytes(o, &c, 1u);
}

// One TSV field: backslash, tab, and line breaks are escaped exactly like g2_tsv_escape.
static inline void sb_out_tsv(SbOut *o, const char *s) {
    if (!s) return;
    for (const unsigned char *q = (const unsigned char *)s; *q; q++) {
        switch (*q) {
            case '\\': sb_out_cstr(o, "\\\\"); break;
            case '\t': sb_out_cstr(o, "\\t"); break;
            case '\n': sb_out_cstr(o, "\\n"); break;
            case '\r': sb_out_cstr(o, "\\r"); break;
            default: sb_out_byte(o, (char)*q); break;
        }
    }
}

static inline void sb_copy_text(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0u) return;
    dst[0] = 0;
    if (!src) return;
    size_t n = strlen(src);
    if (n >= cap) n = cap - 1u;
    memcpy(dst, src, n);
    dst[n] = 0;
}

static inline void sb_lower_ascii(char *s) {
    if (!s) return;
    for (; *s; s++) *s = sb_ascii_lower_ch(*s);
}

// ---------------------------------------------------------------------------------------------
// Minimal, tolerant Windows Contacts XML reader (no external entities, no document mutation).
// ---------------------------------------------------------------------------------------------

static inline bool sb_xml_local_eq(const char *name, size_t n, const char *local) {
    const char *colon = (const char *)memchr(name, ':', n);
    const char *start = colon ? colon + 1 : name;
    size_t m = n - (size_t)(start - name);
    size_t want = strlen(local);
    return m == want && memcmp(start, local, want) == 0;
}

// Finds the next non-self-closing opening or closing tag whose local name is local; returns the
// position just after its '>' and, when tag_start is non-NULL, the '<' that starts it.
static inline const char *sb_xml_find_tag(const char *from, const char *end, const char *local, bool closing, const char **tag_start) {
    const char *p = from;
    while (p && p < end) {
        const char *lt = (const char *)memchr(p, '<', (size_t)(end - p));
        if (!lt || lt + 1 >= end) return NULL;
        if (lt[1] == '!' || lt[1] == '?') {
            const char *gt = (const char *)memchr(lt, '>', (size_t)(end - lt));
            if (!gt) return NULL;
            p = gt + 1;
            continue;
        }
        bool is_close = lt[1] == '/';
        const char *q = lt + (is_close ? 2 : 1);
        const char *name = q;
        while (q < end && *q && *q != '>' && *q != '/' && !sb_is_ascii_space((unsigned char)*q)) q++;
        const char *gt = (const char *)memchr(q, '>', (size_t)(end - q));
        if (!gt) return NULL;
        if (!closing && !is_close && gt > lt && gt[-1] == '/') {
            p = gt + 1;
            continue;
        }
        if (is_close == closing && sb_xml_local_eq(name, (size_t)(q - name), local)) {
            if (tag_start) *tag_start = lt;
            return gt + 1;
        }
        p = gt + 1;
    }
    return NULL;
}

// Returns the body between <local> and </local>; body_end is the '<' of the closing tag.
static inline const char *sb_xml_block(const char *from, const char *end, const char *local, const char **body_end) {
    const char *open_start = NULL;
    const char *body = sb_xml_find_tag(from, end, local, false, &open_start);
    if (!body) return NULL;
    const char *close_start = NULL;
    if (!sb_xml_find_tag(body, end, local, true, &close_start)) return NULL;
    if (body_end) *body_end = close_start;
    return body;
}

static inline size_t sb_entity_decode(const char *ent, size_t n, char u[4]) {
    if (n == 0u) return 0u;
    if (ent[0] == '#') {
        unsigned long cp = 0;
        if (n > 2u && (ent[1] == 'x' || ent[1] == 'X')) {
            for (size_t i = 2u; i < n; i++) {
                int d = sb_hex_digit(ent[i]);
                if (d < 0 || cp > 0x10FFFFu / 16u) return 0u;
                cp = cp * 16u + (unsigned)d;
            }
        } else {
            for (size_t i = 1u; i < n; i++) {
                char c = ent[i];
                if (c < '0' || c > '9' || cp > 0x10FFFFu / 10u) return 0u;
                cp = cp * 10u + (unsigned)(c - '0');
            }
        }
        if (cp == 0u || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return 0u;
        if (cp < 0x80u) { u[0] = (char)cp; return 1u; }
        if (cp < 0x800u) { u[0] = (char)(0xC0u | (cp >> 6)); u[1] = (char)(0x80u | (cp & 0x3Fu)); return 2u; }
        if (cp < 0x10000u) { u[0] = (char)(0xE0u | (cp >> 12)); u[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu)); u[2] = (char)(0x80u | (cp & 0x3Fu)); return 3u; }
        u[0] = (char)(0xF0u | (cp >> 18)); u[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu)); u[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu)); u[3] = (char)(0x80u | (cp & 0x3Fu));
        return 4u;
    }
    if (n == 3u && memcmp(ent, "amp", 3u) == 0) { u[0] = '&'; return 1u; }
    if (n == 2u && memcmp(ent, "lt", 2u) == 0) { u[0] = '<'; return 1u; }
    if (n == 2u && memcmp(ent, "gt", 2u) == 0) { u[0] = '>'; return 1u; }
    if (n == 4u && memcmp(ent, "quot", 4u) == 0) { u[0] = '"'; return 1u; }
    if (n == 4u && memcmp(ent, "apos", 4u) == 0) { u[0] = '\''; return 1u; }
    return 0u;
}

static inline char *sb_xml_text_range(const char *from, const char *end) {
    SbOut o;
    sb_out_init(&o);
    const char *p = from;
    bool pending_space = false;
    while (p < end) {
        if (*p == '<') {
            const char *gt = (const char *)memchr(p, '>', (size_t)(end - p));
            if (!gt) break;
            p = gt + 1;
            continue;
        }
        if (*p == '&') {
            const char *semi = (const char *)memchr(p, ';', (size_t)(end - p));
            if (semi) {
                char u[4];
                size_t un = sb_entity_decode(p + 1, (size_t)(semi - p - 1u), u);
                if (un == 1u && sb_is_ascii_space((unsigned char)u[0])) {
                    if (o.n > 0u) pending_space = true;
                } else if (un > 0u) {
                    if (pending_space) {
                        sb_out_byte(&o, ' ');
                        pending_space = false;
                    }
                    sb_out_bytes(&o, u, un);
                }
                p = semi + 1;
                continue;
            }
        }
        unsigned char c = (unsigned char)*p;
        if (sb_is_ascii_space(c)) {
            if (o.n > 0u) pending_space = true;
        } else {
            if (pending_space) {
                sb_out_byte(&o, ' ');
                pending_space = false;
            }
            sb_out_byte(&o, (char)c);
        }
        p++;
    }
    return o.p ? o.p : NULL;
}

static inline char *sb_xml_text_in(const char *from, const char *end, const char *local) {
    const char *body_end = NULL;
    const char *body = sb_xml_block(from, end, local, &body_end);
    if (!body) return NULL;
    return sb_xml_text_range(body, body_end);
}

static inline char *sb_xml_text_first(const char *from, const char *end, const char *primary, const char *fallback) {
    char *v = sb_xml_text_in(from, end, primary);
    if (v && v[0]) return v;
    free(v);
    return sb_xml_text_in(from, end, fallback);
}

// Reads the first descriptive <Label> (skipping Preferred/Voice modifiers), falling back to <Type>.
static inline void sb_xml_pick_label(const char *body, const char *end, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = 0;
    const char *cur = body;
    const char *lbl_end = NULL;
    const char *lbl = NULL;
    while ((lbl = sb_xml_block(cur, end, "Label", &lbl_end)) != NULL) {
        char *v = sb_xml_text_range(lbl, lbl_end);
        char tmp[64];
        sb_copy_text(tmp, sizeof(tmp), v);
        free(v);
        sb_lower_ascii(tmp);
        if (tmp[0] && strcmp(tmp, "preferred") != 0 && strcmp(tmp, "voice") != 0) {
            sb_copy_text(out, cap, tmp);
            return;
        }
        cur = lbl_end;
    }
    char *typ = sb_xml_text_in(body, end, "Type");
    sb_copy_text(out, cap, typ);
    free(typ);
    sb_lower_ascii(out);
}

// ---------------------------------------------------------------------------------------------
// Shared card model and TSV emission.
// ---------------------------------------------------------------------------------------------

static inline void sb_parse_birthday_text(const char *v, int *year, int *month, int *day) {
    *year = 0;
    *month = 0;
    *day = 0;
    if (!v) return;
    int digits[16];
    int n = 0;
    for (const char *p = v; *p && n < 16; p++) {
        if (*p >= '0' && *p <= '9') digits[n++] = *p - '0';
        else if (*p == 'T' || *p == 't') break;
    }
    if (n >= 8) {
        *year = digits[0] * 1000 + digits[1] * 100 + digits[2] * 10 + digits[3];
        *month = digits[4] * 10 + digits[5];
        *day = digits[6] * 10 + digits[7];
    } else if (n >= 4) {
        *month = digits[0] * 10 + digits[1];
        *day = digits[2] * 10 + digits[3];
    }
    if (*month < 1 || *month > 12 || *day < 1 || *day > 31) {
        *year = 0; *month = 0; *day = 0;
    }
}

typedef struct {
    char label[64];
    char value[SB_CONTACTS_FIELD_MAX];
} SbField;

typedef struct {
    char fn[512];
    char given[256];
    char family[256];
    char nick[256];
    char org[512];
    char title[256];
    int  year;
    int  month;
    int  day;
    SbField *emails;
    SbField *phones;
    SbField *addresses;
    int n_emails;
    int n_phones;
    int n_addresses;
} SbCard;

static inline void sb_card_free(SbCard *c) {
    if (!c) return;
    free(c->emails);
    free(c->phones);
    free(c->addresses);
    free(c);
}

static inline SbCard *sb_card_alloc(void) {
    SbCard *c = (SbCard *)calloc(1u, sizeof(SbCard));
    if (!c) return NULL;
    c->emails = (SbField *)calloc(SB_CONTACTS_MAX_FIELDS, sizeof(SbField));
    c->phones = (SbField *)calloc(SB_CONTACTS_MAX_FIELDS, sizeof(SbField));
    c->addresses = (SbField *)calloc(SB_CONTACTS_MAX_FIELDS, sizeof(SbField));
    if (!c->emails || !c->phones || !c->addresses) {
        sb_card_free(c);
        return NULL;
    }
    return c;
}

static inline void sb_card_reset(SbCard *c) {
    memset(c->fn, 0, sizeof(c->fn));
    memset(c->given, 0, sizeof(c->given));
    memset(c->family, 0, sizeof(c->family));
    memset(c->nick, 0, sizeof(c->nick));
    memset(c->org, 0, sizeof(c->org));
    memset(c->title, 0, sizeof(c->title));
    c->year = 0; c->month = 0; c->day = 0;
    c->n_emails = 0; c->n_phones = 0; c->n_addresses = 0;
    if (c->emails) memset(c->emails, 0, SB_CONTACTS_MAX_FIELDS * sizeof(SbField));
    if (c->phones) memset(c->phones, 0, SB_CONTACTS_MAX_FIELDS * sizeof(SbField));
    if (c->addresses) memset(c->addresses, 0, SB_CONTACTS_MAX_FIELDS * sizeof(SbField));
}

static inline void sb_out_fields(SbOut *out, const char *tag, const SbField *fields, int count) {
    for (int i = 0; i < count; i++) {
        sb_out_cstr(out, tag);
        sb_out_tsv(out, fields[i].label);
        sb_out_byte(out, '\t');
        sb_out_tsv(out, fields[i].value);
        sb_out_byte(out, '\n');
    }
}

static inline void sb_out_contact(SbOut *out, const SbCard *c, const char *open_path, int card_index, bool vcard) {
    if (!open_path || !open_path[0]) return;
    if (out->overflow || out->n > SB_CONTACTS_MAX_BYTES - 8192u) return;

    sb_out_cstr(out, "C\t");
    sb_out_tsv(out, open_path);
    if (vcard && card_index > 0) {
        char suffix[24];
        snprintf(suffix, sizeof(suffix), "#%d", card_index + 1);
        sb_out_cstr(out, suffix);
    }
    sb_out_byte(out, '\t'); sb_out_tsv(out, c->fn);
    sb_out_byte(out, '\t'); sb_out_tsv(out, c->given);
    sb_out_byte(out, '\t'); sb_out_tsv(out, c->family);
    sb_out_byte(out, '\t'); sb_out_tsv(out, c->nick);
    sb_out_byte(out, '\t'); sb_out_tsv(out, c->org);
    sb_out_byte(out, '\t'); sb_out_tsv(out, c->title);
    char nums[96];
    snprintf(nums, sizeof(nums), "\t%d\t%d\t%d\t", c->year, c->month, c->day);
    sb_out_cstr(out, nums);
    sb_out_tsv(out, open_path);
    sb_out_byte(out, '\n');

    sb_out_fields(out, "E\t", c->emails, c->n_emails);
    sb_out_fields(out, "P\t", c->phones, c->n_phones);
    sb_out_fields(out, "A\t", c->addresses, c->n_addresses);
}

static inline void sb_add_field(SbField *fields, int *count, const char *label, const char *value) {
    if (!fields || !count || *count >= (int)SB_CONTACTS_MAX_FIELDS || !value || !value[0]) return;
    SbField *f = &fields[*count];
    sb_copy_text(f->label, sizeof(f->label), label ? label : "");
    sb_copy_text(f->value, sizeof(f->value), value);
    (*count)++;
}

static inline void sb_add_address(SbCard *c, const char *label, const char *street, const char *city,
                                  const char *state, const char *postal, const char *country) {
    SbOut addr;
    sb_out_init(&addr);
    if (street && street[0]) sb_out_cstr(&addr, street);
    if ((city && city[0]) || (state && state[0]) || (postal && postal[0])) {
        if (addr.n > 0u) sb_out_byte(&addr, '\n');
        if (city && city[0]) sb_out_cstr(&addr, city);
        if (state && state[0]) {
            if (city && city[0]) sb_out_cstr(&addr, ", ");
            sb_out_cstr(&addr, state);
        }
        if (postal && postal[0]) {
            if (addr.n > 0u) sb_out_byte(&addr, ' ');
            sb_out_cstr(&addr, postal);
        }
    }
    if (country && country[0]) {
        if (addr.n > 0u) sb_out_byte(&addr, '\n');
        sb_out_cstr(&addr, country);
    }
    sb_add_field(c->addresses, &c->n_addresses, label, addr.p ? addr.p : "");
    free(addr.p);
}

// ---------------------------------------------------------------------------------------------
// Windows Contact Schema (.contact) XML parser.
// ---------------------------------------------------------------------------------------------

static inline void sb_contact_from_xml(const char *doc, const char *open_path, SbOut *out) {
    const char *end = doc + strlen(doc);
    SbCard *c = sb_card_alloc();
    if (!c) return;

    char *v = sb_xml_text_in(doc, end, "FormattedName");
    sb_copy_text(c->fn, sizeof(c->fn), v); free(v);
    v = sb_xml_text_in(doc, end, "GivenName");
    sb_copy_text(c->given, sizeof(c->given), v); free(v);
    v = sb_xml_text_in(doc, end, "FamilyName");
    sb_copy_text(c->family, sizeof(c->family), v); free(v);
    v = sb_xml_text_first(doc, end, "NickName", "Nickname");
    sb_copy_text(c->nick, sizeof(c->nick), v); free(v);

    const char *cur = doc;
    const char *body = NULL;
    const char *close_start = NULL;
    while ((body = sb_xml_block(cur, end, "Position", &close_start)) != NULL) {
        if (!c->org[0]) {
            v = sb_xml_text_first(body, close_start, "Company", "Organization");
            sb_copy_text(c->org, sizeof(c->org), v); free(v);
        }
        if (!c->title[0]) {
            v = sb_xml_text_in(body, close_start, "JobTitle");
            sb_copy_text(c->title, sizeof(c->title), v); free(v);
        }
        if (c->org[0] && c->title[0]) break;
        cur = close_start;
    }
    if (!c->org[0] || !c->title[0]) {
        const char *org_end = NULL;
        const char *org = sb_xml_block(doc, end, "Organization", &org_end);
        if (org) {
            if (!c->org[0]) {
                v = sb_xml_text_in(org, org_end, "Name");
                if ((!v || !v[0]) && !memchr(org, '<', (size_t)(org_end - org))) {
                    free(v);
                    v = sb_xml_text_range(org, org_end);
                }
                sb_copy_text(c->org, sizeof(c->org), v); free(v);
            }
            if (!c->title[0]) {
                v = sb_xml_text_in(org, org_end, "Title");
                sb_copy_text(c->title, sizeof(c->title), v); free(v);
            }
        }
    }

    cur = doc;
    while ((body = sb_xml_block(cur, end, "EmailAddress", &close_start)) != NULL) {
        v = sb_xml_text_in(body, close_start, "Address");
        char label[64];
        sb_xml_pick_label(body, close_start, label, sizeof(label));
        if (!label[0] || strcmp(label, "smtp") == 0) sb_copy_text(label, sizeof(label), "email");
        sb_add_field(c->emails, &c->n_emails, label, v);
        free(v);
        cur = close_start;
    }

    cur = doc;
    while ((body = sb_xml_block(cur, end, "PhoneNumber", &close_start)) != NULL) {
        v = sb_xml_text_in(body, close_start, "Number");
        char label[64];
        sb_xml_pick_label(body, close_start, label, sizeof(label));
        if (strcmp(label, "cell") == 0) sb_copy_text(label, sizeof(label), "mobile");
        sb_add_field(c->phones, &c->n_phones, label, v);
        free(v);
        cur = close_start;
    }

    cur = doc;
    while ((body = sb_xml_block(cur, end, "PhysicalAddress", &close_start)) != NULL) {
        char label[64];
        sb_xml_pick_label(body, close_start, label, sizeof(label));
        if (!label[0]) sb_copy_text(label, sizeof(label), "address");
        char *street = sb_xml_text_in(body, close_start, "Street");
        char *city = sb_xml_text_first(body, close_start, "Locality", "City");
        char *state = sb_xml_text_first(body, close_start, "Region", "State");
        char *postal = sb_xml_text_in(body, close_start, "PostalCode");
        char *country = sb_xml_text_in(body, close_start, "Country");
        sb_add_address(c, label, street, city, state, postal, country);
        free(street); free(city); free(state); free(postal); free(country);
        cur = close_start;
    }

    cur = doc;
    while ((body = sb_xml_block(cur, end, "Date", &close_start)) != NULL) {
        bool is_bday = false;
        const char *lcur = body;
        const char *lend = NULL;
        const char *lbl = NULL;
        while ((lbl = sb_xml_block(lcur, close_start, "Label", &lend)) != NULL) {
            char *lt = sb_xml_text_range(lbl, lend);
            if (lt && sb_ascii_ieq(lt, "wab:Birthday")) is_bday = true;
            free(lt);
            if (is_bday) break;
            lcur = lend;
        }
        if (is_bday) {
            v = sb_xml_text_in(body, close_start, "Value");
            sb_parse_birthday_text(v, &c->year, &c->month, &c->day);
            free(v);
            if (c->month > 0) break;
        }
        cur = close_start;
    }
    if (c->month == 0) {
        v = sb_xml_text_in(doc, end, "Birthday");
        sb_parse_birthday_text(v, &c->year, &c->month, &c->day);
        free(v);
    }

    sb_out_contact(out, c, open_path, 0, false);
    sb_card_free(c);
}

#include "contacts_win_vcard.h"
