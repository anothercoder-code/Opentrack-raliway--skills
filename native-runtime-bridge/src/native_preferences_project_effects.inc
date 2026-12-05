/* Binds the third stock Preferences reader to the reviewed project effects. */
#define RB_PREF_EFFECT_FILES 96u
#define RB_PREF_EFFECT_GROUPS 24u
#define RB_PREF_EFFECT_INCIDENTS 256u
#define RB_PREF_EFFECT_MAX_TEXT (1024u * 1024u + 2u)

typedef enum {
    RB_PREF_EFFECT_GROUP_FILE = 0,
    RB_PREF_EFFECT_OPEN,
    RB_PREF_EFFECT_REUSE,
    RB_PREF_EFFECT_SKIP
} RbPrefEffectDecision;

typedef struct {
    Id path, prior_doc;
    WCHAR wide[RB_MAX_PATH_LEN];
    HANDLE lock;
    char sha[65];
    int type, missing;
    RbPrefEffectDecision decision;
} RbPrefEffectFile;

typedef struct {
    Id name;
    const RbJsonValue *members;
    unsigned first_file, seen;
} RbPrefEffectGroup;

typedef struct RbPrefProjectEffects {
    const RbJsonValue *documents, *incident_names, *sets;
    RbDocSetSession session;
    RbDocSetWindows before, after;
    RbPrefEffectFile files[RB_PREF_EFFECT_FILES];
    RbPrefEffectGroup groups[RB_PREF_EFFECT_GROUPS];
    Id selected_incidents[RB_PREF_EFFECT_INCIDENTS];
    Id original_incidents[RB_PREF_EFFECT_INCIDENTS], original_incident_names[RB_PREF_EFFECT_INCIDENTS];
    unsigned char incident_use_before[RB_PREF_EFFECT_INCIDENTS], incident_use_after[RB_PREF_EFFECT_INCIDENTS];
    Id course_controller, incident_array, original_sets, before_open_items, before_delete_items;
    unsigned file_count, document_count, group_count, incident_count, original_incident_count;
    unsigned planned_open, opened, reused, skipped, added_members;
    int ordered_effects[RB_PREF_EFFECT_FILES + RB_PREF_EFFECT_INCIDENTS];
    unsigned ordered_count;
    int projection_written, projection_cleanup_done;
    DWORD projection_cleanup_error;
    RbJsonBuf projection;
    WCHAR projection_dir[RB_MAX_PATH_LEN], projection_path[RB_MAX_PATH_LEN];
    HANDLE projection_dir_lock, projection_lock;
    Id projection_name;
    char projection_sha[65];
    int write_document_sets, reader_attempted, callbacks_attempted, verified, initialized;
} RbPrefProjectEffects;

static const char *const g_pref_effect_tags[] = {
    "Infrastructure Document", "Train Diagram Document", "Incident", "Document Set Name", "Document Set Document"
};

static int pref_project_setting_token(const char *text)
{
    /* Both original settings readers use substring tests on the raw line. */
    static const char *const keys[] = {
        "DestInfoFile", "DepotFile", "TrainFile", "CourseFile", "StationFile", "TimetableFile", "OutputPath",
        "TrainType", "Use Curve Resistance", "Use Switch Time and Route Res. Time", "Communication Period",
        "Optimization Period", "Optimize Train Sequence", "Safety Margin", "Start Day Offset", "Start Time",
        "Stop Day Offset", "Stop Time", "Break Day Offset", "Break Time", "Step", "Time Ratio",
        "Adhesion Outside", "Adhesion Tunnel", "Delay Scenario", "Mean Delay", "Performance", "Multithreaded",
        "Keep Occupations", "Optimize Dispatching", "Show Train", "Label Size", "Delay Format",
        "Show Current Time", "Show Messages", "Show Instruments", "Output Train Diagram", "Output Timetable (Text)",
        "Output Distance/Time", "Output Speed/Distance", "Output Speed/Time", "Output Acc./Distance",
        "Output Acc./Time", "Output Tract.Effort/Dist.", "Output Resistance/Dist.", "Power/Dist. & Energy/Dist.",
        "Output Time/Dist./Speed/Power", "Output Braking Actions", "Output Instruments",
        "Output Altitude, Gradient & Radius", "Output Station- & Signalpositions", "Output Messages (Text)", "Output Route Occ.",
        "Output Course & Station Statistics", "Output Timetable & Delay Statistics", "Output Simulation Protocol"
    };
    unsigned i;
    for (i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
        if (strstr(text, keys[i])) return 1;
    return 0;
}

static int pref_project_tag(const char *key, const char *value)
{
    unsigned i;
    /* Match the original third reader's priority across the whole raw line. */
    for (i = 0; i < sizeof(g_pref_effect_tags) / sizeof(g_pref_effect_tags[0]); ++i) {
        const char *tag = g_pref_effect_tags[i];
        if (strstr(key, tag) || strstr(value, tag)) return strcmp(key, tag) ? -1 : (int)i + 1;
    }
    return 0;
}

static int pref_project_plain_ansi(const char *value)
{
    const unsigned char *cursor = (const unsigned char *)value;
    if (!*cursor) return 0;
    for (; *cursor; ++cursor)
        if (*cursor < 0x20u || *cursor == 0x7fu) return 0;
    return 1;
}

static Id pref_project_copy_array(Id array)
{
    Id snapshot = array ? SEND0(array, "copy") : NULL;
    if (snapshot) VOID0(snapshot, "autorelease");
    return snapshot;
}

static int pref_project_prepare(RbPrefSession *job, RbPrefProjectEffects *state, const RbJsonValue *effects)
{
    int confirm = 0;
    unsigned i;
    Id root;
    if (!effects || effects->type != RB_JSON_OBJECT || effects->count != 4u ||
        !rb_json_as_bool(rb_json_get(effects, "confirm_document_sets_profile_write"), &confirm))
        return 0;
    state->documents = rb_json_get(effects, "open_documents");
    state->incident_names = rb_json_get(effects, "incident_names");
    state->sets = rb_json_get(effects, "document_sets");
    if (!state->documents || state->documents->type != RB_JSON_ARRAY ||
        state->documents->count > RB_DOCSET_MAX_MEMBERS ||
        !state->incident_names || state->incident_names->type != RB_JSON_ARRAY ||
        state->incident_names->count > RB_PREF_EFFECT_INCIDENTS ||
        !state->sets || state->sets->type != RB_JSON_ARRAY || state->sets->count > RB_PREF_EFFECT_GROUPS ||
        (!confirm && state->sets->count) ||
        !document_set_session(&state->session) || state->session.app != job->app ||
        !document_set_catalog_matches_defaults(&state->session) ||
        !document_set_collect_windows(&state->session, &state->before)) return 0;

    state->original_sets = pref_project_copy_array(state->session.rows);
    state->before_open_items = pref_project_copy_array(SEND0(state->session.open_menu, "itemArray"));
    state->before_delete_items = pref_project_copy_array(SEND0(state->session.delete_menu, "itemArray"));
    state->course_controller = SEND0(job->app, "courseController");
    root = pref_session_root(job, 3u);
    if (!state->original_sets || !state->before_open_items || !state->before_delete_items ||
        !observe_exact_class(state->course_controller, g_lookup("OTCourseController")) ||
        !observe_exact_class(root, g_lookup("OTCourseList"))) return 0;
    state->incident_array = SEND0(root, "incidentArray");
    state->original_incident_count = UINT0(state->incident_array, "count");
    if (state->original_incident_count > RB_PREF_EFFECT_INCIDENTS) return 0;
    for (i = 0; i < state->original_incident_count; ++i) {
        Id incident = AT(state->incident_array, i);
        if (!observe_exact_class(incident, g_lookup("OTIncident")) ||
            !UINT0(SEND0(incident, "incidentName"), "length")) return 0;
        state->original_incidents[i] = incident;
        state->original_incident_names[i] = SEND0(SEND0(incident, "incidentName"), "copy");
        if (!state->original_incident_names[i]) return 0;
        VOID0(state->original_incident_names[i], "autorelease");
        state->incident_use_before[i] = CHAR0(incident, "use") != 0;
    }
    state->write_document_sets = confirm;
    rb_jbuf_init(&state->projection);
    state->initialized = 1;
    return 1;
}

static int pref_project_file(RbPrefProjectEffects *state, const RbJsonValue *input, const char *raw, int type)
{
    const RbJsonValue *sha_arg = rb_json_get(input, "sha256");
    const char *expected_sha = rb_json_as_string(sha_arg);
    const char *decision = rb_json_as_string(rb_json_get(input, "decision"));
    const char *expected_path = rb_json_as_string(rb_json_get(input, "path"));
    RbPrefEffectFile *file;
    WCHAR approved[RB_MAX_PATH_LEN];
    unsigned i;
    if (state->file_count >= RB_PREF_EFFECT_FILES || !input || input->type != RB_JSON_OBJECT ||
        input->count != (decision && type ? 3u : 2u) || !expected_path || !sha_arg ||
        !pref_session_path(expected_path, approved, NULL)) return 0;
    file = &state->files[state->file_count++];
    if (type) {
        if (!decision || !strcmp(decision, "open")) file->decision = RB_PREF_EFFECT_OPEN;
        else if (!strcmp(decision, "reuse")) file->decision = RB_PREF_EFFECT_REUSE;
        else if (!strcmp(decision, "skip")) file->decision = RB_PREF_EFFECT_SKIP;
        else return 0;
    }
    file->path = make_nsstring_ansi(raw);
    if (!file->path || !pref_session_native_path(raw, file->wide, 0) || _wcsicmp(file->wide, approved)) return 0;
    file->type = document_set_path_type(file->wide);
    if (!file->type || (type == 1 && file->type != RB_DOCSET_INFRASTRUCTURE) ||
        (type == 2 && file->type == RB_DOCSET_INFRASTRUCTURE)) return 0;
    if (file->decision == RB_PREF_EFFECT_OPEN) {
        Id stem = SEND0(SEND0(file->path, "lastPathComponent"), "stringByDeletingPathExtension");
        for (i = 0; i < state->before.count; ++i) {
            WCHAR opened[RB_MAX_PATH_LEN];
            if (document_set_wide_path(state->before.rows[i].path, opened) &&
                document_set_same_stem(opened, file->wide)) return 0;
        }
        for (i = 0; i + 1u < state->file_count; ++i)
            if (state->files[i].decision == RB_PREF_EFFECT_OPEN &&
                document_set_same_stem(state->files[i].wide, file->wide)) return 0;
        if (!stem || SEND1(g_lookup("OTDocument"), "docWithName:", stem)) return 0;
        ++state->planned_open;
    } else if (file->decision == RB_PREF_EFFECT_REUSE) {
        const RbDocSetWindow *current = document_batch_find(&state->before, file->path);
        if (!current || current->type != file->type ||
            (file->type != RB_DOCSET_SIMULATION && !current->window)) return 0;
        file->prior_doc = current->doc;
    } else if (file->decision == RB_PREF_EFFECT_SKIP && sha_arg->type == RB_JSON_NULL) {
        file->missing = treno_import_absent(file->wide);
        return file->missing;
    }
    return valid_sha256_text(expected_sha) &&
           pref_session_file(file->wide, &file->lock, file->sha) && !strcmp(file->sha, expected_sha);
}

static int pref_project_group_taken(const RbPrefProjectEffects *state, Id name)
{
    unsigned i;
    if (document_set_group_count(state->session.rows, name)) return 1;
    for (i = 0; i < state->group_count; ++i)
        if (CHAR1(state->groups[i].name, "isEqualToString:", name)) return 1;
    return 0;
}

static Id pref_project_group_result(const RbPrefProjectEffects *state, Id original, const char *name)
{
    Id candidate = original;
    unsigned i = 1;
    char buffer[RB_MAX_NAME_LEN + 1];
    /* Stock 0x41c668 uses %@-%i and includes earlier appended parsed groups. */
    while (pref_project_group_taken(state, candidate)) {
        if (i > RB_DOCSET_MAX_ROWS + RB_PREF_EFFECT_GROUPS ||
            _snprintf_s(buffer, sizeof(buffer), _TRUNCATE, "%s-%u", name, i++) < 0 ||
            !(candidate = make_nsstring_ansi(buffer))) return NULL;
    }
    return document_set_menus_match(&state->session, candidate, 0) ? candidate : NULL;
}

static int pref_project_line(RbPrefProjectEffects *state, int tag, const char *value)
{
    char ansi[RB_MAX_NAME_LEN + 1];
    const RbJsonValue *entry;
    const char *requested, *expected_result = NULL;
    unsigned i;
    Id native_name, incident = NULL;
    RbPrefEffectGroup *group;
    if (!state->initialized || !pref_project_plain_ansi(value)) return 0;
    /* The exported format lists open documents before its group members. */
    if (tag == 1 || tag == 2) {
        if (state->group_count || state->document_count >= state->documents->count) return 0;
        entry = state->documents->items[state->document_count++];
        return pref_project_file(state, entry, value, tag);
    }
    if (tag == 5) {
        if (!state->group_count) return 0;
        group = &state->groups[state->group_count - 1u];
        if (group->seen >= group->members->count) return 0;
        entry = group->members->items[group->seen++];
        if (!pref_project_file(state, entry, value, 0)) return 0;
        for (i = group->first_file; i + 1u < state->file_count; ++i)
            if (!_wcsicmp(state->files[i].wide, state->files[state->file_count - 1u].wide)) return 0;
        return 1;
    }
    if (tag == 3) {
        if (state->incident_count >= state->incident_names->count) return 0;
        entry = state->incident_names->items[state->incident_count];
    } else {
        if (state->group_count >= state->sets->count) return 0;
        if (state->group_count) {
            group = &state->groups[state->group_count - 1u];
            if (group->seen != group->members->count) return 0;
        }
        entry = state->sets->items[state->group_count];
        if (!entry || entry->type != RB_JSON_OBJECT || (entry->count != 2u && entry->count != 3u)) return 0;
        if (entry->count == 3u) {
            expected_result = rb_json_as_string(rb_json_get(entry, "expected_result_name"));
            if (!expected_result) return 0;
        }
        group = &state->groups[state->group_count];
        group->members = rb_json_get(entry, "documents");
        if (!group->members || group->members->type != RB_JSON_ARRAY || !group->members->count ||
            group->members->count > RB_DOCSET_MAX_MEMBERS) return 0;
        entry = rb_json_get(entry, "name");
    }
    requested = rb_json_as_string(entry);
    if (!requested || !document_set_name_ansi(requested, ansi) || strcmp(ansi, value) ||
        !(native_name = make_nsstring_ansi(ansi))) return 0;
    if (tag == 3) {
        for (i = 0; i < state->original_incident_count; ++i) {
            Id candidate = state->original_incidents[i];
            if (!CHAR1(SEND0(candidate, "incidentName"), "isEqualToString:", native_name)) continue;
            if (incident) return 0;
            incident = candidate;
        }
        if (!incident) return 0;
        for (i = 0; i < state->incident_count; ++i)
            if (state->selected_incidents[i] == incident) return 0;
        state->selected_incidents[state->incident_count++] = incident;
        return 1;
    }
    native_name = pref_project_group_result(state, native_name, ansi);
    if (!native_name || (expected_result && !document_set_name_ansi(expected_result, ansi)) ||
        !CSTR0(native_name) || strcmp(CSTR0(native_name), ansi)) return 0;
    group = &state->groups[state->group_count++];
    group->name = native_name;
    group->first_file = state->file_count;
    return 1;
}

static int pref_project_plan_record(RbPrefProjectEffects *state, const char *key, const char *value, int tag)
{
    if ((tag == 1 || tag == 2) && state->files[state->file_count - 1u].decision != RB_PREF_EFFECT_OPEN) return 1;
    if (!state->write_document_sets) {
        /* Retain input order across document and Incident records. A negative
         * index names an Incident, and a positive one names a document. */
        if (state->ordered_count >= _countof(state->ordered_effects)) return 0;
        state->ordered_effects[state->ordered_count++] = tag == 3 ? -(int)state->incident_count : (int)state->file_count;
        return 1;
    }
    rb_jbuf_raw(&state->projection, key);
    rb_jbuf_char(&state->projection, '#');
    rb_jbuf_raw(&state->projection, value);
    rb_jbuf_raw(&state->projection, "#\n");
    return !state->projection.failed && state->projection.len <= RB_PREF_EFFECT_MAX_TEXT;
}

static int pref_project_prepare_projection(RbPrefProjectEffects *state)
{
    static unsigned next_projection;
    WCHAR temp[RB_MAX_PATH_LEN];
    DWORD size, written;
    HANDLE output;
    BY_HANDLE_FILE_INFORMATION directory;
    char digest[65], utf8[RB_SAVE_ALL_TEXT], ansi[RB_MAX_PATH_LEN];
    unsigned i;
    int wrote;
    if (!state->write_document_sets || state->document_count == state->planned_open) return 1;

    if (!state->projection.len) rb_jbuf_raw(&state->projection, "// Reviewed OpenTrack Project Effects\n");
    if (state->projection.failed || state->projection.len > RB_PREF_EFFECT_MAX_TEXT) return 0;
    size = GetTempPathW(RB_MAX_PATH_LEN, temp);
    if (!size || size >= RB_MAX_PATH_LEN || temp[size - 1u] != L'\\') return 0;
    if (size > 3u) temp[--size] = 0;
    if (!live_plain_path(temp, 1)) return 0;
    for (i = 0; i < 32u; ++i) {
        if (_snwprintf_s(state->projection_dir, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls%ls.otr-prefs-%lu-%u",
                         temp, temp[size - 1u] == L'\\' ? L"" : L"\\",
                         GetCurrentProcessId(), ++next_projection) < 0) {
            state->projection_dir[0] = 0;
            return 0;
        }
        if (CreateDirectoryW(state->projection_dir, NULL)) break;
        state->projection_dir[0] = 0;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    if (!*state->projection_dir) return 0;
    state->projection_dir_lock = CreateFileW(state->projection_dir, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                            NULL, OPEN_EXISTING,
                                            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (state->projection_dir_lock == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandle(state->projection_dir_lock, &directory) ||
        !(directory.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (directory.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        _snwprintf_s(state->projection_path, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Effects.txt", state->projection_dir) < 0 ||
        !treno_import_path_text(state->projection_path, utf8, sizeof(utf8), ansi)) return 0;

    state->projection_name = make_nsstring_ansi(ansi);
    if (!state->projection_name || !export_db_sha_bytes((const BYTE *)state->projection.data, (DWORD)state->projection.len, digest)) return 0;
    output = CreateFileW(state->projection_path, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (output == INVALID_HANDLE_VALUE) return 0;
    state->projection_written = 1;
    wrote = WriteFile(output, state->projection.data, (DWORD)state->projection.len, &written, NULL) &&
            written == (DWORD)state->projection.len && FlushFileBuffers(output);
    treno_import_close(&output);
    return wrote && pref_session_file(state->projection_path, &state->projection_lock, state->projection_sha) &&
           !strcmp(digest, state->projection_sha);
}

static void pref_project_clean_projection(RbPrefProjectEffects *state)
{
    if (state->projection_cleanup_done) return;
    state->projection_cleanup_done = 1;
    treno_import_close(&state->projection_lock);
    if (state->projection_written && !DeleteFileW(state->projection_path))
        state->projection_cleanup_error = GetLastError();
    treno_import_close(&state->projection_dir_lock);
    if (*state->projection_dir && !RemoveDirectoryW(state->projection_dir) && !state->projection_cleanup_error)
        state->projection_cleanup_error = GetLastError();
    rb_jbuf_free(&state->projection);
}

static int pref_project_review_complete(const RbPrefProjectEffects *state)
{
    return state->document_count == state->documents->count &&
           state->incident_count == state->incident_names->count && state->group_count == state->sets->count &&
           (!state->group_count || state->groups[state->group_count - 1u].seen ==
                                    state->groups[state->group_count - 1u].members->count) &&
           UINT0(state->original_sets, "count") + state->file_count - state->document_count <= RB_DOCSET_MAX_ROWS &&
           state->before.count + state->planned_open <= RB_DOCSET_MAX_WINDOWS && !state->projection.failed;
}

static int pref_project_menu_appended(Id menu, Id before, unsigned count)
{
    Id rows = SEND0(menu, "itemArray");
    unsigned i, previous = UINT0(before, "count");
    if (!rows || UINT0(rows, "count") != previous + count) return 0;
    for (i = 0; i < previous; ++i)
        if (AT(rows, i) != AT(before, i)) return 0;
    return 1;
}

static int pref_project_apply_session_only(RbPrefSession *job, RbPrefProjectEffects *state)
{
    unsigned i;
    int cleared = 0;
    state->callbacks_attempted = state->ordered_count != 0;
    for (i = 0; i < state->ordered_count; ++i) {
        int index = state->ordered_effects[i];
        if (index > 0) {
            Id path = state->files[(unsigned)(index - 1)].path;
            if (!CHAR1(job->app, "tryToOpenDocumentWithName:", path)) return 0;
        } else {
            unsigned ordinal = (unsigned)(-index - 1);
            Id name = SEND0(state->selected_incidents[ordinal], "incidentName");
            if (!cleared) {
                VOID0(state->course_controller, "unuseAllIncidents");
                cleared = 1;
            }
            if (g_alert_triggered) return 0;
            VOID1(state->course_controller, "useIncidentWithName:", name);
        }
        if (g_alert_triggered) return 0;
    }
    return 1;
}

static int pref_project_verify(RbPrefSession *job, RbPrefProjectEffects *state)
{
    RbDocSetSession now;
    Id list = SEND0(pref_session_root(job, 3u), "incidentArray");
    unsigned i, j, prior_count = UINT0(state->original_sets, "count");
    char digest[65];
    if (state->projection_written &&
        (!live_regular_digest(state->projection_path, digest) || strcmp(digest, state->projection_sha))) return 0;
    if (!document_set_session(&now) || now.app != state->session.app || now.rows != state->session.rows ||
        now.open_menu != state->session.open_menu || now.delete_menu != state->session.delete_menu ||
        SEND0(job->app, "courseController") != state->course_controller || list != state->incident_array ||
        UINT0(list, "count") != state->original_incident_count ||
        UINT0(now.rows, "count") != prior_count + state->file_count - state->document_count ||
        !document_set_catalog_matches_defaults(&now) ||
        !pref_project_menu_appended(now.open_menu, state->before_open_items, state->group_count) ||
        !pref_project_menu_appended(now.delete_menu, state->before_delete_items, state->group_count) ||
        !document_set_collect_windows(&now, &state->after) ||
        state->after.count != state->before.count + state->planned_open ||
        !document_set_windows_preserved(&state->before, &state->after)) return 0;

    for (i = 0; i < state->original_incident_count; ++i) {
        Id incident = AT(list, i);
        int wanted = state->incident_use_before[i] != 0;
        if (incident != state->original_incidents[i] ||
            !CHAR1(SEND0(incident, "incidentName"), "isEqualToString:", state->original_incident_names[i]))
            return 0;
        if (state->incident_count) {
            wanted = 0;
            for (j = 0; j < state->incident_count; ++j)
                if (incident == state->selected_incidents[j]) wanted = 1;
        }
        state->incident_use_after[i] = CHAR0(incident, "use") != 0;
        if (state->incident_use_after[i] != wanted) return 0;
    }
    for (i = 0; i < state->document_count; ++i) {
        const RbPrefEffectFile *file = &state->files[i];
        const RbDocSetWindow *row = document_batch_find(&state->after, file->path);
        if (file->decision == RB_PREF_EFFECT_SKIP) {
            const RbDocSetWindow *before = document_batch_find(&state->before, file->path);
            int opened_by_other_row = 0;
            for (j = 0; j < state->document_count; ++j) {
                if (state->files[j].decision == RB_PREF_EFFECT_OPEN &&
                    !_wcsicmp(file->wide, state->files[j].wide)) opened_by_other_row = 1;
            }
            if (!opened_by_other_row && (row ? row->doc : NULL) != (before ? before->doc : NULL)) return 0;
            ++state->skipped;
        } else {
            if (!row || row->type != file->type || (file->type != RB_DOCSET_SIMULATION && !row->window)) return 0;
            if (file->decision == RB_PREF_EFFECT_OPEN) {
                if (row->dirty) return 0;
                ++state->opened;
            } else {
                if (row->doc != file->prior_doc) return 0;
                ++state->reused;
            }
        }
    }
    for (i = 0; i < prior_count; ++i)
        if (AT(now.rows, i) != AT(state->original_sets, i)) return 0;
    for (i = 0; i < state->group_count; ++i) {
        RbPrefEffectGroup *group = &state->groups[i];
        if (!document_set_menus_match(&now, group->name, 1)) return 0;
        for (j = 0; j < group->seen; ++j) {
            Id row = AT(now.rows, prior_count++);
            if (!observe_exact_class(row, now.item_class) || !document_set_named(row, group->name) ||
                !CHAR0(row, "open") ||
                !document_set_same_path(SEND0(row, "documentName"), state->files[group->first_file + j].path))
                return 0;
            ++state->added_members;
        }
    }
    for (i = 0; i < state->file_count; ++i) {
        char observed[65];
        if (state->files[i].missing) {
            if (!treno_import_absent(state->files[i].wide)) return 0;
        } else if (!live_regular_digest(state->files[i].wide, observed) ||
                   strcmp(observed, state->files[i].sha)) return 0;
    }
    return 1;
}

static void pref_project_receipt_incidents(RbJsonBuf *out, const RbPrefProjectEffects *state,
                                          const unsigned char *active)
{
    unsigned i, emitted = 0;
    rb_jbuf_char(out, '[');
    for (i = 0; i < state->original_incident_count; ++i) {
        if (!active[i]) continue;
        if (emitted++) rb_jbuf_char(out, ',');
        document_set_write_string(out, state->original_incident_names[i]);
    }
    rb_jbuf_char(out, ']');
}

static void pref_project_receipt(RbJsonBuf *out, const RbPrefProjectEffects *state)
{
    unsigned i;
    rb_jbuf_key(out, "project_effects", 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "original_application_reader_invoked", 0); rb_jbuf_bool(out, state->reader_attempted);
    rb_jbuf_key(out, "original_session_callbacks_invoked", 1); rb_jbuf_bool(out, state->callbacks_attempted);
    rb_jbuf_key(out, "verified", 1); rb_jbuf_bool(out, state->verified);
    rb_jbuf_key(out, "verified_open_documents", 1); rb_jbuf_uint(out, state->opened);
    rb_jbuf_key(out, "verified_reused_documents", 1); rb_jbuf_uint(out, state->reused);
    rb_jbuf_key(out, "verified_skipped_documents", 1); rb_jbuf_uint(out, state->skipped);
    rb_jbuf_key(out, "native_projection_sha256", 1);
    if (*state->projection_sha) rb_jbuf_str(out, state->projection_sha); else rb_jbuf_null(out);
    rb_jbuf_key(out, "projection_cleanup", 1); rb_jbuf_str(out,
        state->projection_cleanup_error ? "retained" : (*state->projection_dir ? "removed" : "not_needed"));
    if (state->projection_cleanup_error) {
        char residual[RB_SAVE_ALL_TEXT];
        rb_jbuf_key(out, "projection_cleanup_windows_error", 1); rb_jbuf_uint(out, state->projection_cleanup_error);
        rb_jbuf_key(out, "retained_projection_directory", 1);
        if (WideCharToMultiByte(CP_UTF8, 0, state->projection_dir, -1, residual, sizeof(residual), NULL, NULL))
            rb_jbuf_str(out, residual);
        else rb_jbuf_null(out);
    }
    rb_jbuf_key(out, "verified_document_set_members", 1); rb_jbuf_uint(out, state->added_members);
    rb_jbuf_key(out, "incident_selection_in_source", 1); rb_jbuf_uint(out, state->incident_count);
    rb_jbuf_key(out, "active_incident_names_before", 1);
    pref_project_receipt_incidents(out, state, state->incident_use_before);
    rb_jbuf_key(out, "active_incident_names_after", 1);
    if (state->verified) pref_project_receipt_incidents(out, state, state->incident_use_after);
    else rb_jbuf_null(out);
    rb_jbuf_key(out, "open_documents", 1); rb_jbuf_char(out, '[');
    if (state->verified) {
        for (i = 0; i < state->document_count; ++i) {
            const RbPrefEffectFile *file = &state->files[i];
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_char(out, '{');
            rb_jbuf_key(out, "path", 0); document_set_write_string(out, file->path);
            rb_jbuf_key(out, "sha256", 1);
            if (file->missing) rb_jbuf_null(out); else rb_jbuf_str(out, file->sha);
            rb_jbuf_key(out, "result", 1);
            rb_jbuf_str(out, file->decision == RB_PREF_EFFECT_OPEN ? "opened" :
                             (file->decision == RB_PREF_EFFECT_REUSE ? "reused" : "skipped"));
            rb_jbuf_char(out, '}');
        }
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "applied_document_set_names", 1); rb_jbuf_char(out, '[');
    if (state->verified) {
        for (i = 0; i < state->group_count; ++i) {
            if (i) rb_jbuf_char(out, ',');
            document_set_write_string(out, state->groups[i].name);
        }
    }
    rb_jbuf_char(out, ']'); rb_jbuf_char(out, '}');
}
