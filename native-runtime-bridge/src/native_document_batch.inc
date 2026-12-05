/* Inspect and open the stock folder/recent document lists through the reviewed original opener. */
typedef struct {
    Id path;
    WCHAR wide[RB_MAX_PATH_LEN];
    char digest[65];
    int type, restore_minimized;
    Id existing, resolved;
    const char *collision, *decision, *status;
} RbDocumentBatchRow;

typedef struct {
    RbDocSetSession session;
    RbDocSetWindows before, after;
    RbDocumentBatchRow rows[RB_DOCSET_MAX_MEMBERS];
    unsigned count;
} RbDocumentBatch;

static const RbDocSetWindow *document_batch_find(const RbDocSetWindows *windows, Id path)
{
    const RbDocSetWindow *result = NULL;
    unsigned i;
    for (i = 0; i < windows->count; ++i) {
        if (!document_set_same_path(windows->rows[i].path, path)) continue;
        if (result) return NULL;
        result = &windows->rows[i];
    }
    return result;
}

static int document_batch_matches_type(const RbDocSetWindow *native, int type)
{
    /* OTTController registers an exact OTSimDocument, whose docWindow always returns nil. */
    return native && native->doc && native->type == type && (native->window || type == RB_DOCSET_SIMULATION);
}

static int document_batch_append(RbDocumentBatch *batch, Id path, int type, int restore)
{
    RbDocumentBatchRow *row;
    Id stem, native_match;
    unsigned i;
    if (!path || !type || batch->count == RB_DOCSET_MAX_MEMBERS) return 0;
    row = &batch->rows[batch->count];
    if (!document_set_wide_path(path, row->wide)) return 0;
    row->path = path;
    row->type = type;
    row->restore_minimized = restore;
    (void)live_regular_digest(row->wide, row->digest);
    for (i = 0; i < batch->before.count; ++i) {
        const RbDocSetWindow *other = &batch->before.rows[i];
        WCHAR existing[RB_MAX_PATH_LEN];
        if (!document_set_wide_path(other->path, existing)) continue;
        if (!_wcsicmp(row->wide, existing)) {
            if (row->existing || !document_batch_matches_type(other, type)) row->collision = "ambiguous_window";
            else row->existing = other->doc;
        } else if (document_set_same_stem(row->wide, existing)) {
            row->collision = "different_open_path";
        }
    }
    stem = SEND0(SEND0(path, "lastPathComponent"), "stringByDeletingPathExtension");
    native_match = stem ? SEND1(g_lookup("OTDocument"), "docWithName:", stem) : NULL;
    if (native_match && native_match != row->existing) row->collision = "different_open_path";
    ++batch->count;
    return 1;
}

static int document_batch_folder(RbDocumentBatch *batch, const char *folder)
{
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], err[80];
    Id directory, names, manager;
    DWORD attributes;
    unsigned i, count;
    if (!rb_policy_utf8_to_wide_and_ansi(folder, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), err, sizeof(err)) ||
        !live_plain_path(wide, 1)) return 0;
    attributes = GetFileAttributesW(wide);
    if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    directory = make_nsstring_ansi(ansi);
    manager = SEND0(g_lookup("NSFileManager"), "defaultManager");
    names = SEND1(manager, "directoryContentsAtPath:", directory);
    count = UINT0(names, "count");
    if (!directory || !names || count > 65536u) return 0;
    for (i = 0; i < count; ++i) {
        Id name = AT(names, i), path;
        WCHAR child[RB_MAX_PATH_LEN];
        int type;
        if (CHAR1(batch->session.app, "isDocumentNameForInfrastructureFile:", name)) type = RB_DOCSET_INFRASTRUCTURE;
        else if (CHAR1(batch->session.app, "isDocumentNameForTrainDiagramFile:", name)) type = RB_DOCSET_CORRIDOR;
        else if (CHAR1(batch->session.app, "isDocumentNameForSimFile:", name)) type = RB_DOCSET_SIMULATION;
        else continue;
        path = SEND1(directory, "stringByAppendingPathComponent:", name);
        if (!document_set_wide_path(path, child)) return 0;
        attributes = GetFileAttributesW(child);
        if (attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (document_set_path_type(child) != type || !document_batch_append(batch, path, type, 0)) return 0;
    }
    return 1;
}

static int document_batch_recent(RbDocumentBatch *batch)
{
    Id defaults = SEND0(g_lookup("NSUserDefaults"), "standardUserDefaults");
    Id names = SEND1(defaults, "objectForKey:", make_nsstring_ansi("OT_LastOpenDocumentArray"));
    Id minimized = SEND1(defaults, "objectForKey:", make_nsstring_ansi("OT_LastOpenMiniaturizedDocumentArray"));
    unsigned i, j, n = UINT0(names, "count"), m = UINT0(minimized, "count");
    Class arrays = g_lookup("NSArray"), strings = g_lookup("NSString");
    if (!defaults || !arrays || !strings || n > RB_DOCSET_MAX_MEMBERS || m > RB_DOCSET_MAX_MEMBERS ||
        (names && !CHAR1(names, "isKindOfClass:", arrays)) || (minimized && !CHAR1(minimized, "isKindOfClass:", arrays)))
        return 0;
    for (j = 0; j < m; ++j) if (!CHAR1(AT(minimized, j), "isKindOfClass:", strings)) return 0;
    for (i = 0; i < n; ++i) {
        Id file = AT(names, i);
        WCHAR wide[RB_MAX_PATH_LEN];
        int type, restore = 0;
        if (!CHAR1(file, "isKindOfClass:", strings) || !document_set_wide_path(file, wide) ||
            !(type = document_set_path_type(wide))) return 0;
        for (j = 0; j < m; ++j) if (document_set_same_path(file, AT(minimized, j))) restore = 1;
        if (!document_batch_append(batch, file, type, restore)) return 0;
    }
    return 1;
}

static int document_batch_plan(RbDocumentBatch *batch, const RbJsonValue *members)
{
    unsigned i, j;
    int stopped = 0;
    if (!members || members->type != RB_JSON_ARRAY || members->count != batch->count) return 0;
    for (i = 0; i < batch->count; ++i) {
        RbDocumentBatchRow *row = &batch->rows[i];
        const RbJsonValue *source = members->items[i], *sha_arg = rb_json_get(source, "sha256");
        const char *path = rb_json_as_string(rb_json_get(source, "path"));
        const char *sha = rb_json_as_string(sha_arg);
        const char *decision = rb_json_as_string(rb_json_get(source, "decision"));
        WCHAR reviewed[RB_MAX_PATH_LEN];
        char ansi[RB_MAX_PATH_LEN], err[80];
        if (!source || source->type != RB_JSON_OBJECT || source->count != 3u || !sha_arg || !decision ||
            !rb_policy_utf8_to_wide_and_ansi(path, reviewed, RB_MAX_PATH_LEN, ansi, sizeof(ansi), err, sizeof(err)) ||
            _wcsicmp(row->wide, reviewed) ||
            (*row->digest ? (!valid_sha256_text(sha) || strcmp(row->digest, sha)) : sha_arg->type != RB_JSON_NULL))
            return 0;
        if (stopped) {
            if (strcmp(decision, "skip")) return 0;
        } else if (!strcmp(decision, "stop")) {
            stopped = 1;
        } else if (!strcmp(decision, "open")) {
            if (!*row->digest || row->existing || row->collision) return 0;
            for (j = 0; j < i; ++j)
                if (!strcmp(batch->rows[j].decision, "open") &&
                    document_set_same_stem(row->wide, batch->rows[j].wide)) return 0;
        } else if (!strcmp(decision, "reuse")) {
            if (!*row->digest || !row->existing || row->collision) return 0;
        } else if (strcmp(decision, "skip")) {
            return 0;
        }
        row->decision = decision;
    }
    return 1;
}

static int document_batch_perform(RbDocumentBatch *batch, int recent)
{
    unsigned i;
    int complete = 1, stopped = 0;
    for (i = 0; i < batch->count; ++i) {
        RbDocumentBatchRow *row = &batch->rows[i];
        const RbDocSetWindow *window;
        char sha[65];
        row->status = "skipped";
        if (stopped || !complete) {
            row->status = stopped ? "skipped_after_stop" : "skipped_after_failure";
        } else if (!strcmp(row->decision, "stop")) {
            stopped = 1;
            row->status = "stopped_before_open";
        } else if (strcmp(row->decision, "skip")) {
            row->status = "open_unverified";
            if (!live_regular_digest(row->wide, sha) || strcmp(sha, row->digest)) {
                complete = 0;
                continue;
            }
            if (!row->existing && (!CHAR1(batch->session.app, "tryToOpenDocumentWithName:", row->path) || g_alert_triggered)) {
                complete = 0;
                continue;
            }
            if (!document_set_collect_windows(&batch->session, &batch->after)) return 0;
            window = document_batch_find(&batch->after, row->path);
            if (!document_batch_matches_type(window, row->type) ||
                (row->existing && window->doc != row->existing)) {
                complete = 0;
                continue;
            }
            if (recent && row->restore_minimized && row->type != RB_DOCSET_SIMULATION && !window->minimized) {
                if (row->type == RB_DOCSET_INFRASTRUCTURE)
                    VOID1(batch->session.app, "miniaturizeTheWindow:", window->window);
                else
                    VOID1(batch->session.timetable, "miniaturizeDocumentWithName:", row->path);
                if (!CHAR0(window->window, "isMiniaturized")) {
                    complete = 0;
                    continue;
                }
            }
            row->resolved = window->doc;
            row->status = row->existing ? "reused" : "opened";
        }
    }
    if (recent) {
        VOID0(SEND0(batch->session.app, "simController"), "update");
        VOID0(SEND0(batch->session.app, "courseController"), "update");
        VOID0(document_set_outlet(batch->session.app, "rwsController"), "update");
        VOID_CHAR(document_set_outlet(batch->session.app, "theDestInspector"), "updateWhenInvisible:", 1);
    }
    if (!document_set_collect_windows(&batch->session, &batch->after)) return 0;
    for (i = 0; i < batch->count; ++i) {
        RbDocumentBatchRow *row = &batch->rows[i];
        const RbDocSetWindow *window;
        char sha[65];
        if (strcmp(row->status, "opened") && strcmp(row->status, "reused")) continue;
        window = document_batch_find(&batch->after, row->path);
        if (!document_batch_matches_type(window, row->type) || window->doc != row->resolved ||
            !live_regular_digest(row->wide, sha) || strcmp(sha, row->digest)) {
            row->status = "open_unverified";
            complete = 0;
        }
    }
    for (i = 0; i < batch->before.count; ++i) {
        const RbDocSetWindow *before = &batch->before.rows[i];
        const RbDocSetWindow *after = document_set_window_for_doc(&batch->after, before->doc);
        unsigned j;
        int expected_minimized = before->minimized;
        for (j = 0; j < batch->count; ++j) {
            const RbDocumentBatchRow *row = &batch->rows[j];
            if (recent && row->restore_minimized && row->type != RB_DOCSET_SIMULATION &&
                row->existing == before->doc && !strcmp(row->status, "reused")) expected_minimized = 1;
        }
        if (!after || after->window != before->window || after->type != before->type ||
            after->dirty != before->dirty || after->minimized != expected_minimized ||
            !document_set_same_path(before->path, after->path)) complete = 0;
    }
    return complete;
}

static void document_batch_response(RbExecCtx *ctx, RbDocumentBatch *batch, const char *action, int apply, int complete)
{
    RbJsonBuf *out = &ctx->response;
    unsigned i;
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, action);
    rb_jbuf_key(out, "complete", 1); rb_jbuf_bool(out, complete && !g_alert_triggered);
    rb_jbuf_key(out, "native_alert", 1);
    if (g_alert_triggered) {
        rb_jbuf_str(out, g_alert_summary);
        g_alert_triggered = 0;
    } else rb_jbuf_null(out);
    rb_jbuf_key(out, "members", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < batch->count; ++i) {
        const RbDocumentBatchRow *row = &batch->rows[i];
        const RbDocSetWindow *window = apply ? document_batch_find(&batch->after, row->path) : NULL;
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "path", 0); document_set_write_string(out, row->path);
        rb_jbuf_key(out, "sha256", 1);
        if (*row->digest) rb_jbuf_str(out, row->digest); else rb_jbuf_null(out);
        rb_jbuf_key(out, "document_type", 1);
        rb_jbuf_str(out, row->type == RB_DOCSET_INFRASTRUCTURE ? "worksheet" :
                         row->type == RB_DOCSET_CORRIDOR ? "corridor" : "simulation_results");
        rb_jbuf_key(out, "already_open", 1); rb_jbuf_bool(out, row->existing != NULL);
        rb_jbuf_key(out, "restore_minimized", 1); rb_jbuf_bool(out, row->restore_minimized);
        rb_jbuf_key(out, "collision", 1);
        if (row->collision) rb_jbuf_str(out, row->collision); else rb_jbuf_null(out);
        if (apply) {
            rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, row->status ? row->status : "unverified");
            rb_jbuf_key(out, "window_number", 1);
            if (window && window->window) rb_jbuf_int(out, INT0(window->window, "windowNumber")); else rb_jbuf_null(out);
            rb_jbuf_key(out, "minimized_after", 1);
            if (window) rb_jbuf_bool(out, window->minimized); else rb_jbuf_null(out);
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static void handle_native_document_batch(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *folder = rb_json_as_string(rb_json_get(ctx->params, "directory"));
    const RbJsonValue *members = rb_json_get(ctx->params, "members");
    RbDocumentBatch *batch;
    int recent, apply;
    if (!ctx->params || !action) goto invalid;
    recent = !strcmp(action, "inspect_recent") || !strcmp(action, "open_recent");
    if (!recent && strcmp(action, "inspect_directory") && strcmp(action, "open_directory")) goto invalid;
    apply = !strcmp(action, recent ? "open_recent" : "open_directory");
    if ((!recent) != (folder != NULL) || apply != (members != NULL) ||
        ctx->params->count != (unsigned)(1 + !!folder + !!members)) goto invalid;
    batch = (RbDocumentBatch *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*batch));
    if (!batch) goto unavailable;
    __try {
        batch->session.app = get_controller();
        batch->session.timetable = SEND0(batch->session.app, "oTTTimeTableController");
        if (!batch->session.app || !batch->session.timetable ||
            !document_set_collect_windows(&batch->session, &batch->before) ||
            (recent ? !document_batch_recent(batch) : !document_batch_folder(batch, folder))) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_DOCUMENT_BATCH_UNAVAILABLE",
                             "Could not re-read an exact original directory or recent-document list");
        } else if (apply && !document_batch_plan(batch, members)) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_DOCUMENT_BATCH_PLAN_CHANGED",
                             "Use all inspected files, original order, exact hashes, and explicit conflict decisions");
        } else {
            int complete = !apply || document_batch_perform(batch, recent);
            document_batch_response(ctx, batch, action, apply, complete);
        }
    } __finally {
        HeapFree(GetProcessHeap(), 0, batch);
    }
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use an inspect or open command for a directory or the original recent document list");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_DOCUMENT_BATCH_UNAVAILABLE",
                     "Could not allocate a bounded native document plan");
}

