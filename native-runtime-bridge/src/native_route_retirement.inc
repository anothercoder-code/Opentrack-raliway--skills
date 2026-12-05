/* Original Functions > Delete all Routes for an isolated local worksheet. */
#define RB_ROUTE_RETIREMENT_MAX_ROWS RB_MAX_BATCH_IDS

typedef struct {
    int confirm, matched;
    unsigned calls;
} RbRouteRetirementPrompt;

typedef struct {
    Id route;
    int start, array_id, planned;
    char name[RB_MAX_NAME_LEN + 1u];
} RbRouteRetirementRow;

typedef struct {
    Id app, doc, inspector, preferences, dest, graphics, selection;
    RbDocSlot *slot;
    RbWorksheetSelectionPlan view;
    WCHAR dest_path[RB_MAX_PATH_LEN];
    HANDLE source_lock, dest_lock;
    char source_sha[65], dest_sha[65], before_sha[65], after_sha[65];
    RbRouteRetirementRow before[RB_ROUTE_RETIREMENT_MAX_ROWS], after[RB_ROUTE_RETIREMENT_MAX_ROWS];
    unsigned before_count, after_count, planned;
    int whole, dirty, topology_dirty;
} RbRouteRetirement;

static RbRouteRetirementPrompt *g_route_retirement_prompt;
static int g_route_retirement_tainted;

/* Return address of the exact call in OTController.askRouteConsequences. */
static int native_route_retirement_alert(const void *caller, Id title, Id message,
                                         Id default_button, Id alternate_button, Id other_button, int *answer)
{
    RbRouteRetirementPrompt *prompt = g_route_retirement_prompt;
    const BYTE *base;
    char label[32], text[96], remove[24], cancel[24];
    if (!prompt) return 0;
    base = (const BYTE *)GetModuleHandleW(NULL);
    if (!base || caller != base + 0x2a340u) return 0;
    if (++prompt->calls != 1u || other_button) return 0;
    read_nsstring_utf8(title, label, sizeof(label));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, remove, sizeof(remove));
    read_nsstring_utf8(alternate_button, cancel, sizeof(cancel));
    if (strcmp(label, "Warning") || strcmp(text, "This operation deletes one or more routes.") ||
        strcmp(remove, "Delete") || strcmp(cancel, "Cancel")) return 0;
    prompt->matched = 1;
    *answer = prompt->confirm ? 1 : 0;
    return 1;
}

static const char *route_retirement_binding_error(const RbRouteRetirement *job)
{
    Id docs = SEND0(g_lookup("OTDocument"), "documentList"), simulation = active_simulation();
    WCHAR path[RB_MAX_PATH_LEN];
    char digest[65];
    if (g_alert_triggered || get_controller() != job->app)
        return "The original editor controller changed or an unexpected alert appeared";
    if (SEND0(job->app, "currentDocument") != job->doc)
        return "The reviewed worksheet is not the current original document";
    if (simulation && (!observe_exact_class(simulation, g_lookup("OTSim")) || observe_state(simulation) != 0))
        return "The original simulation is not idle (state 0)";
    if (!docs || UINT0(docs, "count") != 1u || AT(docs, 0) != job->doc)
        return "The original document list must contain exactly the reviewed worksheet";
    if (!doc_is_live(job->doc) || observe_document(job->slot->source_path) != job->doc)
        return "The original worksheet is no longer registered at the reviewed source path";
    if (SEND0(job->app, "currentDocView") != job->view.canvas)
        return "The reviewed worksheet canvas is not the current original view";
    if (SEND0(job->doc, "graphicArray") != job->graphics || SEND0(job->doc, "documentView") != job->view.canvas ||
        SEND0(job->view.canvas, "graphicViews") != job->view.views)
        return "The original worksheet canvas or graphics collection changed";
    if (SEND0(job->app, "getDestInspector") != job->inspector || SEND0(job->inspector, "destInfoList") != job->dest)
        return "The original destination inspector or catalog object changed";
    if (UINT0(job->dest, "count"))
        return "The original destination catalog is not empty";
    if (UINT0(SEND0(job->inspector, "destList"), "count"))
        return "The original destination inspector still has resolved itineraries";
    if (UINT0(SEND0(job->doc, "destList"), "count"))
        return "The reviewed worksheet contains local itineraries";
    if (SEND0(job->app, "preferencesController") != job->preferences ||
        !document_set_wide_path(SEND0(job->preferences, "destInfoFileName"), path) || _wcsicmp(path, job->dest_path))
        return "The original preferences do not bind the reviewed destination catalog path";
    if (!live_regular_digest(job->dest_path, digest) || strcmp(digest, job->dest_sha))
        return "The reviewed destination catalog has changed on disk";
    if (!live_regular_digest(job->slot->source_path, digest) || strcmp(digest, job->source_sha))
        return "The reviewed source worksheet has changed on disk";
    return NULL;
}

static int route_retirement_digest(Id doc, char digest[65])
{
    RbExportDbRun encoder = {0};
    encoder.archiver = g_lookup("NSArchiver");
    return export_db_live_digest(&encoder, doc, digest);
}

static int route_retirement_scope(const RbRouteRetirement *job, Id current, const RbJsonValue *selection)
{
    unsigned i, n, ends = 0;
    if (!current || !worksheet_selection_matches_input(current, selection)) return 0;
    n = UINT0(current, "count");
    for (i = 0; i < n; ++i)
        if (CHAR0(SEND0(AT(current, i), "graphicModel"), "isEndModel")) ++ends;
    return INT0(job->doc, "numberOfSelectedEnds") == (int)ends && (job->whole ? !n : ends != 0u);
}

static int route_retirement_collect(const RbRouteRetirement *job, RbRouteRetirementRow *rows, unsigned *size)
{
    unsigned i, n = UINT0(job->graphics, "count");
    Class end_class = g_lookup("OTEndModel"), route_class = g_lookup("OTRoute");
    *size = 0;
    if (!n || n > RB_SELECTION_MAX_CANVAS_VIEWS || !end_class || !route_class) return 0;
    for (i = 0; i < n; ++i) {
        Id end = AT(job->graphics, i), list;
        unsigned j, count;
        int start, planned;
        if (!CHAR0(end, "isEndModel")) continue;
        if (!observe_exact_class(end, end_class) || SEND0(end, "document") != job->doc ||
            !SEND0(end, "graphicView") || UINT0(SEND0(end, "pathList"), "count")) return 0;
        list = SEND0(end, "routeList");
        count = UINT0(list, "count");
        if (!count) continue;
        start = INT0(end, "identification");
        if (count > RB_ROUTE_RETIREMENT_MAX_ROWS - *size || start < 0 || !CHAR0(end, "routeStartAllowed") ||
            find_end_by_id(job->doc, start) != end) return 0;
        planned = job->whole || CHAR0(SEND0(end, "graphicView"), "isSelected");
        for (j = 0; j < count; ++j) {
            RbRouteRetirementRow *row = &rows[(*size)++];
            Id object = AT(list, j), name;
            unsigned previous;
            if (!observe_exact_class(object, route_class) || CHAR0(object, "continuesInOtherDoc") ||
                SEND0(object, "firstEnd") != end || INT0(object, "identificationOfFirstEnd") != start) return 0;
            name = SEND0(object, "arrayName");
            if (!name || UINT0(name, "length") > RB_MAX_NAME_LEN) return 0;
            row->route = object;
            row->array_id = INT0(object, "arrayID");
            row->start = start;
            row->planned = planned;
            read_nsstring_utf8(name, row->name, sizeof(row->name));
            if (row->array_id < 0 || !row->name[0]) return 0;
            for (previous = 0; previous + 1u < *size; ++previous)
                if (rows[previous].route == object || (rows[previous].start == start &&
                    (rows[previous].array_id == row->array_id || !strcmp(rows[previous].name, row->name)))) return 0;
        }
    }
    return 1;
}

static int route_retirement_matches(const RbRouteRetirement *job, const RbJsonValue *expected)
{
    unsigned i, seen = 0;
    if (!expected || expected->type != RB_JSON_ARRAY || expected->count != job->planned) return 0;
    for (i = 0; i < job->before_count; ++i) {
        const RbRouteRetirementRow *row = &job->before[i];
        const RbJsonValue *item;
        const char *name;
        int start, array_id;
        if (!row->planned) continue;
        item = expected->items[seen++];
        name = rb_json_as_string(rb_json_get(item, "name"));
        if (!item || item->type != RB_JSON_OBJECT || item->count != 3u || !name || strcmp(name, row->name) ||
            !rb_json_as_int(rb_json_get(item, "start_end_id"), &start) || start != row->start ||
            !rb_json_as_int(rb_json_get(item, "array_id"), &array_id) || array_id != row->array_id) return 0;
    }
    return seen == job->planned;
}

static int route_retirement_survivors(const RbRouteRetirement *job, int confirm)
{
    unsigned i, n = 0;
    for (i = 0; i < job->before_count; ++i) {
        const RbRouteRetirementRow *old = &job->before[i], *actual;
        if (confirm && old->planned) continue;
        if (n >= job->after_count) return 0;
        actual = &job->after[n++];
        if (actual->route != old->route || actual->start != old->start || actual->array_id != old->array_id ||
            strcmp(actual->name, old->name)) return 0;
    }
    return n == job->after_count;
}

static void route_retirement_dispatch(void *raw)
{
    RbRouteRetirement *job = (RbRouteRetirement *)raw;
    VOID1(job->app, "deleteAllRoutes:", NULL);
}

static void route_retirement_write_rows(RbJsonBuf *out, const RbRouteRetirementRow *rows, unsigned count,
                                        int planned_only)
{
    unsigned i, seen = 0;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        const RbRouteRetirementRow *row = &rows[i];
        if (planned_only && !row->planned) continue;
        if (seen++) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, row->array_id);
        rb_jbuf_key(out, "start_end_id", 1); rb_jbuf_int(out, row->start);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_route_retirement(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *scope = rb_json_as_string(rb_json_get(ctx->params, "scope"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *dest_path = rb_json_as_string(rb_json_get(ctx->params, "dest_path"));
    const char *dest_sha = rb_json_as_string(rb_json_get(ctx->params, "dest_sha256"));
    const char *live_sha = rb_json_as_string(rb_json_get(ctx->params, "live_archive_sha256"));
    const RbJsonValue *selection = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_routes");
    RbRouteRetirementPrompt prompt = {0};
    RbRouteRetirement *job;
    RbDocSlot *slot;
    int apply, whole, invocation, changed;
    unsigned i;
    char code[64], message[160];
    const char *failure = NULL, *detail = NULL;
    if (!ctx->params || !action || !scope || !selection || selection->type != RB_JSON_ARRAY ||
        selection->count > RB_MAX_BATCH_IDS || !dest_path || !valid_sha256_text(source_sha) ||
        !valid_sha256_text(dest_sha)) goto invalid;
    apply = !strcmp(action, "apply");
    whole = !strcmp(scope, "whole_document");
    if ((!apply && strcmp(action, "inspect")) || (!whole && strcmp(scope, "selected_starts")) ||
        ctx->params->count != (apply ? 10u : 7u) ||
        (apply && (!valid_sha256_text(live_sha) || !expected || expected->type != RB_JSON_ARRAY ||
                   !rb_json_as_bool(rb_json_get(ctx->params, "confirm"), &prompt.confirm)))) goto invalid;
    if (g_route_retirement_tainted || g_route_retirement_prompt) {
        write_error_json(&ctx->response, ctx->id_val, "ROUTE_RETIREMENT_UNVERIFIED",
                         "Discard the owned editor after the unverified original route action");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    job = (RbRouteRetirement *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "ROUTE_RETIREMENT_UNAVAILABLE", "Could not allocate an original route plan");
        return;
    }
    job->source_lock = job->dest_lock = INVALID_HANDLE_VALUE;
    job->whole = whole;
    job->slot = slot;
    job->app = get_controller();
    job->doc = (Id)slot->doc_ptr;
    __try {
        failure = "ROUTE_RETIREMENT_UNAVAILABLE";
        detail = "The licensed original editor with saving enabled is required";
        if (!job->app || !CHAR0(job->app, "isLicensed") || !CHAR0(job->app, "versionAllowsSaving")) __leave;
        job->preferences = SEND0(job->app, "preferencesController");
        job->inspector = SEND0(job->app, "getDestInspector");
        job->dest = SEND0(job->inspector, "destInfoList");
        detail = "The original destination inspector or its serialized catalog has an unexpected class";
        if (!observe_exact_class(job->inspector, g_lookup("OTDestInspector")) ||
            !observe_exact_class(job->dest, g_lookup("OTDestInfoList"))) __leave;
        job->graphics = SEND0(job->doc, "graphicArray");
        job->view.doc = job->doc;
        job->view.canvas = SEND0(job->doc, "documentView");
        job->view.views = SEND0(job->view.canvas, "graphicViews");
        job->view.view_class = g_lookup("OTGraphicView");
        job->view.model_class = g_lookup("OTGraphicModel");
        detail = "The reviewed worksheet does not have a supported original canvas and graphic views";
        if (!observe_exact_class(job->view.canvas, g_lookup("OTDocView")) || !job->graphics || !job->view.views ||
            !job->view.view_class || !job->view.model_class ||
            UINT0(job->view.views, "count") > RB_SELECTION_MAX_CANVAS_VIEWS) __leave;
        detail = "The reviewed destination catalog path must identify a native .dest file";
        if (!pref_session_path(dest_path, job->dest_path, NULL) || !worksheet_file_suffix(job->dest_path, L".dest")) __leave;
        detail = "Could not lock and verify the reviewed source worksheet archive";
        if (!pref_session_file(slot->source_path, &job->source_lock, job->source_sha) || strcmp(source_sha, job->source_sha)) __leave;
        detail = "Could not lock and verify the reviewed destination catalog archive";
        if (!pref_session_file(job->dest_path, &job->dest_lock, job->dest_sha) || strcmp(dest_sha, job->dest_sha)) __leave;
        dismiss_startup_empty_untitled_docs(job->app);
        if ((detail = route_retirement_binding_error(job)) != NULL) __leave;
        failure = "ROUTE_RETIREMENT_SELECTION_CHANGED";
        detail = "Review the exact ordered graphic selection. Whole-document deletion requires an empty selection";
        job->selection = worksheet_selection_snapshot(&job->view);
        if (!route_retirement_scope(job, job->selection, selection)) __leave;
        failure = "ROUTE_RETIREMENT_UNAVAILABLE";
        detail = "The original route inventory contains a dependency or cannot be bound to this local worksheet";
        if (!route_retirement_collect(job, job->before, &job->before_count) ||
            !route_retirement_digest(job->doc, job->before_sha)) __leave;
        job->dirty = CHAR0(job->doc, "isDirty") != 0;
        job->topology_dirty = CHAR0(job->doc, "isDirtyTopo") != 0;
        for (i = 0; i < job->before_count; ++i) if (job->before[i].planned) ++job->planned;
        if (apply) {
            failure = "ROUTE_RETIREMENT_REVIEW_CHANGED";
            detail = "The original live worksheet archive or planned route identities differ from the review";
            if (strcmp(live_sha, job->before_sha) || !route_retirement_matches(job, expected) ||
                !route_retirement_scope(job, worksheet_selection_snapshot(&job->view), selection)) __leave;
            if ((detail = route_retirement_binding_error(job)) != NULL) __leave;
            changed = prompt.confirm && job->planned;
            g_route_retirement_tainted = 1;
            g_route_retirement_prompt = &prompt;
            invocation = rb_exception_invoke(route_retirement_dispatch, job, NULL);
            g_route_retirement_prompt = NULL;
            failure = "ROUTE_RETIREMENT_UNVERIFIED";
            detail = "The original confirmation or route survivors differed. Discard the owned editor without saving";
            if (invocation != 1 || prompt.calls != 1u || !prompt.matched) __leave;
            if ((detail = route_retirement_binding_error(job)) != NULL) __leave;
            detail = "The original route survivors differed. Discard the owned editor without saving";
            if (!route_retirement_scope(job, worksheet_selection_snapshot(&job->view), selection) ||
                !route_retirement_collect(job, job->after, &job->after_count) || !route_retirement_survivors(job, prompt.confirm) ||
                !route_retirement_digest(job->doc, job->after_sha) || (strcmp(job->after_sha, job->before_sha) != 0) != changed ||
                (CHAR0(job->doc, "isDirty") != 0) != (job->dirty || changed) ||
                (CHAR0(job->doc, "isDirtyTopo") != 0) != job->topology_dirty) __leave;
            g_route_retirement_tainted = 0;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
        rb_jbuf_key(&ctx->response, "scope", 1); rb_jbuf_str(&ctx->response, scope);
        rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
        rb_jbuf_key(&ctx->response, "live_archive_sha256", 1); rb_jbuf_str(&ctx->response, job->before_sha);
        rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, job->selection);
        rb_jbuf_key(&ctx->response, "routes_before", 1);
        route_retirement_write_rows(&ctx->response, job->before, job->before_count, 0);
        rb_jbuf_key(&ctx->response, "expected_routes", 1);
        route_retirement_write_rows(&ctx->response, job->before, job->before_count, 1);
        rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, job->dirty);
        if (apply) {
            rb_jbuf_key(&ctx->response, "original_action", 1); rb_jbuf_str(&ctx->response, "deleteAllRoutes:");
            rb_jbuf_key(&ctx->response, "original_confirmation_verified", 1); rb_jbuf_bool(&ctx->response, 1);
            rb_jbuf_key(&ctx->response, "confirmation_rendered", 1); rb_jbuf_bool(&ctx->response, 0);
            rb_jbuf_key(&ctx->response, "confirmed", 1); rb_jbuf_bool(&ctx->response, prompt.confirm);
            rb_jbuf_key(&ctx->response, "live_archive_sha256_after", 1); rb_jbuf_str(&ctx->response, job->after_sha);
            rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, CHAR0(job->doc, "isDirty") != 0);
            rb_jbuf_key(&ctx->response, "routes_after", 1);
            route_retirement_write_rows(&ctx->response, job->after, job->after_count, 0);
        }
        end_ok_json(&ctx->response);
        failure = NULL;
    } __finally {
        if (g_route_retirement_prompt == &prompt) g_route_retirement_prompt = NULL;
        if (job->dest_lock != INVALID_HANDLE_VALUE) CloseHandle(job->dest_lock);
        if (job->source_lock != INVALID_HANDLE_VALUE) CloseHandle(job->source_lock);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (failure) write_error_json(&ctx->response, ctx->id_val, failure, detail);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Review one exact original local route retirement and its confirmation");
}
