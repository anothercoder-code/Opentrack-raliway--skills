/* Original Timetable Function Go on a reviewed hidden table. */
#define RB_FUNCTION_MAX_VISITS 64u
#define RB_FUNCTION_MAX_ROWS 2048u

static const char *const g_timetable_functions[] = {"add_stops", "remove_stops", "set_mean_delay", "set_distribution_name"};

typedef struct {
    Id wait_before, distribution_before, distribution_after;
    float wait_seconds, delay_before, delay_after;
} RbTimetableFunctionFields;

typedef struct {
    RbMarkerSession editor;
    Id button, interval_switch, stops_switch, value_text;
    RbMarkerRow **order;
    RbTimetableFunctionFields *fields;
    int interval, interval_changed, stops_state, propagate, invoked, tag, seconds, all_courses, stops_only;
} RbTimetableFunction;

static int timetable_function_view_matches(const RbTimetableFunction *job)
{
    Id controller = job->editor.controller;
    const Ivar *all = g_get_ivar(g_lookup("OTTimetableController"), "showAll");
    const Ivar *stops = g_get_ivar(g_lookup("OTTimetableController"), "showStopsOnly");
    return all && stops && !strcmp(all->types, "c") && !strcmp(stops->types, "c") &&
           (((const BYTE *)controller)[all->offset] != 0) == job->all_courses &&
           (((const BYTE *)controller)[stops->offset] != 0) == job->stops_only;
}

static const char *timetable_function_interval_getter(const RbTimetableFunction *job)
{
    return job->tag < 2 ? "changeIntervalReferences" : "changeIntervalReferencesForDelays";
}

static int timetable_function_visible(const RbTimetableFunction *job, const RbMarkerRow *row)
{
    return !job->stops_only || !row->index || row->index == INT0(row->row, "maxIndex") || row->next_stop;
}

static RbMarkerRow *timetable_function_filtered(const RbTimetableFunction *job, int index)
{
    unsigned i;
    for (i = 0; i < job->editor.row_count; ++i) {
        RbMarkerRow *row = job->order[i];
        if (timetable_function_visible(job, row) && index-- == 0)
            return row;
    }
    return NULL;
}

static int timetable_function_key(Id course, int index, char key[RB_MAX_NAME_LEN + 18u])
{
    char name[RB_MAX_NAME_LEN + 1u];
    read_nsstring_utf8(course, name, sizeof(name));
    return name[0] && _snprintf_s(key, RB_MAX_NAME_LEN + 18u, _TRUNCATE, "%s#%d", name, index) > 0;
}

static int timetable_function_order(RbTimetableFunction *job, const RbJsonValue *expected)
{
    Id keys = timetable_display_outlet(job->editor.controller, "timetableKeys");
    unsigned i, j;
    if (!expected || expected->type != RB_JSON_ARRAY || expected->count != job->editor.row_count ||
        !keys || UINT0(keys, "count") != job->editor.row_count) return 0;
    for (i = 0; i < job->editor.row_count; ++i) {
        Id key = AT(keys, i), row = SEND1(job->editor.dict, "objectForKey:", key);
        const char *reviewed = rb_json_as_string(expected->items[i]);
        if (!row || !reviewed || !itinerary_documents_name_matches(key, reviewed)) return 0;
        for (j = 0; j < job->editor.row_count && job->editor.rows[j].row != row; ++j) {}
        if (j == job->editor.row_count) return 0;
        job->order[i] = &job->editor.rows[j];
        for (j = 0; j < i; ++j) if (job->order[j] == job->order[i]) return 0;
    }
    return 1;
}

static Id timetable_function_distribution(const RbTimetableFunction *job, const char *name)
{
    Id controller = export_db_controller(job->editor.app, &g_export_db_spec[2]);
    Id list = export_db_root(controller, &g_export_db_spec[2]), array, found = NULL;
    unsigned i, count, matches = 0;
    if (!observe_exact_class(list, g_lookup("OTCourseList"))) return 0;
    array = SEND0(list, "distributionArray");
    count = UINT0(array, "count");
    if (count > RB_FUNCTION_MAX_ROWS) return 0;
    for (i = 0; i < count; ++i) {
        Id distribution = AT(array, i), value;
        if (!observe_exact_class(distribution, g_lookup("OTDistribution"))) return 0;
        value = SEND0(distribution, "distributionName");
        if (itinerary_documents_name_matches(value, name)) {
            found = value;
            ++matches;
        }
    }
    return matches == 1u ? found : NULL;
}

static int timetable_function_controls(RbTimetableFunction *job, Id course, const int *selected,
                                       RbMarkerRow *const *initial, unsigned count, unsigned visible)
{
    Id controller = job->editor.controller, panel, course_field, input, menu, table, picked;
    static const char *const classes[] = {"NSTextField", "NSTextField", "NSPopUpButton", "NSTableView", "NSButton", "NSButton"};
    Id controls[6];
    int menu_size, function_index = -1, index;
    unsigned i;
    panel = timetable_display_outlet(controller, "timetablePanel");
    if (!panel) {
        Id nib = make_nsstring_ansi("OTTimetableController");
        /* Match #36 and bypass the opener's autosave name and orderFront:. */
        if (!nib || !BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", nib, controller)) return 0;
        panel = timetable_display_outlet(controller, "timetablePanel");
    }
    if (!panel || CHAR0(panel, "isVisible") ||
        (CHAR1(panel, "respondsToSelector:", SEL("frameAutosaveName")) && UINT0(SEND0(panel, "frameAutosaveName"), "length"))) return 0;
    controls[0] = course_field = timetable_display_outlet(controller, "courseNumberCell");
    controls[1] = input = timetable_display_outlet(controller, "waitTimeCell");
    controls[2] = menu = timetable_display_outlet(controller, "functionMenu");
    controls[3] = table = timetable_display_outlet(controller, "timetableTableView");
    controls[4] = job->button = timetable_display_outlet(controller, "guiGoButton");
    controls[5] = job->interval_switch = timetable_display_outlet(controller, job->tag < 2 ? "intervalChangeSwitch" : "intervalKeepDelaySwitch");
    for (i = 0; i < _countof(controls); ++i) {
        if (!controls[i] || !CHAR1(controls[i], "isKindOfClass:", g_lookup(classes[i])) ||
            SEND0(controls[i], "window") != panel) return 0;
    }
    if (SEND0(job->button, "target") != controller || SEND0(job->button, "action") != (Id)SEL("timetableFunctionGoPressed:") ||
        SEND0(table, "dataSource") != controller || SEND0(table, "delegate") != controller ||
        (count > 1u && !CHAR0(table, "allowsMultipleSelection"))) return 0;
    if (job->all_courses) {
        VOID1(controller, "showAllPressed:", NULL);
    } else {
        VOID1(course_field, "setStringValue:", course);
        /* Existing timetable only. showTimetableForCourseID: would open the panel. */
        VOID1(controller, "showPressed:", NULL);
        if (!marker_same_string(timetable_display_outlet(controller, "courseIDShown"), course)) return 0;
    }
    if (job->stops_only) {
        Id stops = timetable_display_outlet(controller, "showStopsOnlySwitch");
        if (!stops || !CHAR1(stops, "isKindOfClass:", g_lookup("NSButton")) || SEND0(stops, "window") != panel) return 0;
        job->stops_switch = stops;
        job->stops_state = INT0(job->stops_switch, "state");
        VOID_INT(job->stops_switch, "setState:", 1);
        VOID1(controller, "showStopsOnlyPressed:", job->stops_switch);
    }
    if (!timetable_function_view_matches(job) || INT0(table, "numberOfRows") != (int)visible) return 0;
    if (job->stops_only) {
        for (i = 0; i < count; ++i) {
            Id row = ((Id (__cdecl *)(Id, Sel, int))g_objc_send)(controller,
                SEL("timetableEntryFirstLastStopAtIndex:"), selected[i]);
            if (row != initial[i]->row) return 0;
        }
    }
    for (i = 0; i < count; ++i)
        ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(table, SEL("selectRow:byExtendingSelection:"), selected[i], i != 0u);
    picked = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    if (!picked || UINT0(picked, "count") != count) return 0;
    for (i = 0; i < count; ++i) if (INT0(AT(picked, i), "intValue") != selected[i]) return 0;
    menu_size = INT0(menu, "numberOfItems");
    if (menu_size <= 0 || menu_size > 16) return 0;
    for (index = 0; index < menu_size; ++index) {
        Id item = SEND_UINT(menu, "itemAtIndex:", (unsigned)index);
        if (!item) return 0;
        if (INT0(item, "tag") == job->tag) {
            if (function_index >= 0) return 0;
            function_index = index;
        }
    }
    if (function_index < 0) return 0;
    VOID_INT(menu, "selectItemAtIndex:", function_index);
    VOID1(controller, "timetableFunctionMenuChanged:", menu);
    if (job->tag == 3) {
        VOID1(input, "setStringValue:", job->value_text);
        if (!marker_same_string(SEND0(input, "stringValue"), job->value_text)) return 0;
    } else if (job->tag != 1) {
        VOID_INT(input, "setIntValue:", job->seconds);
        if (INT0(input, "intValue") != job->seconds) return 0;
    }
    job->interval = INT0(job->interval_switch, "state");
    return !g_alert_triggered && CHAR0(job->button, "isEnabled") && INT0(SEND0(menu, "selectedCell"), "tag") == job->tag &&
           (CHAR0(controller, timetable_function_interval_getter(job)) != 0) == (job->interval != 0);
}

static void timetable_function_invoke(void *raw)
{
    RbTimetableFunction *job = raw;
    job->interval_changed = 1;
    VOID_INT(job->interval_switch, "setState:", job->propagate);
    if ((CHAR0(job->editor.controller, timetable_function_interval_getter(job)) != 0) != job->propagate ||
        !marker_path_current(&job->editor)) return;
    job->invoked = 1;
    VOID1(job->editor.controller, "timetableFunctionGoPressed:", job->button);
}

static void timetable_function_restore_switch(void *raw)
{
    RbTimetableFunction *job = raw;
    if (job->interval_changed) VOID_INT(job->interval_switch, "setState:", job->interval);
    if (job->stops_switch) {
        VOID_INT(job->stops_switch, "setState:", job->stops_state);
        VOID1(job->editor.controller, "showStopsOnlyPressed:", job->stops_switch);
    }
}

static void timetable_function_plan_row(RbTimetableFunction *job, const RbMarkerRow *anchor)
{
    RbMarkerSession *editor = &job->editor;
    const RbTimetableFunctionFields *fields = &job->fields[anchor - editor->rows];
    int stop = job->tag == 0;
    int change_stop = job->tag < 2 && anchor->next_stop != stop;
    int change_wait = job->tag == 0 && fields->wait_seconds != (float)job->seconds;
    int change_delay = job->tag == 2 && fields->delay_after != (float)job->seconds;
    int change_dist = job->tag == 3 && !marker_same_string(fields->distribution_after, job->value_text);
    unsigned j;
    if (!change_stop && !change_wait && !change_delay && !change_dist) return;
    for (j = 0; j < editor->row_count; ++j) {
        RbMarkerRow *row = &editor->rows[j];
        RbTimetableFunctionFields *copy = &job->fields[j];
        if (row != anchor && (!job->propagate || row->index != anchor->index || !marker_is_peer(anchor, row))) continue;
        if (change_stop) row->next_stop = stop;
        if (change_wait) {
            row->wait = job->value_text;
            copy->wait_seconds = (float)job->seconds;
        }
        if (change_delay) copy->delay_after = (float)job->seconds;
        if (change_dist) copy->distribution_after = job->value_text;
    }
}

static int g_native_timetable_function_tainted;

static void handle_native_timetable_function(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *course_id = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    const RbJsonValue *stations = rb_json_get(ctx->params, "station_signs");
    const RbJsonValue *selection = rb_json_get(ctx->params, "selected_indexes");
    const RbJsonValue *order = rb_json_get(ctx->params, "unfiltered_view_order");
    const RbJsonValue *expected_applied = rb_json_get(ctx->params, "expected_applied_rows");
    const char *distribution = rb_json_as_string(rb_json_get(ctx->params, "distribution_name"));
    const char *function = rb_json_as_string(rb_json_get(ctx->params, "function"));
    const char *error = NULL, *detail = NULL;
    RbMarkerRequest request = {0};
    RbTimetableFunction job = {0};
    RbMarkerSession *editor = &job.editor;
    RbMarkerRow *source[RB_FUNCTION_MAX_VISITS] = {0}, *initial[RB_FUNCTION_MAX_VISITS] = {0};
    char applied_names[RB_FUNCTION_MAX_VISITS][RB_MAX_NAME_LEN + 18u];
    char selected_names[RB_FUNCTION_MAX_VISITS][RB_MAX_NAME_LEN + 18u], text[32];
    int picked[RB_FUNCTION_MAX_VISITS], apply, invoke_result = -1, restore_result = -1, whole_course;
    unsigned i, count, visits = 0, visible = 0, applied_count, changed = 0, fields;
    Id course = NULL;

    request.path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    request.source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    request.live_sha = rb_json_as_string(rb_json_get(ctx->params, "live_archive_sha256"));
    if (!ctx->params || !action || !request.path || !valid_sha256_text(request.source_sha) ||
        !valid_sha256_text(request.live_sha) || !selection || selection->type != RB_JSON_ARRAY || !selection->count ||
        selection->count > RB_FUNCTION_MAX_VISITS || !rb_json_as_bool(rb_json_get(ctx->params, "propagate_interval"), &job.propagate)) goto invalid;
    apply = strcmp(action, "inspect") != 0;
    if (apply && function) goto invalid;
    if (!function) function = apply ? action : "set_mean_delay";
    for (job.tag = 0; job.tag < (int)_countof(g_timetable_functions) && strcmp(g_timetable_functions[job.tag], function); ++job.tag) {}
    if (job.tag == (int)_countof(g_timetable_functions)) goto invalid;
    fields = 6u + (rb_json_get(ctx->params, "function") != NULL);
    if (job.tag == 0 || job.tag == 2) {
        ++fields;
        if (!rb_json_as_int(rb_json_get(ctx->params, "seconds"), &job.seconds) || job.seconds < 0 || job.seconds > 86400) goto invalid;
    } else if (job.tag == 3) {
        ++fields;
        if (!distribution || strlen(distribution) > RB_MAX_NAME_LEN) goto invalid;
    }
    job.all_courses = order != NULL;
    if (job.all_courses) {
        fields += 3u;
        if (course_id || stations || !expected_applied || expected_applied->type != RB_JSON_ARRAY ||
            expected_applied->count != selection->count || order->type != RB_JSON_ARRAY || order->count > RB_FUNCTION_MAX_ROWS ||
            !rb_json_as_bool(rb_json_get(ctx->params, "show_stops_only"), &job.stops_only) ||
            (job.stops_only && job.tag != 1)) goto invalid;
    } else {
        fields += 2u;
        if (!valid_observe_course_id(course_id) || !stations || stations->type != RB_JSON_ARRAY ||
            !stations->count || stations->count > RB_FUNCTION_MAX_VISITS || selection->count > stations->count) goto invalid;
        visits = (unsigned)stations->count;
        for (i = 0; i < visits; ++i) if (!valid_observe_course_id(rb_json_as_string(stations->items[i]))) goto invalid;
    }
    if (ctx->params->count != fields) goto invalid;
    count = (unsigned)selection->count;
    for (i = 0; i < count; ++i)
        if (!rb_json_as_int(selection->items[i], &picked[i]) || picked[i] < 0 ||
            picked[i] >= (int)(job.all_courses ? order->count : visits) ||
            (i && picked[i] <= picked[i - 1u])) goto invalid;
    whole_course = !job.all_courses && count < 2u;
    applied_count = whole_course ? visits : count;
    if (g_native_timetable_function_tainted) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TIMETABLE_FUNCTION_UNVERIFIED",
                         "Discard the owned editor after the unverified original Function action");
        return;
    }
    editor->request = &request;
    editor->source_lock = INVALID_HANDLE_VALUE;
    __try {
        error = "NATIVE_TIMETABLE_FUNCTION_BINDING";
        detail = "Bind a clean licensed editor to the exact original timetable file";
        if (!marker_bind(editor) || CHAR0(editor->controller, "isDirty") || editor->row_count > RB_FUNCTION_MAX_ROWS) __leave;
        error = "NATIVE_TIMETABLE_FUNCTION_STALE";
        detail = "The live timetable digest or course's reviewed station visits differ";
        if (strcmp(editor->before_sha, request.live_sha)) __leave;
        if (!job.all_courses) {
            course = make_nsstring_ansi(course_id);
            if (!course || INT1(editor->controller, "maxIndexForCourseID:", course) != (int)visits - 1) __leave;
        }
        editor->rows = calloc(editor->row_count, sizeof(*editor->rows));
        job.fields = calloc(editor->row_count, sizeof(*job.fields));
        if (!editor->rows || !job.fields || !marker_snapshot(editor)) __leave;
        if (job.tag == 0) {
            _snprintf_s(text, sizeof(text), _TRUNCATE, "%d", job.seconds);
            job.value_text = make_nsstring_ansi(text);
            if (!job.value_text) __leave;
        } else if (job.tag == 3) {
            error = "NATIVE_TIMETABLE_FUNCTION_SCOPE";
            detail = "A nonempty Distribution must exist exactly once in the bound Courses catalog";
            job.value_text = *distribution ? timetable_function_distribution(&job, distribution) : make_nsstring_ansi("");
            if (!job.value_text) __leave;
            error = "NATIVE_TIMETABLE_FUNCTION_STALE";
            detail = "The live timetable digest or course's reviewed station visits differ";
        }
        for (i = 0; i < editor->row_count; ++i) {
            RbMarkerRow *row = &editor->rows[i];
            RbTimetableFunctionFields *choice = &job.fields[i];
            choice->wait_before = row->wait;
            if (job.tag == 0) choice->wait_seconds = FLOAT0(row->row, "waitTime_s");
            if (job.tag == 2) choice->delay_before = choice->delay_after = FLOAT0(row->row, "meanDelay_s");
            if (job.tag == 3) choice->distribution_before = choice->distribution_after = SEND0(row->row, "distributionName");
            if (!isfinite(choice->delay_before) || !isfinite(choice->wait_seconds)) break;
            if (job.all_courses || !marker_same_string(row->course, course)) continue;
            if (row->index < 0 || row->index >= (int)visits || source[row->index] ||
                !itinerary_documents_name_matches(row->station, rb_json_as_string(stations->items[row->index]))) break;
            source[row->index] = row;
        }
        if (i != editor->row_count) __leave;
        if (job.all_courses) {
            detail = "The original all-courses order or selected displayed indexes differ from review";
            job.order = calloc(editor->row_count, sizeof(*job.order));
            if (!job.order || !timetable_function_order(&job, order)) __leave;
            for (i = 0; i < editor->row_count; ++i)
                if (timetable_function_visible(&job, job.order[i])) ++visible;
        } else {
            for (i = 0; i < visits && source[i]; ++i) {}
            if (i != visits) __leave;
            visible = visits;
        }
        for (i = 0; i < count; ++i) {
            initial[i] = job.all_courses ? timetable_function_filtered(&job, picked[i]) : source[picked[i]];
            if (!initial[i] || !timetable_function_key(initial[i]->course, initial[i]->index, selected_names[i])) break;
        }
        if (i != count) __leave;
        detail = "A selected index maps to a different effective timetable row during native iteration";
        for (i = 0; i < applied_count; ++i) {
            RbMarkerRow *anchor = job.all_courses ? timetable_function_filtered(&job, picked[i]) :
                                  source[whole_course ? i : (unsigned)picked[i]];
            const char *reviewed = job.all_courses ? rb_json_as_string(expected_applied->items[i]) : NULL;
            if (!anchor || !timetable_function_key(anchor->course, anchor->index, applied_names[i]) ||
                (job.all_courses && (!reviewed || strcmp(reviewed, applied_names[i])))) break;
            timetable_function_plan_row(&job, anchor);
        }
        if (i != applied_count) __leave;
        for (i = 0; i < editor->row_count; ++i) {
            RbMarkerRow *row = &editor->rows[i];
            const RbTimetableFunctionFields *choice = &job.fields[i];
            if (row->next_stop != row->stop || !marker_same_string(row->wait, choice->wait_before) ||
                choice->delay_after != choice->delay_before ||
                !marker_same_string(choice->distribution_before, choice->distribution_after)) ++changed;
        }
        strcpy_s(editor->after_sha, sizeof(editor->after_sha), editor->before_sha);
        if (apply) {
            error = "NATIVE_TIMETABLE_FUNCTION_PANEL";
            detail = "The hidden original Function menu, Go button or exact timetable selection did not bind";
            if (!timetable_function_controls(&job, course, picked, initial, count, visible) ||
                !marker_path_current(editor) || CHAR0(editor->controller, "isDirty") ||
                !marker_archive_digest(editor, editor->after_sha) || strcmp(editor->after_sha, editor->before_sha)) {
                if (job.stops_switch) rb_exception_invoke(timetable_function_restore_switch, &job, NULL);
                __leave;
            }
            error = "NATIVE_TIMETABLE_FUNCTION_UNVERIFIED";
            detail = "Original Go readback differed from review. Discard the owned editor without saving";
            g_native_timetable_function_tainted = 1;
            if (changed) ++g_policy.world_epoch;
            __try {
                invoke_result = rb_exception_invoke(timetable_function_invoke, &job, NULL);
            } __finally {
                restore_result = rb_exception_invoke(timetable_function_restore_switch, &job, NULL);
            }
            if (invoke_result != 1 || restore_result != 1 || !job.invoked || g_alert_triggered ||
                INT0(job.interval_switch, "state") != job.interval || !marker_path_current(editor) ||
                (job.stops_switch && INT0(job.stops_switch, "state") != job.stops_state) ||
                (CHAR0(editor->controller, "isDirty") != 0) != (changed != 0) || !marker_verify_plan(editor) ||
                !marker_archive_digest(editor, editor->after_sha) ||
                (strcmp(editor->after_sha, editor->before_sha) != 0) != (changed != 0)) __leave;
            for (i = 0; i < editor->row_count; ++i) {
                Id row = editor->rows[i].row;
                if ((job.tag == 2 && FLOAT0(row, "meanDelay_s") != job.fields[i].delay_after) ||
                    (job.tag == 3 && !marker_same_string(SEND0(row, "distributionName"), job.fields[i].distribution_after))) break;
            }
            if (i != editor->row_count) __leave;
            g_native_timetable_function_tainted = 0;
        }
        error = NULL;
    } __finally {
        if (editor->source_lock != INVALID_HANDLE_VALUE) CloseHandle(editor->source_lock);
        free(editor->rows);
        free(job.fields);
        free(job.order);
    }
    if (error) {
        write_error_json(&ctx->response, ctx->id_val, error, detail);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "native_dispatch", 1);
    if (apply) rb_jbuf_str(&ctx->response, "timetableFunctionGoPressed:"); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "function_tag", 1); rb_jbuf_int(&ctx->response, job.tag);
    rb_jbuf_key(&ctx->response, "selected_count", 1); rb_jbuf_uint(&ctx->response, count);
    rb_jbuf_key(&ctx->response, "whole_course", 1); rb_jbuf_bool(&ctx->response, whole_course);
    rb_jbuf_key(&ctx->response, "selected_rows_in_order", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, selected_names[i]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "applied_rows_in_order", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < applied_count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, applied_names[i]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "expected_changed_rows", 1); rb_jbuf_uint(&ctx->response, changed);
    rb_jbuf_key(&ctx->response, "interval_switch_restored", 1); rb_jbuf_bool(&ctx->response, apply);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, editor->source_sha);
    rb_jbuf_key(&ctx->response, "previous_live_archive_sha256", 1); rb_jbuf_str(&ctx->response, editor->before_sha);
    rb_jbuf_key(&ctx->response, "live_archive_sha256", 1); rb_jbuf_str(&ctx->response, editor->after_sha);
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Supply the exact timetable digests, reviewed view and selected indexes for a supported original Function");
}
