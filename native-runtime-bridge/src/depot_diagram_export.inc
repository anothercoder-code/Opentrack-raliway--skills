/* Export the current stock engine-document canvas, in the renderer's native format. */
static Id depot_diagram_document(Id window, Id *view_out)
{
    Id view = SEND0(window, "delegate");
    Id document;
    if (!observe_exact_class(view, g_lookup("OTEngineDocView"))) return NULL;
    document = SEND0(view, "document");
    if (!observe_exact_class(document, g_lookup("OTEngineDocument")) ||
        SEND0(document, "docWindow") != window || SEND0(document, "documentView") != view) return NULL;
    *view_out = view;
    return document;
}

static int depot_diagram_header(const BYTE *bytes, unsigned size, int eps)
{
    if (!bytes || size < 12u) return 0;
    if (eps) return !memcmp(bytes, "%!PS-Adobe", 10u);
    return !memcmp(bytes, "II\x2a\x00", 4u) || !memcmp(bytes, "MM\x00\x2a", 4u);
}

static int depot_diagram_identity(Id document, Id window, int number, int dirty,
                                  const char *expected_title, const char *expected_path)
{
    char value[RB_SAVE_ALL_TEXT];
    return SEND0(document, "docWindow") == window && INT0(window, "windowNumber") == number &&
           (CHAR0(window, "isDocumentEdited") != 0) == dirty &&
           save_all_read_path(SEND0(window, "title"), value, sizeof(value)) && !strcmp(value, expected_title) &&
           save_all_read_path(SEND0(document, "docFileName"), value, sizeof(value)) && !strcmp(value, expected_path);
}

static void depot_diagram_write_identity(RbJsonBuf *out, int number, const char *title, const char *path, int dirty)
{
    rb_jbuf_key(out, "window_number", 0); rb_jbuf_int(out, number);
    rb_jbuf_key(out, "expected_title", 1); rb_jbuf_str(out, title);
    rb_jbuf_key(out, "expected_path", 1); rb_jbuf_str(out, path);
    rb_jbuf_key(out, "expected_dirty", 1); rb_jbuf_bool(out, dirty);
}

static void depot_diagram_open(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "file_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[120], actual[65], title[RB_SAVE_ALL_TEXT], native_path[RB_SAVE_ALL_TEXT];
    Id app, engines, name, doc, previous, window, view;
    int number, count, index;
    if (ctx->params->count != 3u || !path || !valid_sha256_text(sha)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an exact .depot path and source SHA-256");
        return;
    }
    if (!rb_policy_validate_open_path(path, wide, _countof(wide), ansi, _countof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(wide, L".depot") || !live_plain_path(wide, 1) ||
        !live_regular_digest(wide, actual) || strcmp(actual, sha)) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                         "Use a regular local .depot archive that matches the supplied SHA-256");
        return;
    }
    app = get_controller();
    engines = app ? SEND0(app, "engineController") : NULL;
    name = make_nsstring_ansi(ansi);
    if (!name || !observe_exact_class(engines, g_lookup("OTEngineController"))) goto unavailable;
    previous = SEND1(engines, "engineDocumentWithDocFileName:", name);
    VOID1(engines, "fileOpen:", name);
    doc = SEND1(engines, "engineDocumentWithDocFileName:", name);
    window = doc ? SEND0(doc, "docWindow") : NULL;
    if (!window || g_alert_triggered || depot_diagram_document(window, &view) != doc ||
        (previous && previous != doc) || (number = INT0(window, "windowNumber")) <= 0 ||
        !save_all_read_path(SEND0(window, "title"), title, sizeof(title)) ||
        !save_all_read_path(SEND0(doc, "docFileName"), native_path, sizeof(native_path)) ||
        !live_regular_digest(wide, actual) || strcmp(actual, sha)) goto unavailable;
    count = INT0(doc, "numberOfEngines");
    index = INT0(doc, "indexOfCurrentEngine");
    if (count < 0 || (count > 0 && (index < 0 || index >= count))) goto unavailable;
    begin_ok_json(&ctx->response, ctx->id_val);
    depot_diagram_write_identity(&ctx->response, number, title, native_path, CHAR0(window, "isDocumentEdited") != 0);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, actual);
    rb_jbuf_key(&ctx->response, "reused", 1); rb_jbuf_bool(&ctx->response, previous != NULL);
    rb_jbuf_key(&ctx->response, "engine_count", 1); rb_jbuf_int(&ctx->response, count);
    rb_jbuf_key(&ctx->response, "engine_index", 1);
    if (count > 0) rb_jbuf_int(&ctx->response, index);
    else rb_jbuf_null(&ctx->response);
    end_ok_json(&ctx->response);
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_DEPOT_WINDOW_UNAVAILABLE",
                     "The original engine controller did not open the exact reviewed depot");
}

static int depot_diagram_publish(const WCHAR *target, const BYTE *bytes, unsigned size, char sha[65])
{
    WCHAR parent[RB_MAX_PATH_LEN], temporary[MAX_PATH], *slash;
    HANDLE file;
    DWORD written = 0;
    BY_HANDLE_FILE_INFORMATION info;
    int saved;
    wcsncpy_s(parent, _countof(parent), target, _TRUNCATE);
    slash = wcsrchr(parent, L'\\');
    if (!slash) return 0;
    if (slash == parent + 2) slash[1] = 0;
    else *slash = 0;
    if (wcslen(parent) >= MAX_PATH - 14u ||
        !live_plain_path(target, 0) || !GetTempFileNameW(parent, L"otd", 0, temporary)) return 0;

    file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    saved = 0;
    if (file != INVALID_HANDLE_VALUE) {
        saved = GetFileInformationByHandle(file, &info) && info.nNumberOfLinks == 1 &&
                !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                !info.nFileSizeHigh && !info.nFileSizeLow &&
                WriteFile(file, bytes, size, &written, NULL) && written == size && FlushFileBuffers(file);
        CloseHandle(file);
    }
    if (saved && live_regular_digest(temporary, sha) && live_plain_path(target, 0) &&
        MoveFileExW(temporary, target, MOVEFILE_WRITE_THROUGH)) return 1;
    DeleteFileW(temporary);
    return 0;
}

static void handle_depot_diagram_export(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *format = rb_json_as_string(rb_json_get(ctx->params, "format"));
    const char *title = rb_json_as_string(rb_json_get(ctx->params, "expected_title"));
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "expected_path"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    WCHAR output[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], path_error[128], sha[65];
    Id app, windows, window = NULL, doc = NULL, view = NULL;
    unsigned i, count;
    int inspect, select, eps, dirty = 0, number = 0, index = -1, expected_index = -1;
    if (!action || !ctx->params) goto invalid;
    if (!strcmp(action, "open")) {
        depot_diagram_open(ctx);
        return;
    }
    inspect = !strcmp(action, "inspect");
    select = !strcmp(action, "select_engine");
    eps = format && !strcmp(format, "eps");
    if (inspect ? ctx->params->count != 1u : (ctx->params->count != 7u || !title || !path ||
         !rb_json_as_int(rb_json_get(ctx->params, "window_number"), &number) || number <= 0 ||
         !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty))) goto invalid;
    if (select && (!rb_json_as_int(rb_json_get(ctx->params, "engine_index"), &index) || index < 0 ||
                   !rb_json_as_int(rb_json_get(ctx->params, "expected_engine_index"), &expected_index) ||
                   expected_index < 0)) goto invalid;
    if (!inspect && !select &&
        (strcmp(action, "export") || !target || !format || (!eps && strcmp(format, "tiff")))) goto invalid;

    app = SEND0(g_lookup("NSApplication"), "sharedApplication");
    windows = SEND0(app, "windows");
    count = UINT0(windows, "count");
    if (!windows || count > 1024u) goto unavailable;
    if (inspect) {
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "documents", 0); rb_jbuf_char(&ctx->response, '[');
        int comma = 0;
        for (i = 0; i < count; ++i) {
            char native_title[RB_SAVE_ALL_TEXT], native_path[RB_SAVE_ALL_TEXT];
            window = AT(windows, i);
            number = INT0(window, "windowNumber");
            doc = depot_diagram_document(window, &view);
            if (!doc || number <= 0 ||
                !save_all_read_path(SEND0(window, "title"), native_title, sizeof(native_title)) ||
                !save_all_read_path(SEND0(doc, "docFileName"), native_path, sizeof(native_path))) continue;
            if (comma) rb_jbuf_char(&ctx->response, ',');
            comma = 1;
            rb_jbuf_char(&ctx->response, '{');
            depot_diagram_write_identity(&ctx->response, number, native_title, native_path,
                                         CHAR0(window, "isDocumentEdited") != 0);
            rb_jbuf_char(&ctx->response, '}');
        }
        rb_jbuf_char(&ctx->response, ']');
        end_ok_json(&ctx->response);
        return;
    }

    if (!select && !CHAR0(SEND0(app, "delegate"), "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "The original session does not allow saving");
        return;
    }
    if (!select && (!rb_policy_validate_fresh_save_path(&g_policy, target, output, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), path_error, sizeof(path_error)) ||
        !worksheet_file_suffix(output, eps ? L".eps" : L".tiff") || !live_plain_path(output, 0))) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                         "Supply an absent EPS or TIFF path under an existing regular local directory");
        return;
    }
    for (i = 0; i < count; ++i) {
        Id candidate = AT(windows, i);
        if (INT0(candidate, "windowNumber") != number) continue;
        if (window) goto unavailable;
        window = candidate;
    }
    if (window) doc = depot_diagram_document(window, &view);
    if (!doc || !depot_diagram_identity(doc, window, number, dirty, title, path)) goto unavailable;
    if (select) {
        int engine_count = INT0(doc, "numberOfEngines");
        if (index >= engine_count || INT0(doc, "indexOfCurrentEngine") != expected_index) goto unavailable;
        VOID_INT(doc, "setCurrentEngineToIndex:", index);
        if (INT0(doc, "indexOfCurrentEngine") != index || INT0(doc, "numberOfEngines") != engine_count ||
            g_alert_triggered || !depot_diagram_identity(doc, window, number, dirty, title, path)) goto unavailable;
        begin_ok_json(&ctx->response, ctx->id_val);
        depot_diagram_write_identity(&ctx->response, number, title, path, dirty);
        rb_jbuf_key(&ctx->response, "engine_count", 1); rb_jbuf_int(&ctx->response, engine_count);
        rb_jbuf_key(&ctx->response, "before_engine_index", 1); rb_jbuf_int(&ctx->response, expected_index);
        rb_jbuf_key(&ctx->response, "engine_index", 1); rb_jbuf_int(&ctx->response, index);
        end_ok_json(&ctx->response);
        return;
    }
    {
        Id data = SEND0(view, eps ? "dataForEPS" : "dataForTIFF");
        unsigned size = UINT0(data, "length");
        const BYTE *bytes = data ? ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(data, SEL("bytes")) : NULL;
        if (size > RB_LIVE_ARCHIVE_MAX || !depot_diagram_header(bytes, size, eps) ||
            g_alert_triggered || !depot_diagram_identity(doc, window, number, dirty, title, path) ||
            !depot_diagram_publish(output, bytes, size, sha)) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_DEPOT_DIAGRAM_EXPORT_FAILED",
                             "The original renderer or fresh artifact publication could not be verified");
            return;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "window_number", 0); rb_jbuf_int(&ctx->response, number);
        rb_jbuf_key(&ctx->response, "format", 1); rb_jbuf_str(&ctx->response, format);
        rb_jbuf_key(&ctx->response, "output_path", 1); rb_jbuf_str(&ctx->response, target);
        rb_jbuf_key(&ctx->response, "output_sha256", 1); rb_jbuf_str(&ctx->response, sha);
        rb_jbuf_key(&ctx->response, "bytes", 1); rb_jbuf_uint(&ctx->response, size);
        rb_jbuf_key(&ctx->response, "document_dirty", 1); rb_jbuf_bool(&ctx->response, dirty);
        end_ok_json(&ctx->response);
        return;
    }

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Inspect, open, select an engine in, or export an exact owned depot window");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_DEPOT_WINDOW_UNAVAILABLE",
                     "The exact original depot window and reviewed state could not be resolved");
}

