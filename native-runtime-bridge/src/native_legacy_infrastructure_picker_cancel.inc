/* Test the first Open panel of the reviewed stock infrastructure callbacks.
 * Include after native_protim_filter.inc for the sealed method and picker helpers. */
typedef struct {
    const char *name, *selector;
    DWORD va;
    int format;
} RbLegacyInfrastructureFormat;

static const RbLegacyInfrastructureFormat g_legacy_infrastructure_formats[] = {
    {"simon", "importNetworkDataSIMON:", 0x430b9cu, 3},
    {"mvp", "importNetworkDataMVP:", 0x430b58u, 2},
    {"transrapid", "importNetworkDataTransrapid:", 0x430c68u, 7},
    {"aeplan", "importNetworkDataAeplan:", 0x430a24u, -1},
};

static int legacy_infrastructure_editor_mode(Id app, int aeplan)
{
    return !g_observe_root[0] && observe_exact_class(app, g_lookup("OTController")) &&
        treno_course_idle(app) && CHAR0(app, "isLicensed") && CHAR0(app, "versionAllowsSaving") &&
        !CHAR0(app, "scriptInitOrScriptMode") && (CHAR0(app, "aeplanMode") != 0) == aeplan &&
        !CHAR0(app, "psmMode") && !CHAR0(app, "opnMode") && !CHAR0(app, "isPULSVersion") &&
        !CHAR0(app, "isOTTVersion") && !CHAR0(app, "isOTDVersion") && !CHAR0(app, "isRTSEVersion");
}

static int legacy_infrastructure_ordinary_editor(Id app)
{
    return legacy_infrastructure_editor_mode(app, 0);
}

static int legacy_infrastructure_normal_loop(void)
{
    Class cls = g_lookup("NSApplication");
    const Ivar *running = cls ? g_get_ivar(cls, "_running") : NULL;
    Id app = cls ? SEND0(cls, "sharedApplication") : NULL;
    short level = 0;
    /* The fingerprinted AppKit encodes its normal loop as _running == 1. */
    if (!app || !running || !running->types || strcmp(running->types, "s") || running->offset != 0x32) return 0;
    memcpy(&level, (const BYTE *)app + running->offset, sizeof(level));
    return level == 1;
}

static void handle_native_legacy_infrastructure_picker_cancel(RbExecCtx *ctx)
{
    const char *format = rb_json_as_string(rb_json_get(ctx->params, "format"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbLegacyInfrastructureFormat *spec = NULL;
    Class app_class = g_lookup("OTController"), output_class = g_lookup("OTOutputController");
    const Ivar *import_format, *import_directory;
    RbDocSlot *slot;
    RbExportDbRun encoder = {0};
    RbOttOpenReceipt picker = {0};
    Id app, doc, view, window, output, prior_directory, directory_before, directory_after;
    HANDLE source_lock = INVALID_HANDLE_VALUE;
    WCHAR cwd_before[RB_MAX_PATH_LEN], cwd_after[RB_MAX_PATH_LEN];
    char source_utf8[RB_TRENO_PATH_TEXT], source_ansi[RB_MAX_PATH_LEN];
    char code[64], error[160], disk_sha[65], before[65] = {0}, after[65] = {0};
    const char *stage = "binding_original_infrastructure_callback";
    DWORD cwd_length;
    unsigned i;
    int native_format = -1, aeplan, picker_returned, verified = 0;
    int directory_defaulted = 0, postchecked = 0;
    int import_directory_unchanged = 0, process_directory_preserved = 0, modal_closed = 0;
    int picker_changed_process_directory = 0, process_directory_restored = 0;
    int original_editor_unchanged = 0, worksheet_still_active = 0, worksheet_still_bound = 0;
    int worksheet_still_clean = 0, worksheet_disk_unchanged = 0, worksheet_live_unchanged = 0;

    for (i = 0; format && i < _countof(g_legacy_infrastructure_formats); ++i) {
        if (!strcmp(format, g_legacy_infrastructure_formats[i].name)) {
            spec = &g_legacy_infrastructure_formats[i];
            break;
        }
    }
    if (!ctx->params || ctx->params->count != 3u || !spec || !valid_sha256_text(source_sha)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Bind an exact worksheet and select simon, mvp, transrapid or aeplan for Cancel only");
        return;
    }
    aeplan = spec->format < 0;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    view = SEND0(doc, "documentView");
    window = SEND0(doc, "docWindow");
    output = SEND0(app, "outputController");
    import_format = output_class ? g_get_ivar(output_class, "actualImportFormat") : NULL;
    import_directory = app_class ? g_get_ivar(app_class, "lastImportDirectory") : NULL;
    encoder.archiver = g_lookup("NSArchiver");

    __try {
        if (!g_fingerprinted || !legacy_infrastructure_editor_mode(app, aeplan) ||
            !legacy_infrastructure_normal_loop() ||
            !observe_exact_class(view, g_lookup("OTDocView")) ||
            !slot->retained_worksheet || !window || CHAR0(window, "isMiniaturized") || SEND0(view, "window") != window ||
            SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != view ||
            CHAR0(doc, "isDirty") ||
            !import_directory || import_directory->offset != 436 || !import_directory->types ||
            strcmp(import_directory->types, "@\"NSString\"") ||
            !protim_method(app_class, spec->selector, "v12@0:4@8", spec->va) ||
            !protim_method(app_class, "lastImportDirectory", "@8@0:4", 0x435974u)) __leave;
        if (aeplan) {
            if (!protim_method(g_lookup("OTRailML"), "importNetworkDataAeplan", "v8@0:4", 0x5977b8u)) __leave;
        } else if (!observe_exact_class(output, output_class) || !import_format || import_format->offset != 52 ||
            !import_format->types || strcmp(import_format->types, "i") ||
            !protim_method(output_class, "importNetworkDataInDoc:importFormat:", "v16@0:4@8i12", 0x54a1ccu)) __leave;
        stage = "freezing_original_worksheet_and_directories";
        cwd_length = GetCurrentDirectoryW(_countof(cwd_before), cwd_before);
        if (!cwd_length || cwd_length >= _countof(cwd_before) || !live_plain_path(cwd_before, 1) ||
            !worksheet_file_suffix(slot->source_path, L".opentrack") ||
            !treno_import_path_text(slot->source_path, source_utf8, sizeof(source_utf8), source_ansi) ||
            strlen(source_ansi) >= MAX_PATH || !pref_session_file(slot->source_path, &source_lock, disk_sha) ||
            strcmp(disk_sha, source_sha) || !export_db_live_digest(&encoder, doc, before)) __leave;
        /* Stock resolves a missing or invalid import directory to its home directory
           before showing the chooser. Baseline the actual resolved directory and
           report that one-time change to the original editor's memory. */
        stage = "resolving_original_import_directory";
        memcpy(&prior_directory, (const BYTE *)app + import_directory->offset, sizeof(prior_directory));
        directory_before = SEND0(app, "lastImportDirectory");
        memcpy(&directory_after, (const BYTE *)app + import_directory->offset, sizeof(directory_after));
        directory_defaulted = prior_directory != directory_after;
        if (!directory_before || directory_before != directory_after || g_alert_triggered) __leave;
        stage = "original_first_picker_cancel";
        picker_returned = reviewed_native_open_picker(app, spec->selector, NULL, source_ansi, 0, &picker);
        stage = "verifying_original_cancel_state";
        if (!aeplan) memcpy(&native_format, (const BYTE *)output + import_format->offset, sizeof(native_format));
        memcpy(&directory_after, (const BYTE *)app + import_directory->offset, sizeof(directory_after));
        cwd_length = GetCurrentDirectoryW(_countof(cwd_after), cwd_after);
        import_directory_unchanged = directory_before == directory_after ||
            (directory_after && CHAR1(directory_after, "isEqualToString:", directory_before));
        if (cwd_length && cwd_length < _countof(cwd_after)) {
            picker_changed_process_directory = wcscmp(cwd_before, cwd_after) != 0;
            if (picker_changed_process_directory && SetCurrentDirectoryW(cwd_before)) {
                cwd_length = GetCurrentDirectoryW(_countof(cwd_after), cwd_after);
                process_directory_restored = cwd_length && cwd_length < _countof(cwd_after) &&
                    !wcscmp(cwd_before, cwd_after);
            }
            process_directory_preserved = !picker_changed_process_directory || process_directory_restored;
        }
        modal_closed = legacy_infrastructure_normal_loop();
        original_editor_unchanged = legacy_infrastructure_editor_mode(app, aeplan) && SEND0(app, "outputController") == output;
        worksheet_still_bound = observe_document(slot->source_path) == doc;
        worksheet_still_active = SEND0(app, "currentDocument") == doc && SEND0(app, "currentDocView") == view;
        worksheet_still_clean = worksheet_still_bound && !CHAR0(doc, "isDirty");
        worksheet_disk_unchanged = live_regular_digest(slot->source_path, disk_sha) && !strcmp(disk_sha, source_sha);
        worksheet_live_unchanged = worksheet_still_bound && export_db_live_digest(&encoder, doc, after) && !strcmp(before, after);
        postchecked = 1;
        verified = picker_returned && native_format == spec->format && !picker.accepted && !picker.file_ok && !g_alert_triggered &&
            import_directory_unchanged && process_directory_preserved && modal_closed && original_editor_unchanged &&
            worksheet_still_active && worksheet_still_bound && worksheet_still_clean && worksheet_disk_unchanged &&
            worksheet_live_unchanged;
        if (verified) stage = "verified_original_first_picker_cancel";
    } __finally {
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, verified ? "cancel_verified" : "cancel_unverified");
    export_db_put_string(&ctx->response, "stage", stage);
    export_db_put_string(&ctx->response, "format", spec->name);
    export_db_put_string(&ctx->response, "original_action", spec->selector);
    rb_jbuf_key(&ctx->response, "original_import_format", 1);
    if (aeplan) rb_jbuf_null(&ctx->response); else rb_jbuf_int(&ctx->response, native_format);
    rb_jbuf_key(&ctx->response, "native_panel_observed", 1); rb_jbuf_bool(&ctx->response, picker.observed);
    rb_jbuf_key(&ctx->response, "native_panel_button_posted", 1); rb_jbuf_bool(&ctx->response, picker.posted);
    rb_jbuf_key(&ctx->response, "native_panel_accepted", 1); rb_jbuf_bool(&ctx->response, picker.accepted);
    rb_jbuf_key(&ctx->response, "native_panel_file_ok", 1); rb_jbuf_bool(&ctx->response, picker.file_ok);
    rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1); rb_jbuf_bool(&ctx->response, picker.verified);
    rb_jbuf_key(&ctx->response, "native_panel_dialog_error", 1); rb_jbuf_uint(&ctx->response, picker.dialog_error);
    rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, picker.restored);
    rb_jbuf_key(&ctx->response, "worksheet_and_directories_preserved", 1); rb_jbuf_bool(&ctx->response, verified);
    rb_jbuf_key(&ctx->response, "original_import_directory_defaulted", 1); rb_jbuf_bool(&ctx->response, directory_defaulted);
    rb_jbuf_key(&ctx->response, "picker_changed_process_directory", 1); rb_jbuf_bool(&ctx->response, picker_changed_process_directory);
    rb_jbuf_key(&ctx->response, "process_directory_restored", 1); rb_jbuf_bool(&ctx->response, process_directory_restored);
    if (postchecked) {
        RbJsonBuf *out = &ctx->response;
        rb_jbuf_key(out, "postcheck", 1); rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "original_import_directory_unchanged", 0); rb_jbuf_bool(out, import_directory_unchanged);
        rb_jbuf_key(out, "process_directory_preserved", 1); rb_jbuf_bool(out, process_directory_preserved);
        rb_jbuf_key(out, "modal_closed", 1); rb_jbuf_bool(out, modal_closed);
        rb_jbuf_key(out, "original_editor_unchanged", 1); rb_jbuf_bool(out, original_editor_unchanged);
        rb_jbuf_key(out, "worksheet_still_active", 1); rb_jbuf_bool(out, worksheet_still_active);
        rb_jbuf_key(out, "worksheet_still_bound", 1); rb_jbuf_bool(out, worksheet_still_bound);
        rb_jbuf_key(out, "worksheet_still_clean", 1); rb_jbuf_bool(out, worksheet_still_clean);
        rb_jbuf_key(out, "worksheet_disk_unchanged", 1); rb_jbuf_bool(out, worksheet_disk_unchanged);
        rb_jbuf_key(out, "worksheet_live_unchanged", 1); rb_jbuf_bool(out, worksheet_live_unchanged);
        rb_jbuf_key(out, "native_alert", 1); rb_jbuf_bool(out, g_alert_triggered != 0);
        rb_jbuf_char(out, '}');
    }
    export_db_put_string(&ctx->response, "native_panel_stage", picker.stage);
    export_db_put_string(&ctx->response, "source_worksheet_sha256", verified ? source_sha : NULL);
    export_db_put_string(&ctx->response, "live_worksheet_sha256", verified ? before : NULL);
    end_ok_json(&ctx->response);
}
