// clang -std=c23 -Wall -Wextra -Werror tests/schedule_win_test.c -lole32 -loleaut32 -luuid -lshell32 -o .build/schedule_win_test.exe
// Exercise COM activation, Outlook fetch filtering, and Create Event recurrence without Outlook.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <assert.h>

static int lookups;
static int launches;
static IUnknown *mock_active_app;
static IDispatch *mock_app_ptr;

static HRESULT mock_get_active_object(IUnknown **out) {
    ++lookups;
    if (!mock_active_app) return MK_E_UNAVAILABLE;
    (void)mock_active_app->lpVtbl->AddRef(mock_active_app);
    *out = mock_active_app;
    return S_OK;
}

static HRESULT mock_create_instance(REFCLSID id, LPUNKNOWN outer, DWORD context, REFIID iid,
                                    LPVOID *out) {
    (void)id; (void)outer; (void)context; (void)iid;
    ++launches;
    if (!mock_app_ptr) return REGDB_E_CLASSNOTREG;
    (void)mock_app_ptr->lpVtbl->AddRef(mock_app_ptr);
    *out = mock_app_ptr;
    return S_OK;
}

#define CLSIDFromProgID(name, out) (*(out) = CLSID_NULL, S_OK)
#define GetActiveObject(id, reserved, out) mock_get_active_object(out)
#define CoCreateInstance(id, outer, context, iid, out) \
    mock_create_instance((id), (outer), (context), (iid), (out))
#include "../libs/switchblade_host/win/schedule_win.c"

static_assert(OL_MEETING_CANCELED == 5, "olMeetingCanceled");
static_assert(OL_MEETING_RECEIVED_AND_CANCELED == 7, "olMeetingReceivedAndCanceled");
static_assert(OL_RECUR_DAILY == 0, "olRecursDaily");
static_assert(OL_RECUR_WEEKLY == 1, "olRecursWeekly");
static_assert(OL_RECUR_MONTHLY == 2, "olRecursMonthly");
static_assert(OL_RECUR_YEARLY == 5, "olRecursYearly (3 is olRecursMonthNth)");

uint64_t blood_ui_post_event(uint64_t host, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    (void)host; (void)kind; (void)mods; (void)a; (void)b;
    assert(0);
    return 0;
}

enum {
    MOCK_APP = 1,
    MOCK_SESSION,
    MOCK_FOLDER,
    MOCK_ITEMS,
    MOCK_RANGE,
    MOCK_APPT,
    MOCK_ITEM,
    MOCK_RECUR,
};

enum {
    DID_SESSION = 100,
    DID_GET_DEFAULT_FOLDER,
    DID_NAME,
    DID_ITEMS,
    DID_SORT,
    DID_INCLUDE_RECURRENCES,
    DID_RESTRICT,
    DID_GET_FIRST,
    DID_GET_NEXT,
    DID_CLASS,
    DID_MEETING_STATUS,
    DID_CREATE_ITEM,
    DID_SUBJECT,
    DID_LOCATION,
    DID_BODY,
    DID_START,
    DID_END,
    DID_ALL_DAY,
    DID_GET_RECUR,
    DID_SAVE,
    DID_RECUR_TYPE,
    DID_PATTERN_START,
    DID_INTERVAL,
    DID_NO_END,
    DID_DOW_MASK,
    DID_MONTH_OF_YEAR,
    DID_DAY_OF_MONTH,
};

typedef struct {
    const wchar_t *subject;
    long meeting_status;
    double start_date;
    double end_date;
    bool all_day;
} MockApptSpec;

typedef struct {
    IDispatch disp;
    int kind;
    ULONG refs;
    const MockApptSpec *appt;
} MockDisp;

typedef struct {
    bool got_recur;
    int recur_puts;
    bool has_type;
    long recur_type;
    bool has_start;
    bool has_interval;
    long interval;
    bool has_no_end;
    bool no_end;
    bool has_dow;
    long dow;
    bool has_month;
    long month;
    bool has_day;
    long day;
    int saves;
} MockRec;

#define MOCK_MAX_APPTS 16

static MockDisp g_app, g_session, g_folder, g_items, g_range, g_item, g_recur;
static MockDisp g_appts[MOCK_MAX_APPTS];
static size_t g_appt_count;
static MockDisp *g_filtered[MOCK_MAX_APPTS];
static size_t g_filtered_count;
static size_t g_range_cursor;
static double g_window_from;
static double g_window_to;
static int g_op_seq;
static int g_sort_seq;
static int g_recur_seq;
static int g_restrict_seq;
static wchar_t g_filter[320];
static MockRec g_rec;

static HRESULT STDMETHODCALLTYPE mock_qi(IDispatch *self, REFIID riid, void **out) {
    if (!out) return E_POINTER;
    if (memcmp(riid, &IID_IDispatch, sizeof(IID)) == 0 ||
        memcmp(riid, &IID_IUnknown, sizeof(IID)) == 0) {
        *out = self;
        (void)self->lpVtbl->AddRef(self);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG STDMETHODCALLTYPE mock_addref(IDispatch *self) {
    MockDisp *m = (MockDisp *)self;
    return ++m->refs;
}

static ULONG STDMETHODCALLTYPE mock_release(IDispatch *self) {
    MockDisp *m = (MockDisp *)self;
    assert(m->refs > 0u);
    return --m->refs;
}

static HRESULT STDMETHODCALLTYPE mock_type_count(IDispatch *self, UINT *count) {
    (void)self;
    if (count) *count = 0u;
    return S_OK;
}

static HRESULT STDMETHODCALLTYPE mock_type_info(IDispatch *self, UINT idx, LCID lcid,
                                                ITypeInfo **info) {
    (void)self; (void)idx; (void)lcid;
    if (info) *info = NULL;
    return E_NOTIMPL;
}

static HRESULT STDMETHODCALLTYPE mock_get_ids(IDispatch *self, REFIID riid, LPOLESTR *names,
                                              UINT count, LCID lcid, DISPID *ids) {
    (void)self; (void)riid; (void)lcid;
    if (count != 1u || !names || !names[0] || !ids) return E_INVALIDARG;
    static const struct {
        const wchar_t *name;
        DISPID id;
    } table[] = {
        { L"Session", DID_SESSION },
        { L"GetDefaultFolder", DID_GET_DEFAULT_FOLDER },
        { L"Name", DID_NAME },
        { L"Items", DID_ITEMS },
        { L"Sort", DID_SORT },
        { L"IncludeRecurrences", DID_INCLUDE_RECURRENCES },
        { L"Restrict", DID_RESTRICT },
        { L"GetFirst", DID_GET_FIRST },
        { L"GetNext", DID_GET_NEXT },
        { L"Class", DID_CLASS },
        { L"MeetingStatus", DID_MEETING_STATUS },
        { L"CreateItem", DID_CREATE_ITEM },
        { L"Subject", DID_SUBJECT },
        { L"Location", DID_LOCATION },
        { L"Body", DID_BODY },
        { L"Start", DID_START },
        { L"End", DID_END },
        { L"AllDayEvent", DID_ALL_DAY },
        { L"GetRecurrencePattern", DID_GET_RECUR },
        { L"Save", DID_SAVE },
        { L"RecurrenceType", DID_RECUR_TYPE },
        { L"PatternStartDate", DID_PATTERN_START },
        { L"Interval", DID_INTERVAL },
        { L"NoEndDate", DID_NO_END },
        { L"DayOfWeekMask", DID_DOW_MASK },
        { L"MonthOfYear", DID_MONTH_OF_YEAR },
        { L"DayOfMonth", DID_DAY_OF_MONTH },
    };
    for (size_t i = 0u; i < sizeof(table) / sizeof(table[0]); i++) {
        if (wcscmp(names[0], table[i].name) == 0) {
            ids[0] = table[i].id;
            return S_OK;
        }
    }
    return DISP_E_UNKNOWNNAME;
}

static void mock_ret_disp(VARIANT *out, MockDisp *target) {
    assert(out != NULL);
    V_VT(out) = VT_DISPATCH;
    V_DISPATCH(out) = &target->disp;
    (void)target->disp.lpVtbl->AddRef(&target->disp);
}

static HRESULT STDMETHODCALLTYPE mock_invoke(IDispatch *self, DISPID id, REFIID riid, LCID lcid,
                                             WORD flags, DISPPARAMS *dp, VARIANT *out,
                                             EXCEPINFO *excep, UINT *arg_err) {
    (void)riid; (void)lcid; (void)excep; (void)arg_err;
    MockDisp *m = (MockDisp *)self;
    if (m->kind == MOCK_APP && id == DID_SESSION && (flags & DISPATCH_PROPERTYGET)) {
        mock_ret_disp(out, &g_session);
        return S_OK;
    }
    if (m->kind == MOCK_SESSION && id == DID_GET_DEFAULT_FOLDER && (flags & DISPATCH_METHOD)) {
        assert(dp && dp->cArgs == 1u && dp->rgvarg[0].vt == VT_I4);
        assert(dp->rgvarg[0].lVal == OL_FOLDER_CALENDAR);
        mock_ret_disp(out, &g_folder);
        return S_OK;
    }
    if (m->kind == MOCK_FOLDER && id == DID_NAME && (flags & DISPATCH_PROPERTYGET) && out) {
        V_VT(out) = VT_BSTR;
        V_BSTR(out) = SysAllocString(L"Calendar");
        return S_OK;
    }
    if (m->kind == MOCK_FOLDER && id == DID_ITEMS && (flags & DISPATCH_PROPERTYGET)) {
        mock_ret_disp(out, &g_items);
        return S_OK;
    }
    if ((m->kind == MOCK_ITEMS || m->kind == MOCK_RANGE) && id == DID_SORT &&
        (flags & DISPATCH_METHOD)) {
        assert(dp && dp->cArgs == 1u && V_VT(&dp->rgvarg[0]) == VT_BSTR);
        assert(wcscmp(V_BSTR(&dp->rgvarg[0]), L"[Start]") == 0);
        if (m->kind == MOCK_ITEMS) g_sort_seq = ++g_op_seq;
        return S_OK;
    }
    if ((m->kind == MOCK_ITEMS || m->kind == MOCK_RANGE) && id == DID_INCLUDE_RECURRENCES &&
        (flags & DISPATCH_PROPERTYPUT)) {
        assert(dp && dp->cArgs == 1u && V_VT(&dp->rgvarg[0]) == VT_BOOL);
        assert(V_BOOL(&dp->rgvarg[0]) == VARIANT_TRUE);
        if (m->kind == MOCK_ITEMS) g_recur_seq = ++g_op_seq;
        return S_OK;
    }
    if (m->kind == MOCK_ITEMS && id == DID_RESTRICT && (flags & DISPATCH_METHOD) && out &&
        dp && dp->cArgs == 1u && V_VT(&dp->rgvarg[0]) == VT_BSTR && V_BSTR(&dp->rgvarg[0])) {
        const wchar_t *f = V_BSTR(&dp->rgvarg[0]);
        size_t flen = wcslen(f);
        assert(flen < sizeof(g_filter) / sizeof(g_filter[0]));
        memcpy(g_filter, f, (flen + 1u) * sizeof(wchar_t));
        g_restrict_seq = ++g_op_seq;
        bool overlap = wcsncmp(f, L"[Start] <= '", 12u) == 0 &&
                       wcsstr(f, L"' AND [End] >= '") != NULL;
        bool start_only = !overlap && wcsncmp(f, L"[Start] >= '", 12u) == 0;
        if (!overlap && !start_only) return E_FAIL;
        g_filtered_count = 0u;
        for (size_t i = 0u; i < g_appt_count; i++) {
            const MockApptSpec *a = g_appts[i].appt;
            bool match = overlap
                ? (a->start_date <= g_window_to && a->end_date >= g_window_from)
                : (a->start_date >= g_window_from);
            if (match) g_filtered[g_filtered_count++] = &g_appts[i];
        }
        g_range_cursor = 0u;
        mock_ret_disp(out, &g_range);
        return S_OK;
    }
    if (m->kind == MOCK_RANGE && (id == DID_GET_FIRST || id == DID_GET_NEXT) &&
        (flags & DISPATCH_METHOD) && out) {
        if (id == DID_GET_FIRST) g_range_cursor = 0u;
        if (g_range_cursor >= g_filtered_count) {
            V_VT(out) = VT_EMPTY;
            return S_OK;
        }
        mock_ret_disp(out, g_filtered[g_range_cursor++]);
        return S_OK;
    }
    if (m->kind == MOCK_APPT && m->appt && (flags & DISPATCH_PROPERTYGET) && out) {
        const MockApptSpec *a = m->appt;
        switch (id) {
        case DID_CLASS:
            V_VT(out) = VT_I4;
            V_I4(out) = OL_APPOINTMENT_CLASS;
            return S_OK;
        case DID_MEETING_STATUS:
            V_VT(out) = VT_I4;
            V_I4(out) = a->meeting_status;
            return S_OK;
        case DID_START:
            V_VT(out) = VT_DATE;
            V_DATE(out) = a->start_date;
            return S_OK;
        case DID_END:
            V_VT(out) = VT_DATE;
            V_DATE(out) = a->end_date;
            return S_OK;
        case DID_ALL_DAY:
            V_VT(out) = VT_BOOL;
            V_BOOL(out) = a->all_day ? VARIANT_TRUE : VARIANT_FALSE;
            return S_OK;
        case DID_SUBJECT:
            V_VT(out) = VT_BSTR;
            V_BSTR(out) = SysAllocString(a->subject);
            return S_OK;
        case DID_LOCATION:
        case DID_BODY:
            V_VT(out) = VT_BSTR;
            V_BSTR(out) = SysAllocString(L"");
            return S_OK;
        default:
            break;
        }
    }
    if (m->kind == MOCK_APP && id == DID_CREATE_ITEM && (flags & DISPATCH_METHOD)) {
        assert(dp && dp->cArgs == 1u && dp->rgvarg[0].vt == VT_I4);
        assert(dp->rgvarg[0].lVal == OL_APPOINTMENT_ITEM);
        mock_ret_disp(out, &g_item);
        return S_OK;
    }
    if (m->kind == MOCK_ITEM) {
        if ((flags & DISPATCH_PROPERTYPUT) &&
            (id == DID_SUBJECT || id == DID_START || id == DID_END || id == DID_ALL_DAY)) {
            return S_OK;
        }
        if (id == DID_GET_RECUR && (flags & DISPATCH_METHOD)) {
            g_rec.got_recur = true;
            mock_ret_disp(out, &g_recur);
            return S_OK;
        }
        if (id == DID_SAVE && (flags & DISPATCH_METHOD)) {
            g_rec.saves++;
            return S_OK;
        }
    }
    if (m->kind == MOCK_RECUR && (flags & DISPATCH_PROPERTYPUT)) {
        assert(dp && dp->cArgs == 1u);
        const VARIANT *v = &dp->rgvarg[0];
        // Outlook requires RecurrenceType to be written before any other pattern property.
        if (g_rec.recur_puts == 0) assert(id == DID_RECUR_TYPE);
        g_rec.recur_puts++;
        switch (id) {
        case DID_RECUR_TYPE:
            assert(v->vt == VT_I4);
            g_rec.has_type = true;
            g_rec.recur_type = v->lVal;
            return S_OK;
        case DID_PATTERN_START:
            assert(v->vt == VT_DATE);
            g_rec.has_start = true;
            return S_OK;
        case DID_INTERVAL:
            assert(v->vt == VT_I4);
            g_rec.has_interval = true;
            g_rec.interval = v->lVal;
            return S_OK;
        case DID_NO_END:
            assert(v->vt == VT_BOOL);
            g_rec.has_no_end = true;
            g_rec.no_end = v->boolVal != VARIANT_FALSE;
            return S_OK;
        case DID_DOW_MASK:
            assert(v->vt == VT_I4);
            g_rec.has_dow = true;
            g_rec.dow = v->lVal;
            return S_OK;
        case DID_MONTH_OF_YEAR:
            assert(v->vt == VT_I4);
            g_rec.has_month = true;
            g_rec.month = v->lVal;
            return S_OK;
        case DID_DAY_OF_MONTH:
            assert(v->vt == VT_I4);
            assert(g_rec.has_month);
            g_rec.has_day = true;
            g_rec.day = v->lVal;
            return S_OK;
        default:
            break;
        }
    }
    return DISP_E_MEMBERNOTFOUND;
}

static IDispatchVtbl g_mock_vtbl = {
    .QueryInterface = mock_qi,
    .AddRef = mock_addref,
    .Release = mock_release,
    .GetTypeInfoCount = mock_type_count,
    .GetTypeInfo = mock_type_info,
    .GetIDsOfNames = mock_get_ids,
    .Invoke = mock_invoke,
};

static void test_make_restrict_bounds(void) {
    static const uint64_t k_day_ticks = 864000000000ull;
    SYSTEMTIME before;
    GetLocalTime(&before);
    before.wHour = 0;
    before.wMinute = 0;
    before.wSecond = 0;
    before.wMilliseconds = 0;

    wchar_t filter[320];
    assert(sched_make_restrict(30u, filter, 320u));
    assert(wcsncmp(filter, L"[Start] <= '", 12u) == 0);
    assert(wcsstr(filter, L"' AND [End] >= '") != NULL);
    assert(wcsstr(filter, L"[Start] >=") == NULL);

    SYSTEMTIME after;
    GetLocalTime(&after);
    if (before.wYear == after.wYear && before.wMonth == after.wMonth &&
        before.wDay == after.wDay) {
        FILETIME ft;
        assert(SystemTimeToFileTime(&before, &ft));
        ULARGE_INTEGER u;
        u.LowPart = ft.dwLowDateTime;
        u.HighPart = ft.dwHighDateTime;
        wchar_t fd[80], fc[40], td[80], tc[40], expected[320];
        assert(sched_format_local_bound(u.QuadPart - k_day_ticks, fd, 80, fc, 40));
        assert(sched_format_local_bound(u.QuadPart + 32u * k_day_ticks, td, 80, tc, 40));
        int n = swprintf(expected, 320u, L"[Start] <= '%ls %ls' AND [End] >= '%ls %ls'",
                         td, tc, fd, fc);
        assert(n > 0 && wcscmp(filter, expected) == 0);

        wchar_t capped[320], over[320];
        assert(sched_make_restrict(SCHED_MAX_DAYS, capped, 320u));
        assert(sched_make_restrict(SCHED_MAX_DAYS + 500u, over, 320u));
        assert(wcscmp(capped, over) == 0);
    }

    wchar_t tiny[8];
    assert(!sched_make_restrict(30u, tiny, 8u));
}

static void test_fetch_skips_canceled_and_keeps_ongoing(void) {
    SYSTEMTIME today;
    GetLocalTime(&today);
    today.wHour = 0;
    today.wMinute = 0;
    today.wSecond = 0;
    today.wMilliseconds = 0;
    double midnight = 0.0;
    assert(SystemTimeToVariantTime(&today, &midnight));

    const uint64_t days = 30u;
    g_window_from = midnight - 1.0;
    g_window_to = midnight + (double)(days + 2u);

    const MockApptSpec specs[] = {
        // #662: multi-day ongoing event started 2 days ago, control, past, and beyond horizon.
        { L"EndedEarly", 0, midnight - 3.5, midnight - 1.5, false },
        { L"Workshop", 0, midnight - 1.5, midnight + 2.5, false },
        { L"Control", 0, midnight - 0.5, midnight + 1.5, false },
        // #659: every OlMeetingStatus value (0, 1, 3 kept; 5 and 7 skipped).
        { L"Solo", 0, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"Organized", 1, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"ActiveInvite", 3, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"CanceledByOrg", 5, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"CanceledInvite", 7, midnight + 1.5, midnight + 1.5 + 0.5 / 24.0, false },
        { L"BeyondHorizon", 0, midnight + 40.5, midnight + 40.5 + 1.0 / 24.0, false },
    };

    g_app = (MockDisp){ { &g_mock_vtbl }, MOCK_APP, 1u, NULL };
    g_session = (MockDisp){ { &g_mock_vtbl }, MOCK_SESSION, 1u, NULL };
    g_folder = (MockDisp){ { &g_mock_vtbl }, MOCK_FOLDER, 1u, NULL };
    g_items = (MockDisp){ { &g_mock_vtbl }, MOCK_ITEMS, 1u, NULL };
    g_range = (MockDisp){ { &g_mock_vtbl }, MOCK_RANGE, 1u, NULL };
    g_appt_count = sizeof(specs) / sizeof(specs[0]);
    for (size_t i = 0u; i < g_appt_count; i++) {
        g_appts[i] = (MockDisp){ { &g_mock_vtbl }, MOCK_APPT, 1u, &specs[i] };
    }
    g_op_seq = 0;
    g_sort_seq = 0;
    g_recur_seq = 0;
    g_restrict_seq = 0;
    g_filter[0] = 0;

    mock_active_app = (IUnknown *)&g_app.disp;
    size_t len = 0u;
    char *tsv = sched_fetch_outlook(days, false, &len);
    mock_active_app = NULL;

    assert(tsv && len == strlen(tsv));
    assert(strncmp(tsv, "STATUS\tok\n", 10u) == 0);
    // Outlook requires Sort("[Start]") -> IncludeRecurrences = true -> Restrict(filter).
    assert(g_sort_seq > 0 && g_sort_seq < g_recur_seq && g_recur_seq < g_restrict_seq);
    assert(wcsncmp(g_filter, L"[Start] <= '", 12u) == 0);
    assert(wcsstr(g_filter, L"' AND [End] >= '") != NULL);

    assert(strstr(tsv, "\tWorkshop\t") != NULL);
    assert(strstr(tsv, "\tControl\t") != NULL);
    assert(strstr(tsv, "\tEndedEarly\t") == NULL);
    assert(strstr(tsv, "\tBeyondHorizon\t") == NULL);

    assert(strstr(tsv, "\tSolo\t") != NULL);
    assert(strstr(tsv, "\tOrganized\t") != NULL);
    assert(strstr(tsv, "\tActiveInvite\t") != NULL);
    assert(strstr(tsv, "\tCanceledByOrg\t") == NULL);
    assert(strstr(tsv, "\tCanceledInvite\t") == NULL);

    free(tsv);

    assert(g_app.refs == 1u && g_session.refs == 1u && g_folder.refs == 1u &&
           g_items.refs == 1u && g_range.refs == 1u);
    for (size_t i = 0u; i < g_appt_count; i++) {
        assert(g_appts[i].refs == 1u);
        g_appts[i].appt = NULL;
    }
}

static void run_create(int64_t year, uint64_t month, uint64_t day, uint64_t duration_min,
                       uint64_t recur_packed) {
    g_app = (MockDisp){ { &g_mock_vtbl }, MOCK_APP, 1u, NULL };
    g_session = (MockDisp){ { &g_mock_vtbl }, MOCK_SESSION, 1u, NULL };
    g_folder = (MockDisp){ { &g_mock_vtbl }, MOCK_FOLDER, 1u, NULL };
    g_item = (MockDisp){ { &g_mock_vtbl }, MOCK_ITEM, 1u, NULL };
    g_recur = (MockDisp){ { &g_mock_vtbl }, MOCK_RECUR, 1u, NULL };
    memset(&g_rec, 0, sizeof(g_rec));
    mock_app_ptr = &g_app.disp;

    wchar_t title[] = L"Budget review";
    SchedCreateJob job = {
        .host = 1u,
        .title = title,
        .year = year,
        .month = month,
        .day = day,
        .hour = 11u,
        .minute = 0u,
        .duration_min = duration_min,
        .recur_packed = recur_packed,
    };
    assert(sched_create_outlook(&job) == 0);
    assert(g_rec.saves == 1);
    assert(g_app.refs == 1u && g_session.refs == 1u && g_folder.refs == 1u &&
           g_item.refs == 1u && g_recur.refs == 1u);
    mock_app_ptr = NULL;
}

static void test_create_recurrence(void) {
    // Non-recurring event skips GetRecurrencePattern.
    run_create(2027, 5u, 31u, 60u, 0u);
    assert(!g_rec.got_recur);

    // Daily (1 -> 0), weekly (2 -> 1), monthly (3 -> 2).
    run_create(2027, 5u, 31u, 60u, 1u);
    assert(g_rec.has_type && g_rec.recur_type == 0l);
    assert(g_rec.has_start && g_rec.has_interval && g_rec.interval == 1l);
    assert(g_rec.has_no_end && g_rec.no_end && !g_rec.has_month && !g_rec.has_day);

    run_create(2027, 5u, 31u, 60u, 2u | (0x3eu << 8));
    assert(g_rec.has_type && g_rec.recur_type == 1l);
    assert(g_rec.has_interval && g_rec.interval == 1l);
    assert(g_rec.has_dow && g_rec.dow == 0x3el);

    run_create(2027, 5u, 31u, 60u, 3u);
    assert(g_rec.has_type && g_rec.recur_type == 2l);
    assert(g_rec.has_interval && g_rec.interval == 1l);
    assert(!g_rec.has_month && !g_rec.has_day);

    // Yearly (4 -> olRecursYearly = 5, not olRecursMonthNth = 3); leaves Interval at default.
    run_create(2027, 5u, 31u, 60u, 4u);
    assert(g_rec.has_type && g_rec.recur_type == 5l);
    assert(g_rec.has_start && !g_rec.has_interval);
    assert(g_rec.has_no_end && g_rec.no_end);
    assert(g_rec.has_month && g_rec.month == 5l);
    assert(g_rec.has_day && g_rec.day == 31l);

    // Yearly all-day leap-day event.
    run_create(2028, 2u, 29u, 0u, 4u | (1u << 16));
    assert(g_rec.has_type && g_rec.recur_type == 5l);
    assert(!g_rec.has_interval && g_rec.has_no_end && g_rec.no_end);
    assert(g_rec.has_month && g_rec.month == 2l);
    assert(g_rec.has_day && g_rec.day == 29l);
}

int main(void) {
    size_t len;
    // A closed calendar should leave the last good snapshot alone in the background.
    assert(sched_fetch_outlook(30, false, &len) == NULL);
    assert(len == 0 && lookups == 1 && launches == 0);

    // Explicit requests may try activation, and must tell the user when that fails.
    char *result = sched_fetch_outlook(30, true, &len);
    assert(result && strcmp(result, "STATUS\tunavailable\n") == 0);
    assert(len == strlen(result) && launches == 1);
    free(result);

    test_make_restrict_bounds();
    test_fetch_skips_canceled_and_keeps_ongoing();
    test_create_recurrence();
    return 0;
}
