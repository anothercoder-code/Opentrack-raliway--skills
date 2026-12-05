/* Select using the same width/height intersection and view actions as the stock drag path. */
typedef enum {
    RB_REGION_REPLACE, RB_REGION_ADD, RB_REGION_REMOVE, RB_REGION_ALL, RB_REGION_CLEAR
} RbWorksheetRegionMode;

static int worksheet_region_init(RbWorksheetSelectionPlan *plan)
{
    plan->expected = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 16u);
    plan->expected_set = worksheet_selection_make_set();
    plan->expected_ids = worksheet_selection_make_set();
    return plan->expected && plan->expected_set && plan->expected_ids;
}

static int worksheet_region_rectangle(const RbJsonValue *value, RbWorksheetCanvasRect *rect)
{
    double coordinates[4];
    unsigned i;
    if (!value || value->type != RB_JSON_ARRAY || value->count != 4u) return 0;
    for (i = 0; i < 4; ++i) {
        if (!rb_json_as_double(value->items[i], &coordinates[i]) ||
            !isfinite(coordinates[i]) || fabs(coordinates[i]) > 10000000.0) return 0;
    }
    rect->x = (float)fmin(coordinates[0], coordinates[2]);
    rect->y = (float)fmin(coordinates[1], coordinates[3]);
    rect->width = (float)fmax(coordinates[0], coordinates[2]) - rect->x;
    rect->height = (float)fmax(coordinates[1], coordinates[3]) - rect->y;
    return rect->width > 0.0f && rect->height > 0.0f;
}

static int worksheet_region_hit(Id view, const RbWorksheetCanvasRect *rect, int *hit)
{
    RbWorksheetCanvasRect frame = {0};
    ULONG_PTR result = (ULONG_PTR)&frame;
    if (!view || (result & 0x80000000u)) return 0;
    ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(result | 0x80000000u, view, SEL("frame"));
    if (!isfinite(frame.x) || !isfinite(frame.y) || !isfinite(frame.width) || !isfinite(frame.height)) return 0;
    *hit = frame.width > 0.0f && frame.height > 0.0f &&
           frame.x < rect->x + rect->width && rect->x < frame.x + frame.width &&
           frame.y < rect->y + rect->height && rect->y < frame.y + frame.height;
    return 1;
}

static int worksheet_region_remove_model(RbWorksheetSelectionPlan *removed, Id model)
{
    Id view = model ? SEND0(model, "graphicView") : NULL;
    return !view || !CHAR0(view, "isSelected") || worksheet_selection_add(removed, view);
}

static int worksheet_region_expand_removals(RbWorksheetSelectionPlan *removed)
{
    unsigned i;
    for (i = 0; i < UINT0(removed->expected, "count"); ++i) {
        Id view = AT(removed->expected, i), model;
        if (!CHAR0(view, "isEndView")) continue;
        /* OTEndView.deselect removes the paired End, signal and measuring
         * instrument. Its removal does not deselect adjoining tracks. */
        model = SEND0(view, "graphicModel");
        if (!worksheet_region_remove_model(removed, SEND0(model, "related")) ||
            !worksheet_region_remove_model(removed, SEND0(model, "getSignal")) ||
            !worksheet_region_remove_model(removed, SEND0(model, "measuringInstrument"))) return 0;
    }
    return 1;
}

static void handle_worksheet_region_selection(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *kind = rb_json_as_string(rb_json_get(ctx->params, "mode"));
    const RbJsonValue *rect_value = rb_json_get(ctx->params, "rectangle");
    const RbJsonValue *expected_before = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *expected_hits = rb_json_get(ctx->params, "expected_hit_graphic_ids");
    RbWorksheetSelectionPlan plan = {0}, hit_plan, changed;
    RbWorksheetCanvasRect rect = {0};
    Class model_class = g_lookup("OTGraphicModel");
    Id controller, graphics, initial, after;
    RbDocSlot *slot;
    RbWorksheetRegionMode mode;
    char code[64], message[160];
    ULONGLONG stamp, final_stamp;
    int apply, region, dirty, topo;
    unsigned n, i;
    if (!ctx->params || !action || !kind) goto invalid;
    apply = !strcmp(action, "apply");
    if ((!apply && strcmp(action, "inspect")) ||
        ctx->params->count != (unsigned)(3 + !!rect_value + !!expected_before + !!expected_hits)) goto invalid;
    if (!strcmp(kind, "replace")) mode = RB_REGION_REPLACE;
    else if (!strcmp(kind, "add")) mode = RB_REGION_ADD;
    else if (!strcmp(kind, "remove")) mode = RB_REGION_REMOVE;
    else if (!strcmp(kind, "all")) mode = RB_REGION_ALL;
    else if (!strcmp(kind, "clear")) mode = RB_REGION_CLEAR;
    else goto invalid;
    region = mode <= RB_REGION_REMOVE;
    if ((region && !worksheet_region_rectangle(rect_value, &rect)) || (!region && (rect_value || expected_hits)) ||
        (apply && (!expected_before || (region && !expected_hits)))) goto invalid;

    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    controller = get_controller();
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    graphics = SEND0(plan.doc, "graphicArray");
    if (!controller || !graphics || !model_class || !observe_exact_class(plan.canvas, g_lookup("OTDocView")) ||
        SEND0(controller, "currentDocument") != plan.doc || SEND0(controller, "currentDocView") != plan.canvas)
        goto unavailable;
    plan.views = SEND0(plan.canvas, "graphicViews");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = model_class;
    if (!plan.views || !plan.view_class || (n = UINT0(plan.views, "count")) > RB_SELECTION_MAX_CANVAS_VIEWS)
        goto unavailable;
    initial = worksheet_selection_snapshot(&plan);
    if (!initial || !worksheet_transform_topology(graphics, model_class, &stamp) || !worksheet_region_init(&plan))
        goto unavailable;
    if (!worksheet_selection_matches_input(initial, expected_before)) goto stale;
    dirty = CHAR0(plan.doc, "isDirty") != 0;
    topo = CHAR0(plan.doc, "isDirtyTopo") != 0;

    hit_plan = changed = plan;
    if (!worksheet_region_init(&hit_plan) || !worksheet_region_init(&changed)) goto unavailable;
    if (region) {
        for (i = n; i; --i) {
            Id view = AT(plan.views, i - 1u);
            int hit;
            if (!worksheet_region_hit(view, &rect, &hit)) goto unavailable;
            if (hit && !worksheet_selection_add(&hit_plan, view)) goto unavailable;
        }
        if (!worksheet_selection_matches_input(hit_plan.expected, expected_hits)) goto stale;
    } else if (mode == RB_REGION_ALL) {
        for (i = 0; i < n; ++i) if (!worksheet_selection_add(&hit_plan, AT(plan.views, i))) goto unavailable;
    }

    for (i = 0; i < UINT0(hit_plan.expected, "count"); ++i) {
        Id view = AT(hit_plan.expected, i);
        if (mode == RB_REGION_REMOVE && !CHAR0(view, "isSelected")) continue;
        if (!worksheet_selection_add(&changed, view)) goto unavailable;
    }
    if (mode == RB_REGION_REMOVE ? !worksheet_region_expand_removals(&changed) : !worksheet_selection_add_attached(&changed))
        goto unavailable;
    if (mode == RB_REGION_ADD || mode == RB_REGION_ALL || mode == RB_REGION_REMOVE) {
        for (i = 0; i < UINT0(initial, "count"); ++i) {
            Id view = AT(initial, i);
            if (mode == RB_REGION_REMOVE && CHAR1(changed.expected_set, "containsObject:", view)) continue;
            if (!worksheet_selection_add(&plan, view)) goto unavailable;
        }
    }
    if (mode == RB_REGION_ADD || mode == RB_REGION_REPLACE || mode == RB_REGION_ALL) {
        for (i = 0; i < UINT0(changed.expected, "count"); ++i)
            if (!worksheet_selection_add(&plan, AT(changed.expected, i))) goto unavailable;
    }

    if (apply) {
        if (mode == RB_REGION_CLEAR || mode == RB_REGION_REPLACE) VOID0(plan.canvas, "deselectAllWithRedraw");
        if (mode == RB_REGION_ALL) {
            VOID0(plan.canvas, "selectAll");
        } else if (region) {
            for (i = 0; i < UINT0(hit_plan.expected, "count"); ++i) {
                Id view = AT(hit_plan.expected, i);
                if (mode == RB_REGION_REMOVE) {
                    if (CHAR0(view, "isSelected")) VOID0(view, "deselect");
                } else {
                    VOID0(view, "select");
                    VOID0(view, "invalidateFrame");
                }
            }
        }
        VOID0(plan.canvas, "updateFrame");
        VOID0(controller, "updateInspector");
    }
    after = worksheet_selection_snapshot(&plan);
    if (!after || !doc_is_live(plan.doc) || SEND0(controller, "currentDocument") != plan.doc ||
        SEND0(controller, "currentDocView") != plan.canvas || SEND0(plan.canvas, "graphicViews") != plan.views ||
        SEND0(plan.doc, "graphicArray") != graphics || !worksheet_transform_topology(graphics, model_class, &final_stamp) ||
        final_stamp != stamp || (CHAR0(plan.doc, "isDirty") != 0) != dirty ||
        (CHAR0(plan.doc, "isDirtyTopo") != 0) != topo ||
        (apply ? !worksheet_selection_verify(&plan, after) : !CHAR1(initial, "isEqualToArray:", after))) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REGION_READBACK_MISMATCH",
                         "The resulting native selection, active worksheet, or unchanged topology could not be verified");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "mode", 1); rb_jbuf_str(&ctx->response, kind);
    rb_jbuf_key(&ctx->response, "before_selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, initial);
    rb_jbuf_key(&ctx->response, "hit_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, hit_plan.expected);
    rb_jbuf_key(&ctx->response, "predicted_selected_graphic_ids", 1);
    worksheet_selection_write_ids(&ctx->response, plan.expected);
    rb_jbuf_key(&ctx->response, "after_selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "railway_topology_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use an explicit region or whole-canvas selection operation and the inspected IDs when applying");
    return;
stale:
    write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED",
                     "The initial selection or ordered frame-intersection IDs changed");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REGION_UNAVAILABLE",
                     "Use the exact active worksheet with original frame and selection identities");
}

