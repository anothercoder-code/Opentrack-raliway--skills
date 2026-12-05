/* Original corridor marker dispatch on the exact timetable of an idle editor. */
#define RB_MARKER_MAX_EXACT_SECOND 16777215

typedef enum { RB_MARKER_ARRIVAL, RB_MARKER_DEPARTURE, RB_MARKER_WHOLE } RbMarkerKind;
typedef enum { RB_MARKER_SINGLE, RB_MARKER_UPSTREAM, RB_MARKER_DOWNSTREAM } RbMarkerScope;

typedef struct {
    const char *path, *source_sha, *live_sha, *course, *station, *selector;
    RbMarkerKind marker;
    RbMarkerScope scope;
    int apply, toggle, propagate, index, stop;
    float clock, delta;
} RbMarkerRequest;

typedef struct {
    Id row, course, station, reference, wait;
    int index, stop, next_stop;
    float clock[2], next_clock[2], offset;
} RbMarkerRow;

typedef struct {
    Id app, prefs, controller, dict, interval_switch, course;
    HANDLE source_lock;
    WCHAR path[RB_MAX_PATH_LEN];
    char source_sha[65], before_sha[65], after_sha[65];
    RbMarkerRow *rows;
    RbMarkerRow **course_rows;
    unsigned row_count, changed_rows;
    int interval, invoked, restored;
    const RbMarkerRequest *request;
} RbMarkerSession;

/* A native exception or a readback mismatch requires discarding the owned
 * process. An inverse shift cannot restore a partial native mutation. */
static int g_native_timetable_marker_tainted;

static int marker_parse(const RbJsonValue *params, RbMarkerRequest *request)
{
    static const char *const shift[3][2] = {
        {"add:toArrivalTimeOfCourseID:atStationWithIndex:", "add:toDepartureTimeOfCourseID:atStationWithIndex:"},
        {"add:toArrivalTimeOfCourseID:untilStationWithIndex:", "add:toDepartureTimeOfCourseID:untilStationWithIndex:"},
        {"add:toArrivalTimeOfCourseID:afterStationWithIndex:", "add:toDepartureTimeOfCourseID:afterStationWithIndex:"}
    };
    const char *action = rb_json_as_string(rb_json_get(params, "action"));
    const char *marker, *scope, *operation;
    const RbJsonValue *expected;
    unsigned fields = 9u;
    int value;
    if (!params || !action || params->type != RB_JSON_OBJECT) return 0;
    request->path = rb_json_as_string(rb_json_get(params, "source_path"));
    request->source_sha = rb_json_as_string(rb_json_get(params, "source_sha256"));
    if (!request->path || !valid_sha256_text(request->source_sha)) return 0;
    if (!strcmp(action, "inspect")) return params->count == 3u;
    if (strcmp(action, "apply")) return 0;
    request->apply = 1;
    request->live_sha = rb_json_as_string(rb_json_get(params, "live_archive_sha256"));
    request->course = rb_json_as_string(rb_json_get(params, "course_id"));
    marker = rb_json_as_string(rb_json_get(params, "marker"));
    scope = rb_json_as_string(rb_json_get(params, "scope"));
    operation = rb_json_as_string(rb_json_get(params, "operation"));
    if (!valid_sha256_text(request->live_sha) || !valid_observe_course_id(request->course) ||
        !marker || !scope || !operation ||
        !rb_json_as_bool(rb_json_get(params, "propagate_interval"), &request->propagate)) return 0;
    if (!strcmp(marker, "arrival")) request->marker = RB_MARKER_ARRIVAL;
    else if (!strcmp(marker, "departure")) request->marker = RB_MARKER_DEPARTURE;
    else if (!strcmp(marker, "whole_course")) request->marker = RB_MARKER_WHOLE;
    else return 0;
    if (!strcmp(scope, "single")) request->scope = RB_MARKER_SINGLE;
    else if (!strcmp(scope, "upstream")) request->scope = RB_MARKER_UPSTREAM;
    else if (!strcmp(scope, "downstream")) request->scope = RB_MARKER_DOWNSTREAM;
    else return 0;
    if (!strcmp(operation, "toggle_stop")) request->toggle = 1;
    else if (strcmp(operation, "shift")) return 0;
    if (request->marker == RB_MARKER_WHOLE && (request->toggle || request->scope != RB_MARKER_SINGLE)) return 0;
    if (request->marker != RB_MARKER_WHOLE) {
        fields += 3u;
        request->station = rb_json_as_string(rb_json_get(params, "station_sign"));
        expected = rb_json_get(params, "expected_marker_time_s");
        if (!valid_observe_course_id(request->station) ||
            !rb_json_as_int(rb_json_get(params, "index"), &request->index) || request->index < 0 || !expected) return 0;
        if (expected->type == RB_JSON_NULL && request->toggle) request->clock = -1.0f;
        else if (!rb_json_as_int(expected, &value) || value < 0 || value > RB_MARKER_MAX_EXACT_SECOND) return 0;
        else request->clock = (float)value;
    }
    if (request->toggle) {
        if (request->scope != RB_MARKER_SINGLE ||
            !rb_json_as_bool(rb_json_get(params, "expected_stop_at_station"), &request->stop)) return 0;
        request->selector = "changeStopOfCourseID:atStationWithIndex:";
    } else {
        if (!rb_json_as_int(rb_json_get(params, "delta_s"), &value) ||
            value < -RB_MARKER_MAX_EXACT_SECOND || value > RB_MARKER_MAX_EXACT_SECOND) return 0;
        request->delta = (float)value;
        request->selector = request->marker == RB_MARKER_WHOLE ? "addToAllTimetableEntries:ofCourseID:" :
                            shift[request->scope][request->marker];
    }
    return params->count == fields + 1u;
}

static int marker_same_string(Id left, Id right)
{
    return left == right || (left && right && CHAR1(left, "isEqualToString:", right));
}

static int marker_path_current(const RbMarkerSession *session)
{
    WCHAR current[RB_MAX_PATH_LEN];
    char sha[65];
    return treno_course_idle(session->app) && SEND0(session->app, "preferencesController") == session->prefs &&
           SEND0(session->app, "timetableController") == session->controller &&
           export_db_root(session->controller, &g_export_db_spec[3]) == session->dict &&
           document_set_wide_path(SEND0(session->prefs, "timetableFileName"), current) &&
           !_wcsicmp(current, session->path) && live_regular_digest(session->path, sha) &&
           !strcmp(sha, session->source_sha);
}

static int marker_archive_digest(const RbMarkerSession *session, char sha[65])
{
    RbExportDbRun encoder = {0};
    encoder.archiver = g_lookup("NSArchiver");
    return export_db_live_digest(&encoder, session->dict, sha);
}

static int marker_bind(RbMarkerSession *session)
{
    const RbMarkerRequest *request = session->request;
    session->app = get_controller();
    session->prefs = SEND0(session->app, "preferencesController");
    session->controller = export_db_controller(session->app, &g_export_db_spec[3]);
    session->dict = export_db_root(session->controller, &g_export_db_spec[3]);
    if (!session->app || !session->controller || !session->dict ||
        !observe_exact_class(session->prefs, g_lookup("OTPreferencesController")) ||
        !CHAR0(session->app, "isLicensed") || !CHAR0(session->app, "versionAllowsSaving") ||
        !treno_course_idle(session->app)) return 0;
    if (!pref_session_path(request->path, session->path, NULL) ||
        !worksheet_file_suffix(session->path, L".timetable") ||
        !pref_session_file(session->path, &session->source_lock, session->source_sha) ||
        strcmp(request->source_sha, session->source_sha) || !marker_path_current(session) ||
        !marker_archive_digest(session, session->before_sha)) return 0;
    session->row_count = UINT0(session->dict, "count");
    return session->row_count && session->row_count <= RB_TIMETABLE_LIMIT;
}

static int marker_switch_bind(RbMarkerSession *session)
{
    /* The original getter loads the panel and resolves its switch outlet. */
    int enabled = CHAR0(session->controller, "changeIntervalReferences") != 0;
    session->interval_switch = timetable_display_outlet(session->controller, "intervalChangeSwitch");
    if (!session->interval_switch || !CHAR1(session->interval_switch, "isKindOfClass:", g_lookup("NSButton"))) return 0;
    session->interval = INT0(session->interval_switch, "state");
    return !g_alert_triggered && (session->interval != 0) == enabled;
}

static int marker_clock_domain(float clock)
{
    return isfinite(clock) && clock >= 0.0f && clock <= (float)RB_MARKER_MAX_EXACT_SECOND && clock == floorf(clock);
}

static int marker_snapshot(RbMarkerSession *session)
{
    Id row_enum = SEND0(session->dict, "objectEnumerator");
    Class row_class = g_lookup("OTTimetable");
    unsigned i;
    if (!row_enum || !row_class) return 0;
    for (i = 0; i < session->row_count; ++i) {
        RbMarkerRow *entry = &session->rows[i];
        Id row = SEND0(row_enum, "nextObject");
        if (!observe_exact_class(row, row_class)) return 0;
        entry->row = row;
        entry->course = SEND0(row, "courseID");
        entry->station = SEND0(row, "stationSign");
        entry->reference = SEND0(row, "intervalReferenceCourseID");
        entry->wait = SEND0(row, "wait");
        entry->index = INT0(row, "index");
        entry->offset = FLOAT0(row, "timeToIntervalReference_s");
        entry->next_stop = entry->stop = CHAR0(row, "stopAtStation") != 0;
        entry->next_clock[0] = entry->clock[0] = FLOAT0(row, "arrTime_s");
        entry->next_clock[1] = entry->clock[1] = FLOAT0(row, "depTime_s");
        if (!entry->course || !entry->station || entry->index < 0 || !isfinite(entry->offset) ||
            !isfinite(entry->clock[0]) || !isfinite(entry->clock[1])) return 0;
    }
    return !SEND0(row_enum, "nextObject");
}

static int marker_reference_is_unbound(Id reference)
{
    /* OTTimetable.hasIntervalReference considers these three literal values
     * unbound. Native NSString messages to nil do not match any of them. */
    const char *text = reference ? CSTR0(reference) : NULL;
    return text && UINT0(reference, "length") == strlen(text) &&
           (!text[0] || !strcmp(text, "0") || !strcmp(text, "-1"));
}

static int marker_is_peer(const RbMarkerRow *source, const RbMarkerRow *candidate)
{
    if (!marker_same_string(source->station, candidate->station)) return 0;
    if (marker_same_string(source->course, candidate->reference)) return 1;
    if (!source->reference) return 0;
    if (marker_reference_is_unbound(candidate->reference))
        return marker_same_string(source->reference, candidate->course);
    return marker_same_string(source->reference, candidate->reference);
}

static int marker_effects(const RbMarkerRequest *request, const RbMarkerRow *source, RbMarkerRow *row)
{
    unsigned side;
    int range = (request->scope == RB_MARKER_UPSTREAM && source->index < request->index) ||
                (request->scope == RB_MARKER_DOWNSTREAM && source->index > request->index);
    if (request->toggle) {
        if (source->index == request->index) row->next_stop = !source->stop;
        return 1;
    }
    for (side = 0; side < 2; ++side) {
        int chosen = request->marker == (RbMarkerKind)side;
        int selected = request->marker == RB_MARKER_WHOLE || range || (chosen && source->index == request->index);
        float target;
        if (!selected) continue;
        /* Missing chosen directional clocks can modify dwell, and missing
         * peer clocks have native sentinel-specific rules. Preserve the stock
         * branch that skips undefined whole-course/opposite-side clocks. */
        if (source->clock[side] == -1.0f && !chosen) continue;
        if (!marker_clock_domain(source->clock[side]) || !marker_clock_domain(row->clock[side])) return 0;
        target = row->clock[side] + request->delta;
        if (!marker_clock_domain(target)) return 0;
        row->next_clock[side] = target;
    }
    return 1;
}

/* Return -1 for a stale/invalid anchor, zero for an unsupported action scope. */
static int marker_prepare_plan(RbMarkerSession *session)
{
    const RbMarkerRequest *request = session->request;
    RbMarkerRow *anchor;
    unsigned i;
    int max_index;
    session->course = make_nsstring_ansi(request->course);
    max_index = session->course ? INT1(session->controller, "maxIndexForCourseID:", session->course) : -1;
    if (max_index < 0 || (unsigned)max_index >= session->row_count || request->index > max_index) return -1;
    for (i = 0; i < session->row_count; ++i) {
        RbMarkerRow *row = &session->rows[i];
        if (!marker_same_string(row->course, session->course)) continue;
        if (row->index > max_index || INT0(row->row, "maxIndex") != max_index || session->course_rows[row->index] ||
            timetable_display_row(session->controller, session->course, row->index) != row->row ||
            marker_same_string(row->course, row->reference)) return -1;
        session->course_rows[row->index] = row;
    }
    for (i = 0; i <= (unsigned)max_index; ++i) if (!session->course_rows[i]) return -1;
    anchor = session->course_rows[request->index];
    if (request->marker != RB_MARKER_WHOLE &&
        (!marker_same_string(anchor->station, make_nsstring_ansi(request->station)) ||
         anchor->clock[request->marker] != request->clock ||
         (request->toggle && anchor->stop != request->stop))) return -1;

    for (i = 0; i < session->row_count; ++i) {
        RbMarkerRow *row = &session->rows[i];
        const RbMarkerRow *source = row->index <= max_index ? session->course_rows[row->index] : NULL;
        if (!source || (source != row && (!request->propagate || !marker_is_peer(source, row)))) continue;
        if (!marker_effects(request, source, row)) return 0;
        if (row->clock[0] != row->next_clock[0] || row->clock[1] != row->next_clock[1] || row->stop != row->next_stop)
            ++session->changed_rows;
    }
    return 1;
}

static int marker_verify_plan(const RbMarkerSession *session)
{
    Id row_enum = SEND0(session->dict, "objectEnumerator");
    unsigned i;
    if (!row_enum || UINT0(session->dict, "count") != session->row_count) return 0;
    for (i = 0; i < session->row_count; ++i) {
        const RbMarkerRow *entry = &session->rows[i];
        Id row = SEND0(row_enum, "nextObject");
        if (row != entry->row || INT0(row, "index") != entry->index ||
            !marker_same_string(SEND0(row, "courseID"), entry->course) ||
            !marker_same_string(SEND0(row, "stationSign"), entry->station) ||
            !marker_same_string(SEND0(row, "intervalReferenceCourseID"), entry->reference) ||
            !marker_same_string(SEND0(row, "wait"), entry->wait) ||
            FLOAT0(row, "timeToIntervalReference_s") != entry->offset ||
            FLOAT0(row, "arrTime_s") != entry->next_clock[0] || FLOAT0(row, "depTime_s") != entry->next_clock[1] ||
            (CHAR0(row, "stopAtStation") != 0) != entry->next_stop) return 0;
    }
    return !SEND0(row_enum, "nextObject");
}

static void marker_invoke_stock(void *raw)
{
    RbMarkerSession *session = (RbMarkerSession *)raw;
    const RbMarkerRequest *request = session->request;
    Sel selector = SEL(request->selector);
    if ((session->interval != 0) != request->propagate) VOID_INT(session->interval_switch, "setState:", request->propagate);
    if ((CHAR0(session->controller, "changeIntervalReferences") != 0) != request->propagate ||
        timetable_display_outlet(session->controller, "intervalChangeSwitch") != session->interval_switch ||
        !marker_path_current(session)) return;
    if (request->toggle) {
        ((void (__cdecl *)(Id, Sel, Id, int))g_objc_send)(session->controller, selector, session->course, request->index);
    } else if (request->marker == RB_MARKER_WHOLE) {
        ((void (__cdecl *)(Id, Sel, float, Id))g_objc_send)(session->controller, selector, request->delta, session->course);
    } else {
        ((void (__cdecl *)(Id, Sel, float, Id, int))g_objc_send)(
            session->controller, selector, request->delta, session->course, request->index);
    }
    session->invoked = 1;
}

static void marker_restore_switch(void *raw)
{
    RbMarkerSession *session = (RbMarkerSession *)raw;
    if (timetable_display_outlet(session->controller, "intervalChangeSwitch") != session->interval_switch) return;
    if (INT0(session->interval_switch, "state") != session->interval)
        VOID_INT(session->interval_switch, "setState:", session->interval);
    session->restored = INT0(session->interval_switch, "state") == session->interval;
}

static const char *marker_execute(RbMarkerSession *session)
{
    const RbMarkerRequest *request = session->request;
    int plan, invocation = -1, restoration = -1;
    if (!marker_bind(session)) return "NATIVE_TIMETABLE_MARKER_BINDING";
    if (request->apply && strcmp(session->before_sha, request->live_sha)) return "NATIVE_TIMETABLE_MARKER_STALE";
    if (!marker_switch_bind(session)) return "NATIVE_TIMETABLE_MARKER_UNAVAILABLE";
    if (!request->apply) return NULL;
    session->rows = (RbMarkerRow *)calloc(session->row_count, sizeof(*session->rows));
    session->course_rows = (RbMarkerRow **)calloc(session->row_count, sizeof(*session->course_rows));
    if (!session->rows || !session->course_rows || !marker_snapshot(session)) return "NATIVE_TIMETABLE_MARKER_UNAVAILABLE";
    plan = marker_prepare_plan(session);
    if (plan < 0) return "NATIVE_TIMETABLE_MARKER_STALE";
    if (!plan) return "NATIVE_TIMETABLE_MARKER_SCOPE";
    if (!marker_path_current(session) || !marker_archive_digest(session, session->after_sha) ||
        strcmp(session->before_sha, session->after_sha)) return "NATIVE_TIMETABLE_MARKER_STALE";

    g_native_timetable_marker_tainted = 1;
    __try {
        invocation = rb_exception_invoke(marker_invoke_stock, session, NULL);
    } __finally {
        /* Use an independent OpenStep frame because its exception handling
         * can jump back to rb_exception_invoke without unwinding the body. */
        restoration = rb_exception_invoke(marker_restore_switch, session, NULL);
    }
    if (invocation != 1 || restoration != 1 || !session->invoked || !session->restored ||
        g_alert_triggered || !marker_path_current(session) || !marker_verify_plan(session) ||
        !marker_archive_digest(session, session->after_sha) ||
        ((!strcmp(session->before_sha, session->after_sha)) != (session->changed_rows == 0)))
        return "NATIVE_TIMETABLE_MARKER_UNVERIFIED";
    g_native_timetable_marker_tainted = 0;
    return NULL;
}

static void handle_native_timetable_marker(RbExecCtx *ctx)
{
    RbMarkerRequest request = {0};
    RbMarkerSession session = {0};
    const char *error = NULL;
    if (!marker_parse(ctx->params, &request)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Supply a bound timetable and an exact marker action");
        return;
    }
    if (g_native_timetable_marker_tainted) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TIMETABLE_MARKER_UNVERIFIED", "Discard the owned editor after the unverified native action");
        return;
    }
    session.source_lock = INVALID_HANDLE_VALUE;
    session.request = &request;
    __try {
        error = marker_execute(&session);
    } __finally {
        if (session.source_lock != INVALID_HANDLE_VALUE) CloseHandle(session.source_lock);
        free(session.course_rows);
        free(session.rows);
    }
    if (error) {
        const char *message = "The original editor or loaded timetable did not match the reviewed binding";
        if (!strcmp(error, "NATIVE_TIMETABLE_MARKER_STALE")) message = "The live archive digest or exact marker no longer matches";
        else if (!strcmp(error, "NATIVE_TIMETABLE_MARKER_SCOPE")) message = "The action requires an unsupported clock, dwell or interval update";
        else if (g_native_timetable_marker_tainted) message = "The original timetable update could not be verified. Discard the owned editor without saving";
        write_error_json(&ctx->response, ctx->id_val, error, message);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_sha256", 0); rb_jbuf_str(&ctx->response, session.source_sha);
    rb_jbuf_key(&ctx->response, "live_archive_sha256", 1);
    rb_jbuf_str(&ctx->response, request.apply ? session.after_sha : session.before_sha);
    rb_jbuf_key(&ctx->response, "timetable_rows", 1); rb_jbuf_uint(&ctx->response, session.row_count);
    rb_jbuf_key(&ctx->response, "interval_switch", 1); rb_jbuf_bool(&ctx->response, session.interval != 0);
    if (request.apply) {
        rb_jbuf_key(&ctx->response, "native_dispatch", 1); rb_jbuf_str(&ctx->response, request.selector);
        rb_jbuf_key(&ctx->response, "previous_live_archive_sha256", 1); rb_jbuf_str(&ctx->response, session.before_sha);
        rb_jbuf_key(&ctx->response, "changed_rows", 1); rb_jbuf_uint(&ctx->response, session.changed_rows);
    }
    end_ok_json(&ctx->response);
}
