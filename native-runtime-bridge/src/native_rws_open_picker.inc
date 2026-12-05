/* Only pass reviewed, SHA-bound fixtures to the original RWS file parser. */
typedef struct {
    const char *sha256;
    unsigned links, routes, min_route_links, max_route_links;
} RbRwsPickerFixture;

static const RbRwsPickerFixture g_rws_picker_fixtures[] = {
    {"6e7ca2ea9092c44608542ed506263afe959f0c6d60561fd171c8e112df54057d", 6u, 2u, 3u, 3u},
    /* Peter Giger, RWS 1 release 1.7, complete Table 10 transcription. */
    {"62ebf9cbf8680f07c57ebb2a40759c61268ae790c0227bddc81083964c7c31ce", 42u, 24u, 1u, 11u},
};

static const RbRwsPickerFixture *rws_picker_fixture(const char *sha256)
{
    unsigned i;
    if (!valid_sha256_text(sha256)) return NULL;
    for (i = 0; i < _countof(g_rws_picker_fixtures); ++i) {
        if (!strcmp(sha256, g_rws_picker_fixtures[i].sha256)) return &g_rws_picker_fixtures[i];
    }
    return NULL;
}

typedef struct {
    const char *key, *selector;
} RbRwsPickerField;

static void rws_picker_numbers(RbJsonBuf *out, Id row, const RbRwsPickerField *fields, unsigned count)
{
    unsigned i;
    for (i = 0; i < count; ++i) {
        rb_jbuf_key(out, fields[i].key, i != 0u);
        rb_jbuf_int(out, INT0(row, fields[i].selector));
    }
}

static int rws_picker_rows(RbJsonBuf *out, Id links, Id routes, const RbRwsPickerFixture *fixture)
{
    static const RbRwsPickerField link_fields[] = {
        {"link_id", "linkID"}, {"length_m", "linkLength"}, {"gradient", "linkGradient"},
        {"info", "linkInfo"}, {"info_addition", "linkInfoAddition"},
    };
    static const RbRwsPickerField route_fields[] = {
        {"route_id", "routeID"}, {"route_spec", "routeSpec"}, {"release_time_s", "routeReleaseTime"},
        {"sight_m", "routeSight"}, {"speed_kmh", "routeSpeed"}, {"dlink_1", "routeDLinkID1"},
        {"dlink_2", "routeDLinkID2"}, {"xlink_1", "routeXLinkID1"}, {"xlink_2", "routeXLinkID2"},
        {"slow_start_index", "routeSlowStartIndex"}, {"slow_stop_index", "routeSlowStopIndex"},
    };
    unsigned i;
    rb_jbuf_key(out, "links", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < UINT0(links, "count"); ++i) {
        Id row = AT(links, i);
        if (!observe_exact_class(row, g_lookup("OTRWSLink"))) return 0;
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rws_picker_numbers(out, row, link_fields, _countof(link_fields));
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "routes", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < UINT0(routes, "count"); ++i) {
        Id row = AT(routes, i), ids;
        char indications[100];
        unsigned j, count;
        if (!observe_exact_class(row, g_lookup("OTRWSRoute"))) return 0;
        read_nsstring_utf8(SEND0(row, "routeSigIndString"), indications, sizeof(indications));
        ids = SEND0(row, "routeArrayOfLinkID");
        count = UINT0(ids, "count");
        if (!indications[0] || count < fixture->min_route_links || count > fixture->max_route_links ||
            CHAR0(row, "converted")) return 0;
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rws_picker_numbers(out, row, route_fields, _countof(route_fields));
        rb_jbuf_key(out, "signal_indications", 1); rb_jbuf_str(out, indications);
        rb_jbuf_key(out, "signed_link_ids", 1); rb_jbuf_char(out, '[');
        for (j = 0; j < count; ++j) {
            Id value = AT(ids, j);
            if (!CHAR1(value, "isKindOfClass:", g_lookup("NSNumber"))) return 0;
            if (j) rb_jbuf_char(out, ',');
            rb_jbuf_int(out, INT0(value, "intValue"));
        }
        rb_jbuf_raw(out, "]}");
    }
    rb_jbuf_char(out, ']');
    return !out->failed;
}

static void handle_native_rws_open_picker(RbExecCtx *ctx)
{
    const char *decision = rb_json_as_string(rb_json_get(ctx->params, "panel_decision"));
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "rws_source_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "rws_source_sha256"));
    const char *worksheet_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbRwsPickerFixture *fixture = rws_picker_fixture(source_sha);
    WCHAR path[RB_MAX_PATH_LEN];
    HANDLE source_lock = INVALID_HANDLE_VALUE, worksheet_lock = INVALID_HANDLE_VALUE;
    char source_ansi[MAX_PATH], error[160], code[64], sha[65], before[65], after[65];
    const char *detail = "Use an isolated clean original worksheet and the reviewed RWS fixture";
    Id app, doc, documents, rws, panel, links, routes, table;
    RbDocSlot *slot;
    RbExportDbRun encoder = {0};
    RbOttOpenReceipt picker = {0};
    unsigned before_links, before_routes;
    int proceed, completed = 0;
    if (ctx->params->count != 6u || !decision || (strcmp(decision, "open") && strcmp(decision, "cancel")) ||
        !source || !fixture ||
        !valid_sha256_text(worksheet_sha) ||
        !rb_policy_validate_open_path(source, path, _countof(path), source_ansi, sizeof(source_ansi),
                                      error, sizeof(error)) || !worksheet_file_suffix(path, L".rws")) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Review one original open or cancel action on the verified RWS acceptance fixture");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    proceed = !strcmp(decision, "open");
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    encoder.archiver = g_lookup("NSArchiver");
    __try {
        if (!app || !treno_course_idle(app) || slot->retained_worksheet ||
            rb_policy_active_doc_count(&g_policy) != 1u || !CHAR0(app, "isLicensed") ||
            !CHAR0(app, "versionAllowsSaving") || CHAR0(doc, "isDirty") ||
            !pref_session_file(slot->source_path, &worksheet_lock, sha) || strcmp(sha, worksheet_sha) ||
            !pref_session_file(path, &source_lock, sha) || strcmp(sha, source_sha)) __leave;
        dismiss_startup_empty_untitled_docs(app);
        documents = SEND0(g_lookup("OTDocument"), "documentList");
        if (!documents || UINT0(documents, "count") != 1u || AT(documents, 0) != doc ||
            observe_document(slot->source_path) != doc ||
            !export_db_live_digest(&encoder, doc, before)) __leave;
        detail = "Unable to bind the original hidden RWS controller and table";
        rws = rws_application_controller(app);
        if (!rws) __leave;
        if (!rws_ivar(rws, "rwsPanel") &&
            !BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", make_nsstring_ansi("OTRWSController"), rws)) __leave;
        panel = rws_ivar(rws, "rwsPanel");
        table = rws_ivar(rws, "rwsTableView");
        links = rws_ivar(rws, "rwsLinkArray");
        routes = rws_ivar(rws, "rwsRouteArray");
        if (!CHAR1(panel, "isKindOfClass:", g_lookup("NSPanel")) || CHAR0(panel, "isVisible") ||
            !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != panel ||
            !observe_exact_class(links, g_lookup("OTRWSLinkArray")) ||
            !observe_exact_class(routes, g_lookup("OTRWSRouteArray"))) __leave;
        before_links = UINT0(links, "count");
        before_routes = UINT0(routes, "count");
        if (!reviewed_native_open_picker(rws, "loadRWSFilePressed:", NULL, source_ansi, proceed, &picker)) {
            detail = picker.stage ? picker.stage : "The original RWS file picker could not verify its response";
            __leave;
        }
        detail = "The original RWS worksheet, table or frozen inputs changed unexpectedly";
        if (!treno_course_idle(app) || g_alert_triggered || !doc_is_live(doc) || CHAR0(doc, "isDirty") ||
            observe_document(slot->source_path) != doc || rws_application_controller(app) != rws ||
            rws_ivar(rws, "rwsLinkArray") != links || rws_ivar(rws, "rwsRouteArray") != routes ||
            UINT0(links, "count") != (proceed ? fixture->links : 0u) ||
            UINT0(routes, "count") != (proceed ? fixture->routes : 0u) ||
            CHAR0(panel, "isVisible") || INT0(table, "numberOfRows") != (proceed ? (int)fixture->routes : 0) ||
            !live_regular_digest(slot->source_path, sha) || strcmp(sha, worksheet_sha) ||
            !live_regular_digest(path, sha) || strcmp(sha, source_sha) ||
            !export_db_live_digest(&encoder, doc, after) || strcmp(before, after)) __leave;
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "panel_decision", 0); rb_jbuf_str(&ctx->response, decision);
        rb_jbuf_key(&ctx->response, "original_action", 1); rb_jbuf_str(&ctx->response, "loadRWSFilePressed:");
        rb_jbuf_key(&ctx->response, "native_panel_observed", 1); rb_jbuf_bool(&ctx->response, picker.observed);
        rb_jbuf_key(&ctx->response, "native_panel_button_posted", 1); rb_jbuf_bool(&ctx->response, picker.posted);
        rb_jbuf_key(&ctx->response, "native_panel_accepted", 1); rb_jbuf_bool(&ctx->response, picker.accepted);
        rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1); rb_jbuf_bool(&ctx->response, picker.verified);
        rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, picker.restored);
        rb_jbuf_key(&ctx->response, "worksheet_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "worksheet_live_sha256", 1); rb_jbuf_str(&ctx->response, before);
        rb_jbuf_key(&ctx->response, "rws_source_sha256", 1); rb_jbuf_str(&ctx->response, source_sha);
        rb_jbuf_key(&ctx->response, "before_links", 1); rb_jbuf_uint(&ctx->response, before_links);
        rb_jbuf_key(&ctx->response, "before_routes", 1); rb_jbuf_uint(&ctx->response, before_routes);
        if (!rws_picker_rows(&ctx->response, links, routes, fixture)) {
            rb_jbuf_free(&ctx->response);
            rb_jbuf_init(&ctx->response);
            __leave;
        }
        end_ok_json(&ctx->response);
        completed = 1;
    } __finally {
        if (worksheet_lock != INVALID_HANDLE_VALUE) CloseHandle(worksheet_lock);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
    }
    if (!completed) write_error_json(&ctx->response, ctx->id_val, "NATIVE_RWS_PICKER_UNVERIFIED", detail);
}
