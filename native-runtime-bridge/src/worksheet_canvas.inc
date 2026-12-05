/* Read the original Document Setup results from one SHA-bound worksheet.
 * Its buttons calculate dimensions without opening the modal setup panel. */
typedef struct {
    float x, y, width, height;
} RbWorksheetCanvasRect;

typedef struct {
    int x, y;
    Id line_color, background_color;
    signed char shown;
} RbWorksheetGrid;

static int worksheet_read_grid(Id owner, RbWorksheetGrid *copy)
{
    const RbWorksheetGrid *grid = (const RbWorksheetGrid *)SEND0(owner, "gridParams");
    if (!grid) return 0;
    memcpy(copy, grid, sizeof(*copy));
    return copy->x >= 0 && copy->y >= 0 && (copy->shown == 0 || copy->shown == 1);
}

static Id worksheet_canvas_outlet(Id doc, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTDocument"), name);
    return ivar ? *(Id *)((BYTE *)doc + ivar->offset) : NULL;
}

static int worksheet_canvas_clip_size(Id view, float size[2])
{
    Id clip = SEND0(view, "superview");
    RbWorksheetCanvasRect frame = {0};
    ULONG_PTR address = (ULONG_PTR)&frame;
    if (!clip || (address & 0x80000000u)) return 0;
    /* OpenStep x86 marks the explicit result pointer for an NSRect return. */
    ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(address | 0x80000000u, clip, SEL("frame"));
    size[0] = frame.width;
    size[1] = frame.height;
    return 1;
}

static int worksheet_canvas_button_size(Id doc, const char *selector, float size[2])
{
    Id width = worksheet_canvas_outlet(doc, "docWidthCell");
    Id height = worksheet_canvas_outlet(doc, "docHeightCell");
    Id width_text, height_text;
    if (!width || !height || width == height) return 0;
    width_text = SEND0(SEND0(width, "stringValue"), "copy");
    height_text = SEND0(SEND0(height, "stringValue"), "copy");
    if (!width_text || !height_text) {
        if (width_text) VOID0(width_text, "release");
        if (height_text) VOID0(height_text, "release");
        return 0;
    }
    VOID_FLOAT(width, "setFloatValue:", -1.0f);
    VOID_FLOAT(height, "setFloatValue:", -1.0f);
    VOID1(doc, selector, NULL);
    size[0] = FLOAT0(width, "floatValue");
    size[1] = FLOAT0(height, "floatValue");
    VOID1(width, "setStringValue:", width_text);
    VOID1(height, "setStringValue:", height_text);
    VOID0(width_text, "release");
    VOID0(height_text, "release");
    return 1;
}

static void handle_worksheet_canvas_metrics(RbExecCtx *ctx)
{
    const char *mode = rb_json_as_string(rb_json_get(ctx->params, "mode"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *selector = NULL;
    char code[64], message[160], actual_sha[65];
    float size[2] = {0.0f, 0.0f}, minimum = 10.0f;
    Id doc, view;
    int topology_dirty;
    RbDocSlot *slot;
    if (!ctx->params || ctx->params->count != 3u || !mode || !valid_sha256_text(source_sha)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an exact worksheet, SHA-256 and native canvas mode");
        return;
    }
    if (!strcmp(mode, "content")) selector = "documentSetupAutoscalePressed:";
    else if (!strcmp(mode, "window")) selector = "documentSetupUseWindowSizePressed:";
    else if (!strcmp(mode, "paper")) selector = "documentSetupUsePaperSizePressed:";
    else if (strcmp(mode, "automatic")) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use content, window, paper or automatic");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    doc = (Id)slot->doc_ptr;
    view = SEND0(doc, "documentView");
    if (!view || !SEND0(doc, "docWindow") || CHAR0(doc, "isDirty") ||
        !live_regular_digest(slot->source_path, actual_sha) || strcmp(actual_sha, source_sha)) goto changed;
    topology_dirty = CHAR0(doc, "isDirtyTopo") != 0;
    if (selector) {
        if (!worksheet_canvas_button_size(doc, selector, size)) goto unavailable;
    } else {
        minimum = 0.0f;
        if (!worksheet_canvas_clip_size(view, size) || size[0] <= 0.0f || size[1] <= 0.0f) goto unavailable;
    }
    if (!isfinite(size[0]) || !isfinite(size[1]) || size[0] < minimum || size[1] < minimum ||
        size[0] > 500000.0f || size[1] > 500000.0f) goto unavailable;
    if (CHAR0(doc, "isDirty") || (CHAR0(doc, "isDirtyTopo") != 0) != topology_dirty ||
        observe_document(slot->source_path) != doc ||
        !live_regular_digest(slot->source_path, actual_sha) || strcmp(actual_sha, source_sha)) goto changed;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "mode", 0); rb_jbuf_str(&ctx->response, mode);
    rb_jbuf_key(&ctx->response, "native_method", 1);
    rb_jbuf_str(&ctx->response, selector ? selector : "documentView.superview.frame");
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, actual_sha);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "size_pt", 1); rb_jbuf_char(&ctx->response, '[');
    write_observe_time(&ctx->response, size[0]); rb_jbuf_char(&ctx->response, ',');
    write_observe_time(&ctx->response, size[1]); rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;
changed:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CANVAS_SOURCE_CHANGED",
                     "The clean original worksheet could not be bound to the requested source hash");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CANVAS_UNAVAILABLE",
                     "The original worksheet did not provide a valid Document Setup size");
}
