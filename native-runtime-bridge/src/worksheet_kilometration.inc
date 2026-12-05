/* Original Calculate Kilometre Points on the exact active worksheet selection. */
#define RB_UNSET_KILOMETRE (-99999.0f)

typedef struct {
    Id end;
    float before, after;
} RbWorksheetLocality;

static int worksheet_kilometration_selected_ends(const RbWorksheetSelectionPlan *plan, Id selected,
                                                  Id edges, Id ends, Class end_class)
{
    unsigned index, count = UINT0(selected, "count");
    Class edge_class = g_lookup("OTEdgeModel");
    if (!edge_class) return 0;
    for (index = 0; index < count; ++index) {
        Id view = AT(selected, index), edge, first, last;
        if (!CHAR0(view, "isEdgeView")) continue;
        edge = SEND0(view, "graphicModel");
        if (!observe_exact_class(edge, edge_class)) return 0;
        first = SEND0(edge, "end1");
        last = SEND0(edge, "end2");
        if (!first || !last || !CHAR1(first, "isKindOfClass:", end_class) ||
            !CHAR1(last, "isKindOfClass:", end_class) || SEND0(first, "document") != plan->doc ||
            SEND0(last, "document") != plan->doc) return 0;
        VOID1(edges, "addObject:", view);
        VOID1(ends, "addObject:", first);
        VOID1(ends, "addObject:", last);
    }
    return 1;
}

static int worksheet_kilometration_run(RbExecCtx *ctx, RbDocSlot *slot, Id app,
                                      const RbWorksheetSelectionPlan *plan, Id graphics, unsigned count,
                                      Id before, Id edges, Id selected_ends, int apply, Class end_class,
                                      RbWorksheetLocality *localities)
{
    Id after;
    unsigned index, end_count = 0, selected_count = 0, change_count = 0;
    unsigned view_count = UINT0(plan->views, "count"), edge_count = UINT0(edges, "count");
    ULONGLONG topology_before, topology_after;
    int dirty = CHAR0(plan->doc, "isDirty") != 0;
    if (!worksheet_transform_topology(graphics, plan->model_class, &topology_before)) return 0;
    for (index = 0; index < count; ++index) {
        Id end = AT(graphics, index);
        RbWorksheetLocality *entry;
        if (!CHAR1(end, "isKindOfClass:", end_class)) continue;
        if (SEND0(end, "document") != plan->doc) return 0;
        entry = &localities[end_count++];
        entry->end = end;
        entry->before = FLOAT0(end, "locality");
        if (!isfinite(entry->before)) return 0;
        if (CHAR1(selected_ends, "containsObject:", end)) ++selected_count;
    }
    if (selected_count != UINT0(selected_ends, "count")) return 0;
    if (apply) VOID1(plan->canvas, "calculateKilometrePoints:", NULL);
    if (g_alert_triggered || !doc_is_live(plan->doc) || SEND0(app, "currentDocument") != plan->doc ||
        SEND0(app, "currentDocView") != plan->canvas || SEND0(plan->canvas, "graphicViews") != plan->views ||
        UINT0(plan->views, "count") != view_count || SEND0(plan->doc, "graphicArray") != graphics ||
        !worksheet_transform_topology(graphics, plan->model_class, &topology_after) || topology_after != topology_before)
        return 0;
    after = worksheet_selection_snapshot(plan);
    if (!after || !CHAR1(before, "isEqualToArray:", after)) return 0;
    for (index = 0; index < end_count; ++index) {
        RbWorksheetLocality *entry = &localities[index];
        entry->after = FLOAT0(entry->end, "locality");
        if (observe_float_bits(entry->before) == observe_float_bits(entry->after)) continue;
        if (!apply || edge_count < 2u || entry->before != RB_UNSET_KILOMETRE || !isfinite(entry->after) ||
            !CHAR1(selected_ends, "containsObject:", entry->end)) return 0;
        ++change_count;
    }
    /* The original OTEndModel setter only stores the float. Mark a confirmed change for normal Save. */
    if (change_count && !dirty) VOID0(plan->doc, "dirty");
    if ((CHAR0(plan->doc, "isDirty") != 0) != (dirty || change_count != 0u)) return 0;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, "calculateKilometrePoints:");
    rb_jbuf_key(&ctx->response, "original_action_called", 1); rb_jbuf_bool(&ctx->response, apply);
    rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "selected_edge_ids", 1); worksheet_selection_write_ids(&ctx->response, edges);
    rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, dirty);
    rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, dirty || change_count != 0u);
    rb_jbuf_key(&ctx->response, "changes", 1); rb_jbuf_char(&ctx->response, '[');
    for (index = 0; index < end_count; ++index) {
        const RbWorksheetLocality *entry = &localities[index];
        if (observe_float_bits(entry->before) == observe_float_bits(entry->after)) continue;
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "end_id", 0);
        rb_jbuf_int(&ctx->response, INT0(entry->end, "identification"));
        rb_jbuf_key(&ctx->response, "after_km", 1); rb_jbuf_double(&ctx->response, entry->after);
        rb_jbuf_key(&ctx->response, "after_f32_bits", 1);
        rb_jbuf_uint(&ctx->response, observe_float_bits(entry->after));
        rb_jbuf_char(&ctx->response, '}');
        if (--change_count) rb_jbuf_char(&ctx->response, ',');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return 1;
}

static void handle_worksheet_kilometration(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    int apply = action && !strcmp(action, "apply"), success = 0;
    char code[64], message[160];
    RbDocSlot *slot;
    RbWorksheetSelectionPlan plan = {0};
    Class end_class = g_lookup("OTEndModel");
    Id app, graphics, before, edges, ends;
    unsigned count;
    RbWorksheetLocality *localities;
    if (!action || (!apply && strcmp(action, "inspect")) || (apply && !expected) ||
        ctx->params->count != 3u + (expected != NULL)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Inspect the worksheet selection or apply to exact ordered graphic IDs");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    plan.views = SEND0(plan.canvas, "graphicViews");
    plan.model_class = g_lookup("OTGraphicModel");
    plan.view_class = g_lookup("OTGraphicView");
    graphics = SEND0(plan.doc, "graphicArray");
    if (!app || !graphics || !plan.views || !end_class || !plan.model_class || !plan.view_class ||
        !observe_exact_class(plan.canvas, g_lookup("OTDocView")) ||
        SEND0(app, "currentDocument") != plan.doc || SEND0(app, "currentDocView") != plan.canvas ||
        (count = UINT0(graphics, "count")) > RB_SELECTION_MAX_CANVAS_VIEWS) goto unavailable;
    before = worksheet_selection_snapshot(&plan);
    if (!before || UINT0(before, "count") > RB_MAX_BATCH_IDS) goto unavailable;
    if (!worksheet_selection_matches_input(before, expected)) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED", "The original ordered worksheet selection changed");
        return;
    }
    edges = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", UINT0(before, "count"));
    ends = worksheet_selection_make_set();
    if (!edges || !ends || !worksheet_kilometration_selected_ends(&plan, before, edges, ends, end_class)) goto unavailable;
    localities = (RbWorksheetLocality *)HeapAlloc(GetProcessHeap(), 0, sizeof(*localities) * (count ? count : 1u));
    if (!localities) goto unavailable;
    __try {
        success = worksheet_kilometration_run(ctx, slot, app, &plan, graphics, count, before, edges, ends,
                                             apply, end_class, localities);
    } __finally {
        HeapFree(GetProcessHeap(), 0, localities);
    }
    if (success) return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_KILOMETRATION_UNVERIFIED",
                     "The original worksheet selection, endpoint locality or geometry could not be verified");
}
