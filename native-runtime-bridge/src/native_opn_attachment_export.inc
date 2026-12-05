/* The two stock OpenPowerNet startup data writers, with no partner connection. */
typedef struct {
    RbOtMlExport documents;
    RbExportDbRun catalogs;
    HANDLE directory_lock;
    Id writer, rolling_stock, stations;
    WCHAR target[RB_MAX_PATH_LEN], output[2][RB_MAX_PATH_LEN];
    char sha[2][65];
} RbOpnAttachmentExport;

static const WCHAR *const g_opn_catalog_files[] = {
    L"OTData\\chain.depot", L"OTData\\chain.trains", L"OTData\\chain.courses",
    L"OTData\\chain.timetable", L"OTData\\chain.stations", L"OTData\\chain.dest"
};
static const WCHAR *const g_opn_attachment_files[] = {L"RollingStock.xml", L"Stations.xml"};

static int opn_attachment_in_project(const WCHAR *project, const WCHAR *name, const WCHAR *path)
{
    WCHAR expected[RB_MAX_PATH_LEN];
    return _snwprintf_s(expected, _countof(expected), _TRUNCATE, L"%ls\\%ls", project, name) >= 0 &&
           !_wcsicmp(expected, path);
}

static int opn_attachment_target(RbOpnAttachmentExport *run, const char *target, WCHAR project[RB_MAX_PATH_LEN])
{
    static const WCHAR suffix[] = L"\\runs\\0\\project";
    static const WCHAR prefix[] = L"opn-input-73-";
    WCHAR slot[RB_MAX_PATH_LEN], *leaf;
    size_t length;
    char ansi[RB_MAX_PATH_LEN], error[96];
    if (!target || !rb_policy_validate_fresh_save_path(&g_policy, target, run->target, RB_MAX_PATH_LEN,
            ansi, sizeof(ansi), error, sizeof(error)) || !live_plain_path(run->target, 0) ||
        !native_otml_absent(run->target)) return 0;
    wcscpy_s(project, RB_MAX_PATH_LEN, run->target);
    leaf = wcsrchr(project, L'\\');
    if (!leaf || wcscmp(leaf + 1, L"OPNAttachments")) return 0;
    *leaf = 0;
    length = wcslen(project);
    if (length < _countof(suffix) || wcscmp(project + length - (_countof(suffix) - 1u), suffix)) return 0;
    wcscpy_s(slot, _countof(slot), project);
    slot[length - (_countof(suffix) - 1u)] = 0;
    leaf = wcsrchr(slot, L'\\');
    return leaf && !wcsncmp(leaf + 1, prefix, _countof(prefix) - 1u) &&
           wcslen(leaf + 1) == _countof(prefix) - 1u + 8u;
}

static int opn_attachment_mode(Id app)
{
    Class cls = g_lookup("OTController");
    const Ivar *allowed = g_get_ivar(cls, "allowedToRunOpenTrack");
    char startup_allowed = 0;
    Id partner;
    if (!g_fingerprinted || !observe_exact_class(app, cls) || !allowed || allowed->offset != 46) return 0;
    memcpy(&startup_allowed, (const BYTE *)app + allowed->offset, sizeof(startup_allowed));
    if (!startup_allowed || !CHAR0(app, "isLicensed") || !CHAR0(app, "versionAllowsSaving") ||
        CHAR0(app, "psmMode") || CHAR0(app, "opnMode") || CHAR0(app, "isPULSVersion") ||
        CHAR0(app, "isRTSEVersion") || CHAR0(app, "isOTDVersion") || CHAR0(app, "serverIsRunning") ||
        CHAR0(app, "scriptInitOrScriptMode") || !save_all_simulation_idle()) return 0;
    partner = SEND0(app, "psmController");
    return !partner || (observe_exact_class(partner, g_lookup("OTPSMController")) &&
        !CHAR0(partner, "psmUseOPNInSimulation") && !CHAR0(partner, "pulsUsePuls"));
}

static int opn_attachment_catalogs(RbOpnAttachmentExport *run, const RbJsonValue *manifest, const WCHAR *project)
{
    unsigned matched = 0u, i;
    if (!manifest || manifest->type != RB_JSON_ARRAY || manifest->count != RB_EXPORT_DB_COUNT ||
        !export_db_snapshot(&run->catalogs)) return 0;
    for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
        const RbJsonValue *row = manifest->items[i];
        const char *family = rb_json_as_string(rb_json_get(row, "family"));
        const char *path = rb_json_as_string(rb_json_get(row, "path"));
        const char *sha = rb_json_as_string(rb_json_get(row, "sha256"));
        WCHAR wide[RB_MAX_PATH_LEN];
        char ansi[RB_MAX_PATH_LEN], error[96];
        unsigned index;
        if (!row || row->type != RB_JSON_OBJECT || row->count != 3u || !family || !path || !valid_sha256_text(sha) ||
            !rb_policy_validate_open_path(path, wide, _countof(wide), ansi, sizeof(ansi), error, sizeof(error))) return 0;
        for (index = 0; index < RB_EXPORT_DB_COUNT; ++index) {
            if (!strcmp(family, g_export_db_spec[index].family)) break;
        }
        if (index == RB_EXPORT_DB_COUNT || (matched & (1u << index)) ||
            _wcsicmp(wide, run->catalogs.db[index].source) || strcmp(sha, run->catalogs.db[index].source_sha) ||
            !opn_attachment_in_project(project, g_opn_catalog_files[index], wide)) return 0;
        matched |= 1u << index;
    }
    return run->catalogs.db[1].records && run->catalogs.db[4].records;
}

static int opn_attachment_source_unchanged(RbOpnAttachmentExport *run)
{
    unsigned i;
    Id app = run->documents.primary.app;
    if (!opn_attachment_mode(app) || !native_otml_session(&run->documents, 0) ||
        SEND0(app, "preferencesController") != run->catalogs.preferences ||
        SEND0(app, "outputController") != run->writer) return 0;
    for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
        RbExportDbEntry *entry = &run->catalogs.db[i];
        char path[RB_EXPORT_DB_TEXT], digest[65];
        if (!save_all_read_path(SEND0(run->catalogs.preferences, entry->spec->preference), path, sizeof(path)) ||
            strcmp(path, entry->source_path) || !save_all_existing_digest(entry->source, digest) ||
            strcmp(digest, entry->source_sha)) return 0;
        if (entry->controller && (export_db_controller(app, entry->spec) != entry->controller ||
            export_db_root(entry->controller, entry->spec) != entry->root || UINT0(entry->root, "count") != entry->records ||
            !export_db_live_digest(&run->catalogs, entry->root, digest) || strcmp(digest, entry->live_sha))) return 0;
    }
    return 1;
}

static int opn_attachment_outputs(RbOpnAttachmentExport *run)
{
    BY_HANDLE_FILE_INFORMATION info;
    Id names[2];
    unsigned i;
    if (!opn_attachment_source_unchanged(run) || !CreateDirectoryW(run->target, NULL)) return 0;
    run->directory_lock = CreateFileW(run->target, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (run->directory_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(run->directory_lock, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || !live_plain_path(run->target, 1)) return 0;
    for (i = 0; i < _countof(names); ++i) {
        char ansi[RB_MAX_PATH_LEN];
        if (_snwprintf_s(run->output[i], _countof(run->output[i]), _TRUNCATE, L"%ls\\%ls", run->target,
                g_opn_attachment_files[i]) < 0 || !native_otml_absent(run->output[i]) ||
            !WideCharToMultiByte(CP_ACP, 0, run->output[i], -1, ansi, sizeof(ansi), NULL, NULL)) return 0;
        names[i] = make_nsstring_ansi(ansi);
        if (!names[i]) return 0;
    }
    run->rolling_stock = names[0];
    run->stations = names[1];
    return 1;
}

static void opn_attachment_write_stock(void *raw)
{
    RbOpnAttachmentExport *run = raw;
    VOID1(run->writer, "psmExportRailMLRollingStockToFileName:", run->rolling_stock);
    if (g_alert_triggered || !native_otml_absent(run->output[1])) return;
    VOID1(run->writer, "exportRailMLStationsToFile:", run->stations);
}

static void handle_native_opn_attachment_export(RbExecCtx *ctx)
{
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_directory"));
    const RbJsonValue *docs = rb_json_get(ctx->params, "documents");
    const RbJsonValue *catalogs = rb_json_get(ctx->params, "catalogs");
    const char *failure = "The original writer, worksheets or catalog binding did not verify";
    static const WCHAR *const worksheet_files[] = {
        L"OTDocuments\\EA.opentrack", L"OTDocuments\\RDG.opentrack", L"OTDocuments\\WB.opentrack"
    };
    Id app = get_controller();
    Class cls = g_lookup("OTOutputController");
    RbOpnAttachmentExport *run;
    int handle, success = 0, invoked = -1;
    unsigned i, matched = 0u;
    const char *sha;
    RbDocSlot *slot;
    WCHAR project[RB_MAX_PATH_LEN];
    if (!ctx->params || ctx->params->type != RB_JSON_OBJECT || ctx->params->count != 3u ||
        !docs || docs->type != RB_JSON_ARRAY || docs->count != _countof(worksheet_files) || !catalogs ||
        !rb_json_as_int(rb_json_get(docs->items[0], "doc_handle"), &handle) || handle < 1 ||
        !valid_sha256_text(sha = rb_json_as_string(rb_json_get(docs->items[0], "source_sha256")))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Supply three owned worksheet identities, six catalog identities and a fresh attachment directory");
        return;
    }
    run = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*run));
    if (!run) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPN_ATTACHMENT_EXPORT_UNVERIFIED", "Could not allocate the original attachment scope");
        return;
    }
    __try {
        if (!opn_attachment_mode(app) || !opn_attachment_target(run, target, project) ||
            !protim_method(cls, "psmExportRailMLRollingStockToFileName:", "v12@0:4@8", 0x549920u) ||
            !protim_method(cls, "exportRailMLRollingStockToFile:", "v12@0:4@8", 0x53fdc8u) ||
            !protim_method(cls, "exportRailMLRollingStockToFile:version:", "v16@0:4@8i12", 0x53fde0u) ||
            !protim_method(cls, "exportRailMLStationsToFile:", "v12@0:4@8", 0x53d580u)) __leave;
        slot = rb_policy_find_doc(&g_policy, (unsigned)handle);
        if (!slot) __leave;
        run->documents.primary.app = app;
        run->documents.primary.doc = slot->doc_ptr;
        run->documents.primary.doc_handle = (unsigned)handle;
        strcpy_s(run->documents.primary.source_sha, sizeof(run->documents.primary.source_sha), sha);
        if (!native_otml_bind_worksheets(&run->documents, docs, 0)) __leave;
        for (i = 0; i < run->documents.count; ++i) {
            unsigned index;
            for (index = 0; index < _countof(worksheet_files); ++index) {
                if (opn_attachment_in_project(project, worksheet_files[index], run->documents.worksheets[i].path)) break;
            }
            if (index == _countof(worksheet_files) || (matched & (1u << index))) __leave;
            matched |= 1u << index;
        }
        run->writer = SEND0(app, "outputController");
        if (!observe_exact_class(run->writer, cls) || !opn_attachment_catalogs(run, catalogs, project)) __leave;
        failure = "The stock attachment output directory could not be isolated";
        if (!opn_attachment_outputs(run)) __leave;
        failure = "The original writer outputs or post-export binding did not verify";
        __try {
            invoked = rb_exception_invoke(opn_attachment_write_stock, run, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
        if (invoked != 1 || g_alert_triggered || !opn_attachment_source_unchanged(run) ||
            !live_regular_digest(run->output[0], run->sha[0]) || !live_regular_digest(run->output[1], run->sha[1])) __leave;
        success = 1;
    } __finally {
        native_otml_unlock(&run->documents);
        for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
            HANDLE lock = run->catalogs.db[i].source_lock;
            if (lock && lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        }
        if (run->directory_lock && run->directory_lock != INVALID_HANDLE_VALUE) CloseHandle(run->directory_lock);
    }
    if (!success) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPN_ATTACHMENT_EXPORT_UNVERIFIED", failure);
    } else {
        RbJsonBuf *out = &ctx->response;
        begin_ok_json(out, ctx->id_val);
        rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, "exported");
        rb_jbuf_key(out, "stock_pid", 1); rb_jbuf_uint(out, GetCurrentProcessId());
        rb_jbuf_key(out, "worksheets", 1); rb_jbuf_uint(out, run->documents.count);
        rb_jbuf_key(out, "sources_still_bound", 1); rb_jbuf_bool(out, 1);
        rb_jbuf_key(out, "output_sha256", 1); rb_jbuf_raw(out, "{");
        rb_jbuf_key(out, "rolling_stock", 0); rb_jbuf_str(out, run->sha[0]);
        rb_jbuf_key(out, "stations", 1); rb_jbuf_str(out, run->sha[1]);
        rb_jbuf_raw(out, "}");
        end_ok_json(out);
    }
    HeapFree(GetProcessHeap(), 0, run);
}
