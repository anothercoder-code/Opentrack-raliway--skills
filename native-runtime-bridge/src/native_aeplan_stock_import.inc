/* Reviewed stock AePlan a2p import for the authored single-segment fixture.
 * Include after native_legacy_infrastructure_picker_cancel.inc. */
#define RB_AEPLAN_JAVA_ROOT "D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/support/aeplan-corretto8"
static const char g_aeplan_java_path[] = RB_AEPLAN_JAVA_ROOT "/bin/javaw.exe";
static const WCHAR g_aeplan_java_file[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\support\\aeplan-corretto8\\bin\\javaw.exe";
static const WCHAR g_aeplan_jvm_file[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\support\\aeplan-corretto8\\bin\\server\\jvm.dll";
#undef RB_AEPLAN_JAVA_ROOT

static const char g_aeplan_java_sha[] = "f79fd4b14e35f202ad7463162e551accefd209fa0c127fb337eeaccf8c96a845";
static const char g_aeplan_jvm_sha[] = "f1abb141b2e73529cef3b000c53899222adda532af8fb0456408c1265c1a9fad";
static const char g_aeplan_jar_sha[] = "7ddcb5759fa51e0819373227dbb430d479046b62c614529143d64e011101cfbe";
static const BYTE g_aeplan_stock_java_call[] = {0xe8, 0x8d, 0x97, 0x18, 0x00};

typedef struct {
    const char *sha256;
    int expected_save_changes;
} RbAeplanFixture;

static const RbAeplanFixture g_aeplan_fixtures[] = {
    {"a1a1b1f07629a239509c1fe15c8ba4b6788a183e3b0cf3397f6e6cdd381f579a", 0},
    {"5b0b58d7432bbc2c2736ebd76e1b6ad6ec0a969655262659352fbe9f6b55c032", 1},
};

static const RbAeplanFixture *aeplan_fixture_by_digest(const char *sha256)
{
    unsigned i;
    for (i = 0; i < _countof(g_aeplan_fixtures); ++i) {
        if (!strcmp(sha256, g_aeplan_fixtures[i].sha256)) return &g_aeplan_fixtures[i];
    }
    return NULL;
}

typedef Id (__cdecl *RbAeplanJavaDispatch)(Id, Sel);

typedef struct {
    Id app, original_doc, startup_empty_doc, previous_directory, java_string;
    Sel java_selector;
    BYTE *java_call;
    ULONG original_displacement, hook_displacement;
    DWORD thread;
    RbAeplanJavaDispatch original_dispatch;
    RbOttOpenReceipt picker;
    const char *path, *stage;
    WCHAR plist[RB_MAX_PATH_LEN], map[RB_MAX_PATH_LEN];
    unsigned edges, ends, tracked_document_count, document_count_before, document_count_after;
    int edge_length, window_number, hook_installed, hook_restored, java_handed_off, action_returned;
    int original_import_file_verified, original_import_source_verified, import_directory_preserved;
} RbAeplanStockImport;

static RbAeplanStockImport *g_aeplan_import_active;

static int aeplan_fresh_output(const WCHAR *path)
{
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
}

static int aeplan_no_java_option_overrides(void)
{
    static const WCHAR *const names[] = {L"_JAVA_OPTIONS", L"JAVA_TOOL_OPTIONS", L"JDK_JAVA_OPTIONS"};
    WCHAR value[2];
    unsigned i;
    for (i = 0; i < _countof(names); ++i) {
        SetLastError(ERROR_SUCCESS);
        if (GetEnvironmentVariableW(names[i], value, _countof(value)) ||
            GetLastError() != ERROR_ENVVAR_NOT_FOUND) return 0;
    }
    return 1;
}

static int aeplan_swap_java_target(RbAeplanStockImport *job, ULONG expected, ULONG replacement)
{
    DWORD old, previous;
    ULONG actual;
    int flushed, protected;
    if (*job->java_call != 0xe8) return 0;
    memcpy(&actual, job->java_call + 1, sizeof(actual));
    if (actual != expected || !VirtualProtect(job->java_call, 5u, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy(job->java_call + 1, &replacement, sizeof(replacement));
    flushed = FlushInstructionCache(GetCurrentProcess(), job->java_call, 5u) != 0;
    protected = VirtualProtect(job->java_call, 5u, old, &previous) != 0;
    memcpy(&actual, job->java_call + 1, sizeof(actual));
    job->hook_installed = actual == job->hook_displacement;
    return actual == replacement && flushed && protected;
}

static int aeplan_restore_java_target(RbAeplanStockImport *job)
{
    if (job->hook_installed && !aeplan_swap_java_target(job, job->hook_displacement, job->original_displacement))
        return 0;
    return !memcmp(job->java_call, g_aeplan_stock_java_call, sizeof(g_aeplan_stock_java_call));
}

static Id __declspec(noinline) __cdecl aeplan_java_for_stock_import(Id app, Sel selector)
{
    RbAeplanStockImport *job = g_aeplan_import_active;
    RbAeplanJavaDispatch original = job ? job->original_dispatch : (RbAeplanJavaDispatch)g_objc_send;
    if (!job || _ReturnAddress() != job->java_call + 5u || GetCurrentThreadId() != job->thread ||
        app != job->app || selector != job->java_selector)
        return original(app, selector);

    job->stage = "verifying_original_aeplan_java_request";
    if (!job->picker.verified || !job->picker.accepted || !job->picker.file_ok ||
        job->java_handed_off || !aeplan_fresh_output(job->plist) || !aeplan_fresh_output(job->map)) return NULL;
    job->hook_restored = aeplan_restore_java_target(job);
    if (!job->hook_restored) return NULL;

    job->java_handed_off = 1;
    job->stage = "waiting_for_stock_aeplan_a2p";
    return job->java_string;
}

static void aeplan_stock_open(void *raw)
{
    RbAeplanStockImport *job = raw;
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    job->stage = "binding_stock_aeplan_java_lookup";
    if (!base || g_aeplan_import_active) return;
    job->java_call = base + (0x5979cau - 0x400000u);
    if (memcmp(job->java_call, g_aeplan_stock_java_call, sizeof(g_aeplan_stock_java_call))) return;
    memcpy(&job->original_displacement, g_aeplan_stock_java_call + 1, sizeof(job->original_displacement));
    job->original_dispatch = (RbAeplanJavaDispatch)(base + (0x72115cu - 0x400000u));
    job->hook_displacement = (ULONG)((ULONG_PTR)aeplan_java_for_stock_import - ((ULONG_PTR)job->java_call + 5u));
    job->java_selector = SEL("javaExeFileName");
    job->thread = GetCurrentThreadId();
    job->java_string = make_nsstring_ansi(g_aeplan_java_path);
    if (!job->java_selector || !job->java_string) return;

    g_aeplan_import_active = job;
    __try {
        if (aeplan_swap_java_target(job, job->original_displacement, job->hook_displacement)) {
            job->stage = "opening_reviewed_aeplan_fixture";
            job->action_returned = reviewed_native_open_picker(
                job->app, "importNetworkDataAeplan:", NULL, job->path, 1, &job->picker);
        }
    } __finally {
        if (!job->hook_restored) job->hook_restored = aeplan_restore_java_target(job);
        g_aeplan_import_active = NULL;
    }
}

static void aeplan_restore_import_directory(void *raw)
{
    RbAeplanStockImport *job = raw;
    Id actual;
    VOID1(job->app, "setLastImportDirectory:", job->previous_directory);
    actual = SEND0(job->app, "lastImportDirectory");
    job->import_directory_preserved = actual == job->previous_directory ||
        (actual && CHAR1(actual, "isEqualToString:", job->previous_directory));
    VOID0(job->previous_directory, "release");
}

static int aeplan_is_untracked_empty_untitled(Id doc)
{
    Id graphics;
    if (!doc || rb_policy_find_doc_by_ptr(&g_policy, doc) ||
        !live_session_worksheet_is_untitled(doc) || CHAR0(doc, "isDirty")) return 0;
    graphics = SEND0(doc, "graphicArray");
    return graphics && UINT0(graphics, "count") == 0u;
}

static int aeplan_bind_existing_worksheets(RbAeplanStockImport *job)
{
    Id docs = SEND0(g_lookup("OTDocument"), "documentList");
    job->document_count_before = docs ? UINT0(docs, "count") : 0u;
    if (!doc_is_live(job->original_doc)) return 0;
    if (job->document_count_before == 1u) return AT(docs, 0u) == job->original_doc;
    if (job->document_count_before == 2u) {
        Id other = AT(docs, AT(docs, 0u) == job->original_doc ? 1u : 0u);
        if (other != job->original_doc && aeplan_is_untracked_empty_untitled(other)) {
            job->startup_empty_doc = other;
            return 1;
        }
    }
    return 0;
}

static int aeplan_read_new_worksheet(RbAeplanStockImport *job)
{
    const Class doc_class = g_lookup("OTDocument"), edge_class = g_lookup("OTEdgeModel");
    const Class end_class = g_lookup("OTEndModel");
    Id docs = SEND0(doc_class, "documentList"), candidate = NULL, graphics, native_name;
    const char *name;
    unsigned i, count;
    job->document_count_after = docs ? UINT0(docs, "count") : 0u;
    if (job->document_count_after != job->document_count_before + 1u ||
        !doc_is_live(job->original_doc) ||
        (job->startup_empty_doc && !aeplan_is_untracked_empty_untitled(job->startup_empty_doc))) return 0;
    for (i = 0; i < job->document_count_after; ++i) {
        Id doc = AT(docs, i);
        if (doc == job->original_doc || doc == job->startup_empty_doc) continue;
        if (candidate) return 0;
        candidate = doc;
    }
    if (!live_session_worksheet_is_untitled(candidate)) return 0;
    native_name = SEND0(candidate, "importFileName");
    name = native_name ? CSTR0(native_name) : NULL;
    if (name && name[0] == '/' && strlen(name) >= 4u && name[2] == ':') ++name;
    job->original_import_file_verified = name && ott_open_path_equal(name, job->path);
    job->original_import_source_verified = CHAR1(
        SEND0(candidate, "importSource"), "isEqualToString:", make_nsstring_ansi("AePlan")) != 0;
    job->window_number = INT0(SEND0(candidate, "docWindow"), "windowNumber");
    graphics = SEND0(candidate, "graphicArray");
    count = UINT0(graphics, "count");
    if (!graphics || !count || count > 32u || job->window_number <= 0 ||
        !job->original_import_file_verified || !job->original_import_source_verified) return 0;
    for (i = 0; i < count; ++i) {
        Id object = AT(graphics, i);
        if (observe_exact_class(object, edge_class)) {
            ++job->edges;
            job->edge_length = INT0(object, "length_m");
        }
        if (observe_exact_class(object, end_class)) ++job->ends;
    }
    return job->edges == 1u && job->edge_length == 250 && job->ends == 4u;
}

static int aeplan_stock_jar_path(WCHAR path[RB_MAX_PATH_LEN])
{
    Id bundle = SEND0(g_lookup("NSBundle"), "mainBundle");
    const char *name = bundle ? CSTR0(SEND0(bundle, "bundlePath")) : NULL;
    WCHAR exe[RB_MAX_PATH_LEN], bundle_path[RB_MAX_PATH_LEN], *separator;
    WCHAR canonical[RB_MAX_PATH_LEN];
    DWORD n = GetModuleFileNameW(NULL, exe, _countof(exe)), length;
    if (!name || !n || n >= _countof(exe) || !(separator = wcsrchr(exe, L'\\')) ||
        _wcsicmp(separator + 1, L"OpenTrack.exe")) return 0;
    *separator = L'\0';
    if (name[0] == '/' && strlen(name) >= 4u && name[2] == ':') ++name;
    if (!protim_ascii_path(name) || !MultiByteToWideChar(CP_ACP, 0, name, -1, bundle_path, _countof(bundle_path)))
        return 0;
    length = GetFullPathNameW(bundle_path, _countof(canonical), canonical, NULL);
    if (!length || length >= _countof(canonical)) return 0;
    if (canonical[length - 1u] == L'\\') canonical[length - 1u] = L'\0';
    if (_wcsicmp(canonical, exe)) return 0;
    return !wcscpy_s(path, RB_MAX_PATH_LEN, exe) &&
        !wcscat_s(path, RB_MAX_PATH_LEN, L"\\Resources\\railML4OT.jar");
}

static void handle_native_aeplan_stock_import(RbExecCtx *ctx)
{
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *input = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const Class app_class = g_lookup("OTController"), doc_class = g_lookup("OTDocument");
    const Class railml_class = g_lookup("OTRailML"), edge_class = g_lookup("OTEdgeModel");
    const RbAeplanFixture *fixture = NULL;
    RbAeplanStockImport job = {0};
    RbExportDbRun encoder = {0};
    RbDocSlot *slot;
    RbJsonBuf *out = &ctx->response;
    HANDLE doc_lock = INVALID_HANDLE_VALUE, input_lock = INVALID_HANDLE_VALUE;
    HANDLE java_lock = INVALID_HANDLE_VALUE, jvm_lock = INVALID_HANDLE_VALUE, jar_lock = INVALID_HANDLE_VALUE;
    WCHAR cwd[RB_MAX_PATH_LEN], current[RB_MAX_PATH_LEN], input_wide[RB_MAX_PATH_LEN], jar[RB_MAX_PATH_LEN];
    char input_ansi[RB_MAX_PATH_LEN], code[64], error[160], disk_sha[65], before[65], after[65];
    char plist_hash[65] = {0}, map_hash[65] = {0};
    const WCHAR *separator;
    size_t dir_size;
    DWORD cwd_size;
    Id view, window;
    int verified = 0, cwd_preserved = 0, worksheet_unchanged = 0, input_unchanged = 0;

    if (!ctx->params || ctx->params->count != 3u || !valid_sha256_text(source_sha) || !input ||
        !rb_policy_utf8_to_wide_and_ansi(input, input_wide, _countof(input_wide), input_ansi, sizeof(input_ansi),
                                        error, sizeof(error)) || !protim_ascii_path(input_ansi) ||
        strlen(input_ansi) >= MAX_PATH || !live_plain_path(input_wide, 1)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(out, ctx->id_val, code, error);
        return;
    }
    separator = wcsrchr(slot->source_path, L'\\');
    if (!separator || !worksheet_file_suffix(slot->source_path, L".opentrack")) goto invalid;
    dir_size = (size_t)(separator + 1 - slot->source_path);
    if (wcslen(input_wide) <= dir_size || _wcsnicmp(input_wide, slot->source_path, dir_size) ||
        _wcsicmp(input_wide + dir_size, L"Fixture.aeplan") ||
        wcsncpy_s(job.plist, _countof(job.plist), input_wide, dir_size) ||
        wcsncpy_s(job.map, _countof(job.map), input_wide, dir_size) ||
        wcscat_s(job.plist, _countof(job.plist), L"Fixture.plist") ||
        wcscat_s(job.map, _countof(job.map), L"Fixture.aeplan.map")) goto invalid;

    job.app = get_controller();
    job.original_doc = (Id)slot->doc_ptr;
    job.path = input_ansi;
    job.stage = "binding_licensed_aeplan_worksheet";
    cwd_size = GetCurrentDirectoryW(_countof(cwd), cwd);
    encoder.archiver = g_lookup("NSArchiver");
    __try {
        if (!g_fingerprinted || !cwd_size || cwd_size >= _countof(cwd) || !live_plain_path(cwd, 1) ||
            !legacy_infrastructure_editor_mode(job.app, 1) || !legacy_infrastructure_normal_loop()) __leave;
        job.stage = "binding_aeplan_tracked_worksheet";
        job.tracked_document_count = rb_policy_active_doc_count(&g_policy);
        if (!slot->retained_worksheet || !observe_exact_class(job.original_doc, doc_class) ||
            CHAR0(job.original_doc, "isDirty") || SEND0(job.app, "currentDocument") != job.original_doc ||
            job.tracked_document_count != 1u) __leave;
        job.stage = "checking_aeplan_native_worksheet_baseline";
        if (!aeplan_bind_existing_worksheets(&job)) __leave;
        job.stage = "binding_aeplan_active_worksheet_window";
        view = SEND0(job.original_doc, "documentView");
        window = SEND0(job.original_doc, "docWindow");
        if (!window || CHAR0(window, "isMiniaturized") || !observe_exact_class(view, g_lookup("OTDocView")) ||
            SEND0(view, "window") != window || SEND0(job.app, "currentDocView") != view) __leave;

        job.stage = "verifying_stock_aeplan_methods";
        if (!protim_method(app_class, "importNetworkDataAeplan:", "v12@0:4@8", 0x430a24u) ||
            !protim_method(app_class, "javaExeFileName", "@8@0:4", 0x42ec44u) ||
            !protim_method(app_class, "doOpen:asGModel:openWithoutImages:", "@17@0:4@8c12c16", 0x434248u) ||
            !protim_method(app_class, "lastImportDirectory", "@8@0:4", 0x435974u) ||
            !protim_method(app_class, "setLastImportDirectory:", "v12@0:4@8", 0x435a24u) ||
            !protim_method(railml_class, "importNetworkDataAeplan", "v8@0:4", 0x5977b8u) ||
            !protim_method(doc_class, "importFileName", "@8@0:4", 0x49cad8u) ||
            !protim_method(doc_class, "importSource", "@8@0:4", 0x49cb20u) ||
            !protim_method(edge_class, "length_m", "i8@0:4", 0x4baef8u)) __leave;

        job.stage = "sealing_aeplan_inputs_and_fresh_outputs";
        if (!aeplan_fresh_output(job.plist) || !aeplan_fresh_output(job.map) ||
            !pref_session_file(slot->source_path, &doc_lock, disk_sha) || strcmp(disk_sha, source_sha) ||
            !pref_session_file(input_wide, &input_lock, disk_sha)) __leave;
        fixture = aeplan_fixture_by_digest(disk_sha);
        if (!fixture || !export_db_live_digest(&encoder, job.original_doc, before)) __leave;

        job.stage = "sealing_stock_jar_and_reviewed_java";
        if (!aeplan_no_java_option_overrides() || !aeplan_stock_jar_path(jar) ||
            !pref_session_file(jar, &jar_lock, disk_sha) || strcmp(disk_sha, g_aeplan_jar_sha) ||
            !pref_session_file(g_aeplan_java_file, &java_lock, disk_sha) || strcmp(disk_sha, g_aeplan_java_sha) ||
            !pref_session_file(g_aeplan_jvm_file, &jvm_lock, disk_sha) || strcmp(disk_sha, g_aeplan_jvm_sha)) __leave;

        job.previous_directory = SEND0(SEND0(job.app, "lastImportDirectory"), "retain");
        if (!job.previous_directory || rb_exception_invoke(aeplan_stock_open, &job, NULL) != 1 ||
            !job.action_returned || !job.hook_restored || !job.java_handed_off || g_alert_triggered ||
            !legacy_infrastructure_normal_loop()) __leave;

        job.stage = "checking_stock_aeplan_outputs";
        if (!live_regular_digest(job.plist, plist_hash) || !live_regular_digest(job.map, map_hash)) __leave;
        job.stage = "reading_original_aeplan_worksheet";
        if (!aeplan_read_new_worksheet(&job)) __leave;
        job.stage = "checking_aeplan_inputs_after_import";
        input_unchanged = live_regular_digest(input_wide, disk_sha) && !strcmp(disk_sha, fixture->sha256);
        worksheet_unchanged = observe_document(slot->source_path) == job.original_doc &&
            !CHAR0(job.original_doc, "isDirty") && export_db_live_digest(&encoder, job.original_doc, after) &&
            !strcmp(before, after) && live_regular_digest(slot->source_path, disk_sha) && !strcmp(disk_sha, source_sha);
        verified = input_unchanged && worksheet_unchanged && legacy_infrastructure_editor_mode(job.app, 1);
    } __finally {
        if (job.previous_directory) {
            DWORD size;
            (void)rb_exception_invoke(aeplan_restore_import_directory, &job, NULL);
            size = GetCurrentDirectoryW(_countof(current), current);
            if (size && size < _countof(current) && wcscmp(cwd, current) && SetCurrentDirectoryW(cwd))
                size = GetCurrentDirectoryW(_countof(current), current);
            cwd_preserved = size && size < _countof(current) && !wcscmp(cwd, current);
        }
        if (jvm_lock != INVALID_HANDLE_VALUE) CloseHandle(jvm_lock);
        if (java_lock != INVALID_HANDLE_VALUE) CloseHandle(java_lock);
        if (jar_lock != INVALID_HANDLE_VALUE) CloseHandle(jar_lock);
        if (input_lock != INVALID_HANDLE_VALUE) CloseHandle(input_lock);
        if (doc_lock != INVALID_HANDLE_VALUE) CloseHandle(doc_lock);
    }
    if (verified && (!job.import_directory_preserved || !cwd_preserved)) {
        job.stage = "restoring_original_aeplan_import_state";
        verified = 0;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, verified ? "imported" : "import_unverified");
    export_db_put_string(out, "stage", verified ? "original_aeplan_import_verified" : job.stage);
    export_db_put_string(out, "open_picker_stage", job.picker.stage);
    export_db_put_string(out, "input_sha256", input_unchanged ? fixture->sha256 : NULL);
    export_db_put_string(out, "java_sha256", job.java_handed_off ? g_aeplan_java_sha : NULL);
    export_db_put_string(out, "jar_sha256", job.java_handed_off ? g_aeplan_jar_sha : NULL);
    export_db_put_string(out, "gmodel_sha256", *plist_hash ? plist_hash : NULL);
    export_db_put_string(out, "map_sha256", *map_hash ? map_hash : NULL);
    export_db_put_string(out, "import_file_name", job.original_import_file_verified ? input : NULL);
    export_db_put_string(out, "import_source", job.original_import_source_verified ? "AePlan" : NULL);
    rb_jbuf_key(out, "native_panel_response_verified", 1); rb_jbuf_bool(out, job.picker.verified);
    rb_jbuf_key(out, "panel_hook_restored", 1); rb_jbuf_bool(out, job.picker.restored);
    rb_jbuf_key(out, "java_callsite_restored", 1); rb_jbuf_bool(out, job.hook_restored);
    rb_jbuf_key(out, "stock_java_lookup_reached", 1); rb_jbuf_bool(out, job.java_handed_off);
    rb_jbuf_key(out, "worksheet_unchanged", 1); rb_jbuf_bool(out, worksheet_unchanged);
    rb_jbuf_key(out, "import_directory_preserved", 1); rb_jbuf_bool(out, job.import_directory_preserved);
    rb_jbuf_key(out, "process_directory_preserved", 1); rb_jbuf_bool(out, cwd_preserved);
    rb_jbuf_key(out, "tracked_document_count", 1); rb_jbuf_uint(out, job.tracked_document_count);
    rb_jbuf_key(out, "native_document_count_before", 1); rb_jbuf_uint(out, job.document_count_before);
    rb_jbuf_key(out, "native_document_count_after", 1); rb_jbuf_uint(out, job.document_count_after);
    rb_jbuf_key(out, "startup_empty_untitled_present", 1); rb_jbuf_bool(out, job.startup_empty_doc != NULL);
    rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, job.window_number);
    rb_jbuf_key(out, "edge_count", 1); rb_jbuf_uint(out, job.edges);
    rb_jbuf_key(out, "end_count", 1); rb_jbuf_uint(out, job.ends);
    rb_jbuf_key(out, "edge_length_m", 1); rb_jbuf_int(out, job.edge_length);
    end_ok_json(out);
    return;

invalid:
    write_error_json(out, ctx->id_val, "INVALID_PARAMS",
                     "Use one reviewed active worksheet, its SHA-256, and the adjacent ASCII Fixture.aeplan");
}
