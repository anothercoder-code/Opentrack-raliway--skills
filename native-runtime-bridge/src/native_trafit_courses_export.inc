/* Original trafIT Course save dialog and exact candidate publication. */
#include "native_trafit_save_panel.inc"

typedef struct {
    RbTrenoCourses catalog;
    RbOtMlState state;
    unsigned id;
    UINT_PTR timer;
    HANDLE directory_lock;
    int original_called;
    RbTrafitSavePanel panel;
    WCHAR target[RB_MAX_PATH_LEN], directory[RB_MAX_PATH_LEN], staged_xml[RB_MAX_PATH_LEN];
    char target_text[RB_TRENO_PATH_TEXT], stage_text[RB_TRENO_PATH_TEXT];
    char expected[4][65], output_sha[65];
} RbTrafitExportJob;

static RbTrafitExportJob *g_native_trafit_export;
static unsigned g_native_trafit_next;

static int native_trafit_courses_export_pending(void)
{
    const RbTrafitExportJob *job = g_native_trafit_export;
    return job && (job->state == RB_OTML_QUEUED || job->state == RB_OTML_SAVE_PANEL);
}

static void trafit_export_cleanup(RbTrafitExportJob *job)
{
    treno_import_close(&job->catalog.sources.db[2].source_lock);
    treno_import_close(&job->catalog.sources.db[3].source_lock);
    treno_import_close(&job->directory_lock);
    if (*job->directory) (void)RemoveDirectoryW(job->directory);
}

static int trafit_export_stage(RbTrafitExportJob *job)
{
    WCHAR parent[RB_MAX_PATH_LEN], *leaf;
    char ansi[RB_MAX_PATH_LEN];
    unsigned attempt;
    BY_HANDLE_FILE_INFORMATION info;
    wcscpy_s(parent, _countof(parent), job->target);
    leaf = wcsrchr(parent, L'\\');
    if (!leaf) return 0;
    leaf[1] = 0;
    for (attempt = 0; attempt < 32u; ++attempt) {
        if (_snwprintf_s(job->directory, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls.otr-trafit-%lu-%u",
                         parent, GetCurrentProcessId(), ++g_treno_stage_number) < 0) return 0;
        if (CreateDirectoryW(job->directory, NULL)) break;
        job->directory[0] = 0;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    if (!*job->directory) return 0;
    job->directory_lock = CreateFileW(job->directory, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                      NULL);
    if (job->directory_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(job->directory_lock, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    return _snwprintf_s(job->staged_xml, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Courses.xml", job->directory) >= 0 &&
           treno_import_path_text(job->staged_xml, job->stage_text, sizeof(job->stage_text), ansi) &&
           treno_import_absent(job->staged_xml) && trafit_panel_prepare(&job->panel, job->staged_xml, job->stage_text);
}

static int trafit_export_verify(RbTrafitExportJob *job, char expected[65])
{
    RbTrenoXmlRead read = {0};
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE file;
    int checked = 0;
    read.job = &job->catalog;
    read.trafit = 1;
    if (!live_plain_path(job->staged_xml, 1)) return 0;
    file = CreateFileW(job->staged_xml, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    __try {
        checked = (job->panel.decision == RB_OTML_PANEL_OPERATOR ||
                   (GetFileInformationByHandle(file, &info) && info.nNumberOfLinks == 1u &&
                    !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))) &&
                  save_all_existing_digest(job->staged_xml, expected) && treno_xml_read_stream(file, &read);
    } __finally {
        CloseHandle(file);
    }
    return checked;
}

static void trafit_export_run(void *raw)
{
    RbTrafitExportJob *job = (RbTrafitExportJob *)raw;
    RbTrenoCourses *catalog = &job->catalog;
    char staged_sha[65];
    if (!CHAR0(catalog->app, "isLicensed") || !CHAR0(catalog->app, "versionAllowsSaving") ||
        !treno_course_sources_unchanged(catalog) || !treno_import_absent(job->target) ||
        !treno_import_absent(job->staged_xml)) return;
    if (!trafit_panel_dispatch(&job->panel, job->id, job->staged_xml, job->target, catalog->output_controller,
                               "exportCourseTrafit:", &job->original_called)) return;
    if (treno_import_absent(job->staged_xml)) {
        if (job->panel.decision != RB_OTML_PANEL_SAVE &&
            (job->panel.decision == RB_OTML_PANEL_OPERATOR ||
             (treno_import_absent(job->target) && treno_course_sources_unchanged(catalog))))
            job->state = RB_OTML_NO_OUTPUT;
        return;
    }
    if (job->panel.decision == RB_OTML_PANEL_CANCEL ||
        !treno_course_sources_unchanged(catalog) || !trafit_export_verify(job, staged_sha) ||
        !treno_import_absent(job->target) || !MoveFileExW(job->staged_xml, job->target, MOVEFILE_WRITE_THROUGH) ||
        !save_all_existing_digest(job->target, job->output_sha) || strcmp(staged_sha, job->output_sha)) return;
    job->state = RB_OTML_NATIVE_WRITTEN;
}

static VOID CALLBACK trafit_export_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbTrafitExportJob *job = g_native_trafit_export;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (!job || job->state != RB_OTML_QUEUED || job->timer != timer) return;
    job->timer = 0;
    job->state = RB_OTML_SAVE_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(trafit_export_run, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || job->state == RB_OTML_SAVE_PANEL) job->state = RB_OTML_UNVERIFIED;
    trafit_export_cleanup(job);
}

static void trafit_export_receipt(RbExecCtx *ctx, const RbTrafitExportJob *job)
{
    const char *status = "native_export_unverified";
    RbJsonBuf *out = &ctx->response;
    switch (job->state) {
    case RB_OTML_QUEUED: status = "queued"; break;
    case RB_OTML_SAVE_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_OTML_NO_OUTPUT: status = "no_export_at_native_save_path"; break;
    case RB_OTML_NATIVE_WRITTEN: status = "exported"; break;
    default: break;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "job_id", 0); rb_jbuf_uint(out, job->id);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, status);
    rb_jbuf_key(out, "target_path", 1); rb_jbuf_str(out, job->target_text);
    rb_jbuf_key(out, "native_save_path", 1); rb_jbuf_str(out, job->stage_text);
    rb_jbuf_key(out, "original_export_called", 1); rb_jbuf_bool(out, job->original_called);
    trafit_panel_receipt(out, &job->panel);
    rb_jbuf_key(out, "course_count", 1); rb_jbuf_uint(out, job->catalog.course_count);
    rb_jbuf_key(out, "itinerary_count", 1); rb_jbuf_uint(out, job->catalog.itineraries);
    export_db_put_string(out, "courses_sha256", job->catalog.sources.db[2].source_sha);
    export_db_put_string(out, "timetable_sha256", job->catalog.sources.db[3].source_sha);
    export_db_put_string(out, "output_sha256", *job->output_sha ? job->output_sha : NULL);
    export_db_put_string(out, "retained_stage", job->state == RB_OTML_UNVERIFIED &&
                         GetFileAttributesW(job->staged_xml) != INVALID_FILE_ATTRIBUTES ? job->stage_text : NULL);
    end_ok_json(out);
}

static void trafit_export_preflight(void *raw)
{
    RbTrafitExportJob *job = (RbTrafitExportJob *)raw;
    RbTrenoCourses *catalog = &job->catalog;
    if (!treno_course_bind(catalog) || !treno_expected_names(catalog) ||
        !CHAR0(catalog->app, "isLicensed") || !CHAR0(catalog->app, "versionAllowsSaving") ||
        !treno_import_absent(job->target) || !trafit_export_stage(job)) return;
    job->timer = SetTimer(NULL, 0, 1, trafit_export_timer);
}

static void handle_native_trafit_courses_export(RbExecCtx *ctx)
{
    static const char *const keys[] = {"courses_sha256", "courses_live_archive_sha256",
                                       "timetable_sha256", "timetable_live_archive_sha256"};
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *panel_value = rb_json_get(ctx->params, "panel_decision");
    RbOtMlPanelDecision decision;
    char ansi[RB_MAX_PATH_LEN], error[96];
    RbTrafitExportJob *job;
    unsigned i;
    int id, invoked = -1;
    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) || id <= 0 ||
            !g_native_trafit_export || (unsigned)id != g_native_trafit_export->id) goto invalid;
        trafit_export_receipt(ctx, g_native_trafit_export);
        return;
    }
    if (native_trafit_courses_export_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAFIT_EXPORT_BUSY",
                         "Finish the current stock trafIT save panel first");
        return;
    }
    if (!strcmp(action, "inspect") && ctx->params->count == 1u) {
        handle_native_treno_courses(ctx);
        return;
    }
    if (strcmp(action, "start") || ctx->params->count != 6u + (panel_value != NULL) || !target ||
        !trafit_panel_decision(panel_value, &decision)) goto invalid;
    for (i = 0; i < _countof(keys); ++i) {
        if (!valid_sha256_text(rb_json_as_string(rb_json_get(ctx->params, keys[i])))) goto invalid;
    }
    job = (RbTrafitExportJob *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) goto unavailable;
    job->panel.decision = decision;
    if (strlen(target) >= sizeof(job->target_text) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, job->target, RB_MAX_PATH_LEN, ansi,
                                            sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->target, L".xml")) {
        HeapFree(GetProcessHeap(), 0, job);
        goto invalid;
    }
    strcpy_s(job->target_text, sizeof(job->target_text), target);
    for (i = 0; i < _countof(keys); ++i) {
        strcpy_s(job->expected[i], sizeof(job->expected[i]), rb_json_as_string(rb_json_get(ctx->params, keys[i])));
        job->catalog.expected[i] = job->expected[i];
    }
    __try {
        invoked = rb_exception_invoke(trafit_export_preflight, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = -1;
    }
    if (invoked != 1 || !job->timer) {
        if (job->timer) KillTimer(NULL, job->timer);
        trafit_export_cleanup(job);
        HeapFree(GetProcessHeap(), 0, job);
        goto unavailable;
    }
    job->id = g_native_trafit_next >= 0x7ffffffeu ? 1u : g_native_trafit_next + 1u;
    job->state = RB_OTML_QUEUED;
    g_native_trafit_next = job->id;
    if (g_native_trafit_export) HeapFree(GetProcessHeap(), 0, g_native_trafit_export);
    g_native_trafit_export = job;
    trafit_export_receipt(ctx, job);
    return;

unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAFIT_EXPORT_UNAVAILABLE",
                     "Require a licensed idle session with exact live catalog bindings and a fresh XML target");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Inspect the catalogs, start with their four hashes, a fresh XML target and optional Save or Cancel, or query the exact job ID");
}
