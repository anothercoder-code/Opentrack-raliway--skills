/* Observe the same read-only values used by the stock AePlan menu. */
static void handle_native_aeplan_mode(RbExecCtx *ctx)
{
    const RbJsonValue *handle = rb_json_get(ctx->params, "doc_handle");
    RbDocSlot *slot = NULL;
    Id app, doc = NULL, canvas;
    char code[64], error[160];
    int aeplan_mode, licensed;

    if (!ctx->params || ctx->params->count != (handle ? 1u : 0u)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an optional exact active AePlan worksheet handle");
        return;
    }
    app = get_controller();
    if (!observe_exact_class(app, g_lookup("OTController"))) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_AEPLAN_UNAVAILABLE",
                         "The owned original OpenTrack controller was not found");
        return;
    }
    if (handle) {
        slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
        if (!slot) {
            write_error_json(&ctx->response, ctx->id_val, code, error);
            return;
        }
        doc = (Id)slot->doc_ptr;
        canvas = SEND0(doc, "documentView");
        if (!slot->retained_worksheet || !canvas || SEND0(app, "currentDocument") != doc ||
            SEND0(app, "currentDocView") != canvas) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_AEPLAN_WORKSHEET_CHANGED",
                             "The reviewed worksheet is no longer active in the original AePlan session");
            return;
        }
    }
    aeplan_mode = CHAR0(app, "aeplanMode") != 0;
    licensed = CHAR0(app, "isLicensed") != 0;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "aeplan_mode", 0); rb_jbuf_bool(&ctx->response, aeplan_mode);
    rb_jbuf_key(&ctx->response, "licensed", 1); rb_jbuf_bool(&ctx->response, licensed);
    rb_jbuf_key(&ctx->response, "eligible", 1); rb_jbuf_bool(&ctx->response, aeplan_mode && licensed);
    rb_jbuf_key(&ctx->response, "process_id", 1); rb_jbuf_uint(&ctx->response, (unsigned)GetCurrentProcessId());
    if (slot) {
        rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
        rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
        rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirty") != 0);
    }
    end_ok_json(&ctx->response);
}

