/* Select licensed OpenTrack OTT delay groups using the original preferences format. */
#define RB_OTT_MAX_GROUPS 256u
#define RB_OTT_MAX_ROWS 200000u
#define RB_OTT_LINE 1024u
#define RB_OTT_PROFILE_GROUPS "OT_RailMLLastTypeArray"
#define RB_OTT_PROFILE_SOURCE "OT_RailMLLastUsedFileName"

typedef struct {
    Id name;
    char text[RB_MAX_NAME_LEN + 1u], last_course[RB_MAX_NAME_LEN + 1u];
    unsigned rows, matched, matched_start_stations;
    int last_index, enabled;
} RbOttDelayGroup;

typedef struct {
    RbExecCtx *ctx;
    const RbJsonValue *enabled;
    const char *source_path, *source_sha, *timetable_sha;
    Id app, timetable, preferences, defaults, types, sorted_names, source_name, group_key, source_key, courses;
    Id old_types, old_profile_groups, old_profile_source, old_loaded_source, timetable_name;
    const Ivar *source_ivar;
    HANDLE source_lock, timetable_lock;
    WCHAR source[RB_MAX_PATH_LEN], timetable_path[RB_MAX_PATH_LEN];
    char timetable_utf8[4u * RB_MAX_PATH_LEN], loaded_profile_source[4u * RB_MAX_PATH_LEN];
    char profile_source_before[4u * RB_MAX_PATH_LEN], alert[192];
    unsigned count, rows, enabled_count, error_line;
    int configure, ott_mode, same_profile, had_profile_groups, committed, rolled_back, attempted;
    RbOttDelayGroup groups[RB_OTT_MAX_GROUPS];
} RbOttDelay;

static Id ott_delay_ivar(Id obj, const Ivar *ivar)
{
    Id value = NULL;
    if (obj && ivar) memcpy(&value, (const BYTE *)obj + ivar->offset, sizeof(value));
    return value;
}

static int ott_delay_read_lock(const char *path, const char *sha, const WCHAR *suffix,
                               WCHAR result[RB_MAX_PATH_LEN], HANDLE *guard, Id *native_name)
{
    BY_HANDLE_FILE_INFORMATION info;
    char ansi[RB_MAX_PATH_LEN], error[96], actual[65] = {0};
    if (!rb_policy_validate_open_path(path, result, RB_MAX_PATH_LEN,
                                     ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(result, suffix) || !live_plain_path(result, 1)) return 0;
    if (g_gui_ott_run) {
        size_t length = wcslen(g_observe_root);
        if (_wcsnicmp(result, g_observe_root, length) || result[length] != L'\\') return 0;
    }
    *guard = CreateFileW(result, GENERIC_READ, FILE_SHARE_READ, NULL,
                         OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (*guard == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(*guard, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        !info.nFileSizeLow || info.nFileSizeHigh || info.nFileSizeLow > RB_LIVE_ARCHIVE_MAX ||
        !live_regular_digest(result, actual) || strcmp(actual, sha)) return 0;
    if (native_name) {
        *native_name = make_nsstring_ansi(ansi);
        return *native_name != NULL;
    }
    return 1;
}

static int ott_delay_bind(RbOttDelay *job)
{
    Class timetable_class = g_lookup("OTTimetableController");
    job->app = get_controller();
    job->timetable = SEND0(job->app, "timetableController");
    job->preferences = SEND0(job->app, "preferencesController");
    job->defaults = SEND0(g_lookup("NSUserDefaults"), "standardUserDefaults");
    job->group_key = make_nsstring_ansi(RB_OTT_PROFILE_GROUPS);
    job->source_key = make_nsstring_ansi(RB_OTT_PROFILE_SOURCE);
    if (!job->app || !observe_exact_class(job->timetable, timetable_class) ||
        !observe_exact_class(job->preferences, g_lookup("OTPreferencesController")) || !job->defaults ||
        !job->group_key || !job->source_key || CHAR0(job->timetable, "isDirty")) return 0;
    job->ott_mode = CHAR0(job->app, "isOTTVersion") != 0;
    if (g_gui_ott_run) {
        job->courses = SEND0(job->app, "courseController");
        if (!observe_exact_class(job->courses, g_lookup("OTCourseController"))) return 0;
    }
    job->types = ott_delay_ivar(job->timetable, g_get_ivar(timetable_class, "xmlImportRailMLTypeArray"));
    job->source_ivar = g_get_ivar(timetable_class, "railMLLastUsedFileName");
    job->timetable_name = SEND0(job->preferences, "timetableFileName");
    read_nsstring_utf8(job->timetable_name, job->timetable_utf8, sizeof(job->timetable_utf8));
    return job->types && job->source_ivar &&
           ott_delay_read_lock(job->timetable_utf8, job->timetable_sha, L".timetable", job->timetable_path,
                               &job->timetable_lock, NULL);
}

static int ott_delay_ascii_key(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    size_t size = strlen(text);
    if (!size || size > RB_MAX_NAME_LEN || strstr(text, "_$#$_")) return 0;
    for (; *p; ++p) if (*p < 0x20u || *p > 0x7eu) return 0;
    return 1;
}

static RbOttDelayGroup *ott_delay_find(RbOttDelay *job, const char *text)
{
    unsigned i;
    if (!text) return NULL;
    for (i = 0; i < job->count; ++i) {
        if (!strcmp(text, job->groups[i].text)) return &job->groups[i];
    }
    return NULL;
}

static RbOttDelayGroup *ott_delay_find_or_add(RbOttDelay *job, const char *text)
{
    RbOttDelayGroup *group = ott_delay_find(job, text);
    if (group) return group;
    if (job->count >= RB_OTT_MAX_GROUPS) return NULL;
    group = &job->groups[job->count];
    group->name = make_nsstring_ansi(text);
    if (!group->name) return NULL;
    strcpy_s(group->text, sizeof(group->text), text);
    group->last_index = -1;
    VOID1(job->sorted_names, "addObject:", group->name);
    ++job->count;
    return group;
}

static int ott_delay_number(const char *text)
{
    const char *p;
    char *end;
    double value;
    for (p = text; *p; ++p) {
        if ((*p < '0' || *p > '9') && *p != '+' && *p != '-' && *p != '.' && *p != 'e' && *p != 'E' && *p != ' ') {
            return 0;
        }
    }
    value = strtod(text, &end);
    if (end == text) return 0;
    while (*end == ' ') ++end;
    return !*end && isfinite(value) && value >= -(double)FLT_MAX && value <= (double)FLT_MAX;
}

static int ott_delay_line(RbOttDelay *job, char *line)
{
    char *fields[7] = {line};
    unsigned i;
    RbOttDelayGroup *group;
    int minimum, index;
    Id native_course, native_station, row;
    if (!*line || !strncmp(line, "//", 2u)) return 1;
    if (job->rows >= RB_OTT_MAX_ROWS) return 0;
    for (i = 1; i < 7u; ++i) {
        char *separator = strchr(fields[i - 1u], '\t');
        if (!separator) return 0;
        *separator = '\0';
        fields[i] = separator + 1;
    }
    if (strchr(fields[6], '\t') || !ott_delay_ascii_key(fields[0]) ||
        !ott_delay_ascii_key(fields[1]) || !ott_delay_ascii_key(fields[2])) return 0;
    for (i = 3; i < 7u; ++i) if (!ott_delay_number(fields[i])) return 0;
    group = ott_delay_find_or_add(job, fields[0]);
    if (!group) return 0;
    ++group->rows;
    ++job->rows;

    /* Match the original selected-group traversal: for consecutive accepted
     * rows of the same course start at the next station occurrence. */
    minimum = !strcmp(group->last_course, fields[1]) ? group->last_index + 1 : 0;
    native_course = make_nsstring_ansi(fields[1]);
    native_station = make_nsstring_ansi(fields[2]);
    if (!native_course || !native_station) return 0;
    row = ((Id (__cdecl *)(Id, Sel, Id, Id, int))g_objc_send)(
        job->timetable, SEL("timetableEntryForCourseID:atStation:indexBiggerOrEqualThan:"),
        native_course, native_station, minimum);
    if (row) {
        if (!observe_exact_class(row, g_lookup("OTTimetable"))) return 0;
        index = INT0(row, "index");
        if (index < minimum || index > (int)RB_OTT_MAX_ROWS) return 0;
        group->last_index = index;
        strcpy_s(group->last_course, sizeof(group->last_course), fields[1]);
        ++group->matched;
        if (job->courses && CHAR1(native_station, "isEqualToString:",
                SEND1(job->courses, "startStationSignOfFirstDestForCourseID:", native_course)))
            ++group->matched_start_stations;
    }
    return 1;
}

static int ott_delay_parse(RbOttDelay *job)
{
    char line[RB_OTT_LINE];
    BYTE block[8192];
    unsigned used = 0, line_number = 1;
    DWORD got, i;
    int after_cr = 0;
    job->sorted_names = SEND0(g_lookup("NSMutableArray"), "array");
    if (!job->sorted_names) return 0;
    for (;;) {
        if (!ReadFile(job->source_lock, block, (DWORD)sizeof(block), &got, NULL)) break;
        if (!got) {
            if (used) {
                line[used] = '\0';
                if (!ott_delay_line(job, line)) break;
            }
            if (!job->count) return 0;
            VOID1(job->sorted_names, "sortUsingSelector:", SEL("compare:"));
            return UINT0(job->sorted_names, "count") == job->count;
        }
        for (i = 0; i < got; ++i) {
            const BYTE byte = block[i];
            if (byte == '\n' && after_cr) {
                after_cr = 0;
                continue;
            }
            after_cr = byte == '\r';
            if (byte == '\r' || byte == '\n') {
                line[used] = '\0';
                if (!ott_delay_line(job, line)) goto invalid;
                ++line_number;
                used = 0;
            } else if (!byte || used + 1u >= sizeof(line)) {
                goto invalid;
            } else {
                line[used++] = (char)byte;
            }
        }
    }
invalid:
    job->error_line = line_number;
    return 0;
}

static int ott_delay_key_matches(Id value, Id expected)
{
    return value && expected && CHAR1(value, "isEqual:", expected);
}

static int ott_delay_type_matches(Id item, const RbOttDelayGroup *group, Id source, Id type)
{
    return observe_exact_class(item, g_lookup("OTRailMLType")) &&
           ott_delay_key_matches(SEND0(item, "railMLDate"), group->name) &&
           ott_delay_key_matches(SEND0(item, "railMLSource"), source) &&
           ott_delay_key_matches(SEND0(item, "railMLType"), type);
}

static void ott_delay_inspect_profile(RbOttDelay *job)
{
    Id old_source = SEND1(job->defaults, "objectForKey:", job->source_key);
    Id scratch = SEND0(g_lookup("NSMutableArray"), "array");
    Id source = make_nsstring_ansi("opentimetable"), type = make_nsstring_ansi("actual");
    unsigned i, count;
    read_nsstring_utf8(old_source, job->loaded_profile_source, sizeof(job->loaded_profile_source));
    job->same_profile = ott_delay_key_matches(old_source, job->source_name);
    if (!job->same_profile || !scratch || !source || !type) return;
    VOID1(job->timetable, "readRailMLTypeArrayFromDefaultsIntoArray:", scratch);
    count = UINT0(scratch, "count");
    if (count > RB_OTT_MAX_GROUPS) return;
    for (i = 0; i < count; ++i) {
        Id item = AT(scratch, i);
        RbOttDelayGroup *group;
        char date[RB_MAX_NAME_LEN + 1u];
        if (!observe_exact_class(item, g_lookup("OTRailMLType"))) continue;
        read_nsstring_utf8(SEND0(item, "railMLDate"), date, sizeof(date));
        group = ott_delay_find(job, date);
        if (group && ott_delay_type_matches(item, group, source, type) && CHAR0(item, "railMLUse")) group->enabled = 1;
    }
    for (i = 0; i < job->count; ++i) if (job->groups[i].enabled) ++job->enabled_count;
}

static int ott_delay_select_groups(RbOttDelay *job)
{
    unsigned i;
    for (i = 0; i < job->enabled->count; ++i) {
        const char *name = rb_json_as_string(job->enabled->items[i]);
        RbOttDelayGroup *group = ott_delay_find(job, name);
        if (!group || group->enabled || !group->matched) return 0;
        group->enabled = 1;
        ++job->enabled_count;
    }
    return 1;
}

static Id ott_delay_make_types(RbOttDelay *job, Id source, Id type)
{
    Class item_class = g_lookup("OTRailMLType");
    Id items = SEND0(g_lookup("NSMutableArray"), "array");
    unsigned i;
    if (!items || !item_class || !source || !type) return NULL;
    for (i = 0; i < job->count; ++i) {
        Id name = AT(job->sorted_names, i), item;
        RbOttDelayGroup *group = ott_delay_find(job, CSTR0(name));
        if (!group) return NULL;
        item = SEND0(SEND0(item_class, "alloc"), "init");
        if (!item) return NULL;
        VOID0(item, "autorelease");
        VOID_CHAR(item, "setRailMLUse:", (signed char)group->enabled);
        VOID1(item, "setRailMLSource:", source);
        VOID1(item, "setRailMLType:", type);
        VOID1(item, "setRailMLDate:", name);
        if (!ott_delay_type_matches(item, group, source, type)) return NULL;
        VOID1(items, "addObject:", item);
    }
    return items;
}

static void ott_delay_profile_set(Id defaults, Id value, Id key)
{
    if (value) {
        ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(defaults, SEL("setObject:forKey:"), value, key);
    } else {
        VOID1(defaults, "removeObjectForKey:", key);
    }
}

static int ott_delay_profile_equal(Id expected, Id actual)
{
    return expected == actual || ott_delay_key_matches(expected, actual);
}

static int ott_delay_readback(RbOttDelay *job, Id source, Id type)
{
    Id scratch = SEND0(g_lookup("NSMutableArray"), "array");
    unsigned i, enabled = 0;
    if (!scratch || !ott_delay_key_matches(SEND1(job->defaults, "objectForKey:", job->source_key),
                                           job->source_name)) return 0;
    VOID1(job->timetable, "readRailMLTypeArrayFromDefaultsIntoArray:", scratch);
    if (UINT0(scratch, "count") != job->count) return 0;
    for (i = 0; i < job->count; ++i) {
        Id item = AT(scratch, i);
        RbOttDelayGroup *group = ott_delay_find(job, CSTR0(AT(job->sorted_names, i)));
        int use;
        if (!group || !ott_delay_type_matches(item, group, source, type)) return 0;
        use = CHAR0(item, "railMLUse") != 0;
        if (use != group->enabled) return 0;
        if (use) ++enabled;
    }
    return enabled == job->enabled_count;
}

static void ott_delay_restore(void *raw)
{
    RbOttDelay *job = (RbOttDelay *)raw;
    VOID1(job->types, "setArray:", job->old_types);
    memcpy((BYTE *)job->timetable + job->source_ivar->offset, &job->old_loaded_source, sizeof(job->old_loaded_source));
    ott_delay_profile_set(job->defaults, job->old_profile_source, job->source_key);
    ott_delay_profile_set(job->defaults, job->old_profile_groups, job->group_key);
    job->rolled_back = CHAR0(job->defaults, "synchronize") &&
        ott_delay_profile_equal(job->old_profile_source, SEND1(job->defaults, "objectForKey:", job->source_key)) &&
        ott_delay_profile_equal(job->old_profile_groups, SEND1(job->defaults, "objectForKey:", job->group_key)) &&
        ott_delay_profile_equal(job->old_types, job->types) &&
        ott_delay_ivar(job->timetable, job->source_ivar) == job->old_loaded_source;
}

static void ott_delay_write(void *raw)
{
    RbOttDelay *job = (RbOttDelay *)raw;
    Id source = make_nsstring_ansi("opentimetable"), type = make_nsstring_ansi("actual");
    Id items = ott_delay_make_types(job, source, type), path_copy;
    char source_digest[65], timetable_digest[65];
    if (!items || !live_regular_digest(job->source, source_digest) || strcmp(source_digest, job->source_sha) ||
        !live_regular_digest(job->timetable_path, timetable_digest) || strcmp(timetable_digest, job->timetable_sha) ||
        get_controller() != job->app || SEND0(job->app, "preferencesController") != job->preferences ||
        SEND0(job->app, "timetableController") != job->timetable || CHAR0(job->timetable, "isDirty") ||
        !ott_delay_key_matches(SEND0(job->preferences, "timetableFileName"), job->timetable_name)) return;
    job->old_types = SEND0(job->types, "copy");
    job->old_loaded_source = ott_delay_ivar(job->timetable, job->source_ivar);
    job->old_profile_groups = SEND0(SEND1(job->defaults, "objectForKey:", job->group_key), "copy");
    job->old_profile_source = SEND0(SEND1(job->defaults, "objectForKey:", job->source_key), "copy");
    if (job->old_types) VOID0(job->old_types, "autorelease");
    if (job->old_profile_groups) VOID0(job->old_profile_groups, "autorelease");
    if (job->old_profile_source) VOID0(job->old_profile_source, "autorelease");
    if (!job->old_types) return;
    job->had_profile_groups = job->old_profile_groups != NULL;
    read_nsstring_utf8(job->old_profile_source, job->profile_source_before, sizeof(job->profile_source_before));
    job->attempted = 1;
    VOID1(job->types, "setArray:", items);
    ott_delay_profile_set(job->defaults, job->source_name, job->source_key);
    VOID1(job->timetable, "writeRailMLTypeArrayToDefaultsFromArray:", job->types);
    if (g_alert_triggered || !CHAR0(job->defaults, "synchronize") || !ott_delay_readback(job, source, type)) return;
    path_copy = SEND0(job->source_name, "copy");
    if (!path_copy) return;
    memcpy((BYTE *)job->timetable + job->source_ivar->offset, &path_copy, sizeof(path_copy));
    job->committed = 1;
    job->same_profile = 1;
    read_nsstring_utf8(path_copy, job->loaded_profile_source, sizeof(job->loaded_profile_source));
}

static void ott_delay_receipt(RbOttDelay *job)
{
    RbJsonBuf *out = &job->ctx->response;
    unsigned i, ordinal = 0;
    begin_ok_json(out, job->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, job->configure ? "configure" : "inspect");
    rb_jbuf_key(out, "status", 1);
    rb_jbuf_str(out, job->configure ? (job->committed ? "configured" : "profile_write_unverified") : "inspected");
    rb_jbuf_key(out, "ott_mode", 1); rb_jbuf_bool(out, job->ott_mode);
    rb_jbuf_key(out, "source_path", 1); rb_jbuf_str(out, job->source_path);
    rb_jbuf_key(out, "source_sha256", 1); rb_jbuf_str(out, job->source_sha);
    rb_jbuf_key(out, "timetable_path", 1); rb_jbuf_str(out, job->timetable_utf8);
    rb_jbuf_key(out, "timetable_sha256", 1); rb_jbuf_str(out, job->timetable_sha);
    rb_jbuf_key(out, "profile_source_path", 1);
    if (*job->loaded_profile_source) rb_jbuf_str(out, job->loaded_profile_source); else rb_jbuf_null(out);
    rb_jbuf_key(out, "profile_bound_to_source", 1); rb_jbuf_bool(out, job->same_profile);
    rb_jbuf_key(out, "enabled_count", 1); rb_jbuf_uint(out, job->enabled_count);
    rb_jbuf_key(out, "groups", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job->count; ++i) {
        const RbOttDelayGroup *group = ott_delay_find(job, CSTR0(AT(job->sorted_names, i)));
        if (!group) continue;
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, group->text);
        rb_jbuf_key(out, "rows", 1); rb_jbuf_uint(out, group->rows);
        rb_jbuf_key(out, "matched_rows", 1); rb_jbuf_uint(out, group->matched);
        if (job->courses) {
            rb_jbuf_key(out, "matched_start_station_rows", 1); rb_jbuf_uint(out, group->matched_start_stations);
        }
        rb_jbuf_key(out, "enabled", 1); rb_jbuf_bool(out, group->enabled);
        rb_jbuf_key(out, "native_run_index", 1);
        if (group->enabled) rb_jbuf_uint(out, ordinal++); else rb_jbuf_null(out);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    if (job->configure) {
        rb_jbuf_key(out, "previous_profile_source_path", 1);
        if (*job->profile_source_before) rb_jbuf_str(out, job->profile_source_before); else rb_jbuf_null(out);
        rb_jbuf_key(out, "previous_profile_had_groups", 1); rb_jbuf_bool(out, job->had_profile_groups);
        rb_jbuf_key(out, "profile_restored_after_failure", 1); rb_jbuf_bool(out, job->rolled_back);
        rb_jbuf_key(out, "native_alert", 1);
        if (*job->alert) rb_jbuf_str(out, job->alert); else rb_jbuf_null(out);
    }
    end_ok_json(out);
}

static void ott_delay_dispatch(void *raw)
{
    RbOttDelay *job = (RbOttDelay *)raw;
    RbExecCtx *ctx = job->ctx;
    Id simulation;
    int invocation = -1, state;
    if (!ott_delay_read_lock(job->source_path, job->source_sha, L".txt", job->source,
                            &job->source_lock, &job->source_name)) goto unbound;
    if (g_gui_ott_run) {
        Id controller = get_controller();
        Id sim_controller = SEND0(controller, "simController");
        simulation = SEND0(controller, "simulation");
        if (!sim_controller || !simulation || !isolated_defaults_match() || CHAR0(controller, "scriptInitOrScriptMode") ||
            !CHAR0(controller, "isOTTVersion") ||
            (job->configure && (g_gui_started || observe_state(simulation) != 0)) ||
            !ensure_owned_gui_run_imported(controller, sim_controller)) {
            write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_MODE_UNAVAILABLE",
                             "Import and configure this owned non-script OTT run before its first Go");
            return;
        }
    }
    if (!ott_delay_bind(job)) goto unbound;
    if (!ott_delay_parse(job)) {
        char message[128];
        _snprintf_s(message, sizeof(message), _TRUNCATE,
                    "Expected nonempty stock OTT seven-column tab-separated delay rows; invalid line %u", job->error_line);
        write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_FORMAT", message);
        return;
    }
    if (!job->configure) {
        ott_delay_inspect_profile(job);
        ott_delay_receipt(job);
        return;
    }
    simulation = active_simulation();
    state = simulation ? observe_state(simulation) : 0;
    if (!job->ott_mode || !CHAR0(job->app, "versionAllowsSaving") || (state != 0 && state != 3)) {
        write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_MODE_UNAVAILABLE",
                         "Configuring original runs requires an authorized idle OpenTrack OTT edition");
        return;
    }
    if (!ott_delay_select_groups(job)) {
        write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_GROUP_UNBOUND",
                         "Choose distinct inspected groups, each with at least one matched native timetable visit");
        return;
    }
    __try {
        invocation = rb_exception_invoke(ott_delay_write, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_alert_triggered) {
        strncpy_s(job->alert, sizeof(job->alert), g_alert_summary, _TRUNCATE);
        g_alert_triggered = 0; /* retain the actual alert in the mutation receipt */
    }
    if (invocation != 1) job->committed = 0;
    if (!job->committed) {
        unsigned i;
        if (job->attempted) {
            __try {
                (void)rb_exception_invoke(ott_delay_restore, job, NULL);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                job->rolled_back = 0;
            }
        }
        for (i = 0; i < job->count; ++i) job->groups[i].enabled = 0;
        job->enabled_count = 0;
        ott_delay_inspect_profile(job);
    }
    ott_delay_receipt(job);
    return;

unbound:
    write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_SOURCE_UNBOUND",
                     "Bind the staged OTT .txt and the clean active original timetable to their exact hashes");
}

static void handle_native_ott_delay_groups(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *timetable_sha = rb_json_as_string(rb_json_get(ctx->params, "timetable_sha256"));
    const RbJsonValue *enabled = rb_json_get(ctx->params, "enabled_groups");
    int configure = action && !strcmp(action, "configure"), confirm, invocation = -1;
    RbOttDelay *job;
    if (!ctx->params || !action || !path || !valid_sha256_text(sha) || !valid_sha256_text(timetable_sha) ||
        (configure ? (ctx->params->count != 6u || !enabled || enabled->type != RB_JSON_ARRAY ||
                      !enabled->count || enabled->count > RB_OTT_MAX_GROUPS ||
                      !rb_json_as_bool(rb_json_get(ctx->params, "confirm_profile_write"), &confirm) || !confirm) :
                     (strcmp(action, "inspect") || ctx->params->count != 4u))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use inspect or configure with the OTT source and timetable hashes, selected groups and profile confirmation");
        return;
    }
    job = (RbOttDelay *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_UNAVAILABLE", "OTT group allocation failed");
        return;
    }
    job->ctx = ctx;
    job->configure = configure;
    job->source_path = path;
    job->source_sha = sha;
    job->timetable_sha = timetable_sha;
    job->enabled = enabled;
    __try {
        invocation = rb_exception_invoke(ott_delay_dispatch, job, NULL);
    } __finally {
        if (job->source_lock && job->source_lock != INVALID_HANDLE_VALUE) CloseHandle(job->source_lock);
        if (job->timetable_lock && job->timetable_lock != INVALID_HANDLE_VALUE) CloseHandle(job->timetable_lock);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (invocation != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "OTT_DELAY_RESULT_UNVERIFIED",
                         "Inspect original OTT group settings before retrying");
    }
}
