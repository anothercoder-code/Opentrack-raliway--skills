/* Original Functions > Delete all Paths for one clean owned worksheet. */
#include <limits.h>

#define RB_PATH_RETIREMENT_MAX_ROWS RB_MAX_BATCH_IDS

typedef struct {
    unsigned calls, paths, itineraries;
    int confirm, matched;
    char message[128];
} RbPathRetirementPrompt;

typedef struct {
    Id path;
    int start, array_id, planned;
    char name[RB_MAX_NAME_LEN + 1u];
} RbPathRetirementRow;

typedef struct {
    RbCourseCorridorJob binding;
    RbWorksheetSelectionPlan view;
    RbDocSlot *slot;
    Id doc, graphics, selection, destinations;
    RbPathRetirementRow before[RB_PATH_RETIREMENT_MAX_ROWS], after[RB_PATH_RETIREMENT_MAX_ROWS];
    RbRetireItinerary itineraries[RB_RETIRE_ITINERARY_ROWS];
    unsigned before_count, after_count, path_count, itinerary_count, cascade_count, course_count, incident_count;
    int whole, topology_dirty;
    char before_sha[65], after_sha[65], dest_before_sha[65], dest_after_sha[65];
} RbPathRetirementJob;

static RbPathRetirementPrompt *g_path_retirement_prompt;
static int g_path_retirement_tainted;

/* Original NSRunAlertPanel return site in askDestConsequencesWithNoOfDest:andNoOfPaths:. */
static int native_path_retirement_alert(const void *caller, Id title, Id message,
                                        Id default_button, Id alternate_button, Id other_button, int *answer)
{
    RbPathRetirementPrompt *prompt = g_path_retirement_prompt;
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    char label[32], text[128], remove[24], cancel[24];
    if (!prompt || !base || caller != base + 0x2a8afu) return 0;
    if (++prompt->calls != 1u || !prompt->paths || other_button) return 0;
    read_nsstring_utf8(title, label, sizeof(label));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, remove, sizeof(remove));
    read_nsstring_utf8(alternate_button, cancel, sizeof(cancel));
    if (strcmp(label, "Warning") || strcmp(text, prompt->message) ||
        strcmp(remove, "Delete") || strcmp(cancel, "Cancel")) return 0;
    prompt->matched = 1;
    *answer = prompt->confirm ? 1 : 0;
    return 1;
}

static int path_retirement_scope(const RbPathRetirementJob *job, Id current, const RbJsonValue *selection)
{
    unsigned i, count, ends = 0u;
    if (!current || !worksheet_selection_matches_input(current, selection)) return 0;
    count = UINT0(current, "count");
    for (i = 0; i < count; ++i)
        if (CHAR0(SEND0(AT(current, i), "graphicModel"), "isEndModel")) ++ends;
    return INT0(job->doc, "numberOfSelectedEnds") == (int)ends &&
           (job->whole ? !count : ends != 0u);
}

static int path_retirement_worksheet(const RbPathRetirementJob *job, int dirty)
{
    const RbCourseCorridorJob *scope = &job->binding;
    const RbCourseCorridorDocument *document = &scope->documents[0];
    Id docs = SEND0(g_lookup("OTDocument"), "documentList");
    RbDocSlot *slot = rb_policy_find_doc(&g_policy, document->handle);
    char digest[65];
    return !g_alert_triggered && course_corridor_controller_current(scope, 1) &&
           slot && slot == job->slot && slot->doc_ptr == job->doc && slot->doc_epoch == document->epoch &&
           docs && UINT0(docs, "count") == 1u && AT(docs, 0) == job->doc && doc_is_live(job->doc) &&
           observe_document(document->path) == job->doc && SEND0(scope->app, "currentDocument") == job->doc &&
           SEND0(job->doc, "graphicArray") == job->graphics && SEND0(job->doc, "documentView") == job->view.canvas &&
           SEND0(scope->app, "currentDocView") == job->view.canvas &&
           SEND0(job->view.canvas, "graphicViews") == job->view.views &&
           (CHAR0(job->doc, "isDirty") != 0) == dirty &&
           (CHAR0(job->doc, "isDirtyTopo") != 0) == job->topology_dirty &&
           live_regular_digest(document->path, digest) && !strcmp(digest, document->sha);
}

static int path_retirement_collect(const RbPathRetirementJob *job, RbPathRetirementRow *rows, unsigned *size)
{
    unsigned i, graphics = UINT0(job->graphics, "count");
    Class end_class = g_lookup("OTEndModel"), path_class = g_lookup("OTPath");
    Class list_class = g_lookup("OTPathList");
    *size = 0u;
    if (!graphics || graphics > RB_SELECTION_MAX_CANVAS_VIEWS || !end_class || !path_class || !list_class) return 0;
    for (i = 0; i < graphics; ++i) {
        Id end = AT(job->graphics, i), list;
        unsigned j, count;
        int start, planned;
        if (!CHAR0(end, "isEndModel")) continue;
        if (!observe_exact_class(end, end_class) || SEND0(end, "document") != job->doc ||
            !SEND0(end, "graphicView")) return 0;
        list = SEND0(end, "pathList");
        if (!list) continue;
        if (!observe_exact_class(list, list_class)) return 0;
        count = UINT0(list, "count");
        if (!count) continue;
        start = INT0(end, "identification");
        if (count > RB_PATH_RETIREMENT_MAX_ROWS - *size || start < 0 || !CHAR0(end, "routeStartAllowed") ||
            find_end_by_id(job->doc, start) != end) return 0;
        planned = job->whole || CHAR0(SEND0(end, "graphicView"), "isSelected");
        for (j = 0; j < count; ++j) {
            RbPathRetirementRow *row = &rows[(*size)++];
            Id path = AT(list, j), name;
            unsigned previous;
            if (!observe_exact_class(path, path_class) || CHAR0(path, "isShuntingPath") ||
                SEND0(path, "firstEnd") != end || SEND0(SEND0(path, "lastEnd"), "document") != job->doc) return 0;
            name = SEND0(path, "arrayName");
            if (!name || UINT0(name, "length") > RB_MAX_NAME_LEN) return 0;
            row->path = path;
            row->start = start;
            row->array_id = INT0(path, "arrayID");
            row->planned = planned;
            read_nsstring_utf8(name, row->name, sizeof(row->name));
            if (row->array_id < 0 || !row->name[0]) return 0;
            for (previous = 0; previous + 1u < *size; ++previous)
                if (rows[previous].path == path || (rows[previous].start == start &&
                    (rows[previous].array_id == row->array_id || !strcmp(rows[previous].name, row->name)))) return 0;
        }
    }
    return 1;
}

static const char *path_retirement_itineraries(RbPathRetirementJob *job, const RbJsonValue *inventory)
{
    RbCourseCorridorJob *scope = &job->binding;
    Id infos = scope->catalogs[3].root, local = SEND0(job->doc, "destList");
    unsigned i, j;
    const char *problem;
    job->destinations = SEND0(scope->inspector, "destList");
    if (!observe_exact_class(job->destinations, g_lookup("OTDestList")) ||
        (!observe_exact_class(local, g_lookup("OTMutableArray")) && !observe_exact_class(local, g_lookup("OTDestList"))))
        return "The original worksheet or Inspector itinerary array is unavailable";
    /* Refresh the original Inspector pointers without reordering the serialized catalog. */
    VOID1(g_lookup("OTDocument"), "fillAllDestInList:", job->destinations);
    if (UINT0(infos, "count") != inventory->count || UINT0(local, "count") != inventory->count ||
        UINT0(job->destinations, "count") != inventory->count)
        return "The active .dest catalog and complete live itinerary inventory differ";
    job->itinerary_count = (unsigned)inventory->count;
    for (i = 0; i < job->itinerary_count; ++i) {
        RbRetireItinerary *row = &job->itineraries[i];
        int affected = 0;
        if (!retire_itinerary_binding(row, inventory->items[i], scope, infos, job->destinations,
                                      job->itinerary_count, &problem)) return problem;
        for (j = 0; j < i; ++j)
            if (job->itineraries[j].info == row->info || job->itineraries[j].itinerary == row->itinerary)
                return "The reviewed itinerary inventory repeats a native object";
        for (j = 0; j < job->before_count; ++j) {
            if (job->before[j].planned && INT1(row->itinerary, "indexOfObject:", job->before[j].path) != INT_MAX)
                affected = 1;
        }
        if (row->unused != affected) return "The original itinerary cascade differs from the reviewed scope";
        job->cascade_count += (unsigned)affected;
    }
    return NULL;
}

static const char *path_retirement_live_references(RbPathRetirementJob *job)
{
    const RbCourseCorridorJob *scope = &job->binding;
    const RbExportDbSpec *spec = &g_export_db_spec[2];
    Id courses = scope->catalogs[0].root, incidents;
    Id controller = export_db_controller(scope->app, spec);
    unsigned i;
    if (!controller) return "The original Course controller has an unexpected class";
    /* courseList reloads from disk when the live list contains zero Courses.
     * Read the attested ivar used by the original reference check itself. */
    if (!observe_exact_class(courses, g_lookup("OTCourseList")) || export_db_root(controller, spec) != courses)
        return "The original Course controller no longer owns the reviewed catalog";
    incidents = SEND0(courses, "incidentArray");
    if (!incidents || !CHAR1(incidents, "isKindOfClass:", g_lookup("NSArray")))
        return "The reviewed original Courses catalog has no supported incident array";
    job->course_count = UINT0(courses, "count");
    job->incident_count = UINT0(incidents, "count");
    if (job->incident_count) return "The reviewed original Courses catalog contains an incident";
    for (i = 0; i < job->itinerary_count; ++i)
        if (job->itineraries[i].unused &&
            CHAR1(controller, "existsCourseUsingItineraryWithName:", job->itineraries[i].native_name))
            return "A reviewed itinerary to be deleted still has an original Course reference";
    return NULL;
}

static int path_retirement_matches(const RbPathRetirementJob *job, const RbJsonValue *paths, const RbJsonValue *itineraries)
{
    unsigned i, next = 0u;
    if (paths->count != job->path_count || itineraries->count != job->cascade_count) return 0;
    for (i = 0; i < job->before_count; ++i) {
        const RbPathRetirementRow *row = &job->before[i];
        const RbJsonValue *item;
        const char *name;
        int start, array_id;
        if (!row->planned) continue;
        item = paths->items[next++];
        name = rb_json_as_string(rb_json_get(item, "name"));
        if (!item || item->type != RB_JSON_OBJECT || item->count != 3u || !name || strcmp(name, row->name) ||
            !rb_json_as_int(rb_json_get(item, "start_end_id"), &start) || start != row->start ||
            !rb_json_as_int(rb_json_get(item, "array_id"), &array_id) || array_id != row->array_id) return 0;
    }
    next = 0u;
    for (i = 0; i < job->itinerary_count; ++i) {
        const char *name;
        if (!job->itineraries[i].unused) continue;
        name = rb_json_as_string(itineraries->items[next++]);
        if (!name || strcmp(name, job->itineraries[i].name)) return 0;
    }
    return 1;
}

static int path_retirement_survivors(const RbPathRetirementJob *job, int confirm)
{
    unsigned i, next = 0u;
    for (i = 0; i < job->before_count; ++i) {
        const RbPathRetirementRow *old = &job->before[i], *actual;
        if (confirm && old->planned) continue;
        if (next >= job->after_count) return 0;
        actual = &job->after[next++];
        if (actual->path != old->path || actual->start != old->start || actual->array_id != old->array_id ||
            strcmp(actual->name, old->name)) return 0;
    }
    return next == job->after_count;
}

static void path_retirement_dispatch(void *raw)
{
    RbPathRetirementJob *job = raw;
    VOID1(job->binding.app, "deleteAllPaths:", NULL);
}

static void path_retirement_write_rows(RbJsonBuf *out, const RbPathRetirementRow *rows, unsigned count, int planned_only)
{
    unsigned i, seen = 0u;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        const RbPathRetirementRow *row = &rows[i];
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

static void path_retirement_write_names(RbJsonBuf *out, const RbPathRetirementJob *job, int filter)
{
    unsigned i, seen = 0u;
    rb_jbuf_char(out, '[');
    for (i = 0; i < job->itinerary_count; ++i) {
        const RbRetireItinerary *row = &job->itineraries[i];
        if (filter >= 0 && filter != row->unused) continue;
        if (seen++) rb_jbuf_char(out, ',');
        rb_jbuf_str(out, row->name);
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_path_retirement(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *scope_name = rb_json_as_string(rb_json_get(ctx->params, "scope"));
    const char *live_sha = rb_json_as_string(rb_json_get(ctx->params, "live_archive_sha256"));
    const char *dest_sha = rb_json_as_string(rb_json_get(ctx->params, "live_dest_sha256"));
    const RbJsonValue *selection = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *paths = rb_json_get(ctx->params, "expected_paths");
    const RbJsonValue *itineraries = rb_json_get(ctx->params, "expected_itineraries");
    const RbJsonValue *inventory = rb_json_get(ctx->params, "inventory");
    const RbJsonValue *target_value = rb_json_get(ctx->params, "target_path");
    const char *target = rb_json_as_string(target_value);
    RbPathRetirementPrompt prompt = {0};
    RbPathRetirementJob *job;
    RbCourseCorridorJob *scope;
    RbDocSlot *slot;
    RbExportDbRun encoder = {0};
    Id infos, output = NULL;
    int apply, whole, invocation, changed, cascaded;
    unsigned i;
    WCHAR wide[RB_MAX_PATH_LEN];
    char code[64], message[160], ansi[RB_MAX_PATH_LEN], output_sha[65];
    const char *failure = NULL, *detail = NULL, *row_name = NULL;
    if (!ctx->params || !action || !scope_name || !selection || selection->type != RB_JSON_ARRAY ||
        selection->count > RB_MAX_BATCH_IDS || !inventory || inventory->type != RB_JSON_ARRAY ||
        inventory->count > RB_RETIRE_ITINERARY_ROWS) goto invalid;
    apply = !strcmp(action, "apply");
    whole = !strcmp(scope_name, "whole_document");
    if ((!apply && strcmp(action, "inspect")) || (!whole && strcmp(scope_name, "selected_starts")) ||
        ctx->params->count != (apply ? 12u + (target_value != NULL) : 7u) ||
        (!apply && target_value) || (target_value && !target) ||
        (apply && (!valid_sha256_text(live_sha) || !valid_sha256_text(dest_sha) || !paths ||
                   paths->type != RB_JSON_ARRAY || !itineraries || itineraries->type != RB_JSON_ARRAY ||
                   !rb_json_as_bool(rb_json_get(ctx->params, "confirm"), &prompt.confirm)))) goto invalid;
    if (g_path_retirement_tainted || g_path_retirement_prompt) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_RETIREMENT_UNVERIFIED",
                         "Discard the owned editor after the unverified original path action");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_RETIREMENT_UNAVAILABLE", "Could not allocate an original path plan");
        return;
    }
    scope = &job->binding;
    job->slot = slot;
    job->doc = (Id)slot->doc_ptr;
    job->whole = whole;
    __try {
        failure = "PATH_RETIREMENT_UNAVAILABLE";
        detail = "Bind one clean licensed original worksheet and the four reviewed catalogs";
        scope->app = get_controller();
        scope->preferences = SEND0(scope->app, "preferencesController");
        scope->inspector = SEND0(scope->app, "getDestInspector");
        scope->timetable = SEND0(scope->app, "timetableController");
        scope->document_controller = SEND0(scope->app, "oTTTimeTableController");
        if (!course_corridor_controller_current(scope, 1) || !observe_exact_class(scope->inspector, g_lookup("OTDestInspector")) ||
            !course_corridor_bind_documents(scope, rb_json_get(ctx->params, "documents")) ||
            scope->document_count != 1u || scope->documents[0].object != job->doc ||
            !course_corridor_catalogs(scope, rb_json_get(ctx->params, "catalogs"))) __leave;
        job->graphics = SEND0(job->doc, "graphicArray");
        job->view.doc = job->doc;
        job->view.canvas = SEND0(job->doc, "documentView");
        job->view.views = SEND0(job->view.canvas, "graphicViews");
        job->view.view_class = g_lookup("OTGraphicView");
        job->view.model_class = g_lookup("OTGraphicModel");
        job->topology_dirty = CHAR0(job->doc, "isDirtyTopo") != 0;
        detail = "The original active worksheet does not have a supported canvas";
        if (!observe_exact_class(job->view.canvas, g_lookup("OTDocView")) || !job->graphics || !job->view.views ||
            !job->view.view_class || !job->view.model_class || UINT0(job->view.views, "count") > RB_SELECTION_MAX_CANVAS_VIEWS ||
            !path_retirement_worksheet(job, 0)) __leave;
        failure = "PATH_RETIREMENT_SELECTION_CHANGED";
        detail = "Review the exact original selection. Whole-document deletion requires an empty selection";
        job->selection = worksheet_selection_snapshot(&job->view);
        if (!path_retirement_scope(job, job->selection, selection)) __leave;
        failure = "PATH_RETIREMENT_UNAVAILABLE";
        detail = "The original path inventory is not bound to the reviewed local worksheet";
        if (!path_retirement_collect(job, job->before, &job->before_count)) __leave;
        for (i = 0; i < job->before_count; ++i) if (job->before[i].planned) ++job->path_count;
        detail = path_retirement_itineraries(job, inventory);
        if (detail) __leave;
        failure = "PATH_RETIREMENT_REFERENCE_BLOCKED";
        if ((detail = path_retirement_live_references(job)) != NULL) __leave;
        failure = "PATH_RETIREMENT_UNAVAILABLE";
        detail = "Original worksheet or catalog binding changed during review";
        if (!path_retirement_worksheet(job, 0) || !course_corridor_catalogs(scope, NULL) ||
            !route_retirement_digest(job->doc, job->before_sha)) __leave;
        infos = scope->catalogs[3].root;
        strcpy_s(job->dest_before_sha, sizeof(job->dest_before_sha), scope->catalogs[3].live_sha);
        if (apply) {
            changed = prompt.confirm && job->path_count != 0u;
            cascaded = changed && job->cascade_count != 0u;
            failure = "PATH_RETIREMENT_REVIEW_CHANGED";
            detail = "The original live worksheet, .dest digest, path identities or cascade changed after review";
            if (strcmp(live_sha, job->before_sha) || strcmp(dest_sha, job->dest_before_sha) ||
                !path_retirement_matches(job, paths, itineraries) ||
                !path_retirement_scope(job, worksheet_selection_snapshot(&job->view), selection)) __leave;
            failure = "PATH_RETIREMENT_TARGET_REJECTED";
            detail = "Require a fresh .dest output exactly when confirmed deletion cascades into the active catalog";
            if ((target != NULL) != cascaded) __leave;
            if (target) {
                if (!rb_policy_validate_fresh_save_path(&g_policy, target, wide, _countof(wide), ansi, sizeof(ansi),
                                                        message, sizeof(message)) || !worksheet_file_suffix(wide, L".dest") ||
                    !live_plain_path(wide, 0) || !native_otml_absent(wide)) __leave;
                output = make_nsstring_ansi(ansi);
                if (!output) __leave;
            }
            prompt.paths = job->path_count;
            prompt.itineraries = job->cascade_count;
            if (prompt.paths) _snprintf_s(prompt.message, sizeof(prompt.message), _TRUNCATE,
                "This operation deletes %u itineraries and %u paths.", prompt.itineraries, prompt.paths);
            g_path_retirement_tainted = 1;
            g_path_retirement_prompt = &prompt;
            invocation = rb_exception_invoke(path_retirement_dispatch, job, NULL);
            g_path_retirement_prompt = NULL;
            failure = "PATH_RETIREMENT_UNVERIFIED";
            detail = "The original confirmation count or warning did not match the reviewed cascade";
            if (invocation != 1 || g_alert_triggered || prompt.calls != (prompt.paths ? 1u : 0u) ||
                prompt.matched != (prompt.paths != 0u)) __leave;
            detail = "The original Path survivors, selection, worksheet digest or dirty state differed";
            if (!path_retirement_worksheet(job, changed) ||
                !path_retirement_scope(job, worksheet_selection_snapshot(&job->view), selection) ||
                !path_retirement_collect(job, job->after, &job->after_count) || !path_retirement_survivors(job, prompt.confirm) ||
                !route_retirement_digest(job->doc, job->after_sha) ||
                (strcmp(job->after_sha, job->before_sha) != 0) != changed) __leave;
            detail = "The original itinerary cascade or another catalog differed from the reviewed scope";
            if (SEND0(scope->inspector, "destInfoList") != infos || SEND0(scope->inspector, "destList") != job->destinations ||
                (cascaded && !retire_itinerary_readback(infos, job->destinations, job->itineraries,
                                                       job->itinerary_count, job->cascade_count, &detail, &row_name))) __leave;
            encoder.archiver = g_lookup("NSArchiver");
            if (!export_db_live_digest(&encoder, infos, job->dest_after_sha) ||
                (strcmp(job->dest_after_sha, job->dest_before_sha) != 0) != cascaded) __leave;
            if (cascaded) strcpy_s(scope->catalogs[3].live_sha, sizeof(scope->catalogs[3].live_sha), job->dest_after_sha);
            if (!course_corridor_catalogs(scope, NULL)) __leave;
            detail = "The original serializer could not publish the exact reviewed destination catalog";
            if (target && (!native_otml_absent(wide) || !live_plain_path(wide, 0) ||
                !BOOL2(encoder.archiver, "archiveRootObject:toFile:", infos, output) ||
                !live_regular_digest(wide, output_sha) || strcmp(output_sha, job->dest_after_sha))) __leave;
            g_path_retirement_tainted = 0;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
        export_db_put_string(&ctx->response, "scope", scope_name);
        rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
        export_db_put_string(&ctx->response, "live_archive_sha256", job->before_sha);
        export_db_put_string(&ctx->response, "live_dest_sha256", job->dest_before_sha);
        rb_jbuf_key(&ctx->response, "live_course_records", 1); rb_jbuf_uint(&ctx->response, job->course_count);
        rb_jbuf_key(&ctx->response, "live_incident_records", 1); rb_jbuf_uint(&ctx->response, job->incident_count);
        rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, job->selection);
        rb_jbuf_key(&ctx->response, "paths_before", 1);
        path_retirement_write_rows(&ctx->response, job->before, job->before_count, 0);
        rb_jbuf_key(&ctx->response, "expected_paths", 1);
        path_retirement_write_rows(&ctx->response, job->before, job->before_count, 1);
        rb_jbuf_key(&ctx->response, "itineraries_before", 1); path_retirement_write_names(&ctx->response, job, -1);
        rb_jbuf_key(&ctx->response, "expected_itineraries", 1); path_retirement_write_names(&ctx->response, job, 1);
        if (apply) {
            export_db_put_string(&ctx->response, "original_action", "deleteAllPaths:");
            rb_jbuf_key(&ctx->response, "original_confirmation_verified", 1); rb_jbuf_bool(&ctx->response, prompt.matched);
            rb_jbuf_key(&ctx->response, "original_confirmation_calls", 1); rb_jbuf_uint(&ctx->response, prompt.calls);
            rb_jbuf_key(&ctx->response, "confirmation_rendered", 1); rb_jbuf_bool(&ctx->response, 0);
            if (prompt.matched) export_db_put_string(&ctx->response, "original_confirmation_message", prompt.message);
            rb_jbuf_key(&ctx->response, "confirmed", 1); rb_jbuf_bool(&ctx->response, prompt.confirm);
            rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, CHAR0(job->doc, "isDirty") != 0);
            export_db_put_string(&ctx->response, "live_archive_sha256_after", job->after_sha);
            export_db_put_string(&ctx->response, "live_dest_sha256_after", job->dest_after_sha);
            rb_jbuf_key(&ctx->response, "paths_after", 1);
            path_retirement_write_rows(&ctx->response, job->after, job->after_count, 0);
            rb_jbuf_key(&ctx->response, "itineraries_after", 1);
            path_retirement_write_names(&ctx->response, job, prompt.confirm ? 0 : -1);
            if (target) {
                export_db_put_string(&ctx->response, "target_path", target);
                export_db_put_string(&ctx->response, "output_sha256", output_sha);
            }
        }
        end_ok_json(&ctx->response);
        failure = NULL;
    } __finally {
        if (g_path_retirement_prompt == &prompt) g_path_retirement_prompt = NULL;
        course_corridor_unlock(scope);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (failure) write_error_json(&ctx->response, ctx->id_val, failure, detail);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Review one exact original local Path retirement");
}
