/* Bind an existing original worksheet from this owned process. A checkpoint
 * is a native serialization of the current object graph, published without
 * rebinding the document or clearing the original dirty flag. */
#define RB_LIVE_ARCHIVE_MAX (64u * 1024u * 1024u)

/* Original Finder draws transient marks on the owned worksheet's visible view.
 * Preserve exact path/ID mapping when more than one worksheet is open. */
#define RB_LOCATE_IDS 128u

static unsigned g_locate_marked_handle = 0;

static int locate_graphic_ids(Id doc, const RbJsonValue *items, int ids[RB_LOCATE_IDS], size_t *count)
{
    size_t i, j;
    if (!items || items->type != RB_JSON_ARRAY || !items->count || items->count > RB_LOCATE_IDS) return 0;
    for (i = 0; i < items->count; ++i) {
        Id graphic;
        if (!rb_json_as_int(items->items[i], &ids[i]) || ids[i] < 0) return 0;
        for (j = 0; j < i; ++j) if (ids[i] == ids[j]) return 0;
        graphic = find_graphic_by_id(doc, ids[i]);
        if (!graphic || !SEND0(graphic, "graphicView")) return 0;
    }
    *count = items->count;
    return 1;
}

static int locate_instrument_ids(Id doc, const RbJsonValue *value, int ids[RB_LOCATE_IDS], size_t *count)
{
    int id;
    Id instrument, edges;
    unsigned i, n;
    if (!rb_json_as_int(value, &id) || id < 0) return 0;
    instrument = find_graphic_by_id(doc, id);
    if (!observe_exact_class(instrument, g_lookup("OTMeasuringModel"))) return 0;
    edges = SEND0(instrument, "instrumentEdgeArray");
    n = edges ? UINT0(edges, "count") : 0;
    if (!n || n > RB_LOCATE_IDS / 2u) return 0;
    for (i = 0; i < n; ++i) {
        Id edge = AT(edges, i), ends[2];
        unsigned side;
        if (!edge || !CHAR0(edge, "isEdgeModel") ||
            find_edge_by_id(doc, INT0(edge, "identification")) != edge) return 0;
        ends[0] = SEND0(edge, "end1");
        ends[1] = SEND0(edge, "end2");
        for (side = 0; side < 2u; ++side) {
            size_t j;
            if (!ends[side] || !SEND0(ends[side], "graphicView")) return 0;
            id = INT0(ends[side], "identification");
            if (id < 0 || find_end_by_id(doc, id) != ends[side]) return 0;
            for (j = 0; j < *count && ids[j] != id; ++j) {}
            if (j == *count) ids[(*count)++] = id;
        }
    }
    return *count != 0;
}

static void handle_locate_worksheet_graphics(RbExecCtx *ctx)
{
    char code[64], message[160];
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *id_list = rb_json_get(ctx->params, "graphic_ids");
    const RbJsonValue *instrument = rb_json_get(ctx->params, "instrument_id");
    int is_clear = action && !strcmp(action, "clear");
    int is_locate = action && !strcmp(action, "locate");
    int is_instrument = action && !strcmp(action, "instrument");
    int ids[RB_LOCATE_IDS], was_dirty;
    size_t count = 0, i;
    RbDocSlot *slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    Id doc, window, markers, controller = get_controller();
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    doc = (Id)slot->doc_ptr;
    if (!ctx->params || ctx->params->count != (is_clear ? 2u : 3u) ||
        (!is_clear && !is_locate && !is_instrument) ||
        (is_locate && !locate_graphic_ids(doc, id_list, ids, &count)) ||
        (is_instrument && !locate_instrument_ids(doc, instrument, ids, &count))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select visible local graphic IDs, a measuring instrument, or clear");
        return;
    }
    window = SEND0(doc, "docWindow");
    if (!window || !controller) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_WINDOW_UNAVAILABLE", "No original worksheet view");
        return;
    }
    was_dirty = CHAR0(doc, "isDirty") != 0;
    if (is_clear) {
        if (g_locate_marked_handle == slot->handle_id) {
            VOID1(doc, "unmark:", doc);
            g_locate_marked_handle = 0;
        }
    } else {
        markers = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", (unsigned)count);
        if (!markers) {
            write_error_json(&ctx->response, ctx->id_val, "FINDER_UNAVAILABLE", "Missing original marker array");
            return;
        }
        for (i = 0; i < count; ++i) {
            Id number = SEND_UINT(g_lookup("NSNumber"), "numberWithInt:", (unsigned)ids[i]);
            if (!number) {
                write_error_json(&ctx->response, ctx->id_val, "FINDER_UNAVAILABLE", "Missing original marker ID");
                return;
            }
            VOID1(markers, "addObject:", number);
        }
        if (g_locate_marked_handle) {
            RbDocSlot *previous = rb_policy_find_doc(&g_policy, g_locate_marked_handle);
            if (previous && doc_is_live((Id)previous->doc_ptr)) {
                Id previous_doc = (Id)previous->doc_ptr;
                VOID1(previous_doc, "unmark:", previous_doc);
            }
            g_locate_marked_handle = 0;
        }
        if (CHAR0(window, "isMiniaturized")) VOID1(window, "deminiaturize:", NULL);
        VOID1(window, "makeKeyAndOrderFront:", NULL);
        if (SEND0(controller, "currentDocument") != doc) {
            ensure_appkit_active();
            VOID1(window, "makeKeyAndOrderFront:", NULL);
        }
        if (SEND0(controller, "currentDocument") != doc) {
            write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_WINDOW_UNAVAILABLE", "The exact original worksheet did not become active");
            return;
        }
        VOID1(doc, "scrollToVisible:", find_graphic_by_id(doc, ids[0]));
        ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(
            doc, SEL("markMultiple:andIdentificationNumberArray:"), doc, markers);
        g_locate_marked_handle = slot->handle_id;
    }
    if ((CHAR0(doc, "isDirty") != 0) != was_dirty) {
        write_error_json(&ctx->response, ctx->id_val, "UNEXPECTED_WORKSHEET_CHANGE", "Finder should not change the worksheet dirty state");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "graphic_ids", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, ids[i]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, was_dirty);
    end_ok_json(&ctx->response);
}


static int valid_sha256_text(const char *value)
{
    size_t i;
    if (!value || strlen(value) != 64u) return 0;
    for (i = 0; i < 64u; ++i) if (!((value[i] >= '0' && value[i] <= '9') ||
                                    (value[i] >= 'a' && value[i] <= 'f'))) return 0;
    return 1;
}

static int worksheet_file_suffix(const WCHAR *path, const WCHAR *expected)
{
    const WCHAR *suffix = wcsrchr(path, L'.');
    return suffix && !_wcsicmp(suffix, expected);
}

static int live_plain_path(const WCHAR *path, int leaf_is_present)
{
    WCHAR normalized[RB_MAX_PATH_LEN], probe[RB_MAX_PATH_LEN];
    DWORD size = GetFullPathNameW(path, RB_MAX_PATH_LEN, normalized, NULL);
    size_t i;
    if (!size || size >= RB_MAX_PATH_LEN || _wcsicmp(path, normalized)) return 0;
    wcsncpy_s(probe, RB_MAX_PATH_LEN, normalized, _TRUNCATE);
    for (i = 3; probe[i]; ++i) {
        DWORD attrs;
        if (probe[i] != L'\\') continue;
        probe[i] = 0;
        attrs = GetFileAttributesW(probe);
        probe[i] = L'\\';
        if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY) ||
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    }
    if (leaf_is_present) {
        DWORD attrs = GetFileAttributesW(probe);
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    }
    return 1;
}

static int live_regular_digest(const WCHAR *path, char hash[65])
{
    WIN32_FILE_ATTRIBUTE_DATA data;
    return live_plain_path(path, 1) && GetFileAttributesExW(path, GetFileExInfoStandard, &data) &&
           !(data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           !data.nFileSizeHigh && data.nFileSizeLow && data.nFileSizeLow <= RB_LIVE_ARCHIVE_MAX &&
           rb_hash_file(path, hash);
}

typedef struct RbGModelOpen {
    Id controller;
    Id filename;
    Id document;
} RbGModelOpen;

static void open_original_gmodel(void *raw)
{
    RbGModelOpen *job = (RbGModelOpen *)raw;
    job->document = SEND_OPEN(job->controller, "doOpen:asGModel:openWithoutImages:", job->filename, 1, 0);
}

static void handle_open_gmodel_document(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *expected = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[160], digest[65];
    Id controller, documents;
    RbGModelOpen job = {0};
    RbDocSlot *slot;
    HANDLE lock;
    BY_HANDLE_FILE_INFORMATION info;
    unsigned handle;
    int invoked = 0, matched;

    if (!ctx->params || ctx->params->count != 2u || !valid_sha256_text(expected) ||
        !rb_policy_validate_open_path(path, wide, _countof(wide), ansi, sizeof(ansi), error, sizeof(error)) ||
        (!worksheet_file_suffix(wide, L".plist") && !worksheet_file_suffix(wide, L".opentrackgmodel")) ||
        !live_plain_path(wide, 1)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an exact local GModel .plist or .opentrackgmodel and its SHA-256");
        return;
    }
    controller = get_controller();
    dismiss_startup_empty_untitled_docs(controller);
    documents = SEND0(g_lookup("OTDocument"), "documentList");
    if (!controller || !CHAR0(controller, "versionAllowsSaving") ||
        (documents && UINT0(documents, "count"))) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_GMODEL_SESSION_REQUIRED", "Use a fresh original session that allows saving");
        return;
    }
    job.controller = controller;
    job.filename = make_nsstring_ansi(ansi);
    if (!job.filename) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_GMODEL_UNAVAILABLE", "Cannot create the original source path");
        return;
    }

    lock = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) {
        write_error_json(&ctx->response, ctx->id_val, "SOURCE_CHANGED", "Cannot hold the reviewed original GModel");
        return;
    }
    matched = GetFileInformationByHandle(lock, &info) && info.nNumberOfLinks == 1u &&
        !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
        live_regular_digest(wide, digest) && !strcmp(expected, digest);
    if (matched) {
        g_alert_triggered = 0;
        __try {
            invoked = rb_exception_invoke(open_original_gmodel, &job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = 0;
        }
    }
    CloseHandle(lock);
    if (!matched) {
        write_error_json(&ctx->response, ctx->id_val, "SOURCE_CHANGED", "The GModel path or bytes changed after review");
        return;
    }
    if (invoked != 1 || g_alert_triggered || !observe_exact_class(job.document, g_lookup("OTDocument")) ||
        observe_document(wide) != job.document || !SEND0(job.document, "documentView")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_GMODEL_OPEN_FAILED", "The original GModel loader did not yield one verified worksheet");
        return;
    }
    handle = rb_policy_register_doc(&g_policy, job.document, wide);
    slot = rb_policy_find_doc(&g_policy, handle);
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_HANDLE_UNAVAILABLE", "Cannot bind the opened GModel worksheet");
        return;
    }
    SEND0(job.document, "retain");
    slot->retained_worksheet = 1;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, handle);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, digest);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, CHAR0(job.document, "isDirty") != 0);
    end_ok_json(&ctx->response);
}

static void handle_adopt_open_worksheet(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *expected = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *dirty = rb_json_get(ctx->params, "require_dirty");
    int require_dirty = 1, is_dirty;
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[160], digest[65];
    Id doc;
    RbDocSlot *slot;
    unsigned handle;
    if (!ctx->params || ctx->params->count != (dirty ? 3u : 2u) ||
        !valid_sha256_text(expected) || (dirty && !rb_json_as_bool(dirty, &require_dirty)) ||
        !rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(wide, L".opentrack")) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an exact local .opentrack path and its SHA-256");
        return;
    }
    if (!live_regular_digest(wide, digest) || strcmp(expected, digest)) {
        write_error_json(&ctx->response, ctx->id_val, "SOURCE_CHANGED", "The disk baseline differs from the reviewed worksheet");
        return;
    }
    doc = observe_document(wide);
    if (!observe_exact_class(doc, g_lookup("OTDocument")) || !SEND0(doc, "documentView")) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_NOT_OPEN", "The requested worksheet is not uniquely open in this owned process");
        return;
    }
    is_dirty = CHAR0(doc, "isDirty") != 0;
    if (require_dirty && !is_dirty) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_NOT_DIRTY", "The requested worksheet has no original unsaved state");
        return;
    }
    handle = rb_policy_register_doc(&g_policy, doc, wide);
    slot = rb_policy_find_doc(&g_policy, handle);
    if (!slot || _wcsicmp(slot->source_path, wide)) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_HANDLE_UNAVAILABLE", "Could not bind a current original worksheet handle");
        return;
    }
    if (!slot->retained_worksheet) {
        SEND0(doc, "retain");
        slot->retained_worksheet = 1;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, handle);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "source_path", 1); rb_jbuf_str(&ctx->response, path);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, digest);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, is_dirty);
    rb_jbuf_key(&ctx->response, "is_current_document", 1);
    rb_jbuf_bool(&ctx->response, SEND0(get_controller(), "currentDocument") == doc);
    end_ok_json(&ctx->response);
}

static void handle_checkpoint_open_worksheet(RbExecCtx *ctx)
{
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *expect = rb_json_get(ctx->params, "expected_live_sha256");
    const char *expected = rb_json_as_string(expect);
    const RbJsonValue *format = rb_json_get(ctx->params, "archive_format");
    const char *format_name = rb_json_as_string(format);
    int gmodel = format_name && !strcmp(format_name, "gmodel");
    char code[64], error[160], ansi[RB_MAX_PATH_LEN], digest[65], input[65];
    WCHAR wide[RB_MAX_PATH_LEN], folder[RB_MAX_PATH_LEN], temporary[RB_MAX_PATH_LEN], *sep;
    DWORD parent_attrs;
    RbDocSlot *slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    Id doc, controller = get_controller(), archiver = g_lookup(gmodel ? "GMArchiver" : "NSArchiver"), path;
    int was_dirty;

    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    if (!slot->retained_worksheet || !ctx->params ||
        ctx->params->count != 3u + (expect ? 1u : 0u) + (format ? 1u : 0u) ||
        (format && !gmodel) ||
        !valid_sha256_text(source_sha) || (expect && !valid_sha256_text(expected)) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(wide, gmodel ? L".plist" : L".opentrack") || !live_plain_path(wide, 0)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use a bound live worksheet and a new matching archive target");
        return;
    }
    if (!controller || !archiver || !CHAR0(controller, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SAVE_UNAVAILABLE", "The original session does not allow saving");
        return;
    }
    doc = (Id)slot->doc_ptr;
    if (!live_regular_digest(slot->source_path, input) || strcmp(input, source_sha)) goto source_changed;
    was_dirty = CHAR0(doc, "isDirty") != 0;
    wcsncpy_s(folder, RB_MAX_PATH_LEN, wide, _TRUNCATE);
    sep = wcsrchr(folder, L'\\');
    if (!sep) goto stage_failed;
    sep[sep == folder + 2 ? 1 : 0] = 0;
    parent_attrs = GetFileAttributesW(folder);
    if (parent_attrs == INVALID_FILE_ATTRIBUTES || (parent_attrs & FILE_ATTRIBUTE_REPARSE_POINT) ||
        wcslen(folder) >= MAX_PATH - 14u || !GetTempFileNameW(folder, L"otw", 0, temporary)) goto stage_failed;
    if (!WideCharToMultiByte(CP_ACP, 0, temporary, -1, ansi, sizeof(ansi), NULL, NULL)) goto failed;
    path = make_nsstring_ansi(ansi);
    if (path && gmodel) path = SEND1(g_lookup("NSMutableString"), "stringWithString:", path);
    if (!path || !BOOL2(archiver, "archiveRootObject:toFile:", doc, path) ||
        !live_regular_digest(temporary, digest) ||
        (CHAR0(doc, "isDirty") != 0) != was_dirty || observe_document(slot->source_path) != doc) goto failed;
    if (expected && strcmp(expected, digest)) {
        DeleteFileW(temporary);
        write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_CHANGED", "Current native archive differs from the reviewed live checkpoint");
        return;
    }
    if (!live_regular_digest(slot->source_path, input) || strcmp(input, source_sha)) {
        DeleteFileW(temporary);
        goto source_changed;
    }
    if (!MoveFileExW(temporary, wide, MOVEFILE_WRITE_THROUGH)) goto failed;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "target_path", 1); rb_jbuf_str(&ctx->response, target);
    rb_jbuf_key(&ctx->response, "live_sha256", 1); rb_jbuf_str(&ctx->response, digest);
    rb_jbuf_key(&ctx->response, "archive_format", 1); rb_jbuf_str(&ctx->response, gmodel ? "gmodel" : "typedstream");
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, input);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, was_dirty);
    end_ok_json(&ctx->response);
    return;

failed:
    DeleteFileW(temporary);
stage_failed:
    write_error_json(&ctx->response, ctx->id_val, "LIVE_CHECKPOINT_FAILED", "Could not stage or publish the original worksheet without replacing a file");
    return;
source_changed:
    write_error_json(&ctx->response, ctx->id_val, "SOURCE_CHANGED", "The disk baseline changed while continuing the open worksheet");
}
