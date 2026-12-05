/* Stock licensed Netvisio export, with the original format menu and save panel. */
#define RB_NETVISIO_FILES 4u

static const WCHAR *const g_netvisio_suffixes[] = {L".node", L".edge", L".nodeattr", L".edgeattr"};
static const char *const g_netvisio_receipt_keys[] = {
    "node_sha256", "edge_sha256", "nodeattr_sha256", "edgeattr_sha256"
};

typedef struct {
    RbOtMlJob source;
    RbOtMlExport *scope;
    HANDLE station_guard;
    int geographic, topology_refreshed;
    RbOtMlPanelDecision panel_decision;
    int panel_observed, panel_posted, panel_file_ok, panel_accepted, panel_verified, panel_hook_restored, panel_timed_out;
    DWORD panel_error;
    const char *panel_stage, *output_stage, *failed_output_digest;
    char target_ansi[MAX_PATH];
    WCHAR files[RB_NETVISIO_FILES][RB_MAX_PATH_LEN], stations[RB_MAX_PATH_LEN];
    char hashes[RB_NETVISIO_FILES][65], station_sha[65], station_text[RB_SAVE_ALL_TEXT];
} RbNetvisioJob;

static RbNetvisioJob g_native_netvisio_export;
static unsigned g_native_netvisio_next;

static int native_netvisio_export_pending(void)
{
    RbOtMlState state = g_native_netvisio_export.source.state;
    return state == RB_OTML_QUEUED || state == RB_OTML_SAVE_PANEL;
}

static Id native_netvisio_member(Id output, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTOutputController"), name);
    Id value = NULL;
    if (output && ivar) memcpy(&value, (BYTE *)output + ivar->offset, sizeof(value));
    return value;
}

static int native_netvisio_station_source(RbNetvisioJob *job)
{
    Id prefs = SEND0(job->source.app, "preferencesController");
    WCHAR path[RB_MAX_PATH_LEN];
    char text[RB_SAVE_ALL_TEXT], ansi[RB_MAX_PATH_LEN], error[96], sha[65];
    if (!prefs || !save_all_read_path(SEND0(prefs, "stationFileName"), text, sizeof(text)) ||
        !rb_policy_utf8_to_wide_and_ansi(text, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(path, L".stations") || !live_regular_digest(path, sha) ||
        strcmp(sha, job->station_sha)) return 0;
    if (job->stations[0]) return !_wcsicmp(path, job->stations);
    wcscpy_s(job->stations, _countof(job->stations), path);
    strcpy_s(job->station_text, sizeof(job->station_text), text);
    return 1;
}

static int native_netvisio_sources(RbNetvisioJob *job, int require_active)
{
    if (job->scope) return native_otml_session(job->scope, require_active);
    return native_otml_source(&job->source, require_active) && native_netvisio_station_source(job);
}

static int native_netvisio_topology_ids_fit(const RbOtMlExport *scope)
{
    unsigned i;
    int total = 0;
    /* OTTTopoController reserves highestGivenID + 1 in one signed ID space per document. */
    for (i = 0; i < scope->count; ++i) {
        int highest = INT0(scope->worksheets[i].object, "highestGivenID");
        if (highest < 0 || highest >= INT_MAX - total) return 0;
        total += highest + 1;
    }
    return 1;
}

static void native_netvisio_release_sources(RbNetvisioJob *job)
{
    if (job->scope) native_otml_unlock(job->scope);
    if (job->source.source_guard && job->source.source_guard != INVALID_HANDLE_VALUE) CloseHandle(job->source.source_guard);
    if (job->station_guard && job->station_guard != INVALID_HANDLE_VALUE) CloseHandle(job->station_guard);
    job->source.source_guard = NULL;
    job->station_guard = NULL;
}

static int native_netvisio_targets(const RbNetvisioJob *job)
{
    unsigned i;
    for (i = 0; i < RB_NETVISIO_FILES; ++i) {
        if (!live_plain_path(job->files[i], 0) || !native_otml_absent(job->files[i])) return 0;
    }
    return 1;
}

#include "native_netvisio_save_panel.inc"

static int native_netvisio_empty_file_digest(const WCHAR *path, char sha[65])
{
    static const char empty_sha256[] = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE file;
    int empty;
    if (!live_plain_path(path, 1)) return 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    empty = GetFileType(file) == FILE_TYPE_DISK && GetFileInformationByHandle(file, &info) &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            !info.nFileSizeHigh && !info.nFileSizeLow;
    if (empty) memcpy(sha, empty_sha256, sizeof(empty_sha256));
    CloseHandle(file);
    return empty;
}

static int native_netvisio_digest(const RbNetvisioJob *job, unsigned i, char sha[65])
{
    const WCHAR *path = job->files[i];
    /* Stock always leaves .edgeattr empty and leaves .edge empty without station neighbours. */
    if (i == 3u) return native_netvisio_empty_file_digest(path, sha);
    return live_regular_digest(path, sha) || (i == 1u && native_netvisio_empty_file_digest(path, sha));
}

static int native_netvisio_choose(Id popup, int geographic)
{
    Id selected, item;
    int i, chosen = -1;
    Class cls = g_lookup("NSPopUpButton");
    if (!cls || !CHAR1(popup, "isKindOfClass:", cls) || INT0(popup, "numberOfItems") != 2) return 0;
    for (i = 0; i < 2; ++i) {
        item = SEND_UINT(popup, "itemAtIndex:", (unsigned)i);
        if (!item) return 0;
        if ((INT0(item, "tag") != 0) != geographic) continue;
        if (chosen != -1) return 0;
        chosen = i;
    }
    if (chosen == -1) return 0;
    VOID_INT(popup, "selectItemAtIndex:", chosen);
    selected = SEND0(popup, "selectedItem");
    return selected && selected == SEND_UINT(popup, "itemAtIndex:", (unsigned)chosen) &&
           (INT0(selected, "tag") != 0) == geographic;
}

static void native_netvisio_run_stock(void *raw)
{
    RbNetvisioJob *job = (RbNetvisioJob *)raw;
    Id app = job->source.app, output = SEND0(app, "outputController"), panel, popup;
    unsigned i, absent = 0u;
    if (!native_netvisio_sources(job, 1) || !native_netvisio_targets(job) ||
        !observe_exact_class(output, g_lookup("OTOutputController")) || !g_lookup("NSSavePanel")) return;
    panel = native_netvisio_member(output, "netvisioExportPanel");
    if (panel && CHAR0(panel, "isVisible")) return;
    VOID1(app, "exportNetworkDataNetvisio:", NULL);
    panel = native_netvisio_member(output, "netvisioExportPanel");
    popup = native_netvisio_member(output, "netvisioExportMenu");
    if (!panel || !CHAR0(panel, "isVisible")) return;
    if (!native_netvisio_choose(popup, job->geographic) || !native_netvisio_sources(job, 0)) {
        VOID1(output, "netvisioExportCancelPressed:", NULL);
        return;
    }
    if (job->panel_decision == RB_OTML_PANEL_OPERATOR) {
        VOID1(output, "netvisioExportExportPressed:", NULL);
    } else {
        if (!native_netvisio_panel_begin(job)) {
            VOID1(output, "netvisioExportCancelPressed:", NULL);
            return;
        }
        __try {
            VOID1(output, "netvisioExportExportPressed:", NULL);
        } __finally {
            job->panel_hook_restored = native_netvisio_panel_end(job);
        }
        if (!job->panel_hook_restored || !job->panel_verified) return;
    }
    /* The original Netvisio button refreshes derived topology before it
     * opens the save panel, including when the operator cancels. */
    if (job->scope) {
        for (i = 0; i < job->scope->count; ++i) {
            RbOtMlWorksheet *entry = &job->scope->worksheets[i];
            if (entry->topo_dirty && !CHAR0(entry->object, "isDirtyTopo")) {
                entry->topo_dirty = 0;
                job->topology_refreshed = 1;
            }
        }
    } else if (job->source.topo_dirty && !CHAR0(job->source.doc, "isDirtyTopo")) {
        job->source.topo_dirty = 0;
        job->topology_refreshed = 1;
    }
    job->output_stage = "checking_source_after_original_export";
    if (!native_netvisio_sources(job, 0)) return;
    for (i = 0; i < RB_NETVISIO_FILES; ++i) if (native_otml_absent(job->files[i])) ++absent;
    if (absent == RB_NETVISIO_FILES) {
        job->output_stage = "all_outputs_absent";
        if (job->panel_decision != RB_OTML_PANEL_SAVE) job->source.state = RB_OTML_NO_OUTPUT;
        return;
    }
    job->output_stage = "checking_expected_output_set";
    if (absent || job->panel_decision == RB_OTML_PANEL_CANCEL) return;
    job->output_stage = "checking_output_digests";
    for (i = 0; i < RB_NETVISIO_FILES; ++i) {
        if (!native_netvisio_digest(job, i, job->hashes[i])) {
            job->failed_output_digest = g_netvisio_receipt_keys[i];
            return;
        }
    }
    job->output_stage = "output_digests_verified";
    job->source.state = RB_OTML_NATIVE_WRITTEN;
}

static VOID CALLBACK native_netvisio_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbNetvisioJob *job = &g_native_netvisio_export;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (job->source.state != RB_OTML_QUEUED || job->source.timer != timer) return;
    job->source.timer = 0;
    job->source.state = RB_OTML_SAVE_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(native_netvisio_run_stock, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || job->source.state == RB_OTML_SAVE_PANEL) job->source.state = RB_OTML_UNVERIFIED;
    native_netvisio_release_sources(job);
}

static void native_netvisio_receipt(RbExecCtx *ctx, const RbNetvisioJob *job)
{
    const char *status;
    unsigned i;
    switch (job->source.state) {
    case RB_OTML_QUEUED: status = "queued"; break;
    case RB_OTML_SAVE_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_OTML_NATIVE_WRITTEN: status = "native_files_written"; break;
    case RB_OTML_NO_OUTPUT: status = "no_export_at_target"; break;
    default: status = "native_export_unverified"; break;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "job_id", 0); rb_jbuf_uint(&ctx->response, job->source.id);
    rb_jbuf_key(&ctx->response, "status", 1); rb_jbuf_str(&ctx->response, status);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, job->source.doc_handle);
    rb_jbuf_key(&ctx->response, "source_path", 1); rb_jbuf_str(&ctx->response, job->source.source_text);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, job->source.source_sha);
    rb_jbuf_key(&ctx->response, "station_path", 1); rb_jbuf_str(&ctx->response, job->station_text);
    rb_jbuf_key(&ctx->response, "station_sha256", 1); rb_jbuf_str(&ctx->response, job->station_sha);
    if (job->scope) {
        rb_jbuf_key(&ctx->response, "documents", 1); rb_jbuf_char(&ctx->response, '[');
        for (i = 0; i < job->scope->count; ++i) {
            const RbOtMlWorksheet *entry = &job->scope->worksheets[i];
            if (i) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, entry->handle);
            rb_jbuf_key(&ctx->response, "source_path", 1); rb_jbuf_str(&ctx->response, entry->path_text);
            rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, entry->sha);
            rb_jbuf_char(&ctx->response, '}');
        }
        rb_jbuf_char(&ctx->response, ']');
    }
    rb_jbuf_key(&ctx->response, "target_path", 1); rb_jbuf_str(&ctx->response, job->source.target_text);
    rb_jbuf_key(&ctx->response, "coordinate_mode", 1);
    rb_jbuf_str(&ctx->response, job->geographic ? "geographic" : "grid");
    rb_jbuf_key(&ctx->response, "topology_refreshed", 1); rb_jbuf_bool(&ctx->response, job->topology_refreshed);
    if (job->panel_decision != RB_OTML_PANEL_OPERATOR) native_netvisio_panel_receipt(&ctx->response, job);
    if (job->output_stage) export_db_put_string(&ctx->response, "output_stage", job->output_stage);
    if (job->failed_output_digest) export_db_put_string(&ctx->response, "failed_output_digest", job->failed_output_digest);
    if (job->source.state == RB_OTML_NATIVE_WRITTEN) {
        for (i = 0; i < RB_NETVISIO_FILES; ++i) {
            rb_jbuf_key(&ctx->response, g_netvisio_receipt_keys[i], 1);
            rb_jbuf_str(&ctx->response, job->hashes[i]);
        }
    }
    end_ok_json(&ctx->response);
}

static int native_netvisio_sha(const char *sha)
{
    return sha && strlen(sha) == 64u && strspn(sha, "0123456789abcdef") == 64u;
}

static int native_netvisio_paths(RbNetvisioJob *job, const char *target)
{
    char ansi[RB_MAX_PATH_LEN], error[160];
    const unsigned char *ch;
    size_t stem;
    unsigned i;
    if (!rb_policy_validate_fresh_save_path(&g_policy, target, job->files[0], RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->files[0], L".node")) return 0;
    if (job->panel_decision != RB_OTML_PANEL_OPERATOR) {
        if (strlen(ansi) >= sizeof(job->target_ansi)) return 0;
        for (ch = (const unsigned char *)ansi; *ch; ++ch) if (*ch < 32u || *ch > 126u) return 0;
        strcpy_s(job->target_ansi, sizeof(job->target_ansi), ansi);
    }
    stem = (size_t)(wcsrchr(job->files[0], L'.') - job->files[0]);
    for (i = 1u; i < RB_NETVISIO_FILES; ++i) {
        if (stem + wcslen(g_netvisio_suffixes[i]) >= RB_MAX_PATH_LEN) return 0;
        wcsncpy_s(job->files[i], RB_MAX_PATH_LEN, job->files[0], stem);
        wcscat_s(job->files[i], RB_MAX_PATH_LEN, g_netvisio_suffixes[i]);
    }
    return native_netvisio_targets(job);
}

static void handle_native_netvisio_export(RbExecCtx *ctx)
{
    RbNetvisioJob job = {0};
    RbOtMlJob *source = &job.source;
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *station_sha = rb_json_as_string(rb_json_get(ctx->params, "station_sha256"));
    const char *mode = rb_json_as_string(rb_json_get(ctx->params, "coordinate_mode"));
    const RbJsonValue *manifest = rb_json_get(ctx->params, "documents");
    const RbJsonValue *panel_value = rb_json_get(ctx->params, "panel_decision");
    const char *decision = rb_json_as_string(panel_value);
    char code[64], error[192];
    RbDocSlot *slot;
    int id;

    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) ||
            id <= 0 || (unsigned)id != g_native_netvisio_export.source.id) goto invalid;
        native_netvisio_receipt(ctx, &g_native_netvisio_export);
        return;
    }
    if (strcmp(action, "start") || ctx->params->count != 6u + (panel_value != NULL) + (manifest != NULL) || !target || !mode ||
        (strcmp(mode, "grid") && strcmp(mode, "geographic")) ||
        !native_netvisio_sha(sha) || !native_netvisio_sha(station_sha)) goto invalid;
    if (panel_value) {
        if (!decision || (strcmp(decision, "save") && strcmp(decision, "cancel"))) goto invalid;
        job.panel_decision = !strcmp(decision, "save") ? RB_OTML_PANEL_SAVE : RB_OTML_PANEL_CANCEL;
        job.panel_stage = "queued_original_node_panel";
    }
    if (native_netvisio_export_pending() || native_otml_export_pending()) goto unavailable;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    source->app = get_controller();
    source->doc = (Id)slot->doc_ptr;
    if (!source->app || !CHAR0(source->app, "isLicensed") || !CHAR0(source->app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "The stock Netvisio menu requires an authorized export edition");
        return;
    }
    if (strlen(target) >= sizeof(source->target_text) || !native_netvisio_paths(&job, target)) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                         "Choose a new .node basename whose three companion files are absent");
        return;
    }
    source->doc_handle = slot->handle_id;
    source->doc_epoch = slot->doc_epoch;
    source->graphics = UINT0(SEND0(source->doc, "graphicArray"), "count");
    source->topo_dirty = CHAR0(source->doc, "isDirtyTopo") != 0;
    wcscpy_s(source->source, _countof(source->source), slot->source_path);
    strcpy_s(source->source_sha, sizeof(source->source_sha), sha);
    strcpy_s(source->target_text, sizeof(source->target_text), target);
    strcpy_s(job.station_sha, sizeof(job.station_sha), station_sha);
    job.geographic = !strcmp(mode, "geographic");
    if (manifest) {
        job.scope = calloc(1, sizeof(*job.scope));
        if (!job.scope) goto unavailable;
        job.scope->primary = *source;
        job.scope->catalog_required = 1;
        if (!save_all_simulation_idle() || !native_otml_bind_worksheets(job.scope, manifest, 0) ||
            !native_netvisio_topology_ids_fit(job.scope) ||
            !native_otml_connectors(job.scope, 1) || !native_otml_stations(job.scope, 1) ||
            strcmp(job.scope->stations.source_sha, station_sha) || !native_netvisio_sources(&job, 1)) goto unavailable;
        strcpy_s(source->source_text, sizeof(source->source_text), job.scope->primary.source_text);
        strcpy_s(job.station_text, sizeof(job.station_text), job.scope->stations.source_path);
    } else {
        if (!worksheet_file_suffix(source->source, L".opentrack") ||
            !save_all_read_path(SEND0(source->doc, "docFileName"), source->source_text, sizeof(source->source_text)) ||
            !native_netvisio_sources(&job, 1)) goto unavailable;
        source->source_guard = CreateFileW(source->source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                          FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (source->source_guard == INVALID_HANDLE_VALUE) goto unavailable;
        job.station_guard = CreateFileW(job.stations, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (job.station_guard == INVALID_HANDLE_VALUE) goto unavailable;
    }
    source->id = g_native_netvisio_next >= 0x7ffffffeu ? 1u : g_native_netvisio_next + 1u;
    source->state = RB_OTML_QUEUED;
    source->timer = SetTimer(NULL, 0, 1, native_netvisio_timer);
    if (!source->timer) goto unavailable;
    g_native_netvisio_next = source->id;
    free(g_native_netvisio_export.scope);
    g_native_netvisio_export = job;
    native_netvisio_receipt(ctx, &g_native_netvisio_export);
    return;

unavailable:
    native_netvisio_release_sources(&job);
    free(job.scope);
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_NETVISIO_SOURCE_UNAVAILABLE",
                     "Bind the active saved worksheet, every open worksheet in order when using documents, and the saved Stations catalog");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Start with a bound worksheet and catalog, or query the exact Netvisio job");
}
