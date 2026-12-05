/* Explicit Save / Discard / Cancel for a bound stock document window. */
#define RB_CLOSE_LIVE_MAX_WINDOWS 256u

typedef struct {
    unsigned token;
    RbSaveAllFamily family;
    Id doc, window;
    int window_number, dirty;
    char title[RB_SAVE_ALL_TEXT], path[RB_SAVE_ALL_TEXT], source_sha[65];
} RbCloseLiveTicket;

static RbCloseLiveTicket g_close_live_ticket;
static unsigned g_close_live_next_token;

typedef struct {
    RbExecCtx *ctx;
    RbSaveAllPlan save;
    Id application, held_doc, held_window;
    HANDLE source_guard;
    unsigned closed_handle;
    int list, inspect, window_number, dirty_after, dirty_read, closed;
    RbSaveAllFamily family;
    const char *decision, *status;
    char current_path[RB_SAVE_ALL_TEXT], saved_path[RB_SAVE_ALL_TEXT], verified_sha[65];
} RbCloseLiveRun;

static Id close_live_doc_for_window(RbSaveAllFamily family, Id window)
{
    Id delegate = SEND0(window, "delegate"), doc;
    if (family == RB_SAVE_ALL_CORRIDOR) {
        doc = delegate;
    } else {
        Class view = g_lookup(family == RB_SAVE_ALL_WORKSHEET ? "OTDocView" : "OTEngineDocView");
        if (!observe_exact_class(delegate, view)) return NULL;
        doc = SEND0(delegate, "document");
    }
    return observe_exact_class(doc, g_lookup(g_save_all_spec[family].doc_class)) &&
           SEND0(doc, "docWindow") == window ? doc : NULL;
}

static int close_live_in_controller(Id controller, const RbSaveAllEntry *entry)
{
    Id list;
    unsigned i, count;
    if (entry->family == RB_SAVE_ALL_DEPOT) {
        /* OTEngineController.engineDocuments only lists edited windows. */
        return close_live_doc_for_window(entry->family, entry->window) == entry->doc;
    }
    list = save_all_list(controller, entry->family);
    count = UINT0(list, "count");
    if (count > RB_CLOSE_LIVE_MAX_WINDOWS) return -1;
    for (i = 0; i < count; ++i) {
        if (AT(list, i) == entry->doc) return 1;
    }
    return 0;
}

static Id close_live_find_window(Id application, RbSaveAllFamily family, int window_number)
{
    Id windows = SEND0(application, "windows"), found = NULL;
    unsigned i, count = UINT0(windows, "count");
    if (!count || count > RB_CLOSE_LIVE_MAX_WINDOWS) return NULL;
    for (i = 0; i < count; ++i) {
        Id window = AT(windows, i);
        if (window_number != INT0(window, "windowNumber") ||
            (!CHAR0(window, "isVisible") && !CHAR0(window, "isMiniaturized")) ||
            !close_live_doc_for_window(family, window)) continue;
        if (found) return NULL;
        found = window;
    }
    return found;
}

static void close_live_list_open(RbExecCtx *ctx)
{
    Id app = SEND0(g_lookup("NSApplication"), "sharedApplication"), controller = get_controller();
    Id windows = SEND0(app, "windows");
    RbJsonBuf *out = &ctx->response;
    unsigned i, count = UINT0(windows, "count"), emitted = 0;
    if (!app || !controller || count > RB_CLOSE_LIVE_MAX_WINDOWS) {
        write_error_json(out, ctx->id_val, "LIVE_CLOSE_DOCUMENT_UNAVAILABLE",
                         "The stock editing window inventory is unavailable");
        return;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, "list");
    rb_jbuf_key(out, "documents", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        Id window = AT(windows, i);
        int number = INT0(window, "windowNumber");
        RbSaveAllFamily family;
        if (number <= 0 || (!CHAR0(window, "isVisible") && !CHAR0(window, "isMiniaturized"))) continue;
        for (family = RB_SAVE_ALL_WORKSHEET; family < RB_SAVE_ALL_FAMILY_COUNT; ++family) {
            RbSaveAllEntry entry;
            Id doc = close_live_doc_for_window(family, window);
            char title[RB_SAVE_ALL_TEXT], path[RB_SAVE_ALL_TEXT];
            if (!doc) continue;
            memset(&entry, 0, sizeof(entry));
            entry.family = family;
            entry.doc = doc;
            entry.window = window;
            if (close_live_in_controller(controller, &entry) != 1 ||
                !save_all_read_path(SEND0(window, "title"), title, sizeof(title)) ||
                !save_all_read_path(SEND0(doc, "docFileName"), path, sizeof(path))) continue;
            if (emitted++) rb_jbuf_char(out, ',');
            rb_jbuf_char(out, '{');
            rb_jbuf_key(out, "family", 0); rb_jbuf_str(out, g_save_all_spec[family].name);
            rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, number);
            rb_jbuf_key(out, "title", 1); rb_jbuf_str(out, title);
            rb_jbuf_key(out, "path", 1); rb_jbuf_str(out, path);
            rb_jbuf_key(out, "dirty", 1); rb_jbuf_bool(out, save_all_dirty(&entry));
            rb_jbuf_char(out, '}');
            break;
        }
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static int close_live_observe(RbCloseLiveRun *run)
{
    RbSaveAllEntry *entry = &run->save.entries[0];
    Class application_class = g_lookup("NSApplication");
    Id bundle = SEND0(g_lookup("NSBundle"), "mainBundle"), marker, title;
    char ansi[RB_MAX_PATH_LEN], error[96];
    run->application = SEND0(application_class, "sharedApplication");
    run->save.controller = get_controller();
    if (!run->application || !run->save.controller || !bundle) return 0;
    marker = SEND3(bundle, "localizedStringForKey:value:table:",
                   make_nsstring_ansi("Untitled"), make_nsstring_ansi("Untitled"), NULL);
    run->save.upper_marker = SEND0(marker, "uppercaseString");
    if (!UINT0(run->save.upper_marker, "length") ||
        (run->family == RB_SAVE_ALL_DEPOT &&
         !CHAR1(run->save.upper_marker, "respondsToSelector:", SEL("componentsSeparatedByString:")))) return 0;

    entry->family = run->family;
    entry->window_number = run->window_number;
    entry->window = close_live_find_window(run->application, run->family, run->window_number);
    if (!entry->window) return 0;
    entry->doc = close_live_doc_for_window(run->family, entry->window);
    if (!entry->doc || close_live_in_controller(run->save.controller, entry) != 1) return 0;
    title = SEND0(entry->window, "title");
    entry->name = SEND0(entry->doc, "docFileName");
    entry->dirty = save_all_dirty(entry);
    if (!save_all_read_path(title, entry->title, sizeof(entry->title)) ||
        !save_all_read_path(entry->name, entry->path, sizeof(entry->path))) return 0;
    entry->needs_name = !*entry->path || save_all_has_marker(&run->save, entry->family, entry->name, title);
    if (*entry->path &&
        rb_policy_utf8_to_wide_and_ansi(entry->path, entry->source, RB_MAX_PATH_LEN,
                                       ansi, sizeof(ansi), error, sizeof(error))) {
        save_all_existing_digest(entry->source, entry->prior_sha);
    } else {
        entry->source[0] = 0;
    }
    return 1;
}

static void close_live_issue_ticket(const RbSaveAllEntry *entry)
{
    Id prev_doc = g_close_live_ticket.doc, prev_window = g_close_live_ticket.window;
    g_close_live_next_token = g_close_live_next_token >= 0x7ffffffeu ? 1u : g_close_live_next_token + 1u;
    g_close_live_ticket.doc = SEND0(entry->doc, "retain");
    g_close_live_ticket.window = SEND0(entry->window, "retain");
    g_close_live_ticket.token = g_close_live_next_token;
    g_close_live_ticket.family = entry->family;
    g_close_live_ticket.window_number = entry->window_number;
    g_close_live_ticket.dirty = entry->dirty;
    strcpy_s(g_close_live_ticket.title, sizeof(g_close_live_ticket.title), entry->title);
    strcpy_s(g_close_live_ticket.path, sizeof(g_close_live_ticket.path), entry->path);
    strcpy_s(g_close_live_ticket.source_sha, sizeof(g_close_live_ticket.source_sha), entry->prior_sha);
    if (prev_doc) VOID0(prev_doc, "release");
    if (prev_window) VOID0(prev_window, "release");
}

static int close_live_consume_ticket(RbCloseLiveRun *run)
{
    const RbJsonValue *params = run->ctx->params;
    RbSaveAllEntry *entry = &run->save.entries[0];
    const char *title = rb_json_as_string(rb_json_get(params, "expected_title"));
    const char *path = rb_json_as_string(rb_json_get(params, "expected_path"));
    const char *sha = rb_json_as_string(rb_json_get(params, "source_sha256"));
    int token, dirty, matches;
    if (!rb_json_as_int(rb_json_get(params, "close_token"), &token) || token <= 0 ||
        (unsigned)token != g_close_live_ticket.token ||
        !title || !path || !rb_json_as_bool(rb_json_get(params, "expected_dirty"), &dirty) ||
        strcmp(title, g_close_live_ticket.title) || strcmp(path, g_close_live_ticket.path) ||
        dirty != g_close_live_ticket.dirty ||
        (*g_close_live_ticket.source_sha ? (!sha || strcmp(sha, g_close_live_ticket.source_sha)) : sha != NULL)) return 0;
    matches = g_close_live_ticket.doc == entry->doc && g_close_live_ticket.window == entry->window &&
              g_close_live_ticket.family == entry->family &&
              g_close_live_ticket.window_number == entry->window_number &&
              g_close_live_ticket.dirty == entry->dirty && !strcmp(title, entry->title) &&
              !strcmp(path, entry->path) && !strcmp(g_close_live_ticket.source_sha, entry->prior_sha);
    run->held_doc = g_close_live_ticket.doc;
    run->held_window = g_close_live_ticket.window;
    memset(&g_close_live_ticket, 0, sizeof(g_close_live_ticket));
    return matches;
}

static int close_live_validate_option(RbCloseLiveRun *run)
{
    const RbJsonValue *params = run->ctx->params;
    RbSaveAllEntry *entry = &run->save.entries[0];
    const RbSaveAllSpec *spec = &g_save_all_spec[run->family];
    const RbJsonValue *sha_arg = rb_json_get(params, "source_sha256");
    const RbJsonValue *target_arg = rb_json_get(params, "target_path");
    int naming = entry->dirty && !strcmp(run->decision, "save") && entry->needs_name;
    char ansi[RB_MAX_PATH_LEN], error[96];
    if (params->count != 8u + !!sha_arg + !!target_arg ||
        (sha_arg && !rb_json_as_string(sha_arg)) || (!!target_arg != naming)) return 0;
    if (!strcmp(run->decision, "cancel")) return 1;
    if (!entry->needs_name && !*entry->prior_sha) return 0;
    if (!naming) {
        if (*entry->prior_sha) wcsncpy_s(entry->target, RB_MAX_PATH_LEN, entry->source, _TRUNCATE);
        return 1;
    }
    if (!rb_policy_validate_fresh_save_path(&g_policy, rb_json_as_string(target_arg), entry->target,
                                            RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(entry->target, spec->suffix) || !live_plain_path(entry->target, 0)) return 0;
    entry->target_name = make_nsstring_ansi(ansi);
    return entry->target_name && (entry->family == RB_SAVE_ALL_WORKSHEET ||
           !save_all_has_marker(&run->save, entry->family, entry->target_name, NULL));
}

static int close_live_rebind(RbCloseLiveRun *run)
{
    RbSaveAllEntry *entry = &run->save.entries[0];
    return get_controller() == run->save.controller &&
           close_live_find_window(run->application, entry->family, entry->window_number) == entry->window &&
           close_live_doc_for_window(entry->family, entry->window) == entry->doc &&
           close_live_in_controller(run->save.controller, entry) == 1;
}

static int close_live_origin_guard(RbCloseLiveRun *run)
{
    RbSaveAllEntry *entry = &run->save.entries[0];
    char sha[65] = {0};
    if (!*entry->prior_sha) return 1;
    if (!save_all_existing_digest(entry->source, sha) || strcmp(sha, entry->prior_sha)) return 0;
    run->source_guard = CreateFileW(entry->source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return run->source_guard != INVALID_HANDLE_VALUE &&
           save_all_existing_digest(entry->source, sha) && !strcmp(sha, entry->prior_sha);
}

static void close_live_set_dirty(const RbSaveAllEntry *entry, int dirty)
{
    if (entry->family == RB_SAVE_ALL_WORKSHEET) {
        ((void (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
            entry->doc, SEL("setDirty:updateTopo:"), (signed char)dirty, 0);
    } else {
        VOID_CHAR(entry->doc, "setDirty:", (signed char)dirty);
    }
}

static void close_live_save_stock(void *raw)
{
    RbSaveAllNative *call = (RbSaveAllNative *)raw;
    RbSaveAllEntry *entry = call->entry;
    if (entry->family == RB_SAVE_ALL_WORKSHEET) {
        if (entry->target_name) VOID1(entry->doc, "setFileName:", entry->target_name);
        /* OTController.fileSave: ultimately calls the worksheet save method.
         * Using the bound document directly avoids selecting an unrelated
         * main window, and preserves the stock backup preference. */
        call->succeeded = CHAR0(entry->doc, "save") != 0;
    } else {
        save_all_native(raw);
    }
}

static void close_live_collect_alert(RbCloseLiveRun *run)
{
    if (!g_alert_triggered) return;
    strncpy_s(run->save.alert, sizeof(run->save.alert), g_alert_summary, _TRUNCATE);
    g_alert_triggered = 0; /* logged in this action's receipt */
}

static int close_live_save(RbCloseLiveRun *run)
{
    RbSaveAllEntry *entry = &run->save.entries[0];
    RbSaveAllNative call;
    WCHAR actual[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[96], digest[65] = {0};
    int invocation = -1, match;

    if (!*entry->target) return 0;
    if (entry->target_name) {
        if (!live_plain_path(entry->target, 0) || GetFileAttributesW(entry->target) != INVALID_FILE_ATTRIBUTES ||
            GetLastError() != ERROR_FILE_NOT_FOUND) return 0;
    } else if (!worksheet_file_suffix(entry->target, g_save_all_spec[entry->family].suffix) ||
               !save_all_existing_digest(entry->target, digest) || strcmp(digest, entry->prior_sha)) {
        return 0;
    }

    call.plan = &run->save;
    call.entry = entry;
    call.succeeded = 0;
    __try {
        invocation = rb_exception_invoke(close_live_save_stock, &call, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_alert_triggered) call.succeeded = 0;
    close_live_collect_alert(run);
    if (!close_live_rebind(run)) return 0;
    match = save_all_read_path(SEND0(entry->doc, "docFileName"), run->saved_path, sizeof(run->saved_path)) &&
            rb_policy_utf8_to_wide_and_ansi(run->saved_path, actual, RB_MAX_PATH_LEN,
                                           ansi, sizeof(ansi), error, sizeof(error)) &&
            !_wcsicmp(actual, entry->target);
    if (match && entry->target_name && entry->family == RB_SAVE_ALL_WORKSHEET) {
        RbDocSlot *slot = rb_policy_find_doc_by_ptr(&g_policy, entry->doc);
        if (slot) wcsncpy_s(slot->source_path, RB_MAX_PATH_LEN, actual, _TRUNCATE);
    }
    if (invocation != 1 || !call.succeeded || !match || save_all_dirty(entry) ||
        !save_all_existing_digest(entry->target, run->verified_sha)) {
        if (entry->dirty && !save_all_dirty(entry)) close_live_set_dirty(entry, 1);
        return 0;
    }
    return 1;
}

typedef struct {
    RbCloseLiveRun *run;
    int discard_dirty;
} RbCloseLiveCall;

static void close_live_stock(void *raw)
{
    RbCloseLiveCall *call = (RbCloseLiveCall *)raw;
    RbSaveAllEntry *entry = &call->run->save.entries[0];
    if (call->discard_dirty) close_live_set_dirty(entry, 0);
    VOID1(entry->window, "performClose:", call->run->save.controller);
}

static void close_live_retire_bridge_handle(RbCloseLiveRun *run, Id doc)
{
    RbDocSlot *slot = rb_policy_find_doc_by_ptr(&g_policy, doc);
    int retained;
    if (!slot) return;
    run->closed_handle = slot->handle_id;
    retained = slot->retained_worksheet;
    rb_policy_unregister_doc(&g_policy, run->closed_handle);
    if (g_locate_marked_handle == run->closed_handle) g_locate_marked_handle = 0;
    if (retained) VOID0(doc, "release");
}

static int close_live_finish(RbCloseLiveRun *run, int discard_dirty)
{
    RbSaveAllEntry *entry = &run->save.entries[0];
    RbCloseLiveCall call;
    int invocation = -1;
    int in_controller, inactive, intact = 1;
    if (!close_live_rebind(run) || save_all_dirty(entry) != discard_dirty) return 0;
    call.run = run;
    call.discard_dirty = discard_dirty;
    __try {
        invocation = rb_exception_invoke(close_live_stock, &call, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }

    inactive = !CHAR0(run->held_window, "isVisible") && !CHAR0(run->held_window, "isMiniaturized");
    in_controller = entry->family == RB_SAVE_ALL_DEPOT && inactive ? 0 :
                    close_live_in_controller(run->save.controller, entry);
    run->closed = inactive && in_controller == 0;
    if (entry->family == RB_SAVE_ALL_WORKSHEET && in_controller == 0) {
        close_live_retire_bridge_handle(run, entry->doc);
    }
    if (!run->closed && discard_dirty && close_live_rebind(run) && !save_all_dirty(entry)) {
        close_live_set_dirty(entry, 1);
    }
    if (run->source_guard && run->source_guard != INVALID_HANDLE_VALUE) {
        intact = save_all_existing_digest(entry->source, run->verified_sha) &&
                 !strcmp(entry->prior_sha, run->verified_sha);
    }
    close_live_collect_alert(run);
    return invocation == 1 && run->closed && intact && !*run->save.alert;
}

static void close_live_receipt(RbCloseLiveRun *run)
{
    const RbSaveAllEntry *entry = &run->save.entries[0];
    RbJsonBuf *out = &run->ctx->response;
    begin_ok_json(out, run->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, run->inspect ? "inspect" : "close");
    rb_jbuf_key(out, "family", 1); rb_jbuf_str(out, g_save_all_spec[entry->family].name);
    rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, entry->window_number);
    rb_jbuf_key(out, "expected_title", 1); rb_jbuf_str(out, entry->title);
    rb_jbuf_key(out, "expected_path", 1); rb_jbuf_str(out, entry->path);
    rb_jbuf_key(out, "expected_dirty", 1); rb_jbuf_bool(out, entry->dirty);
    rb_jbuf_key(out, "source_sha256", 1);
    if (*entry->prior_sha) rb_jbuf_str(out, entry->prior_sha); else rb_jbuf_null(out);
    rb_jbuf_key(out, "requires_name", 1); rb_jbuf_bool(out, entry->needs_name);
    if (run->inspect) {
        rb_jbuf_key(out, "close_token", 1); rb_jbuf_uint(out, g_close_live_ticket.token);
    } else {
        rb_jbuf_key(out, "decision", 1); rb_jbuf_str(out, run->decision);
        rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, run->status);
        rb_jbuf_key(out, "closed", 1); rb_jbuf_bool(out, run->closed);
        rb_jbuf_key(out, "previous_doc_handle", 1);
        if (run->closed_handle) rb_jbuf_uint(out, run->closed_handle); else rb_jbuf_null(out);
        rb_jbuf_key(out, "native_alert", 1);
        if (*run->save.alert) rb_jbuf_str(out, run->save.alert); else rb_jbuf_null(out);
        rb_jbuf_key(out, "current_path", 1);
        if (run->dirty_read) rb_jbuf_str(out, run->current_path); else rb_jbuf_null(out);
        rb_jbuf_key(out, "dirty_after", 1);
        if (run->dirty_read) rb_jbuf_bool(out, run->dirty_after); else rb_jbuf_null(out);
        rb_jbuf_key(out, "saved_path", 1);
        if (*run->saved_path) rb_jbuf_str(out, run->saved_path); else rb_jbuf_null(out);
        rb_jbuf_key(out, "verified_sha256", 1);
        if (*run->verified_sha) rb_jbuf_str(out, run->verified_sha); else rb_jbuf_null(out);
    }
    end_ok_json(out);
}

static void close_live_dispatch(void *raw)
{
    RbCloseLiveRun *run = (RbCloseLiveRun *)raw;
    RbExecCtx *ctx = run->ctx;
    RbSaveAllEntry *entry = &run->save.entries[0];
    int saved = 0, discard_dirty = 0;
    if (run->list) {
        close_live_list_open(ctx);
        return;
    }
    if (!close_live_observe(run)) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_CLOSE_DOCUMENT_UNAVAILABLE",
                         "The requested stock document and matching window are unavailable");
        return;
    }
    if (run->inspect) {
        close_live_issue_ticket(entry);
        close_live_receipt(run);
        return;
    }
    if (!close_live_validate_option(run) || !close_live_consume_ticket(run)) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_CLOSE_PLAN_MISMATCH",
                         "Bind a fresh inspection, document identity, expected dirty state and save decision");
        return;
    }
    if (!strcmp(run->decision, "cancel")) {
        run->status = "cancelled";
    } else {
        if (entry->dirty && !strcmp(run->decision, "save")) {
            if (!CHAR0(run->save.controller, "versionAllowsSaving")) {
                close_live_collect_alert(run);
                run->status = "saving_not_authorized";
                goto receipt;
            }
            saved = close_live_save(run);
            if (!saved) {
                run->status = "save_unverified";
                goto receipt;
            }
        } else if (!close_live_origin_guard(run)) {
            run->status = "source_changed";
            goto receipt;
        }
        discard_dirty = entry->dirty && !strcmp(run->decision, "discard");
        if (close_live_finish(run, discard_dirty)) {
            run->status = saved ? "saved_and_closed" : discard_dirty ? "discarded_and_closed" : "closed_clean";
        } else {
            run->status = saved ? "saved_close_unverified" : "close_unverified";
        }
    }
receipt:
    if (!run->closed && close_live_rebind(run)) {
        run->dirty_read = save_all_read_path(SEND0(entry->doc, "docFileName"), run->current_path,
                                             sizeof(run->current_path));
        run->dirty_after = save_all_dirty(entry);
    }
    close_live_receipt(run);
}

static void handle_close_live_document(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *family = rb_json_as_string(rb_json_get(ctx->params, "family"));
    const char *decision = rb_json_as_string(rb_json_get(ctx->params, "decision"));
    RbSaveAllFamily kind;
    RbCloseLiveRun *run;
    int inspect = action && !strcmp(action, "inspect"), window_number = 0, invocation = -1;
    int list = action && !strcmp(action, "list");
    for (kind = RB_SAVE_ALL_WORKSHEET; kind < RB_SAVE_ALL_FAMILY_COUNT; ++kind) {
        if (family && !strcmp(family, g_save_all_spec[kind].name)) break;
    }
    if (!ctx->params || !action ||
        (list ? ctx->params->count != 1u :
                (kind == RB_SAVE_ALL_FAMILY_COUNT ||
                 !rb_json_as_int(rb_json_get(ctx->params, "window_number"), &window_number) || window_number <= 0 ||
                 (inspect ? ctx->params->count != 3u :
                            (strcmp(action, "close") || !decision ||
                             (strcmp(decision, "save") && strcmp(decision, "discard") && strcmp(decision, "cancel"))))))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use list, inspect, or close with a bound document window and explicit close decision");
        return;
    }
    run = (RbCloseLiveRun *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*run));
    if (!run) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_CLOSE_DOCUMENT_UNAVAILABLE", "Live close allocation failed");
        return;
    }
    run->ctx = ctx;
    run->list = list;
    run->inspect = inspect;
    run->family = kind;
    run->window_number = window_number;
    run->decision = decision;
    __try {
        invocation = rb_exception_invoke(close_live_dispatch, run, NULL);
    } __finally {
        if (run->source_guard && run->source_guard != INVALID_HANDLE_VALUE) CloseHandle(run->source_guard);
        if (run->held_doc) VOID0(run->held_doc, "release");
        if (run->held_window) VOID0(run->held_window, "release");
        HeapFree(GetProcessHeap(), 0, run);
    }
    if (invocation != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "LIVE_CLOSE_RESULT_UNVERIFIED",
                         "Inspect the original document window and saved file before retrying");
    }
}
