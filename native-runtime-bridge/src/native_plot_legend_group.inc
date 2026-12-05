/* Original Inspector Rotate/Flip of one reviewed legend group. */
#define RB_PLOT_LEGEND_GROUP_LIMIT 256u

typedef struct {
    Id groups[2];
    unsigned series, counts[2];
} RbPlotLegendLayout;

static int plot_legend_layout(Id model, RbPlotLegendLayout *layout)
{
    unsigned curves = UINT0(SEND0(model, "plotArray"), "count");
    unsigned occupation = UINT0(SEND0(model, "occupationArray"), "count");
    unsigned bars = UINT0(SEND0(model, "barArray"), "count");
    if (curves > INT_MAX / 4u || occupation > INT_MAX / 4u || bars > INT_MAX / 4u) return 0;
    layout->series = curves + occupation + bars;
    layout->groups[0] = SEND0(model, "xAxisLegendArrays");
    layout->groups[1] = SEND0(model, "yAxisLegendArrays");
    layout->counts[0] = UINT0(layout->groups[0], "count");
    layout->counts[1] = UINT0(layout->groups[1], "count");
    return layout->counts[0] <= RB_PLOT_LEGEND_GROUP_LIMIT &&
           layout->counts[1] <= RB_PLOT_LEGEND_GROUP_LIMIT;
}

static int plot_legend_group_matches(Id group, const RbJsonValue *expected)
{
    unsigned i, count;
    if (!group || !expected || expected->type != RB_JSON_ARRAY ||
        !expected->count || expected->count > RB_PLOT_LEGEND_GROUP_LIMIT) return 0;
    count = UINT0(group, "count");
    if (count != expected->count) return 0;
    for (i = 0; i < count; ++i) {
        const RbJsonValue *row = expected->items[i];
        const char *name = rb_json_as_string(rb_json_get(row, "name"));
        char actual_name[RB_MAX_PATH_LEN];
        double angle;
        Id legend = AT(group, i);
        if (!row || row->type != RB_JSON_OBJECT || row->count != 2u || !name ||
            !rb_json_as_double(rb_json_get(row, "angle_deg"), &angle) || !isfinite(angle) ||
            !observe_exact_class(legend, g_lookup("OTPlotAxisLegend"))) return 0;
        read_nsstring_utf8(SEND0(legend, "legendName"), actual_name, sizeof(actual_name));
        if (strcmp(name, actual_name) || FLOAT0(legend, "legendAngle") != (float)angle) return 0;
    }
    return 1;
}

static int plot_legend_same_entries(Id group, Id entries)
{
    unsigned i, count = UINT0(entries, "count");
    if (!group || UINT0(group, "count") != count) return 0;
    for (i = 0; i < count; ++i)
        if (AT(group, i) != AT(entries, i)) return 0;
    return 1;
}

static const char *plot_legend_dispatch(Id app, Id doc, Id canvas, Id view, Id inspector,
                                        Id panel, Id table, Id group, const RbJsonValue *expected,
                                        int row, unsigned rows, const char *selector)
{
    int was_visible = CHAR0(panel, "isVisible") != 0;
    const char *error = NULL;
    __try {
        /* inspector: binds selectedGraphicModel before populating table rows.
         * update: returns immediately when the Inspector has no active panel. */
        VOID1(inspector, "inspector:", NULL);
        if (delay_station_outlet(inspector, "actInspectorPanel") != panel ||
            UINT0(table, "numberOfRows") != rows ||
            !CHAR1(table, "respondsToSelector:", SEL("selectRow:byExtendingSelection:"))) {
            error = "The original Plot Inspector did not populate the reviewed legend table";
            __leave;
        }
        ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
            table, SEL("selectRow:byExtendingSelection:"), row, 0);
        if (INT0(inspector, "indexOfSelectedPlot") != row ||
            SEND0(app, "currentDocument") != doc || SEND0(canvas, "selectedGraphicView") != view ||
            !plot_legend_group_matches(group, expected)) {
            error = "The original selection changed while opening the Plot Inspector";
            __leave;
        }
        /* Programmatic table selection does not send its original action.
         * Populate the same color and style controls as an actual row click. */
        VOID1(inspector, "plotSelected:", table);
        if (INT0(inspector, "indexOfSelectedPlot") != row) {
            error = "The original Plot row action changed the reviewed selection";
            __leave;
        }
        VOID1(inspector, selector, NULL);
    } __finally {
        if (!was_visible && delay_station_outlet(inspector, "actInspectorPanel") == panel) {
            CHAR1(inspector, "windowShouldClose:", panel);
            VOID1(panel, "orderOut:", inspector);
        }
    }
    return error;
}

static void handle_native_plot_legend_group(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *axis_text = rb_json_as_string(rb_json_get(ctx->params, "axis"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_group");
    int axis, plot_id, index, rotate, selected_row, destination, dest_index;
    char code[64], message[160], actual_sha[65];
    const char *selector, *error;
    Id doc, app, canvas, model, view, inspector, table, panel, active_panel, group, entries;
    RbDocSlot *slot;
    RbPlotLegendLayout before = {0}, after = {0};
    unsigned i, rows;
    if (!ctx->params || ctx->params->count != 7u || !action || !axis_text ||
        (strcmp(axis_text, "x") && strcmp(axis_text, "y")) || !valid_sha256_text(source_sha) ||
        !rb_json_as_int(rb_json_get(ctx->params, "plot_id"), &plot_id) || plot_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "group_index"), &index) || index < 0 || !expected)
        goto invalid;
    rotate = !strcmp(action, "rotate");
    if (!rotate && strcmp(action, "flip")) goto invalid;
    selector = rotate ? "plotRotatePressed:" : "plotFlipPressed:";
    axis = !strcmp(axis_text, "y");
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    doc = (Id)slot->doc_ptr;
    app = get_controller();
    canvas = SEND0(doc, "documentView");
    model = find_graphic_by_id(doc, plot_id);
    if (!app || SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != canvas ||
        !observe_exact_class(model, g_lookup("OTPlotModel")) ||
        !live_regular_digest(slot->source_path, actual_sha) || strcmp(actual_sha, source_sha))
        goto changed;
    view = SEND0(model, "graphicView");
    if (!observe_exact_class(view, g_lookup("OTPlotView")) ||
        UINT0(SEND0(canvas, "selectedGraphicViews"), "count") != 1u ||
        SEND0(canvas, "selectedGraphicView") != view ||
        SEND0(view, "graphicModel") != model || !plot_legend_layout(model, &before) ||
        (unsigned)index >= before.counts[axis]) goto changed;
    group = AT(before.groups[axis], (unsigned)index);
    if (!plot_legend_group_matches(group, expected)) goto changed;
    entries = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", (unsigned)expected->count);
    if (!entries) goto unavailable;
    for (i = 0; i < expected->count; ++i) VOID1(entries, "addObject:", AT(group, i));
    inspector = SEND0(app, "getInspector");
    if (!observe_exact_class(inspector, g_lookup("OTInspector"))) goto unavailable;
    table = delay_station_outlet(inspector, "plotTableView");
    if (!table && corridor_display_load_nib_named(inspector, "OTInspector"))
        table = delay_station_outlet(inspector, "plotTableView");
    panel = delay_station_outlet(inspector, "plotInspectorPanel");
    active_panel = delay_station_outlet(inspector, "actInspectorPanel");
    if (!table || !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) ||
        !panel || (active_panel && active_panel != panel)) goto unavailable;
    rows = before.series + before.counts[0] + before.counts[1];
    selected_row = (int)(before.series + (axis ? before.counts[0] : 0u)) + index;
    error = plot_legend_dispatch(app, doc, canvas, view, inspector, panel, table,
                                 group, expected, selected_row, rows, selector);
    if (error) {
        write_error_json(&ctx->response, ctx->id_val, "PLOT_LEGEND_INSPECTOR_UNAVAILABLE", error);
        return;
    }
    destination = rotate ? axis : 1 - axis;
    dest_index = rotate ? index : (int)before.counts[destination];
    if (g_alert_triggered || !plot_legend_layout(model, &after) || after.series != before.series ||
        after.counts[axis] != before.counts[axis] - (unsigned)!rotate ||
        after.counts[1 - axis] != before.counts[1 - axis] + (unsigned)!rotate ||
        !plot_legend_same_entries(AT(after.groups[destination], (unsigned)dest_index), entries))
        goto readback;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "native_selector", 0); rb_jbuf_str(&ctx->response, selector);
    rb_jbuf_key(&ctx->response, "selected_inspector_row", 1); rb_jbuf_int(&ctx->response, selected_row);
    rb_jbuf_key(&ctx->response, "axis_after", 1); rb_jbuf_str(&ctx->response, destination ? "y" : "x");
    rb_jbuf_key(&ctx->response, "group_index_after", 1); rb_jbuf_int(&ctx->response, dest_index);
    rb_jbuf_key(&ctx->response, "angles_after_deg", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < expected->count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_double(&ctx->response, FLOAT0(AT(entries, i), "legendAngle"));
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use one bound original plot, legend group and reviewed action");
    return;
changed:
    write_error_json(&ctx->response, ctx->id_val, "PLOT_LEGEND_REVIEW_MISMATCH", "Review the active Plot and exact original legend group again");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "PLOT_LEGEND_INSPECTOR_UNAVAILABLE", "The original Inspector could not select the reviewed legend row");
    return;
readback:
    write_error_json(&ctx->response, ctx->id_val, "PLOT_LEGEND_READBACK_MISMATCH", "The original action did not retain the reviewed legend entries");
}
