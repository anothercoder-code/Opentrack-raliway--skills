/* Read the owned worksheet's existing AppKit backing image. An EPS redraw
 * would omit transient Finder marks. Never read a desktop or another window. */
static Id worksheet_focused_bitmap(Id canvas, const RbWorksheetCanvasRect *rect)
{
    Class bitmap_class = g_lookup("NSBitmapImageRep");
    Id bitmap = NULL;
    if (!bitmap_class || !g_get_method(bitmap_class, SEL("initWithFocusedViewRect:"))) return NULL;
    VOID0(canvas, "lockFocus");
    __try {
        bitmap = ((Id (__cdecl *)(Id, Sel, RbWorksheetCanvasRect))g_objc_send)(
            SEND0(bitmap_class, "alloc"), SEL("initWithFocusedViewRect:"), *rect);
    } __finally {
        VOID0(canvas, "unlockFocus");
    }
    return bitmap ? SEND0(bitmap, "autorelease") : NULL;
}

static void handle_capture_focused_worksheet(RbExecCtx *ctx)
{
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    char code[64], message[160], ansi[RB_MAX_PATH_LEN], digest[65], output_sha[65];
    WCHAR output[RB_MAX_PATH_LEN];
    RbDocSlot *slot;
    Id app, doc, canvas, window, bitmap, data;
    unsigned length;
    const BYTE *bytes;
    int dirty;
    RbWorksheetCanvasRect visible = {0};
    ULONG_PTR address = (ULONG_PTR)&visible;

    if (!ctx->params || ctx->params->count != 3u || !target || !valid_sha256_text(source_sha) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, output, _countof(output), ansi,
                                            sizeof(ansi), message, sizeof(message)) ||
        !worksheet_file_suffix(output, L".tiff") || !live_plain_path(output, 0)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use a reviewed worksheet source and a fresh local TIFF output");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    window = SEND0(doc, "docWindow");
    canvas = SEND0(doc, "documentView");
    if (!app || !CHAR0(app, "versionAllowsSaving") || SEND0(app, "currentDocument") != doc ||
        SEND0(app, "currentDocView") != canvas || SEND0(canvas, "window") != window ||
        !observe_exact_class(canvas, g_lookup("OTDocView")) || !window || CHAR0(window, "isMiniaturized") ||
        !live_regular_digest(slot->source_path, digest) || strcmp(digest, source_sha) ||
        (address & 0x80000000u)) goto unavailable;
    dirty = CHAR0(doc, "isDirty") != 0;
    ((void (__cdecl *)(ULONG_PTR, Id, Sel))g_objc_send)(address | 0x80000000u, canvas, SEL("visibleRect"));
    if (!isfinite(visible.x) || !isfinite(visible.y) || !isfinite(visible.width) || !isfinite(visible.height) ||
        visible.width < 1.f || visible.height < 1.f || (double)visible.width * visible.height > 4000000.0)
        goto unavailable;
    bitmap = worksheet_focused_bitmap(canvas, &visible);
    data = SEND0(bitmap, "TIFFRepresentation");
    length = UINT0(data, "length");
    bytes = data ? ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(data, SEL("bytes")) : NULL;
    if (g_alert_triggered || SEND0(app, "currentDocument") != doc || SEND0(doc, "documentView") != canvas ||
        (CHAR0(doc, "isDirty") != 0) != dirty || !live_regular_digest(slot->source_path, digest) ||
        strcmp(digest, source_sha) || length > RB_LIVE_ARCHIVE_MAX || !depot_diagram_header(bytes, length, 0) ||
        !depot_diagram_publish(output, bytes, length, output_sha)) goto unavailable;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "output_path", 0); rb_jbuf_str(&ctx->response, target);
    rb_jbuf_key(&ctx->response, "output_sha256", 1); rb_jbuf_str(&ctx->response, output_sha);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "visible_rect", 1); rb_jbuf_char(&ctx->response, '[');
    rb_jbuf_double(&ctx->response, visible.x); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, visible.y); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, visible.width); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, visible.height); rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;

unavailable:
    write_error_json(&ctx->response, ctx->id_val, "FOCUSED_WORKSHEET_CAPTURE_FAILED",
                     "The exact original worksheet backing image could not be verified");
}
