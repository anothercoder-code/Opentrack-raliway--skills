/* Timetable display controls and exact timetable rows of the same original
 * session. Column IDs are the strings used by the four stock GUI handlers. */
typedef struct {
    const char *parameter, *sw, *flag, *action;
} RbTimetableOption;

static const RbTimetableOption timetable_options[] = {
    {"actuals", "showActualDataSwitch", "showActualData", "showActualDataPressed:"},
    {"delay_colors", "showDelayColorsSwitch", "showDelayColors", "showDelayColorsPressed:"},
    {"track_id", "showTrackIDSwitch", "showTrackID", "showTrackIDPressed:"},
    {"delta_load", "showDeltaLoadSwitch", "showDeltaLoad", "showDeltaLoadPressed:"}
};

static Id timetable_display_outlet(Id controller, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTimetableController"), name);
    Id result = NULL;
    if (ivar) memcpy(&result, (const BYTE *)controller + ivar->offset, sizeof(result));
    return result;
}

static Id timetable_display_row(Id controller, Id name, int index)
{
    return ((Id (__cdecl *)(Id, Sel, Id, int))g_objc_send)(
        controller, SEL("timetableEntryForCourseID:forStationAtIndex:"), name, index);
}

static void timetable_write_clock(RbJsonBuf *out, const char *key, float value)
{
    rb_jbuf_key(out, key, 1);
    if (isfinite(value) && value >= 0.0f) write_observe_time(out, value);
    else rb_jbuf_null(out);
}

static Id timetable_display_render(Id content)
{
    struct { float x, y, width, height; } bounds = {0};
    ULONG_PTR address = (ULONG_PTR)&bounds;
    Id eps, image, image_class = g_lookup("NSImage");
    if (!content || !image_class || !CHAR1(content, "isKindOfClass:", g_lookup("NSView")) ||
        (address & 0x80000000u)) return NULL;
    /* OpenStep x86 returns NSRect through a marked structure pointer. */
    ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(address | 0x80000000u, content, SEL("bounds"));
    if (!isfinite(bounds.x) || !isfinite(bounds.y) || !isfinite(bounds.width) || !isfinite(bounds.height) ||
        bounds.width <= 0.0f || bounds.height <= 0.0f || (double)bounds.width * bounds.height > 16000000.0) return NULL;
    eps = ((Id (__cdecl *)(Id, Sel, float, float, float, float))g_objc_send)(
        content, SEL("dataWithEPSInsideRect:"), bounds.x, bounds.y, bounds.width, bounds.height);
    if (!eps) return NULL;
    image = SEND1(SEND0(image_class, "alloc"), "initWithData:", eps);
    if (!image) return NULL;
    VOID0(image, "autorelease");
    return SEND0(image, "TIFFRepresentation");
}

static void handle_native_timetable_display(RbExecCtx *ctx)
{
    static const char *const columns[] = {"12", "13", "20", "19"};
    static const char *const width_fields[] = {
        "actual_arrival_width", "actual_departure_width", "track_id_width", "delta_load_width"
    };
    const char *course_id = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    const char *render_path = rb_json_as_string(rb_json_get(ctx->params, "render_path"));
    const RbJsonValue *value;
    Id app = get_controller(), sim = active_simulation(), controller, table, course_name, shown;
    Id options[4], rows[512];
    unsigned i, fields = 1;
    int index, max_index, state, desired[4], flags[4];
    float widths[4], clock;
    WCHAR output[RB_MAX_PATH_LEN];
    char image_sha[65];
    if (!ctx->params || !valid_observe_course_id(course_id)) goto invalid;
    for (i = 0; i < 4; ++i) {
        value = rb_json_get(ctx->params, timetable_options[i].parameter);
        desired[i] = -1;
        if (value) {
            ++fields;
            if (!rb_json_as_bool(value, &desired[i])) goto invalid;
        }
    }
    if (ctx->params->count != fields + (render_path != NULL)) goto invalid;
    if (!app || !sim || !g_gui_runfile[0] || !g_gui_started) goto unavailable;
    state = observe_state(sim);
    clock = FLOAT0(sim, "simulationTime");
    if ((state != 2 && state != 0) || !isfinite(clock)) goto unavailable;
    if (render_path) {
        char ansi[RB_MAX_PATH_LEN], error[128];
        if (!CHAR0(app, "versionAllowsSaving")) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                             "The original session does not allow saving");
            return;
        }
        if (!rb_policy_validate_fresh_save_path(&g_policy, render_path, output, _countof(output),
                                                ansi, sizeof(ansi), error, sizeof(error)) ||
            !worksheet_file_suffix(output, L".tiff") || !live_plain_path(output, 0)) {
            write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                             "Supply a fresh local .tiff target below an existing regular directory");
            return;
        }
    }
    controller = SEND0(app, "timetableController");
    course_name = make_nsstring_ansi(course_id);
    if (!observe_exact_class(controller, g_lookup("OTTimetableController")) || !course_name) goto unavailable;
    max_index = INT1(controller, "maxIndexForCourseID:", course_name);
    if (max_index < 0 || max_index >= (int)(sizeof(rows) / sizeof(rows[0]))) goto unmatched;
    for (index = 0; index <= max_index; ++index) {
        Id row = timetable_display_row(controller, course_name, index);
        if (!observe_exact_class(row, g_lookup("OTTimetable")) ||
            INT0(row, "index") != index || !CHAR1(SEND0(row, "courseID"), "isEqualToString:", course_name))
            goto unmatched;
        rows[index] = row;
    }
    VOID1(controller, "showTimetableForCourseID:", course_name);
    shown = timetable_display_outlet(controller, "courseIDShown");
    if (!shown || !CHAR1(shown, "isEqualToString:", course_name)) goto mismatch;
    table = timetable_display_outlet(controller, "timetableTableView");
    if (!table) goto unavailable;
    for (i = 0; i < 4; ++i) {
        options[i] = timetable_display_outlet(controller, timetable_options[i].sw);
        if (!options[i]) goto unavailable;
    }
    for (i = 0; i < 4; ++i) {
        if (desired[i] >= 0) {
            VOID_INT(options[i], "setState:", desired[i]);
            VOID1(controller, timetable_options[i].action, options[i]);
        }
        flags[i] = CHAR0(controller, timetable_options[i].flag) != 0;
        if (desired[i] >= 0 && flags[i] != desired[i]) goto mismatch;
        {
            Id column = SEND1(table, "tableColumnWithIdentifier:", make_nsstring_ansi(columns[i]));
            if (!column) goto mismatch;
            widths[i] = FLOAT0(column, "width");
            if (!isfinite(widths[i]) || widths[i] < 0.0f) goto mismatch;
        }
    }
    if ((desired[0] >= 0 && ((widths[0] > 0.0f) != desired[0] || (widths[1] > 0.0f) != desired[0])) ||
        (desired[2] >= 0 && (widths[2] > 0.0f) != desired[2]) ||
        (desired[3] >= 0 && (widths[3] > 0.0f) != desired[3]) ||
        observe_state(sim) != state || observe_float_bits(FLOAT0(sim, "simulationTime")) != observe_float_bits(clock))
        goto mismatch;
    if (render_path) {
        Id window = SEND0(table, "window"), content = SEND0(window, "contentView");
        Id image = timetable_display_render(content);
        unsigned size = image ? UINT0(image, "length") : 0u;
        const BYTE *bytes = image ? ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(image, SEL("bytes")) : NULL;
        if (g_alert_triggered || !window || SEND0(table, "window") != window || SEND0(window, "contentView") != content ||
            timetable_display_outlet(controller, "timetableTableView") != table ||
            timetable_display_outlet(controller, "courseIDShown") != shown || active_simulation() != sim ||
            observe_state(sim) != state || observe_float_bits(FLOAT0(sim, "simulationTime")) != observe_float_bits(clock))
            goto mismatch;
        if (size > RB_LIVE_ARCHIVE_MAX || !depot_diagram_header(bytes, size, 0) ||
            !depot_diagram_publish(output, bytes, size, image_sha)) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_TIMETABLE_RENDER_FAILED",
                             "The original timetable panel did not produce a verified TIFF file");
            return;
        }
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, course_id);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, clock);
    rb_jbuf_key(&ctx->response, "settings", 1); rb_jbuf_char(&ctx->response, '{');
    for (i = 0; i < 4; ++i) {
        rb_jbuf_key(&ctx->response, timetable_options[i].parameter, i != 0); rb_jbuf_bool(&ctx->response, flags[i]);
        rb_jbuf_key(&ctx->response, width_fields[i], 1); rb_jbuf_double(&ctx->response, widths[i]);
    }
    rb_jbuf_char(&ctx->response, '}');
    rb_jbuf_key(&ctx->response, "timetable", 1); rb_jbuf_char(&ctx->response, '[');
    for (index = 0; index <= max_index; ++index) {
        Id row = rows[index];
        char station[RB_MAX_NAME_LEN + 2u], track[RB_MAX_NAME_LEN + 2u];
        float load = FLOAT0(row, "deltaMass_t");
        int valid = CHAR0(row, "isActualDataValid") != 0;
        read_nsstring_utf8(SEND0(row, "stationSign"), station, sizeof(station));
        read_nsstring_utf8(SEND0(row, "trackID"), track, sizeof(track));
        if (index) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "index", 0); rb_jbuf_int(&ctx->response, index);
        rb_jbuf_key(&ctx->response, "station_sign", 1); rb_jbuf_str(&ctx->response, station);
        rb_jbuf_key(&ctx->response, "actual_data_valid", 1); rb_jbuf_bool(&ctx->response, valid);
        rb_jbuf_key(&ctx->response, "track_id", 1); rb_jbuf_str(&ctx->response, track);
        rb_jbuf_key(&ctx->response, "delta_load_t", 1);
        if (isfinite(load)) write_observe_time(&ctx->response, load);
        else rb_jbuf_null(&ctx->response);
        timetable_write_clock(&ctx->response, "planned_arrival_s", FLOAT0(row, "arrTime_s"));
        timetable_write_clock(&ctx->response, "planned_departure_s", FLOAT0(row, "depTime_s"));
        timetable_write_clock(&ctx->response, "actual_arrival_s", valid ? FLOAT0(row, "actualArrTime_s") : -1.0f);
        timetable_write_clock(&ctx->response, "actual_departure_s", valid ? FLOAT0(row, "actualDepTime_s") : -1.0f);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    if (render_path) {
        rb_jbuf_key(&ctx->response, "render_path", 1); rb_jbuf_str(&ctx->response, render_path);
        rb_jbuf_key(&ctx->response, "render_sha256", 1); rb_jbuf_str(&ctx->response, image_sha);
    }
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Supply an exact Course ID and optional original timetable display flags");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_DISPLAY_UNAVAILABLE", "A paused or finished owned original GUI run is required");
    return;
unmatched:
    write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_COURSE_UNAVAILABLE", "The exact Course timetable could not be resolved");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_DISPLAY_MISMATCH", "The original controls or column widths did not confirm the exact request");
}
