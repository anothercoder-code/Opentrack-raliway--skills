/* Original Timetable Function Go: Insert Connection and both turnrounds. */
#define RB_FUNCTION_CONNECTION_ROWS 256u
#define RB_FUNCTION_CONNECTION_LIST 64u
#define RB_FUNCTION_CONNECTION_VISITS 64u

typedef struct {
    RbMarkerRow *row;
    Id array, other_course;
    Id existing[RB_FUNCTION_CONNECTION_LIST], added;
    char existing_sha[RB_FUNCTION_CONNECTION_LIST][65];
    unsigned existing_count;
} RbFunctionConnectionEnd;

typedef struct {
    RbMarkerSession editor;
    RbMarkerRow *selected, *effective, *target;
    RbFunctionConnectionEnd ends[2];
    Id panel, table, menu, button, input, course, target_course;
    const char *stage;
    int function, selected_index, target_index, effective_index, visits, active_after, displayed_after, clicked, sent;
    unsigned end_count;
} RbFunctionConnections;

static int g_function_connections_tainted;

static int function_connections_plan(RbFunctionConnections *job, const RbJsonValue *stations, const char *target_station)
{
    RbMarkerRow *source[RB_FUNCTION_CONNECTION_VISITS] = {0};
    RbMarkerSession *editor = &job->editor;
    unsigned i, target_occurrences = 0u;
    int target_last;
    if (INT1(editor->controller, "maxIndexForCourseID:", job->course) != job->visits - 1) return 0;
    target_last = INT1(editor->controller, "maxIndexForCourseID:", job->target_course);
    if (target_last < 0 || target_last >= (int)RB_FUNCTION_CONNECTION_VISITS || job->target_index > target_last) return 0;
    for (i = 0; i < editor->row_count; ++i) {
        RbMarkerRow *row = &editor->rows[i];
        if (marker_same_string(row->course, job->course)) {
            if (row->index < 0 || row->index >= job->visits || source[row->index] ||
                !itinerary_documents_name_matches(row->station, rb_json_as_string(stations->items[row->index]))) return 0;
            source[row->index] = row;
        }
        if (marker_same_string(row->course, job->target_course) && itinerary_documents_name_matches(row->station, target_station)) {
            ++target_occurrences;
            if (row->index == job->target_index) job->target = row;
        }
    }
    for (i = 0; i < (unsigned)job->visits; ++i) if (!source[i]) return 0;
    if (!job->target || target_occurrences != 1u ||
        timetable_display_row(editor->controller, job->target_course, job->target_index) != job->target->row) return 0;
    job->selected = source[job->selected_index];
    job->effective = job->function == 4 ? job->selected : source[job->function == 5 ? job->visits - 1 : 0];
    job->effective_index = job->effective->index;
    if (!marker_same_string(job->effective->station, job->target->station) ||
        timetable_display_row(editor->controller, job->course, job->selected_index) != job->selected->row ||
        timetable_display_row(editor->controller, job->course, job->effective->index) != job->effective->row) return 0;
    job->ends[0].row = job->effective;
    job->ends[0].other_course = job->target_course;
    job->ends[1].row = job->target;
    job->ends[1].other_course = job->course;
    job->end_count = job->function == 4 ? 1u : 2u;
    return 1;
}

static int function_connections_snapshot(RbFunctionConnections *job, RbExportDbRun *encoder)
{
    unsigned i, j;
    Class list_class = g_lookup("NSArray"), connection_class = g_lookup("OTConnection");
    if (!list_class || !connection_class) return 0;
    for (i = 0; i < job->end_count; ++i) {
        RbFunctionConnectionEnd *end = &job->ends[i];
        end->array = SEND0(end->row->row, "connectionArray");
        if (!end->array || !CHAR1(end->array, "isKindOfClass:", list_class)) return 0;
        end->existing_count = UINT0(end->array, "count");
        if (end->existing_count >= RB_FUNCTION_CONNECTION_LIST) return 0;
        for (j = 0; j < end->existing_count; ++j) {
            Id connection = AT(end->array, j);
            if (!observe_exact_class(connection, connection_class) ||
                marker_same_string(SEND0(connection, "connCourseID"), end->other_course) ||
                !export_db_live_digest(encoder, connection, end->existing_sha[j])) return 0;
            end->existing[j] = connection;
        }
    }
    return 1;
}

static int function_connections_single_row(Id table, int row)
{
    Id selected = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    return INT0(table, "numberOfSelectedRows") == 1 && INT0(table, "selectedRow") == row && selected &&
           UINT0(selected, "count") == 1u && INT0(AT(selected, 0), "intValue") == row;
}

static int function_connections_unfiltered(Id controller)
{
    Class owner = g_lookup("OTTimetableController");
    const Ivar *all = g_get_ivar(owner, "showAll"), *stops = g_get_ivar(owner, "showStopsOnly");
    const BYTE *object = (const BYTE *)controller;
    return all && stops && !strcmp(all->types, "c") && !strcmp(stops->types, "c") &&
           !object[all->offset] && !object[stops->offset];
}

static int function_connections_controls(RbFunctionConnections *job)
{
    Id controller = job->editor.controller, field;
    static const char *const classes[] = {"NSTextField", "NSTextField", "NSPopUpButton", "NSTableView", "NSButton"};
    Id controls[5];
    int size, index, function_index = -1;
    unsigned i;
    job->stage = "The original Timetable panel is unavailable, visible, or configured for autosave";
    job->panel = timetable_display_outlet(controller, "timetablePanel");
    if (!job->panel) {
        Id nib = make_nsstring_ansi("OTTimetableController");
        if (!nib || !BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", nib, controller)) return 0;
        job->panel = timetable_display_outlet(controller, "timetablePanel");
    }
    if (!job->panel || CHAR0(job->panel, "isVisible") ||
        (CHAR1(job->panel, "respondsToSelector:", SEL("frameAutosaveName")) &&
         UINT0(SEND0(job->panel, "frameAutosaveName"), "length"))) return 0;
    job->stage = "The original Timetable controls or NIB action targets differ";
    controls[0] = field = timetable_display_outlet(controller, "courseNumberCell");
    controls[1] = job->input = timetable_display_outlet(controller, "waitTimeCell");
    controls[2] = job->menu = timetable_display_outlet(controller, "functionMenu");
    controls[3] = job->table = timetable_display_outlet(controller, "timetableTableView");
    controls[4] = job->button = timetable_display_outlet(controller, "guiGoButton");
    for (i = 0; i < _countof(controls); ++i) {
        if (!controls[i] || !CHAR1(controls[i], "isKindOfClass:", g_lookup(classes[i])) ||
            SEND0(controls[i], "window") != job->panel) return 0;
    }
    if (SEND0(job->table, "target") != controller || SEND0(job->table, "action") != (Id)SEL("handleTableViewClick:") ||
        SEND0(job->table, "dataSource") != controller || SEND0(job->table, "delegate") != controller ||
        SEND0(job->button, "target") != controller || SEND0(job->button, "action") != (Id)SEL("timetableFunctionGoPressed:")) return 0;
    VOID1(field, "setStringValue:", job->course);
    VOID1(controller, "showPressed:", NULL);
    job->stage = "The original one-course view is filtered or its row count differs";
    if (!function_connections_unfiltered(controller) ||
        !marker_same_string(timetable_display_outlet(controller, "courseIDShown"), job->course) ||
        INT0(job->table, "numberOfRows") != job->visits) return 0;
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        job->table, SEL("selectRow:byExtendingSelection:"), job->selected_index, 0);
    job->stage = "The original table click did not bind the exact sole active Timetable row";
    if (!function_connections_single_row(job->table, job->selected_index)) return 0;
    VOID1(controller, "handleTableViewClick:", job->table);
    if (!function_connections_single_row(job->table, job->selected_index) ||
        timetable_display_outlet(controller, "selectedTimetableEntry") != job->selected->row) return 0;
    job->clicked = 1;
    job->stage = "The original Function menu tag, target field or enabled Go button differed";
    size = INT0(job->menu, "numberOfItems");
    if (size <= 0 || size > 16) return 0;
    for (index = 0; index < size; ++index) {
        Id item = SEND_UINT(job->menu, "itemAtIndex:", (unsigned)index);
        if (!item) return 0;
        if (INT0(item, "tag") != job->function) continue;
        if (function_index >= 0) return 0;
        function_index = index;
    }
    if (function_index < 0) return 0;
    VOID_INT(job->menu, "selectItemAtIndex:", function_index);
    VOID1(controller, "timetableFunctionMenuChanged:", job->menu);
    VOID1(job->input, "setStringValue:", job->target_course);
    return !g_alert_triggered && CHAR0(job->input, "isEditable") && CHAR0(job->button, "isEnabled") &&
           INT0(SEND0(job->menu, "selectedCell"), "tag") == job->function &&
           marker_same_string(SEND0(job->input, "stringValue"), job->target_course) &&
           function_connections_single_row(job->table, job->selected_index) &&
           timetable_display_outlet(controller, "selectedTimetableEntry") == job->selected->row;
}

static void function_connections_go(void *raw)
{
    RbFunctionConnections *job = raw;
    Id controller = job->editor.controller;
    Sel action = SEL("timetableFunctionGoPressed:");
    if (!marker_path_current(&job->editor) || CHAR0(job->panel, "isVisible") ||
        SEND0(job->button, "target") != controller || SEND0(job->button, "action") != (Id)action ||
        !function_connections_single_row(job->table, job->selected_index) ||
        timetable_display_outlet(controller, "selectedTimetableEntry") != job->selected->row) return;
    job->sent = BOOL2(job->button, "sendAction:to:", (Id)action, controller) != 0;
}

static int function_connections_readback(RbFunctionConnections *job, char (*prior_rows)[65], RbExportDbRun *encoder)
{
    RbMarkerSession *editor = &job->editor;
    Id active = timetable_display_outlet(editor->controller, "selectedTimetableEntry");
    unsigned i, j;
    char sha[65];
    job->stage = "The original Go dispatch did not complete against the bound Timetable";
    if (!job->sent || g_alert_triggered || !marker_path_current(editor) || !CHAR0(editor->controller, "isDirty") ||
        CHAR0(job->panel, "isVisible")) return 0;
    job->stage = "The original Go action did not keep the reviewed effective Timetable row active";
    if (active != job->effective->row || !marker_verify_plan(editor)) return 0;
    job->active_after = INT0(active, "index");
    job->displayed_after = INT0(job->table, "selectedRow");
    /* A reload may clear the table highlight; the active model must remain exact. */
    if (job->displayed_after < 0 ? INT0(job->table, "numberOfSelectedRows") != 0 :
        !function_connections_single_row(job->table, job->effective_index)) return 0;
    job->stage = "The original Go action did not create exactly the reviewed connection endpoints";
    for (i = 0; i < job->end_count; ++i) {
        RbFunctionConnectionEnd *end = &job->ends[i];
        if (SEND0(end->row->row, "connectionArray") != end->array ||
            UINT0(end->array, "count") != end->existing_count + 1u) return 0;
        for (j = 0; j < end->existing_count; ++j) {
            Id current = AT(end->array, j);
            if (current != end->existing[j] || !export_db_live_digest(encoder, current, sha) ||
                strcmp(sha, end->existing_sha[j])) return 0;
        }
        end->added = AT(end->array, end->existing_count);
        if (!observe_exact_class(end->added, g_lookup("OTConnection")) ||
            !marker_same_string(SEND0(end->added, "connCourseID"), end->other_course)) return 0;
    }
    job->stage = "The original Go action changed another reviewed row or did not change the live archive";
    for (i = 0; i < editor->row_count; ++i) {
        if (&editor->rows[i] == job->effective || (job->end_count == 2u && &editor->rows[i] == job->target)) continue;
        if (!export_db_live_digest(encoder, editor->rows[i].row, sha) || strcmp(sha, prior_rows[i])) return 0;
    }
    return marker_archive_digest(editor, editor->after_sha) && strcmp(editor->after_sha, editor->before_sha);
}

static void handle_native_timetable_function_connections(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *operation = rb_json_as_string(rb_json_get(ctx->params, "function"));
    const char *course_id = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    const char *target_id = rb_json_as_string(rb_json_get(ctx->params, "target_course_id"));
    const char *target_station = rb_json_as_string(rb_json_get(ctx->params, "target_station_sign"));
    const RbJsonValue *stations = rb_json_get(ctx->params, "station_signs");
    const char *error = NULL, *detail = NULL;
    RbMarkerRequest request = {0};
    RbFunctionConnections job = {0};
    RbMarkerSession *editor = &job.editor;
    RbExportDbRun encoder = {0};
    char (*prior_rows)[65] = NULL;
    unsigned i;
    int apply, invoked;
    request.path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    request.source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    request.live_sha = rb_json_as_string(rb_json_get(ctx->params, "live_archive_sha256"));
    if (!ctx->params || ctx->params->count != 11u || !action || (strcmp(action, "inspect") && strcmp(action, "apply")) ||
        !operation || !request.path || !valid_sha256_text(request.source_sha) || !valid_sha256_text(request.live_sha) ||
        !valid_observe_course_id(course_id) || !valid_observe_course_id(target_id) || !strcmp(course_id, target_id) ||
        !valid_observe_course_id(target_station) || !stations || stations->type != RB_JSON_ARRAY ||
        !stations->count || stations->count > RB_FUNCTION_CONNECTION_VISITS ||
        !rb_json_as_int(rb_json_get(ctx->params, "selected_index"), &job.selected_index) ||
        job.selected_index < 0 || job.selected_index >= (int)stations->count ||
        !rb_json_as_int(rb_json_get(ctx->params, "target_index"), &job.target_index) ||
        job.target_index < 0 || job.target_index >= (int)RB_FUNCTION_CONNECTION_VISITS) goto invalid;
    if (!strcmp(operation, "insert_connection")) job.function = 4;
    else if (!strcmp(operation, "turnround_to")) job.function = 5;
    else if (!strcmp(operation, "turnround_from")) job.function = 6;
    else goto invalid;
    job.visits = (int)stations->count;
    for (i = 0; i < (unsigned)job.visits; ++i)
        if (!valid_observe_course_id(rb_json_as_string(stations->items[i]))) goto invalid;
    apply = !strcmp(action, "apply");
    if (g_function_connections_tainted) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TIMETABLE_CONNECTION_UNVERIFIED",
                         "Discard the owned editor after the unverified original Function action");
        return;
    }
    editor->request = &request;
    editor->source_lock = INVALID_HANDLE_VALUE;
    __try {
        error = "NATIVE_TIMETABLE_CONNECTION_BINDING";
        detail = "Bind a clean licensed editor to the exact original timetable file";
        if (!marker_bind(editor) || CHAR0(editor->controller, "isDirty") || editor->row_count > RB_FUNCTION_CONNECTION_ROWS) __leave;
        error = "NATIVE_TIMETABLE_CONNECTION_STALE";
        detail = "The live timetable digest or the reviewed selected and target visits differ";
        if (strcmp(editor->before_sha, request.live_sha)) __leave;
        job.course = make_nsstring_ansi(course_id);
        job.target_course = make_nsstring_ansi(target_id);
        editor->rows = calloc(editor->row_count, sizeof(*editor->rows));
        if (!job.course || !job.target_course || !editor->rows || !marker_snapshot(editor) ||
            !function_connections_plan(&job, stations, target_station)) __leave;
        encoder.archiver = g_lookup("NSArchiver");
        error = "NATIVE_TIMETABLE_CONNECTION_SCOPE";
        detail = "The original connection arrays are outside the reviewed fresh-insert scope";
        if (!encoder.archiver || !function_connections_snapshot(&job, &encoder)) __leave;
        strcpy_s(editor->after_sha, sizeof(editor->after_sha), editor->before_sha);
        if (apply) {
            error = "NATIVE_TIMETABLE_CONNECTION_PANEL";
            if (!function_connections_controls(&job)) { detail = job.stage; __leave; }
            detail = "The original Timetable archive changed while selecting the Function controls";
            if (!marker_path_current(editor) || CHAR0(editor->controller, "isDirty") ||
                !marker_archive_digest(editor, editor->after_sha) || strcmp(editor->after_sha, editor->before_sha)) __leave;
            error = "NATIVE_TIMETABLE_CONNECTION_SCOPE";
            detail = "Could not capture the reviewed unaffected Timetable row archives";
            prior_rows = calloc(editor->row_count, sizeof(*prior_rows));
            if (!prior_rows) __leave;
            for (i = 0; i < editor->row_count; ++i) {
                if (&editor->rows[i] == job.effective || (job.end_count == 2u && &editor->rows[i] == job.target)) continue;
                if (!export_db_live_digest(&encoder, editor->rows[i].row, prior_rows[i])) break;
            }
            if (i != editor->row_count) __leave;
            g_function_connections_tainted = 1;
            ++g_policy.world_epoch;
            invoked = rb_exception_invoke(function_connections_go, &job, NULL);
            error = "NATIVE_TIMETABLE_CONNECTION_UNVERIFIED";
            detail = "The original Go dispatch raised an exception";
            if (invoked != 1) __leave;
            if (!function_connections_readback(&job, prior_rows, &encoder)) { detail = job.stage; __leave; }
            g_function_connections_tainted = 0;
        }
        error = NULL;
    } __finally {
        if (editor->source_lock != INVALID_HANDLE_VALUE) CloseHandle(editor->source_lock);
        free(editor->rows);
        free(prior_rows);
    }
    if (error) {
        write_error_json(&ctx->response, ctx->id_val, error, detail);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    export_db_put_string(&ctx->response, "function", operation);
    rb_jbuf_key(&ctx->response, "function_tag", 1); rb_jbuf_int(&ctx->response, job.function);
    rb_jbuf_key(&ctx->response, "selected_index", 1); rb_jbuf_int(&ctx->response, job.selected_index);
    rb_jbuf_key(&ctx->response, "effective_index", 1); rb_jbuf_int(&ctx->response, job.effective_index);
    rb_jbuf_key(&ctx->response, "target_index", 1); rb_jbuf_int(&ctx->response, job.target_index);
    rb_jbuf_key(&ctx->response, "connection_end_count", 1); rb_jbuf_uint(&ctx->response, job.end_count);
    if (apply) {
        export_db_put_string(&ctx->response, "native_row_dispatch", "handleTableViewClick:");
        export_db_put_string(&ctx->response, "native_dispatch", "timetableFunctionGoPressed:");
        rb_jbuf_key(&ctx->response, "active_row_verified_before_go", 1); rb_jbuf_bool(&ctx->response, job.clicked);
        rb_jbuf_key(&ctx->response, "active_index_after", 1); rb_jbuf_int(&ctx->response, job.active_after);
        rb_jbuf_key(&ctx->response, "table_index_after", 1); rb_jbuf_int(&ctx->response, job.displayed_after);
        rb_jbuf_key(&ctx->response, "unaffected_row_payloads_verified", 1);
        rb_jbuf_uint(&ctx->response, editor->row_count - job.end_count);
    }
    export_db_put_string(&ctx->response, "source_sha256", editor->source_sha);
    export_db_put_string(&ctx->response, "previous_live_archive_sha256", editor->before_sha);
    export_db_put_string(&ctx->response, "live_archive_sha256", editor->after_sha);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Supply one exact selected Timetable row, a distinct reviewed counterpart visit and both timetable digests");
}
