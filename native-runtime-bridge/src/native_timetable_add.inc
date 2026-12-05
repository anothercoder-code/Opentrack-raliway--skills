/* Original Timetable Add panel on a reviewed catalog in the owned editor. */
#define RB_TIMETABLE_ADD_VISITS 64

typedef struct {
    Id row, sign, reference;
    float arrival, departure, offset;
    int day;
} RbTimetableAddVisit;

static int g_native_timetable_add_tainted;

static int timetable_add_rows(Id controller, Id course, int last, RbTimetableAddVisit *visits)
{
    int i;
    for (i = 0; i <= last; ++i) {
        RbTimetableAddVisit *visit = &visits[i];
        Id row = timetable_display_row(controller, course, i);
        if (!observe_exact_class(row, g_lookup("OTTimetable")) || INT0(row, "index") != i ||
            INT0(row, "maxIndex") != last || !marker_same_string(SEND0(row, "courseID"), course)) return 0;
        visit->row = row;
        visit->sign = SEND0(row, "stationSign");
        visit->reference = SEND0(row, "intervalReferenceCourseID");
        visit->arrival = FLOAT0(row, "arrTime_s");
        visit->departure = FLOAT0(row, "depTime_s");
        visit->offset = FLOAT0(row, "timeToIntervalReference_s");
        visit->day = INT0(row, "depTimeDayOffset");
        if (!visit->sign || !isfinite(visit->arrival) || !isfinite(visit->departure) || !isfinite(visit->offset)) return 0;
    }
    return 1;
}

static int timetable_add_link_scope(Id row, Id recipient, int skip_only)
{
    Id links = SEND0(row, "connectionArray");
    unsigned i, count = UINT0(links, "count");
    if (count > RB_TIMETABLE_ADD_VISITS) return 0;
    for (i = 0; i < count; ++i) {
        Id link = AT(links, i), target;
        if (!observe_exact_class(link, g_lookup("OTConnection"))) return 0;
        target = SEND0(link, "connCourseID");
        /* A seam link copied by stock keeps its old owner. A suffix link to
           the recipient would become a self-link. Keep both out of scope. */
        if (!target || marker_same_string(target, recipient) != skip_only) return 0;
    }
    return 1;
}

static int timetable_add_panel(Id controller, Id values[3], const char *selector, Id *panel_result, Id *button_result)
{
    static const char *const fields[] = {"addCourseIDCell", "addStationIDCell", "addCourseIDAddCell"};
    Id main, panel, controls[3], button;
    unsigned i;
    if (!timetable_display_outlet(controller, "addPanel")) {
        Id nib = make_nsstring_ansi("OTTimetableController");
        /* The normal opener orders a window front and assigns a frame autosave name. */
        if (!nib || !BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", nib, controller)) return 0;
    }
    main = timetable_display_outlet(controller, "timetablePanel");
    panel = timetable_display_outlet(controller, "addPanel");
    /* Only the main panel has the original windowWillClose: autosave delegate. */
    if (!main || !panel || panel == main || !CHAR1(panel, "isKindOfClass:", g_lookup("NSPanel")) ||
        CHAR0(main, "isVisible") || CHAR0(panel, "isVisible") || SEND0(panel, "delegate")) return 0;
    if (CHAR1(panel, "respondsToSelector:", SEL("frameAutosaveName")) &&
        UINT0(SEND0(panel, "frameAutosaveName"), "length")) return 0;
    for (i = 0; i < _countof(fields); ++i) {
        controls[i] = timetable_display_outlet(controller, fields[i]);
        if (!controls[i] || !CHAR1(controls[i], "isKindOfClass:", g_lookup("NSTextField")) ||
            SEND0(controls[i], "window") != panel) return 0;
    }
    button = timetable_display_outlet(controller, !strcmp(selector, "addAddPressed:") ? "guiAddAddButton" : "guiAddCancelButton");
    if (!button || !CHAR1(button, "isKindOfClass:", g_lookup("NSButton")) || SEND0(button, "window") != panel ||
        SEND0(button, "target") != controller || SEND0(button, "action") != (Id)SEL(selector)) return 0;
    for (i = 0; i < _countof(fields); ++i) {
        VOID1(controls[i], "setStringValue:", values[i]);
        if (!marker_same_string(SEND0(controls[i], "stringValue"), values[i])) return 0;
    }
    *panel_result = panel;
    *button_result = button;
    return 1;
}

static int timetable_add_verify(Id controller, Id course, int old_last, int new_last, int first_donor_index,
                                const RbTimetableAddVisit *recipient, const RbTimetableAddVisit *donor)
{
    RbTimetableAddVisit after[RB_TIMETABLE_ADD_VISITS] = {0};
    int i;
    if (!timetable_add_rows(controller, course, new_last, after)) return 0;
    for (i = 0; i <= new_last; ++i) {
        const RbTimetableAddVisit *current = &after[i], *seam = &recipient[old_last];
        const RbTimetableAddVisit *source = i <= old_last ? &recipient[i] : &donor[first_donor_index + i - old_last];
        const RbTimetableAddVisit *departure = i == old_last ? &donor[first_donor_index] : source;
        const RbTimetableAddVisit *reference = i <= old_last ? source : seam;
        if ((i <= old_last ? current->row != source->row : current->row == source->row) ||
            !marker_same_string(current->sign, source->sign) || current->arrival != source->arrival ||
            current->departure != departure->departure || current->day != departure->day ||
            !marker_same_string(current->reference, reference->reference) || current->offset != reference->offset) return 0;
    }
    return 1;
}

static void handle_native_timetable_add(RbExecCtx *ctx)
{
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *course = rb_json_as_string(rb_json_get(ctx->params, "recipient_course_id"));
    const char *donor_course = rb_json_as_string(rb_json_get(ctx->params, "donor_course_id"));
    const char *sign = rb_json_as_string(rb_json_get(ctx->params, "station_sign"));
    const char *selector, *error = NULL, *detail = NULL;
    RbMarkerRequest request = {0};
    RbMarkerSession session = {0};
    RbTimetableAddVisit recipient[RB_TIMETABLE_ADD_VISITS] = {0}, donor[RB_TIMETABLE_ADD_VISITS] = {0};
    Id values[3], panel = NULL, button = NULL;
    int recipient_index, donor_index, final_index = 0, donor_last, i, matched = 0, found = 0, append, inspect_only;
    unsigned after_count = 0;

    request.path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    request.source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    request.live_sha = rb_json_as_string(rb_json_get(ctx->params, "live_archive_sha256"));
    if (!ctx->params || ctx->params->count != 9u || !name ||
        (strcmp(name, "inspect") && strcmp(name, "cancel") && strcmp(name, "append")) ||
        !request.path || !valid_sha256_text(request.source_sha) || !valid_sha256_text(request.live_sha) ||
        !valid_observe_course_id(course) || !valid_observe_course_id(donor_course) ||
        !valid_observe_course_id(sign) || !strcmp(course, donor_course) ||
        !rb_json_as_int(rb_json_get(ctx->params, "expected_recipient_index"), &recipient_index) ||
        !rb_json_as_int(rb_json_get(ctx->params, "expected_donor_index"), &donor_index) ||
        recipient_index < 0 || recipient_index >= RB_TIMETABLE_ADD_VISITS || donor_index < 0 ||
        donor_index >= RB_TIMETABLE_ADD_VISITS) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Bind the original timetable, distinct course IDs, station and exact native row indexes");
        return;
    }
    if (g_native_timetable_add_tainted) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TIMETABLE_ADD_UNVERIFIED",
                         "Discard the owned editor after the unverified original Add action");
        return;
    }
    inspect_only = !strcmp(name, "inspect");
    append = !strcmp(name, "append");
    selector = append ? "addAddPressed:" : "addCancelPressed:";
    session.request = &request;
    session.source_lock = INVALID_HANDLE_VALUE;
    __try {
        error = "NATIVE_TIMETABLE_ADD_BINDING";
        detail = "Bind a clean licensed editor to the exact original timetable file";
        if (!marker_bind(&session) || CHAR0(session.controller, "isDirty")) __leave;
        error = "NATIVE_TIMETABLE_ADD_STALE";
        detail = "The active timetable archive differs from review";
        if (strcmp(session.before_sha, request.live_sha)) __leave;
        values[0] = make_nsstring_ansi(course);
        values[1] = make_nsstring_ansi(sign);
        values[2] = make_nsstring_ansi(donor_course);
        detail = "The original recipient terminal or contiguous donor rows differ from review";
        if (!values[0] || !values[1] || !values[2]) __leave;
        donor_last = INT1(session.controller, "maxIndexForCourseID:", values[2]);
        if (INT1(session.controller, "maxIndexForCourseID:", values[0]) != recipient_index ||
            donor_last < 0 || donor_last >= RB_TIMETABLE_ADD_VISITS ||
            !timetable_add_rows(session.controller, values[0], recipient_index, recipient) ||
            !timetable_add_rows(session.controller, values[2], donor_last, donor) ||
            !marker_same_string(recipient[recipient_index].sign, values[1])) __leave;
        found = ((int (__cdecl *)(Id, Sel, Id, Id, int))g_objc_send)(
            session.controller, SEL("stationIndexOfCourseID:andStationSign:biggerThan:"), values[2], values[1], -1);
        detail = "The stock Add panel selects the first donor visit matching the station code";
        if (found < 0 || found != donor_index) __leave;
        for (i = 0; i <= donor_last; ++i) {
            if (marker_same_string(donor[i].sign, values[1])) {
                if (!matched && i != found) __leave;
                ++matched;
            }
        }
        if (!matched) __leave;
        error = "NATIVE_TIMETABLE_ADD_SCOPE";
        detail = "Review a nonempty donor suffix with valid overnight clocks and connections";
        final_index = recipient_index + donor_last - found;
        if (found == donor_last || final_index >= RB_TIMETABLE_ADD_VISITS ||
            !marker_clock_domain(donor[found].departure) || !marker_clock_domain(recipient[recipient_index].arrival) ||
            donor[found].departure < recipient[recipient_index].arrival ||
            !timetable_add_link_scope(donor[found].row, values[0], 1)) __leave;
        for (i = found + 1; i <= donor_last; ++i) {
            if (!marker_clock_domain(donor[i].arrival) || !marker_clock_domain(donor[i].departure) ||
                donor[i].arrival < donor[i - 1].departure || donor[i].departure < donor[i].arrival ||
                !timetable_add_link_scope(donor[i].row, values[0], 0)) break;
        }
        if (i <= donor_last) __leave;
        error = "NATIVE_TIMETABLE_ADD_PANEL";
        detail = "The hidden original Add panel, its three text fields or its action button did not bind";
        if (!inspect_only && !timetable_add_panel(session.controller, values, selector, &panel, &button)) __leave;
        if (g_alert_triggered || !marker_path_current(&session) || CHAR0(session.controller, "isDirty") ||
            !marker_archive_digest(&session, session.after_sha) || strcmp(session.before_sha, session.after_sha)) __leave;
        if (!inspect_only) {
            error = "NATIVE_TIMETABLE_ADD_UNVERIFIED";
            detail = "Original Add readback differed from review. Discard the owned editor without saving";
            g_native_timetable_add_tainted = 1;
            if (append) ++g_policy.world_epoch;
            /* Pass the original NIB's button through its exact bound action. */
            VOID1(session.controller, selector, button);
            if (g_alert_triggered || !marker_path_current(&session) ||
                (CHAR0(session.controller, "isDirty") != 0) != append ||
                !marker_archive_digest(&session, session.after_sha) ||
                (strcmp(session.before_sha, session.after_sha) != 0) != append ||
                (append && !timetable_add_verify(session.controller, values[0], recipient_index, final_index, found,
                                                 recipient, donor))) __leave;
        }
        after_count = UINT0(session.dict, "count");
        if (after_count != session.row_count + (append ? (unsigned)(donor_last - found) : 0u)) __leave;
        g_native_timetable_add_tainted = 0;
        error = NULL;
    } __finally {
        if (session.source_lock != INVALID_HANDLE_VALUE) CloseHandle(session.source_lock);
    }
    if (error) {
        write_error_json(&ctx->response, ctx->id_val, error, detail);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, name);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, session.source_sha);
    rb_jbuf_key(&ctx->response, "previous_live_archive_sha256", 1); rb_jbuf_str(&ctx->response, session.before_sha);
    rb_jbuf_key(&ctx->response, "live_archive_sha256", 1); rb_jbuf_str(&ctx->response, session.after_sha);
    rb_jbuf_key(&ctx->response, "native_dispatch", 1);
    if (inspect_only) rb_jbuf_null(&ctx->response); else rb_jbuf_str(&ctx->response, selector);
    rb_jbuf_key(&ctx->response, "original_hidden_panel_bound", 1); rb_jbuf_bool(&ctx->response, panel != NULL);
    rb_jbuf_key(&ctx->response, "donor_index", 1); rb_jbuf_int(&ctx->response, found);
    rb_jbuf_key(&ctx->response, "donor_station_occurrences", 1); rb_jbuf_int(&ctx->response, matched);
    rb_jbuf_key(&ctx->response, "recipient_index_before", 1); rb_jbuf_int(&ctx->response, recipient_index);
    rb_jbuf_key(&ctx->response, "recipient_index_after", 1); rb_jbuf_int(&ctx->response, append ? final_index : recipient_index);
    rb_jbuf_key(&ctx->response, "donor_departure_day_offset", 1); rb_jbuf_int(&ctx->response, donor[found].day);
    timetable_write_clock(&ctx->response, "donor_departure_s", donor[found].departure);
    rb_jbuf_key(&ctx->response, "appended_rows", 1); rb_jbuf_uint(&ctx->response, after_count - session.row_count);
    end_ok_json(&ctx->response);
}
