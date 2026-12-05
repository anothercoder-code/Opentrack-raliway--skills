/* Format > Bring to Front / Send to Back on the exact active worksheet. */
#define RB_LAYER_MAX_OBJECTS 2048u

static unsigned worksheet_layer_index(Id array, Id object)
{
    unsigned index, count = UINT0(array, "count");
    for (index = 0; index < count && AT(array, index) != object; ++index) {}
    return index;
}

static int worksheet_layer_move(Id array, unsigned index, Id object, int front)
{
    if (index >= UINT0(array, "count") || AT(array, index) != object) return 0;
    VOID_INT(array, "removeObjectAtIndex:", (int)index);
    if (front) VOID1(array, "addObject:", object);
    else ((void (__cdecl *)(Id, Sel, Id, unsigned))g_objc_send)(array, SEL("insertObject:atIndex:"), object, 0u);
    return 1;
}

static int worksheet_layer_same_members_in_order(Id left, Id right)
{
    unsigned i, count;
    if (!left || !right || (count = UINT0(left, "count")) != UINT0(right, "count")) return 0;
    for (i = 0; i < count; ++i) if (AT(left, i) != AT(right, i)) return 0;
    return 1;
}

static int worksheet_layer_model_order_matches(Id array, const RbJsonValue *ids)
{
    unsigned i, count = UINT0(array, "count");
    if (!ids || ids->type != RB_JSON_ARRAY || ids->count != count) return 0;
    for (i = 0; i < count; ++i) {
        int id;
        if (!rb_json_as_int(ids->items[i], &id) || INT0(AT(array, i), "identification") != id) return 0;
    }
    return 1;
}

static void worksheet_layer_write_models(RbJsonBuf *out, Id array)
{
    unsigned i, count = UINT0(array, "count");
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, INT0(AT(array, i), "identification"));
    }
    rb_jbuf_char(out, ']');
}

static void handle_worksheet_layer_order(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *placement = rb_json_as_string(rb_json_get(ctx->params, "placement"));
    const RbJsonValue *expected_selection = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *expected_order = rb_json_get(ctx->params, "expected_graphic_order");
    RbJsonBuf *out = &ctx->response;
    RbWorksheetSelectionPlan plan = {0};
    RbDocSlot *slot;
    Class arrays;
    Id app, graphics, view_array, subviews, selection, selected, sim;
    Id before, models, views, actual_subviews, seen, movable, ignored;
    unsigned i, count, view_count;
    int front, apply, expected_dirty = 0, dirty, topology_dirty, blocked_index = -1, blocked_view = -1, blocked_selection = -1;
    int changed, safe, sim_state;
    const char *failure_detail;
    char code[64], message[192];

    if (!ctx->params || !action || !placement ||
        (strcmp(action, "inspect") && strcmp(action, "apply")) ||
        (strcmp(placement, "front") && strcmp(placement, "back"))) goto invalid;
    front = !strcmp(placement, "front");
    apply = !strcmp(action, "apply");
    if (ctx->params->count != (apply ? 6u : 3u) ||
        (apply && (!expected_selection || expected_selection->type != RB_JSON_ARRAY ||
         !expected_selection->count || expected_selection->count > RB_LAYER_MAX_OBJECTS ||
         !expected_order || expected_order->type != RB_JSON_ARRAY || expected_order->count > RB_LAYER_MAX_OBJECTS ||
         !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &expected_dirty)))) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(out, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = g_lookup("OTGraphicModel");
    plan.views = view_array = SEND0(plan.canvas, "graphicViews");
    graphics = SEND0(plan.doc, "graphicArray");
    subviews = SEND0(plan.canvas, "subviews");
    arrays = g_lookup("NSMutableArray");
    sim = active_simulation();
    failure_detail = "The reviewed worksheet is not the active original document and canvas";
    if (!worksheet_transfer_active(app, &plan)) goto unavailable;
    failure_detail = "The active simulation is not an original OTSim";
    if (sim && !observe_exact_class(sim, g_lookup("OTSim"))) goto unavailable;
    sim_state = sim ? observe_state(sim) : 0;
    if (sim_state != 0 && sim_state != 3) {
        _snprintf_s(message, sizeof(message), _TRUNCATE, "Format requires an idle editor, current simulation state is %d", sim_state);
        failure_detail = message;
        goto unavailable;
    }
    failure_detail = "The original graphic, graphic-view, or canvas-subview array is absent or exceeds the supported count";
    if (!plan.view_class || !plan.model_class || !arrays || !graphics || !view_array || !subviews ||
        UINT0(graphics, "count") > RB_LAYER_MAX_OBJECTS || UINT0(view_array, "count") > RB_LAYER_MAX_OBJECTS ||
        UINT0(subviews, "count") > RB_LAYER_MAX_OBJECTS) goto unavailable;
    dirty = CHAR0(plan.doc, "isDirty") != 0;
    topology_dirty = CHAR0(plan.doc, "isDirtyTopo") != 0;
    selection = worksheet_selection_snapshot(&plan);
    count = selection ? UINT0(selection, "count") : 0u;
    failure_detail = "The original selection is invalid or exceeds the supported count";
    if (!selection || count > RB_LAYER_MAX_OBJECTS) goto unavailable;
    if (apply && (!worksheet_selection_matches_input(selection, expected_selection) || expected_dirty != dirty ||
                  !worksheet_layer_model_order_matches(graphics, expected_order))) {
        write_error_json(out, ctx->id_val, "WORKSHEET_LAYER_REVIEW_MISMATCH",
                         "Review the exact original selection, saved graphic order and dirty state again");
        return;
    }
    if (apply && !CHAR0(app, "versionAllowsSaving")) {
        write_error_json(out, ctx->id_val, "NATIVE_OPERATION_UNLICENSED", "The original session does not allow saving");
        return;
    }

    before = SEND1(g_lookup("NSArray"), "arrayWithArray:", graphics);
    models = SEND1(arrays, "arrayWithArray:", graphics);
    views = SEND1(arrays, "arrayWithArray:", view_array);
    actual_subviews = SEND1(arrays, "arrayWithArray:", subviews);
    movable = SEND_UINT(arrays, "arrayWithCapacity:", count);
    ignored = SEND_UINT(arrays, "arrayWithCapacity:", count);
    seen = worksheet_selection_make_set();
    failure_detail = "Original Foundation could not allocate the graphic order, view order or selection review arrays";
    if (!before || !models || !views || !actual_subviews || !movable || !ignored || !seen) goto unavailable;
    view_count = UINT0(view_array, "count");
    for (i = 0; i < view_count; ++i) {
        Id view = AT(view_array, i);
        int id;
        if (!worksheet_selection_view_id(&plan, view, &id) || CHAR1(seen, "containsObject:", view)) {
            _snprintf_s(message, sizeof(message), _TRUNCATE,
                        "Original graphic view index %u has an invalid ownership chain or a duplicate view", i);
            failure_detail = message;
            goto unavailable;
        }
        VOID1(seen, "addObject:", view);
    }
    for (i = 0; i < count; ++i) {
        Id view = AT(selection, i), model = SEND0(view, "graphicModel");
        failure_detail = "A selected view is absent from the original graphic-view array or has no Format predicate";
        if (!CHAR1(seen, "containsObject:", view) ||
            !CHAR1(view, "respondsToSelector:", SEL("isArrangableFrontBack"))) goto unavailable;
        if (!CHAR0(view, "isArrangableFrontBack")) {
            VOID1(ignored, "addObject:", view);
            continue;
        }
        VOID1(movable, "addObject:", view);
        if (!worksheet_layer_move(models, worksheet_layer_index(models, model), model, front) ||
            !worksheet_layer_move(actual_subviews, worksheet_layer_index(actual_subviews, view), view, front)) {
            _snprintf_s(message, sizeof(message), _TRUNCATE,
                        "Selected graphic %d is missing from the original graphic array or canvas subviews", INT0(model, "identification"));
            failure_detail = message;
            goto unavailable;
        }
        /* 1.7 indexes gList by the selection offset, even when the object at
           that offset is a different view. Refuse before calling the menu. */
        if (blocked_index < 0 && !worksheet_layer_move(views, i, view, front)) {
            blocked_index = (int)i;
            blocked_selection = INT0(model, "identification");
            if (i < view_count) blocked_view = INT0(SEND0(AT(views, i), "graphicModel"), "identification");
        }
    }
    safe = count != 0 && blocked_index < 0;
    changed = !worksheet_layer_same_members_in_order(before, models);
    if (apply && !safe) {
        _snprintf_s(message, sizeof(message), _TRUNCATE,
                   "Original Format would remove view %d at selection index %d while moving %d",
                   blocked_view, blocked_index, blocked_selection);
        write_error_json(out, ctx->id_val, "WORKSHEET_LAYER_NATIVE_VIEW_INDEX_CONFLICT", message);
        return;
    }
    if (apply) {
        ++g_policy.world_epoch;
        VOID1(app, front ? "bringToFront:" : "sendToBack:", NULL);
        selected = worksheet_selection_snapshot(&plan);
        if (g_alert_triggered || !worksheet_transfer_active(app, &plan) ||
            SEND0(plan.doc, "graphicArray") != graphics || SEND0(plan.canvas, "graphicViews") != view_array)
            failure_detail = "The original Format action ran but detached the original canvas or opened an alert";
        else if (!worksheet_layer_same_members_in_order(graphics, models))
            failure_detail = "The original Format action ran but its saved graphic order differs from review";
        else if (!worksheet_layer_same_members_in_order(view_array, views))
            failure_detail = "The original Format action ran but its graphic-view array differs from review";
        else if (!worksheet_layer_same_members_in_order(SEND0(plan.canvas, "subviews"), actual_subviews))
            failure_detail = "The original Format action ran but its canvas subview stacking differs from review";
        else if (!worksheet_layer_same_members_in_order(selected, selection) || !CHAR0(plan.doc, "isDirty") ||
                 (CHAR0(plan.doc, "isDirtyTopo") != 0) != topology_dirty)
            failure_detail = "The original Format action ran but its selection or worksheet dirty state differs from review";
        else failure_detail = NULL;
        if (failure_detail) {
            write_error_json(out, ctx->id_val, "WORKSHEET_LAYER_RESULT_UNVERIFIED", failure_detail);
            return;
        }
    }

    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "doc_handle", 0); rb_jbuf_uint(out, slot->handle_id);
    rb_jbuf_key(out, "doc_epoch", 1); rb_jbuf_uint(out, slot->doc_epoch);
    rb_jbuf_key(out, "action", 1); rb_jbuf_str(out, action);
    rb_jbuf_key(out, "placement", 1); rb_jbuf_str(out, placement);
    rb_jbuf_key(out, "safe_to_apply", 1); rb_jbuf_bool(out, safe);
    rb_jbuf_key(out, "native_dispatched", 1); rb_jbuf_bool(out, apply);
    rb_jbuf_key(out, "dirty_before", 1); rb_jbuf_bool(out, dirty);
    rb_jbuf_key(out, "dirty_after", 1); rb_jbuf_bool(out, apply || dirty);
    rb_jbuf_key(out, "topology_dirty", 1); rb_jbuf_bool(out, topology_dirty);
    rb_jbuf_key(out, "predicted_order_change", 1); rb_jbuf_bool(out, changed);
    rb_jbuf_key(out, "selected_graphic_ids", 1); worksheet_selection_write_ids(out, selection);
    rb_jbuf_key(out, "arranged_graphic_ids", 1); worksheet_selection_write_ids(out, movable);
    rb_jbuf_key(out, "ignored_graphic_ids", 1); worksheet_selection_write_ids(out, ignored);
    rb_jbuf_key(out, "graphic_order_before", 1); worksheet_layer_write_models(out, before);
    rb_jbuf_key(out, "predicted_graphic_order", 1); worksheet_layer_write_models(out, models);
    rb_jbuf_key(out, "graphic_order_after", 1); worksheet_layer_write_models(out, graphics);
    rb_jbuf_key(out, "view_order_after", 1); worksheet_selection_write_ids(out, view_array);
    if (blocked_index >= 0) {
        rb_jbuf_key(out, "blocked_selection_index", 1); rb_jbuf_int(out, blocked_index);
        rb_jbuf_key(out, "blocked_selection_id", 1); rb_jbuf_int(out, blocked_selection);
        rb_jbuf_key(out, "blocking_view_id", 1); rb_jbuf_int(out, blocked_view);
    }
    end_ok_json(out);
    return;
unavailable:
    write_error_json(out, ctx->id_val, "WORKSHEET_LAYER_UNAVAILABLE", failure_detail);
    return;
invalid:
    write_error_json(out, ctx->id_val, "INVALID_PARAMS",
                     "Inspect front or back, then apply with the reviewed ordered selection, graphic order and dirty state");
}
