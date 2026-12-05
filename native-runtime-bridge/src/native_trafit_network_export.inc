/* Invoke the stock trafIT Network command with its own real save panel. */
typedef struct {
    RbOtMlJob worksheet;
    RbTrenoNetworkExport *network;
    HANDLE directory_lock;
    unsigned document_count;
    int original_called, documents_preserved;
    RbTrafitSavePanel panel;
    WCHAR directory[RB_MAX_PATH_LEN], staged_xml[RB_MAX_PATH_LEN];
    char stage_text[RB_TRENO_PATH_TEXT];
} RbTrafitNetworkJob;

static RbTrafitNetworkJob g_native_trafit_network;
static unsigned g_native_trafit_network_next;

static int native_trafit_network_export_pending(void)
{
    RbOtMlState state = g_native_trafit_network.worksheet.state;
    return state == RB_OTML_QUEUED || state == RB_OTML_SAVE_PANEL;
}

static void trafit_network_cleanup(RbTrafitNetworkJob *job)
{
    unsigned i;
    treno_import_close(&job->worksheet.source_guard);
    treno_import_close(&job->directory_lock);
    if (job->network) {
        for (i = 0; i < job->network->document_count; ++i)
            treno_import_close(&job->network->documents[i].lock);
        HeapFree(GetProcessHeap(), 0, job->network);
        job->network = NULL;
    }
    if (*job->directory) (void)RemoveDirectoryW(job->directory);
}

static int trafit_network_stage(RbTrafitNetworkJob *job)
{
    WCHAR parent[RB_MAX_PATH_LEN], *leaf;
    char ansi[RB_MAX_PATH_LEN];
    BY_HANDLE_FILE_INFORMATION info;
    unsigned attempt;
    wcscpy_s(parent, _countof(parent), job->worksheet.target);
    leaf = wcsrchr(parent, L'\\');
    if (!leaf) return 0;
    leaf[1] = 0;
    for (attempt = 0; attempt < 32u; ++attempt) {
        if (_snwprintf_s(job->directory, _countof(job->directory), _TRUNCATE, L"%ls.otr-trafit-net-%lu-%u",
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
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        return 0;
    return _snwprintf_s(job->staged_xml, _countof(job->staged_xml), _TRUNCATE, L"%ls\\Network.xml", job->directory) >= 0 &&
           treno_import_path_text(job->staged_xml, job->stage_text, sizeof(job->stage_text), ansi) &&
           treno_import_absent(job->staged_xml) && trafit_panel_prepare(&job->panel, job->staged_xml, job->stage_text);
}

static int trafit_network_local_worksheet(const RbOtMlJob *doc, int active)
{
    unsigned i;
    Id graphics;
    if (!native_otml_source(doc, active)) return 0;
    graphics = SEND0(doc->doc, "graphicArray");
    for (i = 0; i < doc->graphics; ++i) {
        if (observe_exact_class(AT(graphics, i), g_lookup("OTConnModel"))) return 0;
    }
    return 1;
}

static int trafit_network_documents_unchanged(RbTrafitNetworkJob *job, int active)
{
    if (!job->network) return trafit_network_local_worksheet(&job->worksheet, active);
    return get_controller() == job->network->app && CHAR0(job->network->app, "isLicensed") &&
           CHAR0(job->network->app, "versionAllowsSaving") && treno_network_documents_unchanged(job->network);
}

static int trafit_network_digest(const WCHAR *path, char digest[65])
{
    static const char lf[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE trafit SYSTEM \"trafit.dtd\">\n<trafIT>\n\t<itineraries>\n";
    static const char crlf[] =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n<!DOCTYPE trafit SYSTEM \"trafit.dtd\">\r\n<trafIT>\r\n\t<itineraries>\r\n";
    char prefix[sizeof(crlf) - 1u];
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE stream;
    DWORD length;
    int verified = 0;
    if (!live_plain_path(path, 1)) return 0;
    stream = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (stream == INVALID_HANDLE_VALUE) return 0;
    __try {
        verified = GetFileInformationByHandle(stream, &info) && info.nNumberOfLinks == 1u &&
                   !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                   ReadFile(stream, prefix, (DWORD)sizeof(prefix), &length, NULL) &&
                   ((length >= sizeof(lf) - 1u && !memcmp(prefix, lf, sizeof(lf) - 1u)) ||
                    (length == sizeof(prefix) && !memcmp(prefix, crlf, sizeof(prefix)))) &&
                   live_regular_digest(path, digest);
    } __finally {
        CloseHandle(stream);
    }
    return verified;
}

static void trafit_network_run_stock(void *raw)
{
    RbTrafitNetworkJob *job = (RbTrafitNetworkJob *)raw;
    RbOtMlJob *doc = &job->worksheet;
    char staged[65];
    if (!trafit_network_documents_unchanged(job, 1) ||
        !treno_import_absent(doc->target) || !treno_import_absent(job->staged_xml) ||
        !observe_exact_class(SEND0(doc->app, "outputController"), g_lookup("OTOutputController")) ||
        !g_lookup("NSSavePanel")) return;
    if (!trafit_panel_dispatch(&job->panel, doc->id, job->staged_xml, doc->target, doc->app,
                               "exportNetworkDataTrafit:", &job->original_called)) return;
    job->documents_preserved = trafit_network_documents_unchanged(job, 0);
    if (treno_import_absent(job->staged_xml)) {
        if (job->panel.decision != RB_OTML_PANEL_SAVE &&
            ((!job->network && job->panel.decision == RB_OTML_PANEL_OPERATOR) ||
             (job->documents_preserved && treno_import_absent(doc->target))))
            doc->state = RB_OTML_NO_OUTPUT;
        return;
    }
    if (job->panel.decision == RB_OTML_PANEL_CANCEL ||
        !job->documents_preserved || !trafit_network_digest(job->staged_xml, staged) ||
        !treno_import_absent(doc->target) || !MoveFileExW(job->staged_xml, doc->target, MOVEFILE_WRITE_THROUGH) ||
        !trafit_network_digest(doc->target, doc->xml_sha) || strcmp(staged, doc->xml_sha)) return;
    doc->state = RB_OTML_NATIVE_WRITTEN;
}

static VOID CALLBACK trafit_network_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbTrafitNetworkJob *job = &g_native_trafit_network;
    RbOtMlJob *doc = &job->worksheet;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (doc->state != RB_OTML_QUEUED || doc->timer != timer) return;
    doc->timer = 0;
    doc->state = RB_OTML_SAVE_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(trafit_network_run_stock, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || doc->state == RB_OTML_SAVE_PANEL) doc->state = RB_OTML_UNVERIFIED;
    trafit_network_cleanup(job);
}

static void trafit_network_receipt(RbExecCtx *ctx, const RbTrafitNetworkJob *job)
{
    const RbOtMlJob *doc = &job->worksheet;
    RbJsonBuf *out = &ctx->response;
    const char *status;
    switch (doc->state) {
    case RB_OTML_QUEUED: status = "queued"; break;
    case RB_OTML_SAVE_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_OTML_NATIVE_WRITTEN: status = "native_file_written"; break;
    case RB_OTML_NO_OUTPUT: status = "no_export_at_target"; break;
    default: status = "native_export_unverified"; break;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "job_id", 0); rb_jbuf_uint(out, doc->id);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, status);
    rb_jbuf_key(out, "doc_handle", 1); rb_jbuf_uint(out, doc->doc_handle);
    rb_jbuf_key(out, "original_export_called", 1); rb_jbuf_bool(out, job->original_called);
    rb_jbuf_key(out, "document_count", 1); rb_jbuf_uint(out, job->document_count);
    rb_jbuf_key(out, "documents_preserved", 1); rb_jbuf_bool(out, job->documents_preserved);
    trafit_panel_receipt(out, &job->panel);
    export_db_put_string(out, "source_path", doc->source_text);
    export_db_put_string(out, "source_sha256", doc->source_sha);
    export_db_put_string(out, "target_path", doc->target_text);
    export_db_put_string(out, "native_save_path", job->stage_text);
    export_db_put_string(out, "xml_sha256", doc->state == RB_OTML_NATIVE_WRITTEN ? doc->xml_sha : NULL);
    export_db_put_string(out, "retained_stage", doc->state == RB_OTML_UNVERIFIED &&
                         GetFileAttributesW(job->staged_xml) != INVALID_FILE_ATTRIBUTES ? job->stage_text : NULL);
    end_ok_json(out);
}

static void handle_native_trafit_network_export(RbExecCtx *ctx)
{
    RbTrafitNetworkJob next = {0};
    RbOtMlJob *doc = &next.worksheet;
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *documents = rb_json_get(ctx->params, "documents");
    const RbJsonValue *panel_value = rb_json_get(ctx->params, "panel_decision");
    char ansi[RB_MAX_PATH_LEN], code[64], error[192];
    BY_HANDLE_FILE_INFORMATION info;
    RbDocSlot *slot;
    int id;
    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) ||
            id <= 0 || (unsigned)id != g_native_trafit_network.worksheet.id) goto invalid;
        trafit_network_receipt(ctx, &g_native_trafit_network);
        return;
    }
    if (strcmp(action, "start") || ctx->params->count != (documents ? 3u : 4u) + (panel_value != NULL) ||
        !target || !trafit_panel_decision(panel_value, &next.panel.decision)) goto invalid;
    if (documents) {
        if (documents->type != RB_JSON_ARRAY || !documents->count || documents->count > RB_MAX_DOCS ||
            rb_json_get(ctx->params, "doc_handle") || rb_json_get(ctx->params, "source_sha256")) goto invalid;
    } else if (!valid_sha256_text(sha)) goto invalid;
    if (native_trafit_network_export_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAFIT_NETWORK_BUSY",
                         "Finish the current stock trafIT Network save panel first");
        return;
    }
    slot = NULL;
    if (!documents) {
        slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
        if (!slot) {
            write_error_json(&ctx->response, ctx->id_val, code, error);
            return;
        }
    }
    doc->app = get_controller();
    if (!doc->app || !CHAR0(doc->app, "isLicensed") || !CHAR0(doc->app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "The original trafIT Network menu requires a licensed saving edition");
        return;
    }
    if (strlen(target) >= sizeof(doc->target_text) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, doc->target, RB_MAX_PATH_LEN, ansi,
                                            sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(doc->target, L".xml") || !treno_import_absent(doc->target)) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED", "Choose a fresh local trafIT Network .xml target");
        return;
    }
    strcpy_s(doc->target_text, sizeof(doc->target_text), target);
    if (documents) {
        const RbTrenoNetworkDocument *first;
        int bound;
        next.network = (RbTrenoNetworkExport *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*next.network));
        if (!next.network) goto unavailable;
        next.network->app = doc->app;
        __try {
            next.network->io.output_controller = SEND0(doc->app, "outputController");
            bound = treno_network_open_docs(next.network, documents) && trafit_network_documents_unchanged(&next, 1);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            bound = 0;
        }
        if (!bound) goto unavailable;
        first = &next.network->documents[0];
        next.document_count = next.network->document_count;
        doc->doc_handle = first->handle;
        strcpy_s(doc->source_text, sizeof(doc->source_text), first->path_text);
        strcpy_s(doc->source_sha, sizeof(doc->source_sha), first->sha);
    } else {
        doc->doc = (Id)slot->doc_ptr;
        doc->doc_handle = slot->handle_id;
        doc->doc_epoch = slot->doc_epoch;
        doc->graphics = UINT0(SEND0(doc->doc, "graphicArray"), "count");
        doc->topo_dirty = CHAR0(doc->doc, "isDirtyTopo") != 0;
        wcscpy_s(doc->source, _countof(doc->source), slot->source_path);
        strcpy_s(doc->source_sha, sizeof(doc->source_sha), sha);
        if (!worksheet_file_suffix(doc->source, L".opentrack") ||
            !save_all_read_path(SEND0(doc->doc, "docFileName"), doc->source_text, sizeof(doc->source_text)) ||
            !trafit_network_local_worksheet(doc, 1)) goto unavailable;
        doc->source_guard = CreateFileW(doc->source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (doc->source_guard == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(doc->source_guard, &info) ||
            info.nNumberOfLinks != 1u) goto unavailable;
        next.document_count = 1u;
    }
    if (!trafit_network_stage(&next)) goto unavailable;
    doc->id = g_native_trafit_network_next >= 0x7ffffffeu ? 1u : g_native_trafit_network_next + 1u;
    doc->state = RB_OTML_QUEUED;
    doc->timer = SetTimer(NULL, 0, 1, trafit_network_timer);
    if (!doc->timer) goto unavailable;
    g_native_trafit_network_next = doc->id;
    g_native_trafit_network = next;
    trafit_network_receipt(ctx, &g_native_trafit_network);
    return;
unavailable:
    trafit_network_cleanup(&next);
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAFIT_NETWORK_SOURCE_UNAVAILABLE",
                     "Bind a sole clean local worksheet or every clean open worksheet in document order with exact hashes");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Start with a worksheet and hash or an ordered document binding, plus a fresh XML target, or query the job ID");
}
