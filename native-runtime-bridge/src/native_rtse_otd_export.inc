/* Invoke the original RTSE/OTD export command in its licensed native mode.
 * Included after native_otml_export.inc for the identical worksheet binding. */
typedef struct {
    RbOtMlExport scope;
    int rtse, explicit_documents;
    unsigned train_category_count;
    char train_categories[100][96];
} RbRtseOtdJob;

static RbRtseOtdJob *g_native_rtse_otd_export;
static unsigned g_native_rtse_otd_next;

static int native_rtse_otd_export_pending(void)
{
    RbOtMlState state = g_native_rtse_otd_export ? g_native_rtse_otd_export->scope.primary.state : RB_OTML_NONE;
    return state == RB_OTML_QUEUED || state == RB_OTML_SAVE_PANEL;
}

static int native_rtse_otd_menu_allowed(Id app, int rtse)
{
    Class cls = g_lookup("OTController");
    const Ivar *allowed = g_get_ivar(cls, "allowedToRunOpenTrack");
    char startup_allowed = 0;
    int original_rtse, original_otd;
    if (!allowed || allowed->offset != 46 || !observe_exact_class(app, cls)) return 0;
    memcpy(&startup_allowed, (const BYTE *)app + allowed->offset, sizeof(startup_allowed));
    if (!startup_allowed || !CHAR0(app, "isLicensed") || !CHAR0(app, "versionAllowsSaving")) return 0;
    original_rtse = CHAR0(app, "isRTSEVersion") != 0;
    original_otd = CHAR0(app, "isOTDVersion") != 0;
    /* Stock -rtse sets both flags and the original RTSE menu takes precedence. */
    return rtse ? original_rtse : original_otd && !original_rtse;
}

static int native_rtse_otd_check_train_profile(RbRtseOtdJob *job, int capture)
{
    RbOtMlJob *doc = &job->scope.primary;
    Id prefs = SEND0(doc->app, "preferencesController");
    unsigned categories, index, label_index, earlier, sheet;
    if (!observe_exact_class(prefs, g_lookup("OTPreferencesController"))) return 0;
    categories = UINT0(prefs, "noOfTrainTypes");
    if (!categories || categories > _countof(job->train_categories) ||
        (!capture && categories != job->train_category_count)) return 0;
    for (index = 0; index < categories; ++index) {
        char label[sizeof(job->train_categories[0])];
        Id native_name = SEND_UINT(prefs, "trainTypeAtIndex:", index);
        read_nsstring_utf8(native_name, label, sizeof(label));
        if (!label[0] || strlen(label) != UINT0(native_name, "length")) return 0;
        for (label_index = 0; label[label_index]; ++label_index) {
            unsigned char ch = (unsigned char)label[label_index];
            if (ch < 32u || ch > 126u || ch == '<' || ch == '>' || ch == '&' || ch == '"') return 0;
        }
        if (capture) {
            for (earlier = 0; earlier < index; ++earlier) {
                if (!strcmp(job->train_categories[earlier], label)) return 0;
            }
            strcpy_s(job->train_categories[index], sizeof(job->train_categories[index]), label);
        } else if (strcmp(job->train_categories[index], label)) return 0;
    }
    for (sheet = 0; sheet < job->scope.count; ++sheet) {
        const RbOtMlWorksheet *member = &job->scope.worksheets[sheet];
        Id graphics = SEND0(member->object, "graphicArray");
        if (!graphics || UINT0(graphics, "count") != member->graphics) return 0;
        for (index = 0; index < member->graphics; ++index) {
            Id edge = AT(graphics, index);
            Id keys, dictionary;
            if (CHAR0(edge, "isConnModel")) {
                Id local_end = SEND0(edge, "related");
                /* Linked Connector graphics do not contribute a vertex or physical Edge. */
                Id peer, remote_end;
                if (!job->explicit_documents || !observe_exact_class(local_end, g_lookup("OTEndModel")) ||
                    SEND0(local_end, "document") != member->object || SEND0(local_end, "related") != edge ||
                    CHAR0(edge, "isStationEndModel") || CHAR0(local_end, "isStationEndModel")) return 0;
                peer = SEND0(edge, "getBlockEnd");
                remote_end = SEND0(peer, "related");
                if (!observe_exact_class(remote_end, g_lookup("OTEndModel")) ||
                    SEND0(local_end, "actualRelated") != remote_end ||
                    SEND0(remote_end, "actualRelated") != local_end) return 0;
                continue;
            }
            if (!observe_exact_class(edge, g_lookup("OTEdgeModel"))) continue;
            if (job->explicit_documents && (CHAR0(SEND0(edge, "end1"), "isConnModel") ||
                                            CHAR0(SEND0(edge, "end2"), "isConnModel"))) return 0;
            keys = SEND0(edge, "speedKeys");
            dictionary = SEND0(edge, "speedDict");
            /* Stock speed12AtIndex: fills missing categories in the live Edge. */
            if (!keys || !dictionary || UINT0(keys, "count") != UINT0(dictionary, "count") ||
                UINT0(dictionary, "count") < categories) return 0;
        }
    }
    job->train_category_count = categories;
    return 1;
}

static int native_rtse_otd_sources(RbRtseOtdJob *job, int require_active)
{
    if (!native_otml_session(&job->scope, require_active)) return 0;
    if (!job->explicit_documents) return native_otml_source(&job->scope.primary, require_active);
    return native_otml_connectors(&job->scope, 0) && !job->scope.empty_connectors;
}

static void native_rtse_otd_run_stock(void *raw)
{
    RbRtseOtdJob *job = (RbRtseOtdJob *)raw;
    RbOtMlJob *doc = &job->scope.primary;
    if (!native_rtse_otd_menu_allowed(doc->app, job->rtse) || !native_rtse_otd_sources(job, 1) ||
        !native_rtse_otd_check_train_profile(job, 0) ||
        !native_otml_absent(doc->target) || !live_plain_path(doc->target, 0) ||
        !observe_exact_class(SEND0(doc->app, "outputController"), g_lookup("OTOutputController")) ||
        !g_lookup("NSSavePanel")) return;

    if (job->rtse) VOID1(doc->app, "exportNetworkDataRTSE:", NULL);
    else VOID1(doc->app, "exportNetworkDataOTD:", NULL);

    if (native_otml_absent(doc->target)) {
        doc->state = RB_OTML_NO_OUTPUT;
        return;
    }
    if (!native_rtse_otd_menu_allowed(doc->app, job->rtse) || !native_rtse_otd_sources(job, 0) ||
        !native_rtse_otd_check_train_profile(job, 0) ||
        !live_regular_digest(doc->target, doc->xml_sha)) return;
    doc->state = RB_OTML_NATIVE_WRITTEN;
}

static VOID CALLBACK native_rtse_otd_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbRtseOtdJob *job = g_native_rtse_otd_export;
    RbOtMlJob *doc;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (!job) return;
    doc = &job->scope.primary;
    if (doc->state != RB_OTML_QUEUED || doc->timer != timer) return;
    doc->timer = 0;
    doc->state = RB_OTML_SAVE_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(native_rtse_otd_run_stock, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || doc->state == RB_OTML_SAVE_PANEL) doc->state = RB_OTML_UNVERIFIED;
    native_otml_unlock(&job->scope);
}

static void native_rtse_otd_receipt(RbExecCtx *ctx, const RbRtseOtdJob *job)
{
    const RbOtMlJob *doc = &job->scope.primary;
    const char *status;
    switch (doc->state) {
    case RB_OTML_QUEUED: status = "queued"; break;
    case RB_OTML_SAVE_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_OTML_NATIVE_WRITTEN: status = "native_file_written"; break;
    case RB_OTML_NO_OUTPUT: status = "no_export_at_target"; break;
    default: status = "native_export_unverified"; break;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "job_id", 0); rb_jbuf_uint(&ctx->response, doc->id);
    rb_jbuf_key(&ctx->response, "status", 1); rb_jbuf_str(&ctx->response, status);
    rb_jbuf_key(&ctx->response, "format", 1); rb_jbuf_str(&ctx->response, job->rtse ? "rtse" : "otd");
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, doc->doc_handle);
    rb_jbuf_key(&ctx->response, "source_path", 1); rb_jbuf_str(&ctx->response, doc->source_text);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, doc->source_sha);
    rb_jbuf_key(&ctx->response, "target_path", 1); rb_jbuf_str(&ctx->response, doc->target_text);
    if (job->explicit_documents) {
        unsigned index;
        rb_jbuf_key(&ctx->response, "documents", 1); rb_jbuf_raw(&ctx->response, "[");
        for (index = 0; index < job->scope.count; ++index) {
            const RbOtMlWorksheet *member = &job->scope.worksheets[index];
            if (index) rb_jbuf_raw(&ctx->response, ",");
            rb_jbuf_raw(&ctx->response, "{");
            rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, member->handle);
            rb_jbuf_key(&ctx->response, "source_path", 1); rb_jbuf_str(&ctx->response, member->path_text);
            rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, member->sha);
            rb_jbuf_raw(&ctx->response, "}");
        }
        rb_jbuf_raw(&ctx->response, "]");
        rb_jbuf_key(&ctx->response, "connector_pair_count", 1); rb_jbuf_uint(&ctx->response, job->scope.connectors);
    }
    if (doc->state == RB_OTML_NATIVE_WRITTEN) {
        unsigned index;
        rb_jbuf_key(&ctx->response, "xml_sha256", 1); rb_jbuf_str(&ctx->response, doc->xml_sha);
        rb_jbuf_key(&ctx->response, "train_categories", 1); rb_jbuf_raw(&ctx->response, "[");
        for (index = 0; index < job->train_category_count; ++index) {
            if (index) rb_jbuf_raw(&ctx->response, ",");
            rb_jbuf_str(&ctx->response, job->train_categories[index]);
        }
        rb_jbuf_raw(&ctx->response, "]");
    }
    end_ok_json(&ctx->response);
}

static void handle_native_rtse_otd_export(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *format = rb_json_as_string(rb_json_get(ctx->params, "format"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *manifest = rb_json_get(ctx->params, "documents");
    const char *failure_code = "NATIVE_RTSE_OTD_SOURCE_UNAVAILABLE";
    const char *failure_detail = "Supply the active saved worksheet and the complete ordered source set with reciprocal connectors";
    char ansi[RB_MAX_PATH_LEN], code[64], error[192];
    const WCHAR *leaf;
    RbRtseOtdJob *job;
    RbOtMlJob *doc;
    RbDocSlot *slot;
    int id, started = 0;

    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) ||
            id <= 0 || !g_native_rtse_otd_export || (unsigned)id != g_native_rtse_otd_export->scope.primary.id)
            goto invalid;
        native_rtse_otd_receipt(ctx, g_native_rtse_otd_export);
        return;
    }
    if (strcmp(action, "start") || ctx->params->count != (manifest ? 6u : 5u) ||
        !format || (strcmp(format, "rtse") && strcmp(format, "otd")) ||
        !target || !valid_sha256_text(sha)) goto invalid;
    if (native_rtse_otd_export_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_RTSE_OTD_EXPORT_BUSY",
                         "The original RTSE or OTD save panel must finish first");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, failure_code, "Cannot allocate the worksheet snapshot");
        return;
    }
    doc = &job->scope.primary;
    __try {
        job->rtse = !strcmp(format, "rtse");
        job->explicit_documents = manifest != NULL;
        doc->app = get_controller();
        doc->doc = (Id)slot->doc_ptr;
        if (!native_rtse_otd_menu_allowed(doc->app, job->rtse)) {
            failure_code = "NATIVE_OPERATION_UNLICENSED";
            failure_detail = "The matching licensed original RTSE or OTD mode must pass its startup permission";
            __leave;
        }
        if (strlen(target) >= sizeof(doc->target_text) ||
            !rb_policy_validate_fresh_save_path(&g_policy, target, doc->target, RB_MAX_PATH_LEN, ansi,
                                                sizeof(ansi), error, sizeof(error)) ||
            !native_otml_absent(doc->target) || !live_plain_path(doc->target, 0)) {
            failure_code = "PATH_POLICY_REJECTED";
            failure_detail = "Choose an absent rtse.xml or otd.xml matching the requested format in an approved local directory";
            __leave;
        }
        leaf = wcsrchr(doc->target, L'\\');
        if (!leaf || wcscmp(leaf + 1, job->rtse ? L"rtse.xml" : L"otd.xml")) {
            failure_code = "PATH_POLICY_REJECTED";
            failure_detail = "Choose an absent rtse.xml or otd.xml matching the requested format in an approved local directory";
            __leave;
        }

        doc->doc_handle = slot->handle_id;
        doc->doc_epoch = slot->doc_epoch;
        doc->graphics = UINT0(SEND0(doc->doc, "graphicArray"), "count");
        doc->topo_dirty = CHAR0(doc->doc, "isDirtyTopo") != 0;
        wcscpy_s(doc->source, _countof(doc->source), slot->source_path);
        strcpy_s(doc->source_sha, sizeof(doc->source_sha), sha);
        strcpy_s(doc->target_text, sizeof(doc->target_text), target);
        if (!save_all_simulation_idle() || !native_otml_bind_worksheets(&job->scope, manifest, 1) ||
            (manifest && (!native_otml_connectors(&job->scope, 1) || job->scope.empty_connectors)) ||
            !native_rtse_otd_sources(job, 1)) __leave;
        if (!native_rtse_otd_check_train_profile(job, 1)) {
            failure_detail = "Every bound worksheet needs complete original Edge speed tables and supported connected geometry";
            __leave;
        }
        doc->timer = SetTimer(NULL, 0, USER_TIMER_MINIMUM, native_rtse_otd_timer);
        if (!doc->timer) __leave;
        doc->id = g_native_rtse_otd_next >= 0x7ffffffeu ? 1u : g_native_rtse_otd_next + 1u;
        doc->state = RB_OTML_QUEUED;
        g_native_rtse_otd_next = doc->id;
        if (g_native_rtse_otd_export) HeapFree(GetProcessHeap(), 0, g_native_rtse_otd_export);
        g_native_rtse_otd_export = job;
        native_rtse_otd_receipt(ctx, job);
        started = 1;
    } __finally {
        if (g_native_rtse_otd_export != job) {
            native_otml_unlock(&job->scope);
            HeapFree(GetProcessHeap(), 0, job);
        }
    }
    if (!started) write_error_json(&ctx->response, ctx->id_val, failure_code, failure_detail);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Start with format, bound worksheet, SHA-256, optional ordered documents and absent XML target, or query the exact job ID");
}
