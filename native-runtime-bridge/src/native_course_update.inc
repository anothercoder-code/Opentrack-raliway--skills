/* Reviewed stock Courses > Update Course, with one bounded confirmation. */
#define RB_COURSE_UPDATE_MAX_SELECTION 32u

typedef struct {
    Id course, course_id;
    const RbJsonValue *before, *after;
    int table_row;
} RbCourseUpdateSelection;

typedef struct {
    unsigned selected, prompt_count;
    int confirm, prompt_matched;
} RbCourseUpdatePrompt;

static RbCourseUpdatePrompt *g_course_update_prompt;

/* Called from the existing RPC alert guard, whose tail jump preserves the
 * return address of the exact stock NSRunAlertPanel call. */
static int native_course_update_alert(const void *caller, Id title, Id message,
                                      Id default_button, Id alternate_button, Id other_button, int *answer)
{
    RbCourseUpdatePrompt *prompt = g_course_update_prompt;
    char expected[96], label[96], text[96], yes[24], no[24];
    const BYTE *base;
    if (!prompt) return 0;
    base = (const BYTE *)GetModuleHandleW(NULL);
    if (!base || caller != base + 0x2ae06u) return 0;
    if (++prompt->prompt_count != 1u || other_button) return 0;
    read_nsstring_utf8(title, label, sizeof(label));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, yes, sizeof(yes));
    read_nsstring_utf8(alternate_button, no, sizeof(no));
    /* Stock concatenates "Update entries for ", " %i ", "courses" and "?". */
    _snprintf_s(expected, sizeof(expected), _TRUNCATE, "Update entries for  %u courses?", prompt->selected);
    if (strcmp(label, "Timetable") || strcmp(text, expected) || strcmp(yes, "Yes") || strcmp(no, "No"))
        return 0;
    prompt->prompt_matched = 1;
    *answer = prompt->confirm ? 1 : 0;
    return 1;
}

static int course_update_sign_list(const RbJsonValue *signs)
{
    size_t i;
    if (!signs || signs->type != RB_JSON_ARRAY || !signs->count || signs->count > RB_COURSE_CORRIDOR_SIGNS)
        return 0;
    for (i = 0; i < signs->count; ++i) {
        const char *sign = rb_json_as_string(signs->items[i]);
        if (!sign || !*sign || strlen(sign) > RB_MAX_NAME_LEN) return 0;
    }
    return 1;
}

static int course_update_live_signs(Id timetable, Id dest, const RbJsonValue *expected,
                                    const char *course_id, char *error, size_t error_size)
{
    Id signs = SEND1(timetable, "arrayOfRelevantStationSignsForDest:", dest);
    unsigned count = UINT0(signs, "count");
    size_t i;
    int matches = 0;
    __try {
        if (!signs || count != expected->count) {
            _snprintf_s(error, error_size, _TRUNCATE, "%s original itinerary station count %u differs from reviewed %u",
                        course_id, count, (unsigned)expected->count);
            __leave;
        }
        for (i = 0; i < expected->count; ++i) {
            const char *sign = rb_json_as_string(expected->items[i]);
            if (i && !strcmp(sign, rb_json_as_string(expected->items[i - 1u]))) {
                _snprintf_s(error, error_size, _TRUNCATE, "%s reviewed itinerary has adjacent repeat '%s' at %u",
                            course_id, sign, (unsigned)i);
                __leave;
            }
            if (!itinerary_documents_name_matches(AT(signs, (unsigned)i), sign)) {
                char actual[RB_MAX_NAME_LEN + 1u];
                read_nsstring_utf8(AT(signs, (unsigned)i), actual, sizeof(actual));
                _snprintf_s(error, error_size, _TRUNCATE, "%s original itinerary station %u is '%s' and review expects '%s'",
                            course_id, (unsigned)i, actual, sign);
                __leave;
            }
        }
        matches = 1;
    } __finally {
        VOID0(signs, "release");
    }
    return matches;
}

static int course_update_rows(Id timetable, Id dictionary, Id course, const RbJsonValue *expected,
                              char *error, size_t error_size)
{
    Class item_class = g_lookup("OTTimetable");
    const char *course_id = CSTR0(course);
    size_t i;
    char key[RB_MAX_NAME_LEN + 18u];
    int last = ((int (__cdecl *)(Id, Sel, Id))g_objc_send)(timetable, SEL("maxIndexForCourseID:"), course);
    if (!course_id || last != (int)expected->count - 1) {
        _snprintf_s(error, error_size, _TRUNCATE, "%s original timetable last index %d differs from reviewed %u",
                    course_id ? course_id : "Course", last, (unsigned)expected->count - 1u);
        return 0;
    }
    for (i = 0; i < expected->count; ++i) {
        Id row;
        if (_snprintf_s(key, sizeof(key), _TRUNCATE, "%s#%u", course_id, (unsigned)i) < 0) {
            _snprintf_s(error, error_size, _TRUNCATE, "Original timetable row key exceeds the reviewed length bound");
            return 0;
        }
        row = SEND1(dictionary, "objectForKey:", make_nsstring_ansi(key));
        if (!observe_exact_class(row, item_class)) {
            _snprintf_s(error, error_size, _TRUNCATE, "%s original timetable key has no exact OTTimetable object", key);
            return 0;
        }
        if (INT0(row, "index") != (int)i || !CHAR1(SEND0(row, "courseID"), "isEqualToString:", course) ||
            !itinerary_documents_name_matches(SEND0(row, "stationSign"), rb_json_as_string(expected->items[i]))) {
            _snprintf_s(error, error_size, _TRUNCATE, "%s original timetable visit differs from the reviewed identity", key);
            return 0;
        }
    }
    return 1;
}

static int course_update_selection(Id controller, Id list, Id table, const RbCourseUpdateSelection *items, unsigned count)
{
    Id selected = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    unsigned i, mask = 0;
    if (!selected || UINT0(selected, "count") != count || SEND0(controller, "courseList") != list) return 0;
    for (i = 0; i < count; ++i) {
        int row = INT0(AT(selected, i), "intValue");
        unsigned j;
        for (j = 0; j < count; ++j)
            if (items[j].table_row == row) break;
        if (j == count || (mask & (1u << j)) || AT(list, (unsigned)row) != items[j].course) return 0;
        mask |= 1u << j;
    }
    return 1;
}

static void handle_native_course_update(RbExecCtx *ctx)
{
    const RbJsonValue *courses = rb_json_get(ctx->params, "courses");
    const char *error = "Bind every clean original worksheet and the exact four source catalogs";
    RbCourseUpdateSelection items[RB_COURSE_UPDATE_MAX_SELECTION] = {0};
    RbCourseUpdatePrompt prompt = {0};
    RbExportDbRun encoder = {0};
    RbCourseCorridorJob *job = NULL;
    Id controller, list, panel, table, dictionary, live_destinations;
    unsigned i, after_count;
    char timetable_before[65], timetable_sha[65], destination_sha[65], diagnostic[240];
    int completed = 0;

    if (!ctx->params || ctx->params->count != 4u || !courses || courses->type != RB_JSON_ARRAY ||
        !courses->count || courses->count > RB_COURSE_UPDATE_MAX_SELECTION ||
        !rb_json_get(ctx->params, "documents") || !rb_json_get(ctx->params, "catalogs") ||
        !rb_json_as_bool(rb_json_get(ctx->params, "confirm"), &prompt.confirm)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Provide reviewed courses, worksheets, catalogs and an explicit confirmation decision");
        return;
    }
    prompt.selected = (unsigned)courses->count;
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_UPDATE_UNAVAILABLE", "Could not allocate the original action scope");
        return;
    }
    __try {
        job->app = get_controller();
        job->preferences = SEND0(job->app, "preferencesController");
        job->inspector = SEND0(job->app, "getDestInspector");
        job->timetable = SEND0(job->app, "timetableController");
        job->document_controller = SEND0(job->app, "oTTTimeTableController");
        controller = SEND0(job->app, "courseController");
        if (!course_corridor_controller_current(job, 1) ||
            !observe_exact_class(controller, g_lookup("OTCourseController")) ||
            !course_corridor_bind_documents(job, rb_json_get(ctx->params, "documents")) ||
            !course_corridor_catalogs(job, rb_json_get(ctx->params, "catalogs")) ||
            CHAR0(controller, "isDirty") || CHAR0(job->timetable, "isDirty")) __leave;
        list = job->catalogs[0].root;
        dictionary = job->catalogs[1].root;
        after_count = UINT0(dictionary, "count");
        /* First stage of stock updateWhenInvisible: (0x487c04). Populate only
         * the OTDest references read by Update Course. The later Inspector
         * stage may append or reorder serialized OTDestInfo metadata. */
        live_destinations = SEND0(job->inspector, "destList");
        error = "The original Destination Inspector has no live itinerary list";
        if (!observe_exact_class(live_destinations, g_lookup("OTDestList"))) __leave;
        VOID1(g_lookup("OTDocument"), "fillAllDestInList:", live_destinations);
        VOID0(live_destinations, "sort");
        error = "The original live itinerary refresh did not preserve the reviewed worksheet bindings";
        if (g_alert_triggered || SEND0(job->inspector, "destList") != live_destinations ||
            !course_corridor_documents_current(job)) __leave;
        encoder.archiver = g_lookup("NSArchiver");
        error = "The original live itinerary refresh changed the serialized destination catalog";
        if (course_corridor_catalog_root(job, 3u) != job->catalogs[3].root ||
            !export_db_live_digest(&encoder, job->catalogs[3].root, destination_sha) ||
            strcmp(destination_sha, job->catalogs[3].live_sha)) __leave;
        error = "A reviewed source catalog changed during the live itinerary refresh";
        if (!course_corridor_catalogs(job, NULL)) __leave;
        error = "The original Courses table is unavailable";
        /* This stock helper loads its real table without opening the panel or
         * assigning the user-facing frame autosave name used by courses:. */
        VOID0(controller, "loadCoursesPanelIfNeeded");
        panel = course_corridor_course_outlet(controller, "coursePanel");
        table = course_corridor_course_outlet(controller, "courseTableView");
        if (!panel || !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != panel ||
            (prompt.selected > 1u && !CHAR0(table, "allowsMultipleSelection"))) __leave;
        for (i = 0; i < prompt.selected; ++i) {
            const RbJsonValue *entry = courses->items[i];
            const char *id = rb_json_as_string(rb_json_get(entry, "course_id"));
            const char *primary = rb_json_as_string(rb_json_get(entry, "primary_itinerary"));
            Id name, info, dest;
            unsigned j, paths;
            items[i].before = rb_json_get(entry, "stations_before");
            items[i].after = rb_json_get(entry, "stations_after");
            error = "Each reviewed course must supply its ID, primary itinerary and both station sequences";
            if (!entry || entry->type != RB_JSON_OBJECT || entry->count != 4u || !id || !valid_observe_course_id(id) ||
                !primary || !*primary || strlen(primary) > RB_MAX_NAME_LEN ||
                !course_update_sign_list(items[i].before) || !course_update_sign_list(items[i].after)) __leave;
            items[i].course_id = make_nsstring_ansi(id);
            items[i].course = SEND1(list, "getItemWithCourseID:", items[i].course_id);
            error = "The reviewed course ID did not resolve in the original course catalog";
            if (!observe_exact_class(items[i].course, g_lookup("OTCourse"))) __leave;
            name = SEND0(items[i].course, "firstDestName");
            error = "The original course's first itinerary does not match the reviewed name";
            if (!itinerary_documents_name_matches(name, primary)) __leave;
            info = course_corridor_named_itinerary(job->inspector, name);
            paths = UINT0(SEND0(info, "pathInfoExtArray"), "count");
            dest = SEND1(live_destinations, "getDestWithName:", name);
            error = "The original first itinerary does not have a unique catalog entry and resolved live object";
            if (!info || !paths || paths > RB_ITINERARY_DOC_MAX_PATHS ||
                !observe_exact_class(dest, g_lookup("OTDest"))) __leave;
            error = "The original first itinerary still has unresolved live paths or routes";
            if (!itinerary_documents_all_paths_resolved(dest, paths)) __leave;
            items[i].table_row = course_corridor_course_row(list, items[i].course, id);
            if (items[i].table_row < 0 || items[i].table_row >= INT0(table, "numberOfRows")) {
                _snprintf_s(diagnostic, sizeof(diagnostic), _TRUNCATE, "%s original row %d is outside the Courses table of %d rows",
                            id, items[i].table_row, INT0(table, "numberOfRows"));
                error = diagnostic;
                __leave;
            }
            error = diagnostic;
            if (!course_update_live_signs(job->timetable, dest, items[i].after, id, diagnostic, sizeof(diagnostic)) ||
                !course_update_rows(job->timetable, dictionary, items[i].course_id, items[i].before,
                                    diagnostic, sizeof(diagnostic))) __leave;
            error = "The reviewed course selection contains a duplicate course";
            for (j = 0; j < i; ++j)
                if (items[i].course == items[j].course) __leave;
            if (prompt.confirm) after_count = after_count - (unsigned)items[i].before->count + (unsigned)items[i].after->count;
        }
        for (i = 0; i < prompt.selected; ++i) {
            ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
                table, SEL("selectRow:byExtendingSelection:"), items[i].table_row, i != 0u);
        }
        error = "The original selection or input catalogs changed before Update Course";
        if (g_alert_triggered || !course_update_selection(controller, list, table, items, prompt.selected) ||
            !course_corridor_controller_current(job, 1) || !course_corridor_documents_current(job) ||
            !course_corridor_catalogs(job, NULL) || g_course_update_prompt) __leave;
        strcpy_s(timetable_before, sizeof(timetable_before), job->catalogs[1].live_sha);
        g_course_update_prompt = &prompt;
        VOID1(controller, "updateCoursePressed:", NULL);
        g_course_update_prompt = NULL;
        error = "The original Update Course prompt or rebuilt timetable did not match the reviewed scope";
        if (g_alert_triggered || !prompt.prompt_matched || prompt.prompt_count != 1u ||
            course_corridor_catalog_root(job, 1u) != dictionary || UINT0(dictionary, "count") != after_count ||
            !export_db_live_digest(&encoder, dictionary, timetable_sha) ||
            (strcmp(timetable_sha, timetable_before) != 0) != prompt.confirm ||
            (CHAR0(job->timetable, "isDirty") != 0) != prompt.confirm || CHAR0(controller, "isDirty") ||
            !course_corridor_documents_current(job) || !course_corridor_controller_current(job, 1)) __leave;
        strcpy_s(job->catalogs[1].live_sha, sizeof(job->catalogs[1].live_sha), timetable_sha);
        if (!course_corridor_catalogs(job, NULL)) __leave;
        for (i = 0; i < prompt.selected; ++i) {
            if (!course_update_rows(job->timetable, dictionary, items[i].course_id,
                                    prompt.confirm ? items[i].after : items[i].before,
                                    diagnostic, sizeof(diagnostic))) {
                error = diagnostic;
                __leave;
            }
        }

        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "courses_selected", 0); rb_jbuf_uint(&ctx->response, prompt.selected);
        rb_jbuf_key(&ctx->response, "original_action", 1); rb_jbuf_str(&ctx->response, "updateCoursePressed:");
        rb_jbuf_key(&ctx->response, "original_confirmation_verified", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "confirmation_rendered", 1); rb_jbuf_bool(&ctx->response, 0);
        rb_jbuf_key(&ctx->response, "confirmed", 1); rb_jbuf_bool(&ctx->response, prompt.confirm);
        rb_jbuf_key(&ctx->response, "timetable_before_sha256", 1); rb_jbuf_str(&ctx->response, timetable_before);
        rb_jbuf_key(&ctx->response, "timetable_after_sha256", 1); rb_jbuf_str(&ctx->response, timetable_sha);
        end_ok_json(&ctx->response);
        completed = 1;
    } __finally {
        if (g_course_update_prompt == &prompt) g_course_update_prompt = NULL;
        course_corridor_unlock(job);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (!completed) write_error_json(&ctx->response, ctx->id_val, "COURSE_UPDATE_UNVERIFIED", error);
}
