/* Direct stock Edit > Shift+Delete contraction of a selected double vertex. */
typedef struct {
    Id canvas;
    int invoked;
} RbShiftDeleteCall;

static void native_delete_with_shift_invoke(void *raw)
{
    RbShiftDeleteCall *call = (RbShiftDeleteCall *)raw;
    VOID1(call->canvas, "deleteWithShift:", NULL);
    call->invoked = 1;
}

static void native_delete_with_shift_write_edge(RbJsonBuf *out, Id edge)
{
    Id end1 = SEND0(edge, "end1");
    Id end2 = SEND0(edge, "end2");
    float grad = FLOAT0(edge, "gradient");
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "edge_id", 0); rb_jbuf_int(out, INT0(edge, "identification"));
    rb_jbuf_key(out, "end1_id", 1); rb_jbuf_int(out, end1 ? INT0(end1, "identification") : -1);
    rb_jbuf_key(out, "end2_id", 1); rb_jbuf_int(out, end2 ? INT0(end2, "identification") : -1);
    rb_jbuf_key(out, "length", 1); rb_jbuf_int(out, INT0(edge, "length"));
    rb_jbuf_key(out, "gradient", 1); rb_jbuf_double(out, (double)grad);
    rb_jbuf_key(out, "gradient_f32_bits", 1); rb_jbuf_uint(out, observe_float_bits(grad));
    rb_jbuf_char(out, '}');
}

static int native_delete_with_shift_collect_edge_ids(Id doc, int *ids, unsigned cap, unsigned *count_out)
{
    Id graphics = SEND0(doc, "graphicArray");
    Class edge_class = g_lookup("OTEdgeModel");
    unsigned i, n, out = 0;
    if (!graphics || !edge_class) return 0;
    n = UINT0(graphics, "count");
    if (n > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
    for (i = 0; i < n; ++i) {
        Id obj = AT(graphics, i);
        if (obj && CHAR1(obj, "isKindOfClass:", edge_class)) {
            if (out >= cap) return 0;
            ids[out++] = INT0(obj, "identification");
        }
    }
    *count_out = out;
    return 1;
}

static int native_delete_with_shift_id_in(const int *ids, unsigned count, int target)
{
    unsigned i;
    for (i = 0; i < count; ++i) {
        if (ids[i] == target) return 1;
    }
    return 0;
}

static void handle_native_delete_with_shift(RbExecCtx *ctx)
{
    const RbJsonValue *params = ctx->params;
    const char *action = rb_json_as_string(rb_json_get(params, "action"));
    const RbJsonValue *expected = rb_json_get(params, "expected_selected_ids");
    RbDocSlot *slot;
    RbWorksheetSelectionPlan sel;
    Id app, doc, canvas, before, selected, end0 = NULL, end1 = NULL;
    Id e0a, e0b, e1a, e1b, sig0, sig1;
    char code[48], message[160];
    int apply, dirty_before, topo_before, cons0, cons1, id0, id1;
    int deg0, deg1;
    int *before_edges = NULL;
    unsigned before_edge_count = 0, before_count = 0, end_count = 0, i;
    Class end_class = g_lookup("OTEndModel");
    Class edge_class = g_lookup("OTEdgeModel");

    if (!params || !action || !expected || expected->type != RB_JSON_ARRAY ||
        expected->count < 2u || expected->count > 8u || params->count != 3u) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Supply doc_handle, action (inspect or apply), and 2..8 expected_selected_ids");
        return;
    }
    apply = strcmp(action, "apply") == 0;
    if (!apply && strcmp(action, "inspect") != 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "action must be inspect or apply");
        return;
    }
    slot = resolve_live_doc(params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    canvas = doc ? SEND0(doc, "documentView") : NULL;
    if (!app || !end_class || !edge_class || !observe_exact_class(doc, g_lookup("OTDocument")) ||
        !observe_exact_class(canvas, g_lookup("OTDocView")) ||
        SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != canvas) {
        write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_UNAVAILABLE",
                         "Use an active original worksheet in the owned editing session");
        return;
    }
    if (apply && !CHAR0(app, "isLicensed")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "Original worksheet mutation requires an authorized editor session");
        return;
    }

    memset(&sel, 0, sizeof(sel));
    sel.doc = doc;
    sel.canvas = canvas;
    sel.views = SEND0(canvas, "graphicViews");
    sel.model_class = g_lookup("OTGraphicModel");
    sel.view_class = g_lookup("OTGraphicView");
    selected = SEND0(canvas, "selectedGraphicViews");
    if (!sel.views || !sel.model_class || !sel.view_class || !selected ||
        !(before = worksheet_selection_snapshot(&sel))) {
        write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_UNAVAILABLE",
                         "Could not inspect current worksheet selection");
        return;
    }
    before_count = UINT0(before, "count");
    if (!worksheet_selection_matches_input(before, expected) || before_count < 2u || before_count > 8u) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED",
                         "The original ordered worksheet selection does not match expected_selected_ids");
        return;
    }
    for (i = 0; i < before_count; ++i) {
        Id view = AT(before, i);
        if (CHAR0(view, "isEndView")) {
            if (end_count == 0u) end0 = SEND0(view, "graphicModel");
            else if (end_count == 1u) end1 = SEND0(view, "graphicModel");
            ++end_count;
        } else if (!CHAR0(view, "isEdgeView") && !CHAR0(view, "isSignalView")) {
            write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_NOT_DOUBLE_VERTEX",
                             "Selected graphics must contain only two paired non-connector Ends and their incident Edges/Signals");
            return;
        }
    }
    if (end_count != 2u) {
        write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_NOT_DOUBLE_VERTEX",
                         "Selected graphics must be two paired non-connector End views");
        return;
    }
    if (!end0 || !end1 || !CHAR1(end0, "isKindOfClass:", end_class) || !CHAR1(end1, "isKindOfClass:", end_class) ||
        CHAR0(end0, "isConnModel") || CHAR0(end1, "isConnModel") ||
        SEND0(end0, "related") != end1 || SEND0(end1, "related") != end0) {
        write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_NOT_DOUBLE_VERTEX",
                         "Selected Ends must form a paired non-connector double vertex");
        return;
    }

    id0 = INT0(end0, "identification");
    id1 = INT0(end1, "identification");
    e0a = SEND0(end0, "getFirstEdge");
    e0b = SEND0(end0, "getSecondEdge");
    e1a = SEND0(end1, "getFirstEdge");
    e1b = SEND0(end1, "getSecondEdge");
    sig0 = SEND0(end0, "getSignal");
    sig1 = SEND0(end1, "getSignal");
    for (i = 0; i < before_count; ++i) {
        Id view = AT(before, i);
        if (CHAR0(view, "isEdgeView")) {
            Id model = SEND0(view, "graphicModel");
            if (!model || (model != e0a && model != e0b && model != e1a && model != e1b)) {
                write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_NOT_DOUBLE_VERTEX",
                                 "Selected Edge is not incident to the selected double vertex");
                return;
            }
        } else if (CHAR0(view, "isSignalView")) {
            Id model = SEND0(view, "graphicModel");
            if (!model || (model != sig0 && model != sig1)) {
                write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_NOT_DOUBLE_VERTEX",
                                 "Selected Signal is not attached to the selected double vertex");
                return;
            }
        }
    }
    deg0 = e0a ? (e0b ? 2 : 1) : 0;
    deg1 = e1a ? (e1b ? 2 : 1) : 0;
    cons0 = CHAR1(doc, "routeConsequencesByShiftDeletionOf:", end0) != 0;
    cons1 = CHAR1(doc, "routeConsequencesByShiftDeletionOf:", end1) != 0;
    dirty_before = CHAR0(doc, "isDirty") != 0;
    topo_before = CHAR0(doc, "isDirtyTopo") != 0;

    if (!apply) {
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
        rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
        rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, action);
        rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, "deleteWithShift:");
        rb_jbuf_key(&ctx->response, "original_action_called", 1); rb_jbuf_bool(&ctx->response, 0);
        rb_jbuf_key(&ctx->response, "end_ids", 1);
        rb_jbuf_char(&ctx->response, '['); rb_jbuf_int(&ctx->response, id0); rb_jbuf_char(&ctx->response, ','); rb_jbuf_int(&ctx->response, id1); rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "side_degrees", 1);
        rb_jbuf_char(&ctx->response, '['); rb_jbuf_int(&ctx->response, deg0); rb_jbuf_char(&ctx->response, ','); rb_jbuf_int(&ctx->response, deg1); rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "route_consequences", 1); rb_jbuf_bool(&ctx->response, cons0 || cons1);
        rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, dirty_before);
        rb_jbuf_key(&ctx->response, "topology_dirty_before", 1); rb_jbuf_bool(&ctx->response, topo_before);
        end_ok_json(&ctx->response);
        return;
    }

    if (cons0 || cons1) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_ROUTE_CONSEQUENCES",
                         "Stock routeConsequencesByShiftDeletionOf: returned true; refusing to invoke askRouteConsequences modal");
        return;
    }
    if (deg0 < 1 || deg1 < 1) {
        write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_UNSUPPORTED_DEGREE",
                         "Both paired ends must have at least one attached edge for Shift+Delete contraction");
        return;
    }

    before_edges = (int *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, RB_SELECTION_MAX_CANVAS_VIEWS * sizeof(int));
    if (!before_edges || !native_delete_with_shift_collect_edge_ids(doc, before_edges, RB_SELECTION_MAX_CANVAS_VIEWS, &before_edge_count)) {
        if (before_edges) HeapFree(GetProcessHeap(), 0, before_edges);
        write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_UNAVAILABLE",
                         "Could not snapshot existing edges before Shift+Delete");
        return;
    }

    {
        RbShiftDeleteCall call;
        int invocation = -1;
        call.canvas = canvas;
        call.invoked = 0;
        g_alert_triggered = 0;
        ++g_policy.world_epoch;
        __try {
            invocation = rb_exception_invoke(native_delete_with_shift_invoke, &call, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invocation = -1;
        }
        if (invocation != 1 || !call.invoked || g_alert_triggered || !doc_is_live(doc) ||
            SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != canvas) {
            HeapFree(GetProcessHeap(), 0, before_edges);
            write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_FAILED",
                             g_alert_triggered ? "Original deleteWithShift: triggered an alert panel" :
                                                 "Original deleteWithShift: failed or left the document invalid");
            return;
        }
    }

    {
        Id graphics = SEND0(doc, "graphicArray");
        unsigned gcount = graphics ? UINT0(graphics, "count") : 0u;
        int *after_edges = (int *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, RB_SELECTION_MAX_CANVAS_VIEWS * sizeof(int));
        unsigned after_edge_count = 0;
        int comma;
        if (!after_edges || !native_delete_with_shift_collect_edge_ids(doc, after_edges, RB_SELECTION_MAX_CANVAS_VIEWS, &after_edge_count)) {
            if (after_edges) HeapFree(GetProcessHeap(), 0, after_edges);
            HeapFree(GetProcessHeap(), 0, before_edges);
            write_error_json(&ctx->response, ctx->id_val, "SHIFT_DELETE_READBACK_FAILED",
                             "Could not read back worksheet edges after deleteWithShift:");
            return;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
        rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, g_policy.world_epoch);
        rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, action);
        rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, "deleteWithShift:");
        rb_jbuf_key(&ctx->response, "original_action_called", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "removed_end_ids", 1);
        rb_jbuf_char(&ctx->response, '['); rb_jbuf_int(&ctx->response, id0); rb_jbuf_char(&ctx->response, ','); rb_jbuf_int(&ctx->response, id1); rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "side_degrees", 1);
        rb_jbuf_char(&ctx->response, '['); rb_jbuf_int(&ctx->response, deg0); rb_jbuf_char(&ctx->response, ','); rb_jbuf_int(&ctx->response, deg1); rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "removed_edge_ids", 1);
        rb_jbuf_char(&ctx->response, '[');
        comma = 0;
        for (i = 0; i < before_edge_count; ++i) {
            if (!native_delete_with_shift_id_in(after_edges, after_edge_count, before_edges[i])) {
                if (comma) rb_jbuf_char(&ctx->response, ',');
                comma = 1;
                rb_jbuf_int(&ctx->response, before_edges[i]);
            }
        }
        rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "created_edges", 1);
        rb_jbuf_char(&ctx->response, '[');
        comma = 0;
        for (i = 0; i < gcount; ++i) {
            Id obj = AT(graphics, i);
            if (obj && CHAR1(obj, "isKindOfClass:", edge_class)) {
                int eid = INT0(obj, "identification");
                if (!native_delete_with_shift_id_in(before_edges, before_edge_count, eid)) {
                    if (comma) rb_jbuf_char(&ctx->response, ',');
                    comma = 1;
                    native_delete_with_shift_write_edge(&ctx->response, obj);
                }
            }
        }
        rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "edge_count_before", 1); rb_jbuf_uint(&ctx->response, before_edge_count);
        rb_jbuf_key(&ctx->response, "edge_count_after", 1); rb_jbuf_uint(&ctx->response, after_edge_count);
        rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, dirty_before);
        rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirty") != 0);
        rb_jbuf_key(&ctx->response, "topology_dirty_before", 1); rb_jbuf_bool(&ctx->response, topo_before);
        rb_jbuf_key(&ctx->response, "topology_dirty_after", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirtyTopo") != 0);
        end_ok_json(&ctx->response);
        HeapFree(GetProcessHeap(), 0, after_edges);
        HeapFree(GetProcessHeap(), 0, before_edges);
    }
}
