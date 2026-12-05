/* Station replacement and Timetable append or replacement use the
 * original framework alert result, restricted to the known two call sites. */
typedef struct {
    RbGModelDatabase *db;
    Id record, original_keys, original_rows[RB_GMODEL_IMPORT_ROWS], decoded, fresh_root, archive_name;
    const char *stage;
    unsigned prompt_count, selected_records;
    int station, replace, matched, panel_retired, completed;
} RbGModelCatalogImport;

static RbGModelCatalogImport *g_gmodel_catalog_prompt;

static int native_gmodel_catalog_alert(const void *caller, Id title, Id message,
                                      Id default_button, Id alternate_button, Id other_button, int *answer)
{
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    RbGModelCatalogImport *job = g_gmodel_catalog_prompt;
    int station;
    char name[32], text[96], no[16], yes[16];
    if (!base || (caller != base + 0x292d8u && caller != base + 0x290e0u)) return 0;
    station = caller == base + 0x292d8u;
    /* No is the default. Keep it even when the exact native prompt arrives
     * outside a matching RPC or with unknown text/buttons. */
    *answer = 1;
    if (!job || !g_in_rpc_call || job->station != station ||
        !rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) || ++job->prompt_count != 1u || other_button) return 1;
    read_nsstring_utf8(title, name, sizeof(name));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, no, sizeof(no));
    read_nsstring_utf8(alternate_button, yes, sizeof(yes));
    if (strcmp(name, "OpenTrack") || strcmp(no, "No") || strcmp(yes, "Yes") ||
        strcmp(text, station ? "Remove all existing Stations in Database?" : "Remove all existing Timetable Entries in Database?")) return 1;
    job->matched = 1;
    if (job->replace) *answer = 0;
    return 1;
}

static Id gmodel_catalog_ivar(const RbGModelCatalogImport *job, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup(job->station ? "OTStationController" : "OTTimetableController"), name);
    Id value = NULL;
    if (ivar && ivar->types && ivar->types[0] == '@' && ivar->offset >= 4)
        memcpy(&value, (const BYTE *)job->db->controller + ivar->offset, sizeof(value));
    return value;
}

static void gmodel_catalog_decode(void *raw)
{
    RbGModelCatalogImport *job = raw;
    job->decoded = SEND2(g_lookup("GMUnarchiver"), "unarchiveObjectWithName:fromFile:",
                         make_nsstring_ansi("RootObject"), job->db->target_name);
}

static int gmodel_catalog_matches_station_keys(const RbGModelCatalogImport *job)
{
    Id keys = SEND0(job->decoded, "allKeys");
    unsigned i, count = UINT0(keys, "count");
    if (!count || count > RB_GMODEL_IMPORT_ROWS || UINT0(job->fresh_root, "count") != count) return 0;
    for (i = 0; i < count; ++i) {
        Id key = AT(keys, i), row = SEND1(job->fresh_root, "objectForKey:", key);
        if (!observe_exact_class(row, g_lookup("OTStation")) || !CHAR1(SEND0(row, "stationSign"), "isEqualToString:", key)) return 0;
    }
    return 1;
}

static int gmodel_catalog_timetable_intake(RbGModelCatalogImport *job)
{
    Id keys = SEND0(job->decoded, "allKeys");
    unsigned count = UINT0(keys, "count"), old_count = job->db->source_records, i;
    int first_index_seen = 0;
    if (count > RB_GMODEL_IMPORT_ROWS || old_count > RB_GMODEL_IMPORT_ROWS) return 0;
    for (i = 0; i < old_count; ++i) {
        Id key = AT(job->original_keys, i), row = SEND1(job->db->root, "objectForKey:", key);
        if (!observe_exact_class(row, g_lookup("OTTimetable")) || CHAR1(SEND0(row, "courseID"), "isEqualToString:", job->record)) return 0;
        job->original_rows[i] = row;
    }
    for (i = 0; i < count; ++i) {
        Id key = AT(keys, i), row = SEND1(job->decoded, "objectForKey:", key);
        if (!observe_exact_class(row, g_lookup("OTTimetable"))) return 0;
        if (!CHAR1(SEND0(row, "courseID"), "isEqualToString:", job->record)) continue;
        if (SEND1(job->db->root, "objectForKey:", key)) return 0;
        if (INT0(row, "index") == 0) first_index_seen += 1;
        ++job->selected_records;
    }
    return first_index_seen == 1 && job->selected_records > 0u;
}

static void gmodel_catalog_commit_timetable(void *raw)
{
    RbGModelCatalogImport *job = raw;
    Id controller = job->db->controller, table = gmodel_catalog_ivar(job, "protimFilterCourseTableView");
    Id panel = gmodel_catalog_ivar(job, "protimFilterPanel"), rows = gmodel_catalog_ivar(job, "protimCourseArray");
    Id button = gmodel_catalog_ivar(job, "protimFilterImportButton");
    Class cls = g_lookup("OTTimetableController");
    unsigned count = UINT0(rows, "count"), chosen = RB_GMODEL_IMPORT_ROWS, i;
    job->stage = "binding_original_timetable_filter";
    if (!panel || !CHAR0(panel, "isVisible") || !observe_exact_class(table, g_lookup("NSTableView")) ||
        !count || count > RB_GMODEL_IMPORT_ROWS || UINT0(table, "numberOfRows") != count ||
        !gmodel_database_valid_root(job->db, gmodel_catalog_ivar(job, "importTimetableDict")) ||
        !ott_panel_button(button, controller, "protimFilterImportPressed:") ||
        !gmodel_database_method(cls, "protimFilterImportPressed:", 0, "v12@0:4@8", 0x6aa480u) ||
        !gmodel_database_method(cls, "protimFilterSelectCoursePressed:", 0, "v12@0:4@8", 0x6a93d4u) ||
        !gmodel_database_method(cls, "protimFilterDeselectCoursePressed:", 0, "v12@0:4@8", 0x6a9488u)) return;
    job->stage = "selecting_exact_nonconflicting_timetable_course";
    for (i = 0; i < count; ++i) {
        Id candidate = AT(rows, i);
        if (!observe_exact_class(candidate, g_lookup("OTImportCourse"))) return;
        if (CHAR1(SEND0(candidate, "courseID"), "isEqualToString:", job->record)) {
            if (chosen != RB_GMODEL_IMPORT_ROWS) return;
            chosen = i;
        } else if (CHAR0(candidate, "use")) {
            if (!gmodel_import_select_row(table, i)) return;
            VOID1(controller, "protimFilterDeselectCoursePressed:", NULL);
        }
    }
    if (chosen == RB_GMODEL_IMPORT_ROWS || !gmodel_import_select_row(table, chosen)) return;
    VOID1(controller, "protimFilterSelectCoursePressed:", NULL);
    for (i = 0; i < count; ++i) if ((CHAR0(AT(rows, i), "use") != 0) != (i == chosen)) return;
    if (!CHAR0(button, "isEnabled") || g_alert_triggered) return;
    job->stage = job->replace ? "original_timetable_import_remove_existing_prompt" :
                                "original_timetable_import_keep_existing_prompt";
    VOID1(controller, "protimFilterImportPressed:", button);
    job->panel_retired = !CHAR0(panel, "isVisible") && !gmodel_catalog_ivar(job, "importTimetableDict") &&
                        !gmodel_catalog_ivar(job, "protimCourseArray");
}

static int gmodel_catalog_matches_timetable_rows(const RbGModelCatalogImport *job)
{
    Id keys = SEND0(job->fresh_root, "allKeys");
    Id timetable_keys = job->replace ? gmodel_catalog_ivar(job, "timetableKeys") : NULL;
    unsigned i, next_count = UINT0(keys, "count"), old_count = job->db->source_records, additions = 0;
    unsigned retained_count = job->replace ? 0u : old_count;
    if (next_count != retained_count + job->selected_records || job->fresh_root != job->db->root ||
        (job->replace && UINT0(timetable_keys, "count") != next_count)) return 0;
    for (i = 0; i < old_count; ++i) {
        Id actual = SEND1(job->fresh_root, "objectForKey:", AT(job->original_keys, i));
        if (actual != (job->replace ? NULL : job->original_rows[i])) return 0;
    }
    for (i = 0; i < next_count; ++i) {
        Id key = AT(keys, i), row = SEND1(job->fresh_root, "objectForKey:", key);
        if (!observe_exact_class(row, g_lookup("OTTimetable")) ||
            (job->replace && !CHAR1(timetable_keys, "containsObject:", key))) return 0;
        if (CHAR1(SEND0(row, "courseID"), "isEqualToString:", job->record)) {
            Id from = SEND1(job->decoded, "objectForKey:", key);
            if (!observe_exact_class(from, g_lookup("OTTimetable")) || !CHAR1(SEND0(from, "courseID"), "isEqualToString:", job->record)) return 0;
            ++additions;
        }
    }
    return additions == job->selected_records;
}

static void gmodel_catalog_cancel_timetable(void *raw)
{
    RbGModelCatalogImport *job = raw;
    if (gmodel_catalog_ivar(job, "protimCourseArray") &&
        gmodel_database_method(g_lookup("OTTimetableController"), "protimFilterCancelPressed:", 0, "v12@0:4@8", 0x6a924cu))
        VOID1(job->db->controller, "protimFilterCancelPressed:", NULL);
}

static void gmodel_catalog_publish(void *raw)
{
    RbGModelCatalogImport *job = raw;
    VOID1(job->db->controller, job->station ? "exportStationsToFile:" : "exportTimetableToFile:", job->archive_name);
}

static int gmodel_catalog_isolated_timetable_paths(const WCHAR *bound, const WCHAR *input, const WCHAR *output)
{
    static const WCHAR marker[] = L"\\evidence\\gmodel-timetable-replace-107-";
    const WCHAR *folder = wcsstr(bound, marker), *leaf;
    size_t dir_length;
    if (!folder) return 0;
    folder += _countof(marker) - 1u;
    leaf = wcschr(folder, L'\\');
    if (!leaf || leaf == folder || _wcsicmp(leaf, L"\\target-reading\\OTData\\chain.timetable")) return 0;
    dir_length = (size_t)(leaf - bound);
    return !_wcsnicmp(input, bound, dir_length) &&
           !_wcsicmp(input + dir_length, L"\\original-sources\\infrastructure.timetablegmodel") &&
           !_wcsnicmp(output, bound, dir_length) &&
           !_wcsicmp(output + dir_length, L"\\cold-timetable\\chain.timetable");
}

static void gmodel_database_accept_catalog(RbExecCtx *ctx, RbGModelDatabase *db, unsigned family_index,
                                          const WCHAR *bound, const char *bound_sha, const WCHAR *input,
                                          const char *input_ansi, const char *input_sha)
{
    const char *decision = rb_json_as_string(rb_json_get(ctx->params, "decision"));
    const char *record = rb_json_as_string(rb_json_get(ctx->params, "record_id"));
    const char *archive = rb_json_as_string(rb_json_get(ctx->params, "archive_path"));
    const RbGModelDatabaseSeal *seal = &g_gmodel_export_seals[family_index];
    RbGModelCatalogImport job = {0};
    HANDLE bound_lock = INVALID_HANDLE_VALUE, input_lock = INVALID_HANDLE_VALUE;
    WCHAR output[RB_MAX_PATH_LEN];
    char fs_ansi[RB_MAX_PATH_LEN], record_ansi[RB_MAX_NAME_LEN + 1], error[128], actual[65], output_sha[65] = {0};
    int ok = 0;
    job.station = db->spec->db_index == 4u;
    job.db = db;
    if (!decision || !archive || !valid_sha256_text(input_sha) || (!job.station && db->spec->db_index != 3u) ||
        (job.station && (record || (strcmp(decision, "keep") && strcmp(decision, "replace")))) ||
        (!job.station && ((strcmp(decision, "append") && strcmp(decision, "replace")) || !record || !*record ||
                         !utf8_to_ansi_text(record, record_ansi, sizeof(record_ansi)))) ||
        ctx->params->count != (job.station ? 8u : 9u) ||
        !rb_policy_validate_fresh_save_path(&g_policy, archive, output, _countof(output), fs_ansi, sizeof(fs_ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(output, db->spec->source_suffix) || !live_plain_path(output, 0)) goto invalid;
    job.replace = !strcmp(decision, "replace");
    if (!job.station && job.replace &&
        (!gmodel_catalog_isolated_timetable_paths(bound, input, output) ||
         !gmodel_database_method(g_lookup("OTController"), "askTimetableRemoveAll", 0, "c8@0:4", 0x428ff4u))) goto invalid;
    if (g_gmodel_catalog_prompt || _wcsicmp(input, seal->path) || strcmp(input_sha, seal->sha) ||
        (!job.station && (gmodel_catalog_ivar(&job, "importTimetableDict") || gmodel_catalog_ivar(&job, "protimCourseArray"))) ||
        !gmodel_database_method(g_lookup(job.station ? "OTStationController" : "OTTimetableController"),
                               job.station ? "exportStationsToFile:" : "exportTimetableToFile:",
                               0, "v12@0:4@8", job.station ? 0x665bf8u : 0x684eb0u)) goto unverified;
    if (!job.station) job.record = make_nsstring_ansi(record_ansi);
    job.archive_name = make_nsstring_ansi(fs_ansi);
    job.original_keys = SEND0(db->root, "allKeys");
    if (!job.archive_name || (!job.station && !job.record) || UINT0(job.original_keys, "count") != db->source_records) goto unverified;
    __try {
        job.stage = "binding_sealed_original_catalog_input";
        if (!pref_session_file(bound, &bound_lock, actual) || strcmp(actual, bound_sha) ||
            !pref_session_file(input, &input_lock, actual) || strcmp(actual, input_sha) ||
            rb_exception_invoke(gmodel_catalog_decode, &job, NULL) != 1 ||
            !gmodel_database_valid_root(db, job.decoded) || job.decoded == db->root ||
            (!job.station && !gmodel_catalog_timetable_intake(&job)) || g_alert_triggered) __leave;
        job.stage = job.station ? "original_station_import_replacement_prompt" : "original_timetable_import_open_picker";
        /* Only the Station open callback contains the replacement prompt. */
        if (job.station) g_gmodel_catalog_prompt = &job;
        if (!reviewed_native_open_picker(db->app, db->spec->import_selector, NULL, input_ansi, 1, &db->picker) ||
            !db->picker.accepted || !db->picker.file_ok || g_alert_triggered) __leave;
        if (!job.station) {
            if (gmodel_database_root(db) != db->root || !gmodel_database_archive_sha(db->root, actual) ||
                strcmp(actual, db->source_live_sha)) __leave;
            g_gmodel_catalog_prompt = &job;
            if (rb_exception_invoke(gmodel_catalog_commit_timetable, &job, NULL) != 1 || !job.panel_retired || g_alert_triggered) __leave;
        }
        g_gmodel_catalog_prompt = NULL;
        job.fresh_root = gmodel_database_root(db);
        job.completed = job.matched && job.prompt_count == 1u && gmodel_database_valid_root(db, job.fresh_root);
        if (!job.completed) __leave;
        job.stage = "verifying_original_catalog_readback";
        if (job.station && !job.replace) {
            if (job.fresh_root != db->root || !gmodel_database_archive_sha(db->root, actual) || strcmp(actual, db->source_live_sha)) __leave;
        } else if (job.station ? (job.fresh_root == db->root || !gmodel_catalog_matches_station_keys(&job)) :
                                 !gmodel_catalog_matches_timetable_rows(&job)) __leave;
        if (!job.station || job.replace) {
            job.stage = "writing_fresh_original_catalog_readback";
            if (GetFileAttributesW(output) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND ||
                rb_exception_invoke(gmodel_catalog_publish, &job, NULL) != 1 || g_alert_triggered ||
                !live_regular_digest(output, output_sha)) __leave;
        }
        ok = live_regular_digest(bound, actual) && !strcmp(actual, bound_sha) &&
             live_regular_digest(input, actual) && !strcmp(actual, input_sha);
    } __finally {
        g_gmodel_catalog_prompt = NULL;
        if (!job.station && !job.panel_retired) rb_exception_invoke(gmodel_catalog_cancel_timetable, &job, NULL);
        if (input_lock != INVALID_HANDLE_VALUE) CloseHandle(input_lock);
        if (bound_lock != INVALID_HANDLE_VALUE) CloseHandle(bound_lock);
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, ok ? decision : "unverified");
    rb_jbuf_key(&ctx->response, "stage", 1); rb_jbuf_str(&ctx->response, job.stage);
    rb_jbuf_key(&ctx->response, "before_count", 1); rb_jbuf_uint(&ctx->response, db->source_records);
    rb_jbuf_key(&ctx->response, "after_count", 1); rb_jbuf_uint(&ctx->response, UINT0(job.fresh_root, "count"));
    rb_jbuf_key(&ctx->response, "selected_records", 1); rb_jbuf_uint(&ctx->response, job.selected_records);
    rb_jbuf_key(&ctx->response, "prompt_count", 1); rb_jbuf_uint(&ctx->response, job.prompt_count);
    rb_jbuf_key(&ctx->response, "prompt_matched", 1); rb_jbuf_bool(&ctx->response, job.matched);
    rb_jbuf_key(&ctx->response, "panel_retired", 1); rb_jbuf_bool(&ctx->response, job.panel_retired);
    rb_jbuf_key(&ctx->response, "archive_sha256", 1);
    if (*output_sha) rb_jbuf_str(&ctx->response, output_sha); else rb_jbuf_null(&ctx->response);
    ott_panel_picker_receipt(&ctx->response, "original_picker", &db->picker);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Review a Station keep/replace, a nonconflicting Timetable append, or a staged Timetable replacement");
    return;
unverified:
    write_error_json(&ctx->response, ctx->id_val, "G_MODEL_IMPORT_REJECTED", "Use a sealed original export from this session and the reviewed staged catalog");
}
