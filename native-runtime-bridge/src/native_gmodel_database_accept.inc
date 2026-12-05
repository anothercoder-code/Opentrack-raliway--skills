/* Commit one nonconflicting row through the original import panel. */
typedef struct {
    WCHAR path[RB_MAX_PATH_LEN];
    char sha[65];
} RbGModelDatabaseSeal;

static RbGModelDatabaseSeal g_gmodel_export_seals[_countof(g_gmodel_databases)];

typedef struct {
    const char *row_class, *identity, *preview, *accept_button, *cancel_button;
    const char *select_button, *deselect_button;
    unsigned accept_va, cancel_va, select_va, deselect_va;
} RbGModelImportPanel;

static const RbGModelImportPanel g_gmodel_import_panels[] = {
    {"OTTrain", "trainName", "importTrainList", "guiImportImportButton", "guiImportCancelButton",
     NULL, NULL, 0x6cc9fcu, 0x6ccbc0u, 0u, 0u},
    {"OTCourse", "courseID", "importCourseList", "guiImportImportButton", "guiImportCancelButton",
     "guiImportSelectButton", "guiImportDeselectButton", 0x469508u, 0x469734u, 0x4693a0u, 0x469454u},
    {0},
    {"OTDestInfo", "itemName", "importDestInfoList", "guiDestImportImportButton", "guiDestImportCancelButton",
     "guiDestImportSelectButton", "guiDestImportDeselectButton", 0x48edc8u, 0x48efb0u, 0x48ec60u, 0x48ed14u},
    {0},
};

#define RB_GMODEL_IMPORT_ROWS 256u

typedef struct {
    RbGModelDatabase *db;
    const RbGModelImportPanel *spec;
    Class controller_class;
    Id record_name, archive_name, selected, new_row;
    Id before[RB_GMODEL_IMPORT_ROWS];
    const char *stage;
    unsigned before_count, preview_count;
    int exact_selection, committed, retired;
} RbGModelImport;

static Id gmodel_import_outlet(const RbGModelImport *job, const char *outlet)
{
    Ivar *ivar = outlet ? g_get_ivar(job->controller_class, outlet) : NULL;
    Id value = NULL;
    if (ivar && ivar->types && ivar->types[0] == '@' && ivar->offset >= 4)
        memcpy(&value, (const BYTE *)job->db->controller + ivar->offset, sizeof(value));
    return value;
}

static Id gmodel_import_button(const RbGModelImport *job, const char *outlet, const char *selector, unsigned va)
{
    Id button = gmodel_import_outlet(job, outlet);
    return button && gmodel_database_method(job->controller_class, selector, 0, "v12@0:4@8", va) &&
           ott_panel_button(button, job->db->controller, selector) ? button : NULL;
}

static int gmodel_import_select_row(Id table, unsigned row)
{
    Id selection;
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(table, SEL("selectRow:byExtendingSelection:"), (int)row, 0);
    selection = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    return selection && UINT0(selection, "count") == 1u && INT0(AT(selection, 0), "intValue") == (int)row;
}

static Id gmodel_import_identity(const RbGModelImport *job, Id row)
{
    return observe_exact_class(row, g_lookup(job->spec->row_class)) ? SEND0(row, job->spec->identity) : NULL;
}

static void gmodel_import_run(void *raw)
{
    RbGModelImport *job = raw;
    RbGModelDatabase *db = job->db;
    Id controller = db->controller, preview = gmodel_import_outlet(job, job->spec->preview);
    Id panel = gmodel_import_outlet(job, "importPanel"), table = gmodel_import_outlet(job, "importTableView");
    Id accept, select, deselect, incident, candidate, identity;
    unsigned i, chosen = RB_GMODEL_IMPORT_ROWS, count;
    job->stage = "binding_original_import_panel";
    if (!gmodel_database_valid_root(db, preview) || !panel || !CHAR0(panel, "isVisible") ||
        !observe_exact_class(table, g_lookup("NSTableView"))) return;
    count = UINT0(preview, "count");
    if (count > RB_GMODEL_IMPORT_ROWS || UINT0(table, "numberOfRows") != count) return;
    job->preview_count = count;
    accept = gmodel_import_button(job, job->spec->accept_button, "importImportPressed:", job->spec->accept_va);
    if (!accept || !gmodel_import_button(job, job->spec->cancel_button, "importCancelPressed:", job->spec->cancel_va)) return;
    select = gmodel_import_button(job, job->spec->select_button, "importSelectPressed:", job->spec->select_va);
    deselect = gmodel_import_button(job, job->spec->deselect_button, "importDeselectPressed:", job->spec->deselect_va);
    if (job->spec->select_button && (!select || !deselect)) return;
    if (db->spec->db_index == 2u) {
        incident = gmodel_import_outlet(job, "importIncidentSwitch");
        if (!observe_exact_class(incident, g_lookup("NSButton"))) return;
        VOID_INT(incident, "setState:", 0);
        if (INT0(incident, "state") != 0) return;
    }
    job->stage = "selecting_exact_nonconflicting_record";
    for (i = 0; i < count; ++i) {
        candidate = AT(preview, i);
        identity = gmodel_import_identity(job, candidate);
        if (!identity || !UINT0(identity, "length")) return;
        if (CHAR1(identity, "isEqualToString:", job->record_name)) {
            if (chosen != RB_GMODEL_IMPORT_ROWS) return;
            chosen = i;
            job->selected = candidate;
        }
    }
    if (!job->selected) return;
    for (i = 0; i < count && deselect; ++i) {
        if (i == chosen || !CHAR0(AT(preview, i), "use")) continue;
        if (!gmodel_import_select_row(table, i)) return;
        VOID1(controller, "importDeselectPressed:", deselect);
    }
    if (!gmodel_import_select_row(table, chosen)) return;
    if (select) {
        VOID1(controller, "importSelectPressed:", select);
        for (i = 0; i < count; ++i)
            if ((CHAR0(AT(preview, i), "use") != 0) != (i == chosen)) return;
    }
    if (!CHAR0(accept, "isEnabled") || g_alert_triggered) return;
    job->exact_selection = 1;
    job->stage = "original_import_accept";
    VOID1(controller, "importImportPressed:", accept);
    job->retired = !CHAR0(panel, "isVisible") && !gmodel_import_outlet(job, job->spec->preview);
    if (g_alert_triggered || !job->retired || gmodel_database_root(db) != db->root ||
        UINT0(db->root, "count") != job->before_count + 1u) return;
    job->stage = "verifying_added_and_untouched_records";
    for (i = 0; i < job->before_count + 1u; ++i) {
        unsigned j;
        candidate = AT(db->root, i);
        identity = gmodel_import_identity(job, candidate);
        if (!identity) return;
        if (CHAR1(identity, "isEqualToString:", job->record_name)) {
            if (job->new_row) return;
            job->new_row = candidate;
        } else {
            for (j = 0; j < job->before_count; ++j) if (job->before[j] == candidate) break;
            if (j == job->before_count) return;
            job->before[j] = NULL;
        }
    }
    job->committed = job->new_row != NULL;
}

static void gmodel_import_close(void *raw)
{
    RbGModelImport *job = raw;
    Id button = gmodel_import_button(job, job->spec->cancel_button, "importCancelPressed:", job->spec->cancel_va);
    if (button && gmodel_import_outlet(job, job->spec->preview))
        VOID1(job->db->controller, "importCancelPressed:", button);
}

static void gmodel_import_archive(void *raw)
{
    RbGModelImport *job = raw;
    if (!BOOL2(g_lookup("NSArchiver"), "archiveRootObject:toFile:", job->db->root, job->archive_name))
        job->committed = 0;
}

static void gmodel_database_accept(RbExecCtx *ctx, RbGModelDatabase *db, unsigned family_index,
                                   const WCHAR *bound, const char *bound_sha, const WCHAR *input,
                                   const char *input_ansi, const char *input_sha)
{
    const char *record = rb_json_as_string(rb_json_get(ctx->params, "record_id"));
    const char *archive = rb_json_as_string(rb_json_get(ctx->params, "archive_path"));
    const RbGModelDatabaseSeal *seal = &g_gmodel_export_seals[family_index];
    RbGModelImport job = {0};
    HANDLE bound_lock = INVALID_HANDLE_VALUE, input_lock = INVALID_HANDLE_VALUE;
    WCHAR output[RB_MAX_PATH_LEN];
    char fs_ansi[RB_MAX_PATH_LEN], record_ansi[RB_MAX_NAME_LEN + 1], error[128], actual[65], output_sha[65] = {0};
    unsigned i;
    int ok = 0;
    job.spec = &g_gmodel_import_panels[family_index];
    job.db = db;
    if (ctx->params->count != 8u || !job.spec->row_class || !record || !*record ||
        !utf8_to_ansi_text(record, record_ansi, sizeof(record_ansi)) || !archive || !valid_sha256_text(input_sha) ||
        !rb_policy_validate_fresh_save_path(&g_policy, archive, output, _countof(output), fs_ansi, sizeof(fs_ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(output, db->spec->source_suffix) || !live_plain_path(output, 0)) goto invalid;
    if (_wcsicmp(input, seal->path) || strcmp(input_sha, seal->sha) || db->source_records >= RB_GMODEL_IMPORT_ROWS)
        goto unverified;
    job.controller_class = g_lookup(db->spec->db_index == 5u ? "OTDestInspector" : g_export_db_spec[db->spec->db_index].controller_class);
    job.record_name = make_nsstring_ansi(record_ansi);
    job.archive_name = make_nsstring_ansi(fs_ansi);
    job.before_count = db->source_records;
    if (!job.record_name || !job.archive_name || gmodel_import_outlet(&job, job.spec->preview)) goto unverified;
    for (i = 0; i < job.before_count; ++i) {
        Id name;
        job.before[i] = AT(db->root, i);
        name = gmodel_import_identity(&job, job.before[i]);
        if (!name || CHAR1(name, "isEqualToString:", job.record_name)) goto unverified;
    }
    __try {
        job.stage = "binding_sealed_original_input";
        if (!pref_session_file(bound, &bound_lock, actual) || strcmp(actual, bound_sha) ||
            !pref_session_file(input, &input_lock, actual) || strcmp(actual, input_sha)) __leave;
        job.stage = "original_import_open_picker";
        if (!reviewed_native_open_picker(db->app, db->spec->import_selector, NULL, input_ansi, 1, &db->picker) ||
            !db->picker.accepted || !db->picker.file_ok || g_alert_triggered || gmodel_database_root(db) != db->root ||
            !gmodel_database_archive_sha(db->root, actual) || strcmp(actual, db->source_live_sha)) __leave;
        if (rb_exception_invoke(gmodel_import_run, &job, NULL) != 1 || !job.committed || g_alert_triggered) __leave;
        job.stage = "writing_fresh_typedstream_readback";
        if (GetFileAttributesW(output) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND ||
            rb_exception_invoke(gmodel_import_archive, &job, NULL) != 1 || !job.committed || g_alert_triggered ||
            !live_regular_digest(output, output_sha) || !live_regular_digest(bound, actual) || strcmp(actual, bound_sha) ||
            !live_regular_digest(input, actual) || strcmp(actual, input_sha)) __leave;
        ok = 1;
    } __finally {
        if (job.controller_class && !job.retired) rb_exception_invoke(gmodel_import_close, &job, NULL);
        if (input_lock != INVALID_HANDLE_VALUE) CloseHandle(input_lock);
        if (bound_lock != INVALID_HANDLE_VALUE) CloseHandle(bound_lock);
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, ok ? "original_import_accepted" : "unverified");
    rb_jbuf_key(&ctx->response, "stage", 1); rb_jbuf_str(&ctx->response, job.stage);
    rb_jbuf_key(&ctx->response, "record_id", 1); rb_jbuf_str(&ctx->response, record);
    rb_jbuf_key(&ctx->response, "preview_count", 1); rb_jbuf_uint(&ctx->response, job.preview_count);
    rb_jbuf_key(&ctx->response, "before_count", 1); rb_jbuf_uint(&ctx->response, job.before_count);
    rb_jbuf_key(&ctx->response, "after_count", 1); rb_jbuf_uint(&ctx->response, UINT0(db->root, "count"));
    rb_jbuf_key(&ctx->response, "exact_selection", 1); rb_jbuf_bool(&ctx->response, job.exact_selection);
    rb_jbuf_key(&ctx->response, "panel_retired", 1); rb_jbuf_bool(&ctx->response, job.retired);
    rb_jbuf_key(&ctx->response, "archive_sha256", 1);
    if (*output_sha) rb_jbuf_str(&ctx->response, output_sha); else rb_jbuf_null(&ctx->response);
    ott_panel_picker_receipt(&ctx->response, "original_picker", &db->picker);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Accept an exact nonconflicting train, course, or itinerary row into a fresh archive");
    return;
unverified:
    write_error_json(&ctx->response, ctx->id_val, "G_MODEL_IMPORT_REJECTED", "Use a sealed original export from this session and a unique record absent from the bound catalog");
}
