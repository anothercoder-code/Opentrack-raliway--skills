/* Original worksheet grid, zoom and persisted drawing switches. */
typedef struct {
    RbWorksheetGrid grid;
    RbWorksheetCanvasRect visible;
    float scale;
    int edge_direction, big_ends, dirty, topology_dirty, selected_tag;
} RbWorksheetDisplay;

typedef struct {
    int x, y, shown, edge_direction, big_ends, zoom_percent, zoom_step;
} RbWorksheetDisplayRequest;

static int worksheet_display_capture(Id doc, Id canvas, Id popup, RbWorksheetDisplay *state)
{
    ULONG_PTR result = (ULONG_PTR)&state->visible;
    Id selected = SEND0(popup, "selectedCell");
    if (!selected || (result & 0x80000000u) || !worksheet_read_grid(doc, &state->grid)) return 0;
    ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(result | 0x80000000u, canvas, SEL("visibleRect"));
    state->scale = FLOAT0(canvas, "scaleFactorOfZoomScrollView");
    state->selected_tag = INT0(selected, "tag");
    state->edge_direction = CHAR0(doc, "showEdgeDirection") != 0;
    state->big_ends = CHAR0(doc, "showBigEnds") != 0;
    state->dirty = CHAR0(doc, "isDirty") != 0;
    state->topology_dirty = CHAR0(doc, "isDirtyTopo") != 0;
    return isfinite(state->scale) && state->scale > 0.0f && isfinite(state->visible.x) &&
           isfinite(state->visible.y) && isfinite(state->visible.width) && state->visible.width >= 0.0f &&
           isfinite(state->visible.height) && state->visible.height >= 0.0f;
}

static int worksheet_display_request(const RbJsonValue *settings, RbWorksheetDisplayRequest *req)
{
    const RbJsonValue *x, *y, *shown, *direction, *big, *percent, *step;
    const char *word;
    if (!settings || settings->type != RB_JSON_OBJECT || !settings->count) return 0;
    x = rb_json_get(settings, "grid_spacing_x");
    y = rb_json_get(settings, "grid_spacing_y");
    shown = rb_json_get(settings, "grid_visible");
    direction = rb_json_get(settings, "show_edge_direction");
    big = rb_json_get(settings, "show_big_ends");
    percent = rb_json_get(settings, "zoom_percent");
    step = rb_json_get(settings, "zoom_step");
    if (settings->count != (unsigned)(!!x + !!y + !!shown + !!direction + !!big + !!percent + !!step) ||
        (step && percent)) return 0;
    if ((x && (!rb_json_as_int(x, &req->x) || req->x <= 0)) ||
        (y && (!rb_json_as_int(y, &req->y) || req->y <= 0)) ||
        (shown && !rb_json_as_bool(shown, &req->shown)) ||
        (direction && !rb_json_as_bool(direction, &req->edge_direction)) ||
        (big && !rb_json_as_bool(big, &req->big_ends)) ||
        (percent && (!rb_json_as_int(percent, &req->zoom_percent) || req->zoom_percent <= 0))) return 0;
    if (step) {
        word = rb_json_as_string(step);
        if (!word) return 0;
        if (!strcmp(word, "in")) req->zoom_step = 1;
        else if (!strcmp(word, "out")) req->zoom_step = -1;
        else return 0;
    }
    return 1;
}

static int worksheet_display_zoom_tags(Id popup, int tags[64], unsigned *count)
{
    int n = INT0(popup, "numberOfItems");
    unsigned i, previous;
    if (n <= 0 || n > 64) return 0;
    *count = (unsigned)n;
    for (i = 0; i < *count; ++i) {
        Id item = SEND_UINT(popup, "itemAtIndex:", i);
        if (!item || (tags[i] = INT0(item, "tag")) <= 0) return 0;
        for (previous = 0; previous < i; ++previous) if (tags[previous] == tags[i]) return 0;
    }
    return 1;
}

static void worksheet_display_write(RbJsonBuf *out, const RbWorksheetDisplay *s)
{
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "grid_spacing_x", 0); rb_jbuf_int(out, s->grid.x);
    rb_jbuf_key(out, "grid_spacing_y", 1); rb_jbuf_int(out, s->grid.y);
    rb_jbuf_key(out, "grid_visible", 1); rb_jbuf_bool(out, s->grid.shown != 0);
    rb_jbuf_key(out, "show_edge_direction", 1); rb_jbuf_bool(out, s->edge_direction);
    rb_jbuf_key(out, "show_big_ends", 1); rb_jbuf_bool(out, s->big_ends);
    rb_jbuf_key(out, "zoom_factor", 1); rb_jbuf_double(out, s->scale);
    rb_jbuf_key(out, "menu_zoom_percent", 1); rb_jbuf_int(out, s->selected_tag);
    rb_jbuf_key(out, "dirty", 1); rb_jbuf_bool(out, s->dirty);
    rb_jbuf_key(out, "topology_dirty", 1); rb_jbuf_bool(out, s->topology_dirty);
    rb_jbuf_key(out, "visible_rect", 1); rb_jbuf_char(out, '[');
    rb_jbuf_double(out, s->visible.x); rb_jbuf_char(out, ',');
    rb_jbuf_double(out, s->visible.y); rb_jbuf_char(out, ',');
    rb_jbuf_double(out, s->visible.width); rb_jbuf_char(out, ',');
    rb_jbuf_double(out, s->visible.height); rb_jbuf_char(out, ']');
    rb_jbuf_char(out, '}');
}

static void worksheet_write_native_cut_grid(Id app, RbJsonBuf *out)
{
    Class app_class = g_lookup("OTController");
    const Ivar *controller_slot = g_get_ivar(app_class, "gridController");
    Id controller = NULL;
    RbWorksheetGrid grid;
    rb_jbuf_key(out, "native_cut_grid", 1);
    /* Stock gridX/gridY both return dimensions from this controller's gridParams.
       The document retains its own drawing grid, which may have other values. */
    if (controller_slot && observe_exact_class(app, app_class))
        memcpy(&controller, (const BYTE *)app + controller_slot->offset, sizeof(controller));
    if (!observe_exact_class(controller, g_lookup("OTGridController")) ||
        !worksheet_read_grid(controller, &grid)) {
        rb_jbuf_null(out);
        return;
    }
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "x", 0); rb_jbuf_int(out, grid.x);
    rb_jbuf_key(out, "y", 1); rb_jbuf_int(out, grid.y);
    rb_jbuf_char(out, '}');
}

static void handle_worksheet_display(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *settings = rb_json_get(ctx->params, "settings");
    RbWorksheetDisplayRequest req = {-1, -1, -1, -1, -1, -1, 0};
    RbWorksheetDisplay before = {0}, after = {0};
    RbWorksheetGrid target;
    RbDocSlot *slot;
    char code[64], message[160];
    Id doc, canvas, scroll, popup, app, graphics, window;
    Class model_class = g_lookup("OTGraphicModel");
    const Ivar *popup_slot = g_get_ivar(g_lookup("OTZoomScrollView"), "zoomButton");
    ULONGLONG stamp_before, stamp_after;
    int apply, grid_changed, tags[64], selected_index = -1, requested_index = -1, zoom_tag;
    unsigned n, i;
    float zoom_target;

    if (!ctx->params || !action) goto invalid;
    apply = !strcmp(action, "apply");
    if ((!apply && strcmp(action, "inspect")) || ctx->params->count != (apply ? 3u : 2u) ||
        (apply ? !worksheet_display_request(settings, &req) : settings != NULL)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    canvas = SEND0(doc, "documentView");
    window = SEND0(doc, "docWindow");
    graphics = SEND0(doc, "graphicArray");
    if (!app || !window || !graphics || !model_class || !popup_slot ||
        !observe_exact_class(canvas, g_lookup("OTDocView")) || SEND0(app, "currentDocument") != doc ||
        SEND0(app, "currentDocView") != canvas) goto unavailable;
    scroll = SEND0(canvas, "scrollView");
    if (!observe_exact_class(scroll, g_lookup("OTZoomScrollView"))) goto unavailable;
    memcpy(&popup, (const BYTE *)scroll + popup_slot->offset, sizeof(popup));
    if (!popup || !worksheet_display_zoom_tags(popup, tags, &n) ||
        !worksheet_display_capture(doc, canvas, popup, &before)) goto unavailable;
    for (i = 0; i < n; ++i) {
        if (tags[i] == before.selected_tag) selected_index = (int)i;
        if (tags[i] == req.zoom_percent) requested_index = (int)i;
    }
    if ((req.zoom_percent > 0 && requested_index < 0) || (req.zoom_step && selected_index < 0)) goto invalid;

    target = before.grid;
    if (req.x >= 0) target.x = req.x;
    if (req.y >= 0) target.y = req.y;
    if (req.shown >= 0) target.shown = (signed char)req.shown;
    grid_changed = target.x != before.grid.x || target.y != before.grid.y || target.shown != before.grid.shown;
    if (grid_changed && target.shown && (target.x <= 0 || target.y <= 0)) goto invalid;
    zoom_target = before.scale;
    zoom_tag = before.selected_tag;
    if (req.zoom_step) {
        requested_index = selected_index + req.zoom_step;
        if (requested_index < 0 || (unsigned)requested_index >= n) requested_index = -1;
    }
    if (requested_index >= 0) {
        zoom_tag = tags[requested_index];
        zoom_target = (float)zoom_tag / 100.0f;
        if (!req.zoom_step && zoom_target == before.scale) zoom_tag = before.selected_tag;
    }
    if (!worksheet_transform_topology(graphics, model_class, &stamp_before)) goto unavailable;
    if (apply) {
        if (grid_changed) {
            Class grid_cls = g_lookup("OTGridController");
            Id sender = SEND0(SEND0(grid_cls, "alloc"), "init");
            if (!observe_exact_class(sender, grid_cls)) {
                if (sender) VOID0(sender, "release");
                goto unavailable;
            }
            VOID0(sender, "autorelease");
            {
                RbWorksheetGrid *params = (RbWorksheetGrid *)SEND0(sender, "gridParams");
                if (!params) goto unavailable;
                memcpy(params, &target, sizeof(target));
            }
            VOID1(doc, "takeGridParamsFrom:", sender);
        }
        if (req.edge_direction >= 0 && req.edge_direction != before.edge_direction) {
            VOID_CHAR(doc, "setShowEdgeDirection:", (signed char)req.edge_direction);
            VOID1(app, "showDirectionOfDocument:", doc);
        }
        if (req.big_ends >= 0 && req.big_ends != before.big_ends) {
            VOID_CHAR(doc, "setShowBigEnds:", (signed char)req.big_ends);
            VOID1(app, "showBigEndsOfDocument:", doc);
        }
        if (req.zoom_step) {
            VOID1(doc, req.zoom_step == 1 ? "zoomIn:" : "zoomOut:", NULL);
        } else if (req.zoom_percent > 0) {
            VOID_FLOAT(canvas, "setScaleFactorOfZoomScrollView:", zoom_target);
        }
    }
    if (!doc_is_live(doc) || SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != canvas ||
        SEND0(doc, "docWindow") != window || SEND0(doc, "graphicArray") != graphics ||
        !worksheet_display_capture(doc, canvas, popup, &after) ||
        !worksheet_transform_topology(graphics, model_class, &stamp_after) || stamp_after != stamp_before ||
        after.grid.x != target.x || after.grid.y != target.y || after.grid.shown != target.shown ||
        after.grid.line_color != before.grid.line_color || after.grid.background_color != before.grid.background_color ||
        after.edge_direction != (req.edge_direction < 0 ? before.edge_direction : req.edge_direction) ||
        after.big_ends != (req.big_ends < 0 ? before.big_ends : req.big_ends) ||
        after.scale != zoom_target || after.selected_tag != zoom_tag ||
        (!apply && (after.dirty != before.dirty || after.topology_dirty != before.topology_dirty))) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_DISPLAY_CHANGED",
                         "Original display settings, window, or unchanged railway geometry could not be verified");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "window_number", 1); rb_jbuf_int(&ctx->response, INT0(window, "windowNumber"));
    rb_jbuf_key(&ctx->response, "zoom_options_percent", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < n; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, tags[i]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "before", 1); worksheet_display_write(&ctx->response, &before);
    rb_jbuf_key(&ctx->response, "after", 1); worksheet_display_write(&ctx->response, &after);
    worksheet_write_native_cut_grid(app, &ctx->response);
    rb_jbuf_key(&ctx->response, "stored_grid_colors_preserved", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "railway_topology_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Inspect the worksheet or supply explicit display settings and an original zoom choice");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_DISPLAY_UNAVAILABLE",
                     "Use the exact active worksheet, original grid storage and native zoom control");
}

