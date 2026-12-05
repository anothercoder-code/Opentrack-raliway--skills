/* Read one original course-bound series without adopting or saving the worksheet. */
#define RB_PLOT_SNAPSHOT_PAGE 1024u

static Id worksheet_snapshot_plot(Id document, int plot_id)
{
    Id graphics = SEND0(document, "graphicArray"), match = NULL;
    unsigned count = graphics ? UINT0(graphics, "count") : 0u;
    unsigned index;
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphics, index);
        if (!graphic || INT0(graphic, "identification") != plot_id) continue;
        if (match || !observe_exact_class(graphic, g_lookup("OTPlotModel"))) return NULL;
        match = graphic;
    }
    return match && SEND0(match, "document") == document ? match : NULL;
}

static Id worksheet_snapshot_source(const char *path, const char *sha, WCHAR wide[RB_MAX_PATH_LEN])
{
    char ansi[RB_MAX_PATH_LEN], error[96], actual[65];
    unsigned index;
    if (!rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(wide, L".opentrack")) return NULL;
    for (index = 0; index < g_gui_imported_worksheet_count; ++index) {
        const RbGuiImportedWorksheet *entry = &g_gui_imported_worksheets[index];
        if (_wcsicmp(entry->path, wide)) continue;
        if (strcmp(entry->source_sha256, sha) || observe_document(wide) != entry->document ||
            !live_regular_digest(wide, actual) || strcmp(actual, sha)) return NULL;
        return entry->document;
    }
    return NULL;
}

static void handle_native_worksheet_plot_snapshot(RbExecCtx *ctx)
{
    const RbJsonValue *offset_value = rb_json_get(ctx->params, "offset");
    const RbJsonValue *limit_value = rb_json_get(ctx->params, "limit");
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "series_name"));
    const char *course = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    char actual_name[RB_MAX_NAME_LEN + 2u], actual_course[RB_OBSERVE_MAX_COURSE_ID + 2u];
    WCHAR wide[RB_MAX_PATH_LEN];
    Id simulation, document, plot, lines, series, points;
    int plot_id, series_index, plot_type, state, started, offset = 0, limit = (int)RB_PLOT_SNAPSHOT_PAGE;
    unsigned series_count, total, count, index, clock_bits;
    unsigned coordinates[RB_PLOT_SNAPSHOT_PAGE][2];
    float clock;

    if (!ctx->params || ctx->params->count != 6u + (offset_value != NULL) + (limit_value != NULL) ||
        !path || !valid_sha256_text(sha) || !name || !*name || strlen(name) > RB_MAX_NAME_LEN ||
        !course || !*course || strlen(course) > RB_OBSERVE_MAX_COURSE_ID ||
        !rb_json_as_int(rb_json_get(ctx->params, "plot_id"), &plot_id) || plot_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "series_index"), &series_index) || series_index < 0 ||
        (offset_value && (!rb_json_as_int(offset_value, &offset) || offset < 0)) ||
        (limit_value && (!rb_json_as_int(limit_value, &limit) || limit < 1 || limit > (int)RB_PLOT_SNAPSHOT_PAGE))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Bind the worksheet SHA-256, Plot ID, series index, series name and course ID");
        return;
    }
    simulation = active_simulation();
    started = g_gui_started;
    if (!g_gui_runfile[0] || g_gui_imported != 1 || !observe_exact_class(simulation, g_lookup("OTSim"))) {
        write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE", "Import the owned original GUI run first");
        return;
    }
    state = observe_state(simulation);
    if (state != 0 && state != 2) {
        write_error_json(&ctx->response, ctx->id_val, "PLOT_SNAPSHOT_STATE",
                         "Read the original Plot when the run is ready, paused or stopped");
        return;
    }
    clock = FLOAT0(simulation, "simulationTime");
    if (!isfinite(clock)) goto mismatch;
    clock_bits = observe_float_bits(clock);
    document = worksheet_snapshot_source(path, sha, wide);
    if (!document) {
        write_error_json(&ctx->response, ctx->id_val, "PLOT_SOURCE_MISMATCH",
                         "The worksheet must match the source loaded by this run and its exact original SHA-256");
        return;
    }
    plot = worksheet_snapshot_plot(document, plot_id);
    if (!plot) goto missing;
    lines = SEND0(plot, "plotArray");
    if (!lines || !CHAR1(lines, "isKindOfClass:", g_lookup("NSArray"))) goto mismatch;
    series_count = UINT0(lines, "count");
    if ((unsigned)series_index >= series_count) goto missing;
    series = AT(lines, (unsigned)series_index);
    if (!observe_exact_class(series, g_lookup("OTPlot"))) goto missing;
    read_nsstring_utf8(SEND0(series, "plotName"), actual_name, sizeof(actual_name));
    read_nsstring_utf8(SEND0(series, "courseID"), actual_course, sizeof(actual_course));
    plot_type = INT0(series, "plotType");
    if (strcmp(actual_name, name) || strcmp(actual_course, course) ||
        ((plot_type < 3 || plot_type > 7) && plot_type != 27)) goto missing;
    points = SEND0(series, "plotPointArray");
    if (!points || !CHAR1(points, "isKindOfClass:", g_lookup("NSArray"))) goto mismatch;
    total = UINT0(points, "count");
    if ((unsigned)offset > total) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "The point offset exceeds the series length");
        return;
    }
    count = total - (unsigned)offset;
    if (count > (unsigned)limit) count = (unsigned)limit;
    for (index = 0; index < count; ++index) {
        Id point = AT(points, (unsigned)offset + index);
        float x, y;
        if (!observe_exact_class(point, g_lookup("OTPlotPoint"))) goto mismatch;
        x = FLOAT0(point, "getX");
        y = FLOAT0(point, "getY");
        if (!isfinite(x) || !isfinite(y)) goto mismatch;
        coordinates[index][0] = observe_float_bits(x);
        coordinates[index][1] = observe_float_bits(y);
    }
    if (active_simulation() != simulation || g_gui_started != started || observe_state(simulation) != state ||
        observe_float_bits(FLOAT0(simulation, "simulationTime")) != clock_bits ||
        observe_document(wide) != document || SEND0(plot, "plotArray") != lines || UINT0(lines, "count") != series_count ||
        AT(lines, (unsigned)series_index) != series || SEND0(series, "plotPointArray") != points ||
        UINT0(points, "count") != total) goto mismatch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "document", 0); rb_jbuf_str(&ctx->response, path);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, sha);
    rb_jbuf_key(&ctx->response, "simulation_state", 1);
    rb_jbuf_str(&ctx->response, state == 2 ? "paused" : started ? "stopped" : "ready");
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, clock);
    rb_jbuf_key(&ctx->response, "clock_f32_bits", 1); rb_jbuf_uint(&ctx->response, clock_bits);
    rb_jbuf_key(&ctx->response, "plot_id", 1); rb_jbuf_int(&ctx->response, plot_id);
    rb_jbuf_key(&ctx->response, "series_index", 1); rb_jbuf_int(&ctx->response, series_index);
    rb_jbuf_key(&ctx->response, "series_count", 1); rb_jbuf_uint(&ctx->response, series_count);
    rb_jbuf_key(&ctx->response, "series_name", 1); rb_jbuf_str(&ctx->response, actual_name);
    rb_jbuf_key(&ctx->response, "course_id", 1); rb_jbuf_str(&ctx->response, actual_course);
    rb_jbuf_key(&ctx->response, "plot_type", 1); rb_jbuf_int(&ctx->response, plot_type);
    rb_jbuf_key(&ctx->response, "overwrite_data", 1); rb_jbuf_bool(&ctx->response, CHAR0(series, "overwriteData") != 0);
    rb_jbuf_key(&ctx->response, "plot_online", 1); rb_jbuf_bool(&ctx->response, CHAR0(series, "plotOnline") != 0);
    rb_jbuf_key(&ctx->response, "point_count", 1); rb_jbuf_uint(&ctx->response, total);
    rb_jbuf_key(&ctx->response, "offset", 1); rb_jbuf_int(&ctx->response, offset);
    rb_jbuf_key(&ctx->response, "points_f32_bits", 1); rb_jbuf_char(&ctx->response, '[');
    for (index = 0; index < count; ++index) {
        if (index) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '[');
        rb_jbuf_uint(&ctx->response, coordinates[index][0]); rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_uint(&ctx->response, coordinates[index][1]); rb_jbuf_char(&ctx->response, ']');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;
missing:
    write_error_json(&ctx->response, ctx->id_val, "PLOT_SERIES_NOT_FOUND",
                     "The original Plot and course-bound line series must match the requested identities");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH",
                     "The original Plot values or simulation step changed or are unreadable");
}
