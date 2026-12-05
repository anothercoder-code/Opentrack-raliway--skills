/* #53 reviewed fixtures. Include after native_protim_filter.inc. The dedicated
 * alert handler must precede the GModel and generic alert handlers. */
static const char g_protim_roundtrip_source_sha[] =
    "8d6fb0f66a9e54ec09eb455c8cdb8d2f017a3bc01e6ceb288d3b4c05241cf5c7";
static const char g_protim_roundtrip_filtered_sha[] =
    "02f9521e6af849bc378e34520c860e33e488a89387476ad7440e30a1823b573b";
static const char g_protim_roundtrip_midnight_filtered_sha[] =
    "0b48e3264576e9b7844611fe0973a0fee7de941d81fd855276e734ff23c41319";
static const char g_protim_dated_legacy_sha[] =
    "2472b6690b344bbc1cbe8b1e2f1836127d01954a871abdc496390ff33067f6f4";
static const char g_protim_dated_legacy_overlay_sha[] =
    "c511c68b7918ee3ab0f1d1fd999e8a63f2ba4dc0a38aad081a447b8e28347093";
static const char g_protim_dated_legacy_batch_sha[] =
    "6da232b73f67cd8bfe629f9ffedf3f1240502861803ad9b93f442faca3f6141b";
static const char g_protim_dated_legacy_day_sha[] =
    "9924fd9fc8558660a4fe07f5f2457f87acef996f6b32f439ab445cf776e43e17";
static const char g_protim_dated_vendor_sha[] =
    "a007afc385d401058f56df3b4684eee92458c83fe83cb5465ef6efdeaba1aaa0";
static const char g_protim_dated_pass_carry_sha[] =
    "02aed2cf5fa76d0fc639a36d68f5965539295f2ffd0fa314476a002774521cff";
static const char g_protim_dated_pass_carry_control_sha[] =
    "b07158c6cd6d82469f5c83817eaca0ef07e632632813aacb879aed81b4bdb6f3";

typedef struct {
    const char *clock, *sha;
    float saved_arrival_s;
} RbProtimMidnightCase;

/* Exact variants of the accepted single-course PIF with its final THD and TMV clocks changed. */
static const RbProtimMidnightCase g_protim_midnight_cases[] = {
    {"23:59:59", "3a63d4554673382e21f1c80713caa5936b8b0e47ef48053fe72257c591208d4c", 86399.0f},
    {"24:00:00", "d4811204bb2be2068d25ba307fcb2be6c1b277a9e4793d1555e8b7aab196088e", 0.0f},
    {"24:00:01", "bfcdc334baa5f3b028cf4f701d1839e30fa65f5589400ea41d6ca4c3fd430d7a", 86401.0f}
};

enum {
    RB_PROTIM_NO_REMOVE, RB_PROTIM_NO_CREATE, RB_PROTIM_SKIP, RB_PROTIM_SUMMARY
};

#define RB_PROTIM_MAX_COURSES 10u
#define RB_PROTIM_MAX_PROMPTS (3u + RB_PROTIM_MAX_COURSES)
#define RB_PROTIM_MAX_ROUNDTRIP_ROWS 100u

static const char *const g_protim_roundtrip_prompt_names[] = {
    "no_remove", "no_create", "skip_conflict", "summary"
};
static const char *const g_protim_authored_courses[] = {"PIF804"};
static const char *const g_protim_authored_midnight_courses[] = {"PIF808"};
static const char *const g_protim_dated_courses[] = {"1F04AA"};
static const char *const g_protim_dated_batch_courses[] = {"1F03AA", "1F05BB"};
static const char *const g_protim_dated_day_courses[] = {
    "1E00AA", "1F00AA", "1E01AA", "1E02AA", "1E03AA", "1E04AA", "1F01AA", "1F02AA", "1F03AA", "1F05BB"
};
static const char *const g_protim_pass_carry_courses[] = {"PIF804", "PIF805"};
typedef struct {
    const char *key, *station;
    float arrival_s, departure_s, wait_s;
    int stop;
} RbProtimRoundtripExpected;

static const RbProtimRoundtripExpected g_protim_roundtrip_authored[] = {
    {"PIF804#0", "West",     -1.0f, 85080.0f,   0.0f, 0},
    {"PIF804#1", "PLAT",  85330.0f, 85570.0f, 240.0f, 1},
    {"PIF804#2", "East",  85860.0f,    -1.0f,   0.0f, 1}
};

static const RbProtimRoundtripExpected g_protim_roundtrip_authored_midnight[] = {
    {"PIF808#0", "West",     -1.0f, 85080.0f,   0.0f, 0},
    {"PIF808#1", "PLAT",  85330.0f, 85570.0f, 240.0f, 1},
    {"PIF808#2", "East",  87600.0f,    -1.0f,   0.0f, 1}
};

enum { RB_PROTIM_PASS_CARRY_ROW = 4u };

static const RbProtimRoundtripExpected g_protim_roundtrip_pass_carry[] = {
    {"PIF804#0", "EA",      -1.0f, 32400.0f,  0.0f, 0},
    {"PIF804#1", "RDG",  33000.0f, 33060.0f, 60.0f, 1},
    {"PIF804#2", "WB",   33600.0f,    -1.0f,  0.0f, 1},
    {"PIF805#0", "EA",      -1.0f, 36000.0f,  0.0f, 0},
    {"PIF805#1", "RDG",     -1.0f, 36600.0f,  0.0f, 0},
    {"PIF805#2", "WB",   37200.0f,    -1.0f,  0.0f, 1}
};

static const RbProtimRoundtripExpected g_protim_roundtrip_dated_legacy[] = {
    {"1F04AA#0", "SWANSEA",     -1.0f, 48600.0f,  0.0f, 0},
    {"1F04AA#1", "SWANSLE",     -1.0f, 48720.0f,  0.0f, 0},
    {"1F04AA#2", "NEATH",    49200.0f, 49260.0f, 60.0f, 1},
    {"1F04AA#3", "PTALBOT",  49620.0f, 49680.0f, 60.0f, 1},
    {"1F04AA#4", "MRGMMJN",     -1.0f, 49920.0f,  0.0f, 0},
    {"1F04AA#5", "STORMY",      -1.0f, 50130.0f,  0.0f, 0},
    {"1F04AA#6", "BRGEND",   50340.0f, 50400.0f, 60.0f, 1},
    {"1F04AA#7", "PONYCLN",     -1.0f, 50910.0f,  0.0f, 0},
    {"1F04AA#8", "LCKWTHJ",     -1.0f, 51390.0f,  0.0f, 0},
    {"1F04AA#9", "CRDFCEN",  51540.0f,    -1.0f,  0.0f, 1}
};

/* Overlay from the reviewed dated fixture, with planned clocks five minutes later. */
static const RbProtimRoundtripExpected g_protim_roundtrip_dated_legacy_overlay[] = {
    {"1F04AA#0", "SWANSEA",     -1.0f, 48900.0f,  0.0f, 0},
    {"1F04AA#1", "SWANSLE",     -1.0f, 49020.0f,  0.0f, 0},
    {"1F04AA#2", "NEATH",    49500.0f, 49560.0f, 60.0f, 1},
    {"1F04AA#3", "PTALBOT",  49920.0f, 49980.0f, 60.0f, 1},
    {"1F04AA#4", "MRGMMJN",     -1.0f, 50220.0f,  0.0f, 0},
    {"1F04AA#5", "STORMY",      -1.0f, 50430.0f,  0.0f, 0},
    {"1F04AA#6", "BRGEND",   50640.0f, 50700.0f, 60.0f, 1},
    {"1F04AA#7", "PONYCLN",     -1.0f, 51210.0f,  0.0f, 0},
    {"1F04AA#8", "LCKWTHJ",     -1.0f, 51690.0f,  0.0f, 0},
    {"1F04AA#9", "CRDFCEN",  51840.0f,    -1.0f,  0.0f, 1}
};

static const RbProtimRoundtripExpected g_protim_roundtrip_dated_legacy_batch[] = {
    {"1F03AA#0", "SWANSEA",     -1.0f, 45000.0f,  0.0f, 0},
    {"1F03AA#1", "SWANSLE",     -1.0f, 45120.0f,  0.0f, 0},
    {"1F03AA#2", "NEATH",    45600.0f, 45660.0f, 60.0f, 1},
    {"1F03AA#3", "PTALBOT",  46020.0f, 46080.0f, 60.0f, 1},
    {"1F03AA#4", "MRGMMJN",     -1.0f, 46320.0f,  0.0f, 0},
    {"1F03AA#5", "STORMY",      -1.0f, 46530.0f,  0.0f, 0},
    {"1F03AA#6", "BRGEND",   46740.0f, 46800.0f, 60.0f, 1},
    {"1F03AA#7", "PONYCLN",     -1.0f, 47310.0f,  0.0f, 0},
    {"1F03AA#8", "LCKWTHJ",     -1.0f, 47790.0f,  0.0f, 0},
    {"1F03AA#9", "CRDFCEN",  47940.0f,    -1.0f,  0.0f, 1},
    {"1F05BB#0", "SWANSEA",     -1.0f, 48780.0f,  0.0f, 0},
    {"1F05BB#1", "SWANSLE",     -1.0f, 48900.0f,  0.0f, 0},
    {"1F05BB#2", "NEATH",    49380.0f, 49440.0f, 60.0f, 1},
    {"1F05BB#3", "PTALBOT",  49800.0f, 49860.0f, 60.0f, 1},
    {"1F05BB#4", "MRGMMJN",     -1.0f, 50100.0f,  0.0f, 0},
    {"1F05BB#5", "STORMY",      -1.0f, 50310.0f,  0.0f, 0},
    {"1F05BB#6", "BRGEND",   50520.0f, 50580.0f, 60.0f, 1},
    {"1F05BB#7", "PONYCLN",     -1.0f, 51090.0f,  0.0f, 0},
    {"1F05BB#8", "LCKWTHJ",     -1.0f, 51570.0f,  0.0f, 0},
    {"1F05BB#9", "CRDFCEN",  51720.0f,    -1.0f,  0.0f, 1}
};

/* In the reviewed 2023-05-05 table, each direction has one relative schedule. */
#define RB_PROTIM_DAY_FROM_CARDIFF(course, start) \
    {course "#0", "CRDFCEN",          -1.0f, (start),           0.0f, 0}, \
    {course "#1", "LCKWTHJ",          -1.0f, (start) +  120.0f, 0.0f, 0}, \
    {course "#2", "PONYCLN",          -1.0f, (start) +  660.0f, 0.0f, 0}, \
    {course "#3", "BRGEND", (start) + 1110.0f, (start) + 1170.0f, 60.0f, 1}, \
    {course "#4", "STORMY",           -1.0f, (start) + 1440.0f, 0.0f, 0}, \
    {course "#5", "MRGMMJN",          -1.0f, (start) + 1590.0f, 0.0f, 0}, \
    {course "#6", "PTALBOT", (start) + 1800.0f, (start) + 1860.0f, 60.0f, 1}, \
    {course "#7", "NEATH",   (start) + 2220.0f, (start) + 2280.0f, 60.0f, 1}, \
    {course "#8", "SWANSLE",          -1.0f, (start) + 2820.0f, 0.0f, 0}, \
    {course "#9", "SWANSEA", (start) + 2940.0f,          -1.0f,  0.0f, 1}

#define RB_PROTIM_DAY_FROM_SWANSEA(course, start) \
    {course "#0", "SWANSEA",          -1.0f, (start),           0.0f, 0}, \
    {course "#1", "SWANSLE",          -1.0f, (start) +  120.0f, 0.0f, 0}, \
    {course "#2", "NEATH",   (start) + 600.0f, (start) +  660.0f, 60.0f, 1}, \
    {course "#3", "PTALBOT", (start) + 1020.0f, (start) + 1080.0f, 60.0f, 1}, \
    {course "#4", "MRGMMJN",          -1.0f, (start) + 1320.0f, 0.0f, 0}, \
    {course "#5", "STORMY",           -1.0f, (start) + 1530.0f, 0.0f, 0}, \
    {course "#6", "BRGEND", (start) + 1740.0f, (start) + 1800.0f, 60.0f, 1}, \
    {course "#7", "PONYCLN",          -1.0f, (start) + 2310.0f, 0.0f, 0}, \
    {course "#8", "LCKWTHJ",          -1.0f, (start) + 2790.0f, 0.0f, 0}, \
    {course "#9", "CRDFCEN", (start) + 2940.0f,          -1.0f,  0.0f, 1}

static const RbProtimRoundtripExpected g_protim_roundtrip_dated_legacy_day[] = {
    RB_PROTIM_DAY_FROM_CARDIFF("1E00AA", 32400.0f),
    RB_PROTIM_DAY_FROM_SWANSEA("1F00AA", 34200.0f),
    RB_PROTIM_DAY_FROM_CARDIFF("1E01AA", 36000.0f),
    RB_PROTIM_DAY_FROM_CARDIFF("1E02AA", 39600.0f),
    RB_PROTIM_DAY_FROM_CARDIFF("1E03AA", 43200.0f),
    RB_PROTIM_DAY_FROM_CARDIFF("1E04AA", 46980.0f),
    RB_PROTIM_DAY_FROM_SWANSEA("1F01AA", 37800.0f),
    RB_PROTIM_DAY_FROM_SWANSEA("1F02AA", 41400.0f),
    RB_PROTIM_DAY_FROM_SWANSEA("1F03AA", 45000.0f),
    RB_PROTIM_DAY_FROM_SWANSEA("1F05BB", 48780.0f)
};
#undef RB_PROTIM_DAY_FROM_CARDIFF
#undef RB_PROTIM_DAY_FROM_SWANSEA

typedef struct {
    char station[32], arrival[16], departure[16];
    double arrival_s, departure_s, wait_s;
    int present, is_timetable, index, stop;
} RbProtimRoundtripRow;

typedef struct {
    RbOttOpenReceipt open;
    RbProtimRoundtripRow rows[RB_PROTIM_MAX_ROUNDTRIP_ROWS];
    const char *const *courses;
    char summary[128];
    unsigned course_count, skipped_courses;
    unsigned seen[RB_PROTIM_MAX_PROMPTS], count, prompt_matches, live_count;
    int duplicate, matched, dirty, panel_visible, same_dictionary, old_rows_preserved, trip_matches;
    int observe_direct_import;
} RbProtimRoundtripImport;

typedef struct {
    RbProtimFilter filter;
    const RbProtimMidnightCase *midnight;
    const char *movement_line_case;
    const char *source_profile;
    const char *const *courses;
    const char *filtered_sha;
    const RbProtimRoundtripExpected *trip;
    RbProtimRoundtripImport imports[2];
    RbOttOpenReceipt filter_open;
    Id dict, original_rows, original_keys, appended_rows;
    WCHAR original_export[RB_MAX_PATH_LEN], imported_export[RB_MAX_PATH_LEN];
    char original_name[MAX_PATH], imported_name[MAX_PATH], source_path[MAX_PATH];
    char before_sha[65], after_sha[65];
    HANDLE filtered_lock;
    unsigned old_count, course_count, trip_count;
    int observe_direct_import, menu_binding_verified, invoked_filter, restored, completed;
} RbProtimRoundtrip;

static RbProtimRoundtripImport *g_protim_roundtrip_prompt;

static int native_protim_roundtrip_alert(const void *caller, Id title, Id message,
                                         Id default_button, Id alternate_button, Id other_button, int *answer)
{
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    RbProtimRoundtripImport *job = g_protim_roundtrip_prompt;
    static const char *const messages[] = {
        "Remove all existing Timetable Entries in Database?", "Create new Courses?",
        NULL, NULL
    };
    static const char *const default_names[] = {"No", "No", "Skip", ""};
    static const char *const alternate_names[] = {"Yes", "Yes", "Replace", ""};
    static const char *const other_names[] = {"", "", "Replace All", ""};
    unsigned prompt, next, expected_prompt, index, skip_count;
    int expected_text = 0;
    char text[128], title_text[32], def[16], alt[16], other[16];
    if (!job || !base) return 0;
    if (caller == base + 0x290e0u) prompt = RB_PROTIM_NO_REMOVE;
    else if (caller == base + 0x291dcu) prompt = RB_PROTIM_NO_CREATE;
    else if (caller == base + 0x24865u) prompt = RB_PROTIM_SKIP;
    else if (caller == base + 0x26171u) prompt = RB_PROTIM_SUMMARY;
    else return 0;

    /* A mismatched prompt must still take the original non-destructive choice. */
    *answer = 1;
    if (!g_in_rpc_call || !rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId())) return 1;
    next = job->count++;
    if (next >= _countof(job->seen)) { job->matched = 0; return 1; }
    job->seen[next] = prompt;
    read_nsstring_utf8(title, title_text, sizeof(title_text));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, def, sizeof(def));
    read_nsstring_utf8(alternate_button, alt, sizeof(alt));
    read_nsstring_utf8(other_button, other, sizeof(other));
    if (prompt == RB_PROTIM_SKIP) {
        char expected[128];
        for (index = 0; index < job->course_count; ++index) {
            if ((job->skipped_courses & (1u << index)) ||
                _snprintf_s(expected, sizeof(expected), _TRUNCATE, "Timetable Entry for the following Course exists: %s",
                            job->courses[index]) < 0 || strcmp(text, expected)) continue;
            job->skipped_courses |= 1u << index;
            expected_text = 1;
            break;
        }
    } else if (prompt == RB_PROTIM_SUMMARY) {
        char expected[128];
        strcpy_s(job->summary, sizeof(job->summary), text);
        expected_text = _snprintf_s(expected, sizeof(expected), _TRUNCATE,
                                    "Imported Timetable Data for %u Trains", job->course_count) >= 0 && !strcmp(text, expected);
        if (job->observe_direct_import && !strcmp(text, "Imported Timetable Data for 0 Trains")) expected_text = 1;
    } else {
        expected_text = !strcmp(text, messages[prompt]);
    }
    skip_count = job->duplicate ? job->course_count : 0u;
    expected_prompt = next < 2u ? next : (next < 2u + skip_count ? RB_PROTIM_SKIP : RB_PROTIM_SUMMARY);
    if (strcmp(title_text, "OpenTrack") || !expected_text ||
        strcmp(def, default_names[prompt]) || strcmp(alt, alternate_names[prompt]) ||
        strcmp(other, other_names[prompt]) || prompt != expected_prompt || next > 2u + skip_count)
        job->matched = 0;
    else job->prompt_matches |= 1u << next;
    return 1;
}

static int protim_roundtrip_old_rows(const RbProtimRoundtrip *job, Id dict, int require_same_objects)
{
    unsigned i;
    for (i = 0; i < job->old_count; ++i) {
        Id key = AT(job->original_keys, i), row = SEND1(dict, "objectForKey:", key);
        if (!observe_exact_class(row, g_lookup("OTTimetable")) ||
            (require_same_objects && row != SEND1(job->original_rows, "objectForKey:", key))) return 0;
    }
    return 1;
}

static int protim_roundtrip_hold_row(Id snapshot, Id key, Id row)
{
    if (!snapshot || !key || !observe_exact_class(row, g_lookup("OTTimetable"))) return 0;
    ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(snapshot, SEL("setObject:forKey:"), row, key);
    return SEND1(snapshot, "objectForKey:", key) == row;
}

static int protim_roundtrip_trip(const RbProtimRoundtrip *job, Id dict, int check_same, RbProtimRoundtripImport *report)
{
    unsigned i, count = UINT0(dict, "count");
    int old_rows_preserved = protim_roundtrip_old_rows(job, dict, dict == job->dict);
    int matches = count == job->old_count + job->trip_count && old_rows_preserved;
    if (report) {
        report->live_count = count;
        report->old_rows_preserved = old_rows_preserved;
    }
    for (i = 0; i < job->trip_count; ++i) {
        const RbProtimRoundtripExpected *expected = &job->trip[i];
        RbProtimRoundtripRow fields = {0};
        float arrival_s = job->midnight && i == job->trip_count - 1u ? job->midnight->saved_arrival_s : expected->arrival_s;
        int check_wait = job->source_profile || i == 1u;
        char course[32], key_text[48];
        Id key = make_nsstring_ansi(expected->key), row = SEND1(dict, "objectForKey:", key);
        fields.present = row != NULL;
        fields.is_timetable = observe_exact_class(row, g_lookup("OTTimetable"));
        if (fields.is_timetable) {
            read_nsstring_utf8(SEND0(row, "stationSign"), fields.station, sizeof(fields.station));
            read_nsstring_utf8(SEND0(row, "courseID"), course, sizeof(course));
            fields.index = INT0(row, "index");
            fields.arrival_s = FLOAT0(row, "arrTime_s");
            fields.departure_s = FLOAT0(row, "depTime_s");
            fields.stop = CHAR0(row, "stopAtStation") != 0;
            if (check_wait) fields.wait_s = FLOAT0(row, "waitTime_s");
            if (report) {
                read_nsstring_utf8(SEND0(row, "arrTime"), fields.arrival, sizeof(fields.arrival));
                read_nsstring_utf8(SEND0(row, "depTime"), fields.departure, sizeof(fields.departure));
            }
            if (strcmp(fields.station, expected->station) ||
                _snprintf_s(key_text, sizeof(key_text), _TRUNCATE, "%s#%d", course, fields.index) < 0 ||
                strcmp(key_text, expected->key) ||
                fields.arrival_s != arrival_s || fields.departure_s != expected->departure_s ||
                fields.stop != expected->stop || (check_wait && fields.wait_s != expected->wait_s) ||
                (check_same && row != SEND1(job->appended_rows, "objectForKey:", key))) matches = 0;
        } else matches = 0;
        if (report) report->rows[i] = fields;
    }
    return matches;
}

static Id protim_roundtrip_export(RbProtimRoundtrip *job, const WCHAR *path, const char *ansi, char sha[65])
{
    Id name = make_nsstring_ansi(ansi), root;
    if (!name || !protim_profile_guard(&job->filter) || !live_plain_path(path, 0) ||
        !native_otml_absent(path) || g_alert_triggered) return NULL;
    VOID1(job->filter.timetable, "exportTimetableToFile:", name);
    if (g_alert_triggered || !live_plain_path(path, 1) || !live_regular_digest(path, sha)) return NULL;
    root = SEND1(g_lookup("NSUnarchiver"), "unarchiveObjectWithFile:", name);
    return CHAR1(root, "isKindOfClass:", g_lookup("NSDictionary")) ? root : NULL;
}

static int protim_roundtrip_import(RbProtimRoundtrip *job, unsigned phase)
{
    RbProtimRoundtripImport *step = &job->imports[phase];
    RbProtimFilter *filter = &job->filter;
    int result = 0;
    if (g_protim_roundtrip_prompt || !protim_profile_guard(filter)) return 0;
    step->duplicate = phase != 0u;
    step->matched = 1;
    step->observe_direct_import = job->observe_direct_import;
    step->courses = job->courses;
    step->course_count = job->course_count;
    g_protim_roundtrip_prompt = step;
    filter->open = step->open;
    __try {
        result = protim_picker(filter, filter->app, "importProtimTimetable:", NULL, 0);
    } __finally {
        step->open = filter->open;
        g_protim_roundtrip_prompt = NULL;
    }
    if (!result) return 0;
    step->dirty = CHAR0(filter->timetable, "isDirty") != 0;
    step->panel_visible = CHAR0(protim_outlet(filter->timetable, "importPanel", 184), "isVisible") != 0;
    step->same_dictionary = protim_state(filter->timetable, "timetableDict", 208, "@\"NSMutableDictionary\"") == job->dict;
    step->trip_matches = step->same_dictionary && protim_roundtrip_trip(job, job->dict, phase != 0u, step);
    if (step->observe_direct_import) return step->same_dictionary && !step->panel_visible && !g_alert_triggered;
    return step->matched && step->count == 3u + phase * job->course_count &&
           (!phase || step->skipped_courses == (1u << job->course_count) - 1u) && !g_alert_triggered &&
           step->dirty && !step->panel_visible && step->trip_matches;
}

static void protim_roundtrip_transaction(void *raw)
{
    RbProtimRoundtrip *job = raw;
    RbProtimFilter *filter = &job->filter;
    Class controller = g_lookup("OTTimetableController");
    Id exported, keys, original_rows, appended_rows;
    unsigned i;
    filter->stage = "binding_original_protim_roundtrip";
    if (!protim_method(g_lookup("OTController"), "importProtimTimetable:", "v12@0:4@8", 0x430508u) ||
        !protim_method(controller, "importProtimTimetable:", "v12@0:4@8", 0x696cd4u) ||
        !protim_method(controller, "exportTimetableToFile:", "v12@0:4@8", 0x684eb0u) ||
        !protim_method(controller, "setDirty:", "v9@0:4c8", 0x6b0de4u)) return;
    job->menu_binding_verified = 1;
    job->dict = protim_state(filter->timetable, "timetableDict", 208, "@\"NSMutableDictionary\"");
    job->old_count = UINT0(job->dict, "count");
    filter->timetable_keys = protim_state(filter->timetable, "timetableKeys", 212, "@\"NSMutableArray\"");
    if (!job->old_count || job->old_count > 256u || UINT0(filter->timetable_keys, "count") != job->old_count ||
        !CHAR1(job->dict, "respondsToSelector:", SEL("setDictionary:")) ||
        !CHAR1(filter->timetable_keys, "respondsToSelector:", SEL("setArray:"))) return;
    if ((job->observe_direct_import || job->source_profile) && job->old_count != 3u) return;
    for (i = 0; i < job->trip_count; ++i)
        if (SEND1(job->dict, "objectForKey:", make_nsstring_ansi(job->trip[i].key))) return;
    keys = SEND0(job->dict, "allKeys");
    original_rows = SEND_UINT(g_lookup("NSMutableDictionary"), "dictionaryWithCapacity:", job->old_count);
    for (i = 0; i < job->old_count; ++i) {
        char course[32];
        unsigned j;
        Id key = AT(keys, i), row = SEND1(job->dict, "objectForKey:", key);
        if (!protim_roundtrip_hold_row(original_rows, key, row)) return;
        read_nsstring_utf8(SEND0(row, "courseID"), course, sizeof(course));
        if (!*course) return;
        for (j = 0; j < job->course_count; ++j) {
            if (!strcmp(course, job->courses[j])) return;
        }
    }
    job->original_rows = original_rows;
    job->original_keys = keys;
    filter->original_key_order = SEND0(SEND0(filter->timetable_keys, "copy"), "autorelease");
    if (!job->original_rows || !filter->original_key_order) return;

    filter->stage = "original_timetable_baseline_export";
    exported = protim_roundtrip_export(job, job->original_export, job->original_name, job->before_sha);
    if (!exported || UINT0(exported, "count") != job->old_count ||
        !protim_roundtrip_old_rows(job, exported, 0)) return;
    if (job->filtered_sha) {
        job->invoked_filter = 1;
        protim_run(filter);
        job->filter_open = filter->open;
        if (!filter->retired || !filter->timetable_restored || !filter->save.verified || g_alert_triggered ||
            strcmp(filter->output_sha, job->filtered_sha)) return;
        if (filter->midnight_case && (!filter->controls_entered || !filter->controls_applied ||
                                     !filter->selection_observed || !filter->produce_enabled || filter->masks[1] != 32u ||
                                     filter->applied.end_tag != filter->midnight_case->end_comparator ||
                                     strcmp(filter->applied.end, filter->midnight_case->end_clock))) return;

        filter->stage = "locking_original_filtered_bytes";
        if (!ott_delay_read_lock(filter->target_ansi, job->filtered_sha, L".pif",
                                filter->source, &job->filtered_lock, NULL) ||
            strcpy_s(filter->source_ansi, sizeof(filter->source_ansi), filter->target_ansi)) return;
    }
    filter->stage = "original_protim_append";
    if (!protim_roundtrip_import(job, 0u)) return;
    if (job->observe_direct_import) {
        filter->stage = job->movement_line_case ? "original_timetable_movement_line_export" :
                                                 "original_timetable_vendor_export";
        exported = protim_roundtrip_export(job, job->imported_export, job->imported_name, job->after_sha);
        job->completed = exported && UINT0(exported, "count") == job->imports[0].live_count;
        return;
    }
    appended_rows = SEND_UINT(g_lookup("NSMutableDictionary"), "dictionaryWithCapacity:", job->trip_count);
    for (i = 0; i < job->trip_count; ++i) {
        Id key = make_nsstring_ansi(job->trip[i].key);
        if (!protim_roundtrip_hold_row(appended_rows, key, SEND1(job->dict, "objectForKey:", key))) return;
    }
    job->appended_rows = appended_rows;
    filter->stage = "original_protim_skip_existing";
    if (!protim_roundtrip_import(job, 1u)) return;
    filter->stage = "original_timetable_reimported_export";
    exported = protim_roundtrip_export(job, job->imported_export, job->imported_name, job->after_sha);
    if (!exported || !protim_roundtrip_trip(job, exported, 0, NULL)) return;
    job->completed = 1;
}

static void protim_roundtrip_cleanup(void *raw)
{
    RbProtimRoundtrip *job = raw;
    RbProtimFilter *filter = &job->filter;
    if (job->invoked_filter && !filter->retired) protim_cleanup(filter);
    if (!job->original_rows || !filter->original_key_order ||
        protim_state(filter->timetable, "timetableDict", 208, "@\"NSMutableDictionary\"") != job->dict) return;
    if (UINT0(job->dict, "count") != job->old_count || !protim_roundtrip_old_rows(job, job->dict, 1))
        VOID1(job->dict, "setDictionary:", job->original_rows);
    job->restored = protim_restore_timetable(filter) && UINT0(job->dict, "count") == job->old_count &&
                    protim_roundtrip_old_rows(job, job->dict, 1);
}

static int protim_roundtrip_sibling(const WCHAR *source, size_t dir, const WCHAR *leaf,
                                    WCHAR *wide, size_t wide_size, char *ansi, size_t ansi_size)
{
    if (_snwprintf_s(wide, wide_size, _TRUNCATE, L"%.*ls%ls", (int)dir, source, leaf) < 0 ||
        !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, -1, ansi, (int)ansi_size, NULL, NULL) ||
        !protim_ascii_path(ansi)) return 0;
    return live_plain_path(wide, 0) && native_otml_absent(wide);
}

static void protim_roundtrip_prompts(RbJsonBuf *out, const char *name, const RbProtimRoundtripImport *step)
{
    unsigned i;
    rb_jbuf_key(out, name, 1);
    rb_jbuf_char(out, '[');
    for (i = 0; i < step->count && i < _countof(step->seen); ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_str(out, g_protim_roundtrip_prompt_names[step->seen[i]]);
    }
    rb_jbuf_char(out, ']');
}

static void protim_roundtrip_readback(RbJsonBuf *out, const char *name, const RbProtimRoundtrip *job,
                                      const RbProtimRoundtripImport *step)
{
    unsigned i;
    rb_jbuf_key(out, name, 1);
    if (!step->open.verified) { rb_jbuf_null(out); return; }
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "matched_prompt_mask", 0); rb_jbuf_uint(out, step->prompt_matches);
    rb_jbuf_key(out, "dirty", 1); rb_jbuf_bool(out, step->dirty);
    rb_jbuf_key(out, "panel_visible", 1); rb_jbuf_bool(out, step->panel_visible);
    rb_jbuf_key(out, "same_dictionary", 1); rb_jbuf_bool(out, step->same_dictionary);
    rb_jbuf_key(out, "old_rows_preserved", 1); rb_jbuf_bool(out, step->old_rows_preserved);
    rb_jbuf_key(out, "live_count", 1); rb_jbuf_uint(out, step->live_count);
    rb_jbuf_key(out, "trip_matches", 1); rb_jbuf_bool(out, step->trip_matches);
    rb_jbuf_key(out, "summary", 1); rb_jbuf_str(out, step->summary);
    rb_jbuf_key(out, "prompts_matched", 1);
    rb_jbuf_bool(out, step->matched && step->count == 3u + (step->duplicate ? job->course_count : 0u));
    rb_jbuf_key(out, "skipped_course_ids", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job->course_count; ++i) {
        unsigned bit = 1u << i;
        if (!(step->skipped_courses & bit)) continue;
        if (step->skipped_courses & (bit - 1u)) rb_jbuf_char(out, ',');
        rb_jbuf_str(out, job->courses[i]);
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "expected_keys", 1); rb_jbuf_char(out, '{');
    for (i = 0; i < job->trip_count; ++i) {
        const RbProtimRoundtripRow *row = &step->rows[i];
        rb_jbuf_key(out, job->trip[i].key, i != 0u);
        if (!row->present) { rb_jbuf_null(out); continue; }
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "is_timetable", 0); rb_jbuf_bool(out, row->is_timetable);
        if (row->is_timetable) {
            rb_jbuf_key(out, "index", 1); rb_jbuf_int(out, row->index);
            rb_jbuf_key(out, "station", 1); rb_jbuf_str(out, row->station);
            rb_jbuf_key(out, "arrival", 1); rb_jbuf_str(out, row->arrival);
            rb_jbuf_key(out, "departure", 1); rb_jbuf_str(out, row->departure);
            rb_jbuf_key(out, "arrival_s", 1); rb_jbuf_double(out, row->arrival_s);
            rb_jbuf_key(out, "departure_s", 1); rb_jbuf_double(out, row->departure_s);
            rb_jbuf_key(out, "stop", 1); rb_jbuf_bool(out, row->stop);
            if (job->source_profile || i == 1u) { rb_jbuf_key(out, "wait_s", 1); rb_jbuf_double(out, row->wait_s); }
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, '}');
    rb_jbuf_char(out, '}');
}

static void handle_native_protim_roundtrip(RbExecCtx *ctx)
{
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *timetable_sha = rb_json_as_string(rb_json_get(ctx->params, "reviewed_timetable_sha256"));
    const char *courses_sha = rb_json_as_string(rb_json_get(ctx->params, "reviewed_courses_sha256"));
    const RbJsonValue *midnight = rb_json_get(ctx->params, "midnight_case");
    const RbJsonValue *movement_line = rb_json_get(ctx->params, "movement_line_case");
    const RbJsonValue *source_profile = rb_json_get(ctx->params, "source_profile");
    const char *source_sha = g_protim_roundtrip_source_sha;
    const char *stages[] = {"loaded", "date_and_times", "station_removed", "course_removed"};
    RbProtimRoundtrip job = {0};
    RbProtimRoundtripExpected pass_carry_control[_countof(g_protim_roundtrip_pass_carry)];
    RbProtimFilter *filter = &job.filter;
    RbJsonBuf *out = &ctx->response;
    HANDLE source_lock = INVALID_HANDLE_VALUE, timetable_lock = INVALID_HANDLE_VALUE, courses_lock = INVALID_HANDLE_VALUE;
    const WCHAR *filename, *folder, *source_name = L"AuthoredProTim.pif";
    WCHAR courses_path[RB_MAX_PATH_LEN], expected_courses[RB_MAX_PATH_LEN];
    size_t dir;
    char actual[65], error[128], bound_courses[RB_MAX_PATH_LEN];
    unsigned i, options = (midnight != NULL) + (movement_line != NULL) + (source_profile != NULL);
    int ran = 0, unchanged = 0, filtered_file_unchanged = 0;
    if (!ctx->params || options > 1u || ctx->params->count != 3u + options || !source ||
        !valid_sha256_text(timetable_sha) || !valid_sha256_text(courses_sha) ||
        !rb_policy_validate_open_path(source, filter->source, _countof(filter->source), filter->source_ansi,
                                      sizeof(filter->source_ansi), error, sizeof(error)) ||
        !protim_ascii_path(filter->source_ansi) || strcpy_s(job.source_path, sizeof(job.source_path), filter->source_ansi))
        goto invalid;
    job.courses = g_protim_authored_courses;
    job.course_count = _countof(g_protim_authored_courses);
    job.trip = g_protim_roundtrip_authored;
    job.trip_count = _countof(g_protim_roundtrip_authored);
    job.filtered_sha = g_protim_roundtrip_filtered_sha;
    if (source_profile) {
        const char *profile = rb_json_as_string(source_profile);
        if (!profile) goto invalid;
        job.source_profile = profile;
        if (!strcmp(profile, "authored_midnight")) {
            filter->midnight_case = &g_protim_filter_cases[0];
            job.filtered_sha = g_protim_roundtrip_midnight_filtered_sha;
            job.courses = g_protim_authored_midnight_courses;
            job.course_count = _countof(g_protim_authored_midnight_courses);
            job.trip = g_protim_roundtrip_authored_midnight;
            job.trip_count = _countof(g_protim_roundtrip_authored_midnight);
        } else if (!strcmp(profile, "dated_pass_carry") || !strcmp(profile, "dated_pass_carry_control")) {
            int control = !strcmp(profile, "dated_pass_carry_control");
            source_sha = control ? g_protim_dated_pass_carry_control_sha : g_protim_dated_pass_carry_sha;
            source_name = control ? L"PassSelectionControl.pif" : L"PassSelection.pif";
            job.filtered_sha = NULL;
            job.courses = g_protim_pass_carry_courses;
            job.course_count = _countof(g_protim_pass_carry_courses);
            job.trip = g_protim_roundtrip_pass_carry;
            job.trip_count = _countof(g_protim_roundtrip_pass_carry);
            if (control) {
                memcpy(pass_carry_control, g_protim_roundtrip_pass_carry, sizeof(pass_carry_control));
                pass_carry_control[RB_PROTIM_PASS_CARRY_ROW].arrival_s = 36600.0f;
                pass_carry_control[RB_PROTIM_PASS_CARRY_ROW].stop = 1;
                job.trip = pass_carry_control;
            }
        } else if (!strcmp(profile, "dated_legacy_overlay")) {
            source_sha = g_protim_dated_legacy_overlay_sha;
            source_name = L"OverlaySelection.pif";
            job.filtered_sha = NULL;
            job.courses = g_protim_dated_courses;
            job.course_count = _countof(g_protim_dated_courses);
            job.trip = g_protim_roundtrip_dated_legacy_overlay;
            job.trip_count = _countof(g_protim_roundtrip_dated_legacy_overlay);
        } else if (!strcmp(profile, "dated_legacy_batch")) {
            source_sha = g_protim_dated_legacy_batch_sha;
            source_name = L"DatedSelection.pif";
            job.filtered_sha = NULL;
            job.courses = g_protim_dated_batch_courses;
            job.course_count = _countof(g_protim_dated_batch_courses);
            job.trip = g_protim_roundtrip_dated_legacy_batch;
            job.trip_count = _countof(g_protim_roundtrip_dated_legacy_batch);
        } else if (!strcmp(profile, "dated_legacy_day")) {
            source_sha = g_protim_dated_legacy_day_sha;
            source_name = L"DatedSelection.pif";
            job.filtered_sha = NULL;
            job.courses = g_protim_dated_day_courses;
            job.course_count = _countof(g_protim_dated_day_courses);
            job.trip = g_protim_roundtrip_dated_legacy_day;
            job.trip_count = _countof(g_protim_roundtrip_dated_legacy_day);
        } else {
            if (!strcmp(profile, "dated_legacy")) {
                source_sha = g_protim_dated_legacy_sha;
                source_name = L"DatedSelection.pif";
            } else if (!strcmp(profile, "dated_vendor")) {
                source_sha = g_protim_dated_vendor_sha;
                source_name = L"VendorSelection.pif";
                job.observe_direct_import = 1;
            } else goto invalid;
            job.filtered_sha = NULL;
            job.courses = g_protim_dated_courses;
            job.course_count = _countof(g_protim_dated_courses);
            job.trip = g_protim_roundtrip_dated_legacy;
            job.trip_count = _countof(g_protim_roundtrip_dated_legacy);
        }
    }
    if (midnight) {
        const char *clock = rb_json_as_string(midnight);
        if (!clock) goto invalid;
        for (i = 0; i < _countof(g_protim_midnight_cases); ++i) {
            if (!strcmp(clock, g_protim_midnight_cases[i].clock)) {
                job.midnight = &g_protim_midnight_cases[i];
                source_sha = job.midnight->sha;
                break;
            }
        }
        if (!job.midnight) goto invalid;
        source_name = L"Midnight.pif";
        job.filtered_sha = NULL;
    }
    if (movement_line) {
        job.movement_line_case = rb_json_as_string(movement_line);
        if (!job.movement_line_case) goto invalid;
        if (!strcmp(job.movement_line_case, "filled")) source_sha = g_protim_roundtrip_filtered_sha;
        else if (!strcmp(job.movement_line_case, "blank")) source_sha = g_protim_expected_sha;
        else goto invalid;
        source_name = L"DirectImport.pif";
        job.observe_direct_import = 1;
        job.filtered_sha = NULL;
    }
    if (!job.course_count || job.course_count > RB_PROTIM_MAX_COURSES ||
        !job.trip_count || job.trip_count > RB_PROTIM_MAX_ROUNDTRIP_ROWS) goto invalid;
    filename = wcsrchr(filter->source, L'\\');
    folder = wcsstr(filter->source, L"\\evidence\\protim-roundtrip-53-");
    if (!filename || _wcsicmp(filename + 1, source_name) || !folder ||
        wcschr(folder + _countof(L"\\evidence\\protim-roundtrip-53-") - 1u, L'\\') != filename) goto invalid;
    dir = (size_t)(filename - filter->source + 1);
    filter->ordinary = 1;
    filter->timetable_sha = timetable_sha;
    if ((job.filtered_sha &&
         !protim_roundtrip_sibling(filter->source, dir, L"OriginalFiltered.pif", filter->target,
                                                   _countof(filter->target), filter->target_ansi, sizeof(filter->target_ansi))) ||
        !protim_roundtrip_sibling(filter->source, dir, L"Before.timetable", job.original_export,
                                  _countof(job.original_export), job.original_name, sizeof(job.original_name)) ||
        !protim_roundtrip_sibling(filter->source, dir, L"Reimported.timetable", job.imported_export,
                                  _countof(job.imported_export), job.imported_name, sizeof(job.imported_name)) ||
        _snwprintf_s(filter->timetable_file, _countof(filter->timetable_file), _TRUNCATE,
                     L"%.*lsCatalogs\\chain\\chain.timetable", (int)dir, filter->source) < 0 ||
        _snwprintf_s(expected_courses, _countof(expected_courses), _TRUNCATE,
                     L"%.*lsCatalogs\\chain\\chain.courses", (int)dir, filter->source) < 0) goto invalid;
    filter->app = get_controller();
    filter->timetable = SEND0(filter->app, "timetableController");
    filter->stage = "checking_original_protim_roundtrip_session";
    if (!g_fingerprinted || g_gui_ott_run ||
        !observe_exact_class(filter->app, g_lookup("OTController")) ||
        !observe_exact_class(filter->timetable, g_lookup("OTTimetableController")) ||
        CHAR0(filter->app, "scriptInitOrScriptMode") || CHAR0(filter->timetable, "isDirty") ||
        !CHAR0(filter->app, "isLicensed") || !CHAR0(filter->app, "versionAllowsSaving") ||
        (active_simulation() && observe_state(active_simulation()) != 0) || !protim_profile_guard(filter)) {
        write_error_json(out, ctx->id_val, "PROTIM_ROUNDTRIP_MODE_UNAVAILABLE",
                         "Requires an idle licensed editor bound to the reviewed staged timetable");
        return;
    }
    read_nsstring_utf8(SEND0(SEND0(filter->app, "preferencesController"), "courseFileName"),
                       bound_courses, sizeof(bound_courses));
    if (!pref_session_path(bound_courses, courses_path, NULL) || _wcsicmp(courses_path, expected_courses) ||
        !pref_session_file(courses_path, &courses_lock, actual) || strcmp(actual, courses_sha) ||
        !pref_session_file(filter->timetable_file, &timetable_lock, actual) || strcmp(actual, timetable_sha) ||
        !ott_delay_read_lock(source, source_sha, L".pif", filter->source, &source_lock, NULL))
        goto invalid;
    job.filtered_lock = INVALID_HANDLE_VALUE;
    __try {
        ran = rb_exception_invoke(protim_roundtrip_transaction, &job, NULL);
    } __finally {
        rb_exception_invoke(protim_roundtrip_cleanup, &job, NULL);
        unchanged = pref_session_path(job.source_path, filter->source, NULL) &&
                    live_regular_digest(filter->source, actual) && !strcmp(actual, source_sha) &&
                    live_regular_digest(filter->timetable_file, actual) && !strcmp(actual, timetable_sha) &&
                    live_regular_digest(courses_path, actual) && !strcmp(actual, courses_sha);
        if (job.filtered_lock != INVALID_HANDLE_VALUE) {
            filtered_file_unchanged = live_regular_digest(filter->target, actual) && !strcmp(actual, job.filtered_sha);
            CloseHandle(job.filtered_lock);
        }
        CloseHandle(source_lock);
        CloseHandle(timetable_lock);
        CloseHandle(courses_lock);
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0);
    rb_jbuf_str(out, ran == 1 && job.completed && job.restored && unchanged && !g_alert_triggered &&
                         (!job.filtered_sha || filtered_file_unchanged)
                     ? (job.observe_direct_import ? "direct_import_observed_and_restored" : "reimported_and_restored")
                     : "native_protim_roundtrip_unverified");
    rb_jbuf_key(out, "stage", 1); rb_jbuf_str(out, filter->stage);
    rb_jbuf_key(out, "timetable_restored", 1); rb_jbuf_bool(out, job.restored);
    rb_jbuf_key(out, "inputs_unchanged", 1); rb_jbuf_bool(out, unchanged);
    if (job.midnight) {
        rb_jbuf_key(out, "midnight_case", 1); rb_jbuf_str(out, job.midnight->clock);
    }
    if (filter->midnight_case) protim_midnight_receipt(out, filter);
    if (job.movement_line_case) {
        rb_jbuf_key(out, "movement_line_case", 1); rb_jbuf_str(out, job.movement_line_case);
    }
    if (job.source_profile) {
        rb_jbuf_key(out, "source_profile", 1); rb_jbuf_str(out, job.source_profile);
    }
    rb_jbuf_key(out, "import_source_sha256", 1);
    if (job.filtered_sha) {
        if (filtered_file_unchanged) rb_jbuf_str(out, job.filtered_sha); else rb_jbuf_null(out);
        rb_jbuf_key(out, "same_original_filtered_file", 1);
        rb_jbuf_bool(out, filtered_file_unchanged && job.imports[0].open.verified && job.imports[1].open.verified);
    } else {
        rb_jbuf_str(out, source_sha);
    }
    rb_jbuf_key(out, "import_menu_selector", 1); rb_jbuf_str(out, "importProtimTimetable:");
    rb_jbuf_key(out, "native_menu_binding_verified", 1); rb_jbuf_bool(out, job.menu_binding_verified);
    rb_jbuf_key(out, "reviewed_courses", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job.course_count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_str(out, job.courses[i]);
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "old_records", 1); rb_jbuf_uint(out, job.old_count);
    rb_jbuf_key(out, "filtered_sha256", 1); rb_jbuf_str(out, filter->output_sha);
    rb_jbuf_key(out, "before_sha256", 1); rb_jbuf_str(out, job.before_sha);
    rb_jbuf_key(out, "reimported_sha256", 1); rb_jbuf_str(out, job.after_sha);
    rb_jbuf_key(out, "masks", 1); rb_jbuf_char(out, '{');
    for (i = 0; i < _countof(stages); ++i) {
        rb_jbuf_key(out, stages[i], i != 0u); rb_jbuf_uint(out, filter->masks[i]);
    }
    rb_jbuf_char(out, '}');
    protim_roundtrip_prompts(out, "first_prompts", &job.imports[0]);
    protim_roundtrip_prompts(out, "second_prompts", &job.imports[1]);
    protim_roundtrip_readback(out, "first_readback", &job, &job.imports[0]);
    protim_roundtrip_readback(out, "second_readback", &job, &job.imports[1]);
    ott_panel_picker_receipt(out, "filter_picker", &job.filter_open);
    ott_panel_picker_receipt(out, "filter_save", &filter->save);
    ott_panel_picker_receipt(out, "first_import_picker", &job.imports[0].open);
    ott_panel_picker_receipt(out, "second_import_picker", &job.imports[1].open);
    end_ok_json(out);
    return;
invalid:
    if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
    if (timetable_lock != INVALID_HANDLE_VALUE) CloseHandle(timetable_lock);
    if (courses_lock != INVALID_HANDLE_VALUE) CloseHandle(courses_lock);
    write_error_json(out, ctx->id_val, "INVALID_PARAMS",
                     "Use a sealed #53 PIF and the reviewed timetable in its staged workspace");
}
