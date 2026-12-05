/* Narrow live document edits for OTEngineDocument (.depot) and OTSimDocument (.otsimnet). */
typedef struct {
    Id doc;
    Id arg_str;
    int is_depot;
    Id created_engine;
    int ok;
} RbLiveDocEditCall;

static void native_live_doc_edit_invoke(void *raw)
{
    RbLiveDocEditCall *call = (RbLiveDocEditCall *)raw;
    if (call->is_depot) {
        VOID1(call->doc, "engineNewEnginePressed:", NULL);
        call->created_engine = SEND0(call->doc, "currentEngine");
        if (call->created_engine && call->arg_str) {
            VOID1(call->created_engine, "setVehicleName:", call->arg_str);
        }
        call->ok = call->created_engine != NULL;
    } else {
        VOID1(call->doc, "setComment:", call->arg_str);
        VOID_CHAR(call->doc, "setDirty:", 1);
        call->ok = 1;
    }
}

static int native_live_doc_ascii_text(const char *text, size_t min_len, size_t max_len)
{
    size_t i, n;
    if (!text) return 0;
    n = strlen(text);
    if (n < min_len || n > max_len) return 0;
    for (i = 0; i < n; ++i) {
        unsigned char ch = (unsigned char)text[i];
        if (ch < 0x20u || ch > 0x7eu) return 0;
    }
    return 1;
}

static void handle_native_live_document_edit(RbExecCtx *ctx)
{
    const RbJsonValue *params = ctx->params;
    const char *family = rb_json_as_string(rb_json_get(params, "family"));
    const char *action = rb_json_as_string(rb_json_get(params, "action"));
    const char *expected_title = rb_json_as_string(rb_json_get(params, "expected_title"));
    const char *expected_path = rb_json_as_string(rb_json_get(params, "expected_path"));
    int expected_dirty = 0;
    Id controller = get_controller();

    if (!params || !family || !action || !expected_title || !expected_path ||
        !rb_json_as_bool(rb_json_get(params, "expected_dirty"), &expected_dirty)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Supply family, action, expected_title, expected_path, and expected_dirty");
        return;
    }
    if (!controller || !CHAR0(controller, "isLicensed")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "Live document edits require an authorized editor session");
        return;
    }

    if (!strcmp(family, "depot") && !strcmp(action, "add_engine")) {
        const RbJsonValue *name_val = rb_json_get(params, "engine_name");
        const char *engine_name = name_val ? rb_json_as_string(name_val) : NULL;
        int window_number = 0, count_before, count_after, cur_index, dirty_after, invocation = -1;
        unsigned i, wcount;
        Id app, windows, window = NULL, doc = NULL, view = NULL, ns_name = NULL;
        char actual_name[256] = {0};
        RbLiveDocEditCall call;
        if (!rb_json_as_int(rb_json_get(params, "window_number"), &window_number) || window_number <= 0 ||
            (name_val ? (params->count != 7u || !native_live_doc_ascii_text(engine_name, 1u, 128u)) : (params->count != 6u))) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                             "depot/add_engine requires window_number and optional printable ASCII engine_name");
            return;
        }
        app = SEND0(g_lookup("NSApplication"), "sharedApplication");
        windows = app ? SEND0(app, "windows") : NULL;
        wcount = windows ? UINT0(windows, "count") : 0u;
        for (i = 0; i < wcount; ++i) {
            Id cand_win = AT(windows, i);
            Id cand_view = NULL;
            Id cand_doc = depot_diagram_document(cand_win, &cand_view);
            if (cand_doc && INT0(cand_win, "windowNumber") == window_number) {
                window = cand_win;
                doc = cand_doc;
                view = cand_view;
                break;
            }
        }
        if (!doc || !window || !view ||
            !depot_diagram_identity(doc, window, window_number, expected_dirty, expected_title, expected_path)) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_DEPOT_STATE_MISMATCH",
                             "Open depot document identity does not match expected window/title/path/dirty");
            return;
        }
        if (engine_name) {
            ns_name = make_nsstring_ansi(engine_name);
            if (!ns_name) {
                write_error_json(&ctx->response, ctx->id_val, "LIVE_DOCUMENT_EDIT_FAILED",
                                 "Failed to allocate NSString for engine_name");
                return;
            }
            if (((signed char (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(
                    doc, SEL("testEngineName:engineOtherThan:"), ns_name, NULL) != 0) {
                write_error_json(&ctx->response, ctx->id_val, "NATIVE_ENGINE_NAME_EXISTS",
                                 "An engine with the requested engine_name already exists in this depot");
                return;
            }
        }
        count_before = INT0(doc, "numberOfEngines");
        memset(&call, 0, sizeof(call));
        call.doc = doc;
        call.arg_str = ns_name;
        call.is_depot = 1;
        g_alert_triggered = 0;
        __try {
            invocation = rb_exception_invoke(native_live_doc_edit_invoke, &call, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invocation = -1;
        }
        count_after = INT0(doc, "numberOfEngines");
        dirty_after = CHAR0(window, "isDocumentEdited") != 0;
        cur_index = INT0(doc, "indexOfCurrentEngine");
        if (invocation != 1 || !call.ok || g_alert_triggered || count_after != count_before + 1 || !dirty_after ||
            !save_all_read_path(SEND0(call.created_engine, "vehicleName"), actual_name, sizeof(actual_name)) ||
            (engine_name && strcmp(actual_name, engine_name) != 0)) {
            write_error_json(&ctx->response, ctx->id_val, "LIVE_DOCUMENT_EDIT_FAILED",
                             "Original engineNewEnginePressed: did not produce the expected dirty depot state");
            return;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "family", 0); rb_jbuf_str(&ctx->response, "depot");
        rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, "add_engine");
        rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, "engineNewEnginePressed:");
        rb_jbuf_key(&ctx->response, "window_number", 1); rb_jbuf_int(&ctx->response, window_number);
        rb_jbuf_key(&ctx->response, "expected_title", 1); rb_jbuf_str(&ctx->response, expected_title);
        rb_jbuf_key(&ctx->response, "expected_path", 1); rb_jbuf_str(&ctx->response, expected_path);
        rb_jbuf_key(&ctx->response, "engine_count_before", 1); rb_jbuf_int(&ctx->response, count_before);
        rb_jbuf_key(&ctx->response, "engine_count_after", 1); rb_jbuf_int(&ctx->response, count_after);
        rb_jbuf_key(&ctx->response, "current_engine_index", 1); rb_jbuf_int(&ctx->response, cur_index);
        rb_jbuf_key(&ctx->response, "engine_name", 1); rb_jbuf_str(&ctx->response, actual_name);
        rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, expected_dirty);
        rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, dirty_after);
        end_ok_json(&ctx->response);
        return;
    }

    if (!strcmp(family, "simulation_network") && !strcmp(action, "set_comment")) {
        const char *comment = rb_json_as_string(rb_json_get(params, "comment"));
        int index = -1, dirty_after, invocation = -1;
        Id list, doc, before_obj, ns_comment;
        Class sim_class = g_lookup("OTSimDocument");
        char actual_title[RB_SAVE_ALL_TEXT], actual_path[RB_SAVE_ALL_TEXT];
        char comment_before[1025] = {0}, comment_after[1025] = {0};
        RbLiveDocEditCall call;
        if (params->count != 7u || !rb_json_as_int(rb_json_get(params, "index"), &index) || index < 0 ||
            !native_live_doc_ascii_text(comment, 0u, 1024u)) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                             "simulation_network/set_comment requires index >= 0 and printable ASCII comment");
            return;
        }
        if (!save_all_simulation_idle()) {
            write_error_json(&ctx->response, ctx->id_val, "SIMULATION_ACTIVE",
                             "Cannot edit an OTSimDocument while simulation is running");
            return;
        }
        list = save_all_list(controller, RB_SAVE_ALL_CORRIDOR);
        if (!sim_class || !list || (unsigned)index >= UINT0(list, "count")) {
            write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NETWORK_STATE_MISMATCH",
                             "Open simulation_network index is out of range");
            return;
        }
        doc = AT(list, (unsigned)index);
        if (!observe_exact_class(doc, sim_class) || SEND0(doc, "docWindow") != NULL ||
            !save_all_read_path(SEND0(doc, "documentName"), actual_title, sizeof(actual_title)) ||
            !save_all_read_path(SEND0(doc, "docFileName"), actual_path, sizeof(actual_path)) ||
            strcmp(actual_title, expected_title) != 0 || strcmp(actual_path, expected_path) != 0 ||
            (CHAR0(doc, "isDirty") != 0) != expected_dirty) {
            write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NETWORK_STATE_MISMATCH",
                             "Open simulation_network identity does not match expected title/path/dirty");
            return;
        }
        before_obj = SEND0(doc, "comment");
        if (before_obj) save_all_read_path(before_obj, comment_before, sizeof(comment_before));
        ns_comment = make_nsstring_ansi(comment);
        if (!ns_comment) {
            write_error_json(&ctx->response, ctx->id_val, "LIVE_DOCUMENT_EDIT_FAILED",
                             "Failed to allocate NSString for comment");
            return;
        }
        memset(&call, 0, sizeof(call));
        call.doc = doc;
        call.arg_str = ns_comment;
        call.is_depot = 0;
        g_alert_triggered = 0;
        __try {
            invocation = rb_exception_invoke(native_live_doc_edit_invoke, &call, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invocation = -1;
        }
        dirty_after = CHAR0(doc, "isDirty") != 0;
        if (invocation != 1 || !call.ok || g_alert_triggered || !dirty_after ||
            !save_all_read_path(SEND0(doc, "comment"), comment_after, sizeof(comment_after)) ||
            strcmp(comment_after, comment) != 0) {
            write_error_json(&ctx->response, ctx->id_val, "LIVE_DOCUMENT_EDIT_FAILED",
                             "Original OTSimDocument setComment:/setDirty: did not verify on readback");
            return;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "family", 0); rb_jbuf_str(&ctx->response, "simulation_network");
        rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, "set_comment");
        rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, "setComment:");
        rb_jbuf_key(&ctx->response, "index", 1); rb_jbuf_int(&ctx->response, index);
        rb_jbuf_key(&ctx->response, "expected_title", 1); rb_jbuf_str(&ctx->response, expected_title);
        rb_jbuf_key(&ctx->response, "expected_path", 1); rb_jbuf_str(&ctx->response, expected_path);
        rb_jbuf_key(&ctx->response, "comment_before", 1); rb_jbuf_str(&ctx->response, comment_before);
        rb_jbuf_key(&ctx->response, "comment_after", 1); rb_jbuf_str(&ctx->response, comment_after);
        rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, expected_dirty);
        rb_jbuf_key(&ctx->response, "dirty_after", 1); rb_jbuf_bool(&ctx->response, dirty_after);
        end_ok_json(&ctx->response);
        return;
    }

    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use depot/add_engine or simulation_network/set_comment");
}
