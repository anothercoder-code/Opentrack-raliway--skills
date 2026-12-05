/* Original selection-rectangle export using the stock worksheet renderer. */
#define RB_SELECTION_TIFF_MAX_AXIS 8192.0
#define RB_SELECTION_TIFF_MAX_PIXELS (32.0 * 1024.0 * 1024.0)

static int worksheet_transfer_get_bounds(Id canvas, Id selection, RbWorksheetCanvasRect *bounds)
{
    const ULONG_PTR address = (ULONG_PTR)bounds;
    if (address & 0x80000000u) return 0;
    /* OpenStep marks the hidden x86 structure return pointer. */
    ((void (__cdecl *)(ULONG_PTR, Id, Sel, RbWorksheetCanvasRect, Id))g_objc_send)(
        address | 0x80000000u, canvas, SEL("getBBox:of:"), *bounds, selection);
    return isfinite(bounds->x) && isfinite(bounds->y) && isfinite(bounds->width) &&
           isfinite(bounds->height) && bounds->width > 0.0f && bounds->height > 0.0f;
}

static int worksheet_transfer_active(Id app, const RbWorksheetSelectionPlan *plan)
{
    return app && doc_is_live(plan->doc) && SEND0(app, "currentDocument") == plan->doc &&
           SEND0(app, "currentDocView") == plan->canvas &&
           SEND0(plan->doc, "documentView") == plan->canvas &&
           observe_exact_class(plan->canvas, g_lookup("OTDocView"));
}

static void handle_export_native_worksheet_selection(RbExecCtx *ctx)
{
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_selection_ids");
    const char *format = rb_json_as_string(rb_json_get(ctx->params, "format"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    char code[64], message[192], ansi[RB_MAX_PATH_LEN], sha[65];
    WCHAR output[RB_MAX_PATH_LEN];
    RbDocSlot *slot;
    RbWorksheetSelectionPlan plan = {0};
    RbWorksheetCanvasRect bounds = {0};
    Id app, before, after, graphics, data;
    const BYTE *bytes;
    unsigned graphic_count, view_count, length;
    int eps, dirty, topo_dirty;

    if (!ctx->params || ctx->params->count != 5u || !target || !format ||
        (strcmp(format, "eps") && strcmp(format, "tiff")) ||
        !expected || expected->type != RB_JSON_ARRAY || expected->count < 1u ||
        expected->count > RB_SELECTION_MAX_IDS ||
        !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use a nonempty ordered native selection, document state and fresh EPS or TIFF path");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    if (!app || !CHAR0(app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "The original session does not allow exporting");
        return;
    }
    eps = !strcmp(format, "eps");
    if (!rb_policy_validate_fresh_save_path(&g_policy, target, output, RB_MAX_PATH_LEN, ansi,
                                            sizeof(ansi), message, sizeof(message)) ||
        !worksheet_file_suffix(output, eps ? L".eps" : L".tiff") || !live_plain_path(output, 0)) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                         "Supply an absent EPS or TIFF path under a regular local directory");
        return;
    }
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = g_lookup("OTGraphicModel");
    plan.views = SEND0(plan.canvas, "graphicViews");
    graphics = SEND0(plan.doc, "graphicArray");
    if (!worksheet_transfer_active(app, &plan) || !plan.view_class || !plan.model_class ||
        !plan.views || !graphics || (CHAR0(plan.doc, "isDirty") != 0) != dirty) goto selection_changed;
    view_count = UINT0(plan.views, "count");
    graphic_count = UINT0(graphics, "count");
    topo_dirty = CHAR0(plan.doc, "isDirtyTopo") != 0;
    before = worksheet_selection_snapshot(&plan);
    if (!before || !worksheet_selection_matches_input(before, expected)) goto selection_changed;
    if (!worksheet_transfer_get_bounds(plan.canvas, before, &bounds) ||
        (!eps && (bounds.width > RB_SELECTION_TIFF_MAX_AXIS || bounds.height > RB_SELECTION_TIFF_MAX_AXIS ||
                  (double)bounds.width * bounds.height > RB_SELECTION_TIFF_MAX_PIXELS))) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_SELECTION_EXPORT_BOUNDS",
                         "The stock selection rectangle is empty, invalid or exceeds the TIFF raster bound");
        return;
    }
    data = SEND0(plan.canvas, eps ? "dataForSelectedEPS" : "dataForSelectedTIFF");
    /* The original nonempty EPS branch returns a retained NSData. */
    if (eps && data) VOID0(data, "autorelease");
    length = data ? UINT0(data, "length") : 0u;
    bytes = data ? ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(data, SEL("bytes")) : NULL;
    after = worksheet_selection_snapshot(&plan);
    if (g_alert_triggered || !worksheet_transfer_active(app, &plan) || !after ||
        !CHAR1(before, "isEqualToArray:", after) || SEND0(plan.canvas, "graphicViews") != plan.views ||
        UINT0(plan.views, "count") != view_count || SEND0(plan.doc, "graphicArray") != graphics ||
        UINT0(graphics, "count") != graphic_count || (CHAR0(plan.doc, "isDirty") != 0) != dirty ||
        (CHAR0(plan.doc, "isDirtyTopo") != 0) != topo_dirty) goto selection_changed;
    if (length > RB_LIVE_ARCHIVE_MAX || !depot_diagram_header(bytes, length, eps) ||
        !depot_diagram_publish(output, bytes, length, sha)) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_SELECTION_EXPORT_FAILED",
                         "The original selection renderer or fresh artifact publication could not be verified");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "format", 1); rb_jbuf_str(&ctx->response, format);
    rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "bounds", 1); rb_jbuf_char(&ctx->response, '[');
    rb_jbuf_double(&ctx->response, bounds.x); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, bounds.y); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, bounds.width); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, bounds.height); rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "output_path", 1); rb_jbuf_str(&ctx->response, target);
    rb_jbuf_key(&ctx->response, "output_sha256", 1); rb_jbuf_str(&ctx->response, sha);
    rb_jbuf_key(&ctx->response, "bytes", 1); rb_jbuf_uint(&ctx->response, length);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, dirty);
    rb_jbuf_key(&ctx->response, "topology_dirty", 1); rb_jbuf_bool(&ctx->response, topo_dirty);
    end_ok_json(&ctx->response);
    return;

selection_changed:
    write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED",
                     "The exact active worksheet, ordered selection or worksheet state differs");
}
