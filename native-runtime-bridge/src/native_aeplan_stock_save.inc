/* Exercise stock AePlan Save and Export for the reviewed Fixture.aeplan copy.
 * Include after native_aeplan_stock_import.inc and native_simon_stock_import.inc. */
static const BYTE g_aeplan_save_java_call[] = {0xe8, 0xad, 0x9c, 0x18, 0x00};
static const BYTE g_aeplan_save_modal_call[] = {0xe8, 0x55, 0xe0, 0x11, 0x00};
static const WCHAR g_aeplan_save_stage_prefix[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\aeplan-";

typedef struct {
    RbAeplanStockImport java;
    RbSimonImport modal;
    RbTrafitSavePanel export_picker;
    Id railml, doc;
    const Ivar *console_panel, *console_view, *answer;
    const RbAeplanFixture *fixture;
    HANDLE source_lock;
    const char *stage;
    WCHAR source[RB_MAX_PATH_LEN], map[RB_MAX_PATH_LEN], plist[RB_MAX_PATH_LEN];
    WCHAR candidate[RB_MAX_PATH_LEN], backup[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN];
    char candidate_hash[65];
    int exporting, proceed, changes, answered, invoked, modal_entered, console_verified, close_verified;
    int answer_verified, java_restored, modal_restored;
} RbAeplanStockSave;

static RbAeplanStockSave *g_aeplan_save_active;

static Id aeplan_save_object(Id value, const Ivar *ivar)
{
    Id object;
    memcpy(&object, (const BYTE *)value + ivar->offset, sizeof(object));
    return object;
}

static int aeplan_save_matches_path(Id value, const char *path)
{
    const char *text = value ? CSTR0(value) : NULL;
    if (text && text[0] == '/' && strlen(text) >= 4u && text[2] == ':') ++text;
    return text && ott_open_path_equal(text, path);
}

static int aeplan_save_console_line(const char *text, const char *line)
{
    const char *start = strstr(text, line);
    char end;
    if (!start || (start != text && start[-1] != '\n')) return 0;
    end = start[strlen(line)];
    return end == '\r' || end == '\n' || end == '\0';
}

static int aeplan_save_restore_java(RbAeplanStockSave *job)
{
    RbAeplanStockImport *java = &job->java;
    if (java->hook_installed &&
        !aeplan_swap_java_target(java, java->hook_displacement, java->original_displacement)) return 0;
    return !memcmp(java->java_call, g_aeplan_save_java_call, sizeof(g_aeplan_save_java_call));
}

static Id __declspec(noinline) __cdecl aeplan_save_java(Id app, Sel selector)
{
    RbAeplanStockSave *job = g_aeplan_save_active;
    RbAeplanStockImport *java = job ? &job->java : NULL;
    RbAeplanJavaDispatch original = java ? java->original_dispatch : (RbAeplanJavaDispatch)g_objc_send;
    char sha[65];
    if (!java || _ReturnAddress() != java->java_call + 5u ||
        GetCurrentThreadId() != java->thread || app != java->app || selector != java->java_selector)
        return original(app, selector);

    job->stage = "checking_stock_aeplan_save_gmodel";
    if (java->java_handed_off || !live_regular_digest(job->plist, sha) || !aeplan_fresh_output(job->candidate) ||
        (job->exporting && (!job->export_picker.verified || !job->export_picker.accepted ||
                            !job->export_picker.file_ok || !aeplan_fresh_output(job->target))))
        return NULL;
    job->java_restored = aeplan_save_restore_java(job);
    if (!job->java_restored) return NULL;
    job->stage = "waiting_for_stock_aeplan_p2a";
    java->java_handed_off = 1;
    return java->java_string;
}

static void aeplan_save_console_reply(void *raw)
{
    RbAeplanStockSave *job = raw;
    Id view = aeplan_save_object(job->railml, job->console_view);
    Id string = view ? SEND0(view, "string") : NULL;
    const char *text = string ? CSTR0(string) : NULL;
    char sha[65];
    int answer;
    job->stage = "checking_stock_aeplan_save_console";
    if (text && strlen(text) < 8192u && SEND0(view, "window") == job->modal.panel &&
        aeplan_save_console_line(text, "Starting search for changes...") &&
        aeplan_save_console_line(text, "Total warnings: 0") &&
        aeplan_save_console_line(text, "Finished search for changes.")) {
        if (aeplan_save_console_line(text, "Total changes: 0")) job->changes = 0;
        if (aeplan_save_console_line(text, "Total changes: 1")) job->changes = 1;
    }
    job->console_verified = job->changes == job->fixture->expected_save_changes &&
        live_regular_digest(job->candidate, job->candidate_hash) &&
        strcmp(job->candidate_hash, job->fixture->sha256) &&
        live_regular_digest(job->source, sha) && !strcmp(sha, job->fixture->sha256) &&
        aeplan_fresh_output(job->backup) && (!job->exporting || aeplan_fresh_output(job->target));
    job->answered = job->proceed && job->console_verified ? 2 : 3;
    VOID1(job->railml, job->answered == 2 ? "importConsoleAcceptPressed:" : "importConsoleCancelPressed:", NULL);
    memcpy(&answer, (const BYTE *)job->railml + job->answer->offset, sizeof(answer));
    job->answer_verified = answer == job->answered;
    job->close_verified = !CHAR0(job->modal.panel, "isVisible");

    /* Stock copies the two paths only after its marked modal returns. */
    if (job->answered == 2 && !job->exporting) {
        CloseHandle(job->source_lock);
        job->source_lock = INVALID_HANDLE_VALUE;
    }
}

static Id __cdecl aeplan_save_modal_event(Id app, Sel selector, unsigned mask, Id deadline, Id mode, signed char dequeue)
{
    RbAeplanStockSave *job = g_aeplan_save_active;
    RbSimonImport *modal = job ? &job->modal : NULL;
    RbSimonNextEvent original = modal ? modal->original_next_event : (RbSimonNextEvent)g_objc_send;
    if (modal && app == modal->ns_app && GetCurrentThreadId() == modal->thread &&
        selector == SEL("nextEventMatchingMask:untilDate:inMode:dequeue:") && mode == modal->modal_mode &&
        mask == (unsigned)-1 && dequeue == 1 && job->java.java_handed_off && !job->modal_entered) {
        const BYTE *session = NULL;
        Id pane = aeplan_save_object(job->railml, job->console_panel), owner, window;
        short level;
        int previous;
        memcpy(&session, modal->appkit + 0x2b962cu, sizeof(session));
        if (session && pane && CHAR1(pane, "isKindOfClass:", g_lookup("NSPanel"))) {
            memcpy(&owner, session, sizeof(owner));
            memcpy(&window, session + 4, sizeof(window));
            memcpy(&previous, session + 12, sizeof(previous));
            memcpy(&level, (const BYTE *)app + modal->running->offset, sizeof(level));
            if (owner == app && window == pane && previous == 1 && level == 2) {
                job->modal_entered = 1;
                modal->panel = pane;
                (void)rb_exception_invoke(aeplan_save_console_reply, job, NULL);
                memcpy(&level, (const BYTE *)app + modal->running->offset, sizeof(level));
                if (level != 1) {
                    VOID_INT(app, "stopModalWithCode:", -1000);
                    VOID0(pane, "close");
                }
                return NULL;
            }
        }
    }
    return original(app, selector, mask, deadline, mode, dequeue);
}

static int aeplan_save_prepare_hooks(RbAeplanStockSave *job)
{
    RbSimonImport *modal = &job->modal;
    RbAeplanStockImport *java = &job->java;
    BYTE *exe = (BYTE *)GetModuleHandleW(NULL);
    Class cls = g_lookup("NSApplication");
    const Id *mode;
    Method *stop, *run;
    if (!exe || !cls || g_aeplan_save_active || g_simon_active || g_aeplan_import_active) return 0;
    modal->appkit = (BYTE *)GetModuleHandleW(L"AppKit.dll");
    if (!modal->appkit) return 0;
    modal->running = g_get_ivar(cls, "_running");
    modal->ns_app = SEND0(cls, "sharedApplication");
    modal->next_event_call = modal->appkit + 0x8c1b0u;
    mode = (const Id *)(const void *)GetProcAddress((HMODULE)modal->appkit, "NSModalPanelRunLoopMode");
    stop = g_get_method(cls, SEL("stopModalWithCode:"));
    run = g_get_method(cls, SEL("runModalForWindow:"));
    java->java_call = exe + (0x5974aau - 0x400000u);
    if (!transrapid_import_ivar(modal->running, 0x32, "s") || !modal->ns_app ||
        (const BYTE *)mode != modal->appkit + 0x2b963cu || !*mode ||
        !stop || !stop->types || strcmp(stop->types, "v12@0:4i8") || stop->imp != modal->appkit + 0x8c4ecu ||
        !run || !run->types || strcmp(run->types, "i12@0:4@8") || run->imp != modal->appkit + 0x8c3e0u ||
        memcmp(modal->next_event_call, g_aeplan_save_modal_call, sizeof(g_aeplan_save_modal_call)) ||
        memcmp(java->java_call, g_aeplan_save_java_call, sizeof(g_aeplan_save_java_call))) return 0;
    modal->modal_mode = *mode;
    modal->original_next_event = (RbSimonNextEvent)(modal->appkit + 0x1aa20au);
    memcpy(&modal->original_displacement, g_aeplan_save_modal_call + 1, sizeof(modal->original_displacement));
    modal->hook_displacement = (ULONG)((ULONG_PTR)aeplan_save_modal_event - ((ULONG_PTR)modal->next_event_call + 5u));
    modal->thread = GetCurrentThreadId();
    java->original_dispatch = (RbAeplanJavaDispatch)(exe + (0x72115cu - 0x400000u));
    memcpy(&java->original_displacement, g_aeplan_save_java_call + 1, sizeof(java->original_displacement));
    java->hook_displacement = (ULONG)((ULONG_PTR)aeplan_save_java - ((ULONG_PTR)java->java_call + 5u));
    java->java_selector = SEL("javaExeFileName");
    java->java_string = make_nsstring_ansi(g_aeplan_java_path);
    java->thread = modal->thread;
    return java->java_selector && java->java_string;
}

static int aeplan_stock_export_picker(RbAeplanStockSave *job)
{
    int invoked = 0;
    job->stage = "invoking_original_aeplan_export_picker";
    return trafit_panel_dispatch(&job->export_picker, 0xae15u, job->target, job->target,
                                 job->java.app, "exportNetworkDataAeplan:", &invoked) && invoked;
}

static void aeplan_stock_save_action(void *raw)
{
    RbAeplanStockSave *job = raw;
    RbSimonImport *modal = &job->modal;
    RbAeplanStockImport *java = &job->java;
    if (job->exporting && !job->proceed) {
        job->invoked = aeplan_stock_export_picker(job);
        return;
    }
    job->stage = "binding_stock_aeplan_save_hooks";
    if (!aeplan_save_prepare_hooks(job)) return;
    g_aeplan_save_active = job;
    __try {
        modal->hook_installed = simon_swap_event_dispatch(modal, modal->original_displacement, modal->hook_displacement);
        if (modal->hook_installed &&
            aeplan_swap_java_target(java, java->original_displacement, java->hook_displacement)) {
            if (job->exporting) {
                job->invoked = aeplan_stock_export_picker(job);
            } else {
                job->stage = "invoking_original_aeplan_save";
                VOID1(java->app, "saveNetworkDataAeplan:", NULL);
                job->invoked = 1;
            }
        }
    } __finally {
        if (!job->java_restored) job->java_restored = aeplan_save_restore_java(job);
        if (modal->hook_installed)
            job->modal_restored = simon_swap_event_dispatch(modal, modal->hook_displacement, modal->original_displacement);
        g_aeplan_save_active = NULL;
    }
}

static int aeplan_save_path(WCHAR target[RB_MAX_PATH_LEN], const WCHAR *directory, size_t length, const WCHAR *leaf)
{
    return !wcsncpy_s(target, RB_MAX_PATH_LEN, directory, length) &&
        !wcscat_s(target, RB_MAX_PATH_LEN, leaf);
}

static void handle_native_aeplan_stock_output(RbExecCtx *ctx, int exporting)
{
    const char *input = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *document_sha = rb_json_as_string(rb_json_get(ctx->params, "worksheet_sha256"));
    const char *map_sha = rb_json_as_string(rb_json_get(ctx->params, "map_sha256"));
    const char *decision = rb_json_as_string(rb_json_get(ctx->params, "decision"));
    const char *target_path = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const Class app_class = g_lookup("OTController"), doc_class = g_lookup("OTDocument");
    const Class railml_class = g_lookup("OTRailML");
    const Ivar *railml_engine;
    RbAeplanStockSave job = {0};
    RbExportDbRun encoder = {0};
    RbDocSlot *slot;
    RbJsonBuf *out = &ctx->response;
    HANDLE doc_lock = INVALID_HANDLE_VALUE, map_lock = INVALID_HANDLE_VALUE;
    HANDLE java_lock = INVALID_HANDLE_VALUE, jvm_lock = INVALID_HANDLE_VALUE, jar_lock = INVALID_HANDLE_VALUE;
    const WCHAR *separator;
    WCHAR jar[RB_MAX_PATH_LEN], cwd[RB_MAX_PATH_LEN], current[RB_MAX_PATH_LEN];
    char code[64], error[160], source_ansi[RB_MAX_PATH_LEN], worksheet_ansi[RB_MAX_PATH_LEN];
    char sha[65], actual[65] = {0}, backup[65] = {0}, plist[65] = {0};
    char target_hash[65] = {0}, before[65], after[65];
    Id view;
    size_t prefix, directory;
    int verified = 0, backup_present = 0, candidate_removed = 0, sidecars_preserved = 0;
    int source_preserved = 0, worksheet_live_preserved = 0, cwd_preserved = 0;
    DWORD cwd_size = 0;

    if (!ctx->params || ctx->params->count != (exporting ? 6u : 5u) || !input || !decision ||
        (strcmp(decision, "cancel") && strcmp(decision, "accept")) ||
        !valid_sha256_text(document_sha) || !valid_sha256_text(map_sha) ||
        !rb_policy_utf8_to_wide_and_ansi(input, job.source, _countof(job.source), source_ansi, sizeof(source_ansi),
                                        error, sizeof(error)) || !protim_ascii_path(source_ansi) ||
        strlen(source_ansi) >= MAX_PATH || !live_plain_path(job.source, 1)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(out, ctx->id_val, code, error);
        return;
    }
    prefix = _countof(g_aeplan_save_stage_prefix) - 1u;
    separator = wcsrchr(job.source, L'\\');
    if (_wcsnicmp(job.source, g_aeplan_save_stage_prefix, prefix) || !separator ||
        separator <= job.source + prefix || wcschr(job.source + prefix, L'\\') != separator ||
        _wcsicmp(separator + 1, L"Fixture.aeplan")) goto invalid;
    directory = (size_t)(separator + 1 - job.source);
    if (_wcsnicmp(slot->source_path, job.source, directory) ||
        _wcsicmp(slot->source_path + directory, L"AePlanSaveWork.opentrack") ||
        !WideCharToMultiByte(CP_ACP, 0, slot->source_path, -1, worksheet_ansi, sizeof(worksheet_ansi), NULL, NULL) ||
        !aeplan_save_path(job.map, job.source, directory, L"Fixture.aeplan.map") ||
        !aeplan_save_path(job.backup, job.source, directory,
                          exporting ? L"AePlanExported.xml.1.backup" : L"Fixture.aeplan.1.backup") ||
        !aeplan_save_path(job.plist, job.source, directory, L"AePlanSaveWork.plist") ||
        !aeplan_save_path(job.candidate, job.source, directory, L"AePlanSaveWork.temp")) goto invalid;

    job.exporting = exporting;
    job.proceed = !strcmp(decision, "accept");
    if (exporting) {
        job.export_picker.decision = job.proceed ? RB_OTML_PANEL_SAVE : RB_OTML_PANEL_CANCEL;
        if (!target_path || !aeplan_save_path(job.target, job.source, directory, L"AePlanExported.xml") ||
            !trafit_panel_prepare(&job.export_picker, job.target, target_path) ||
            !protim_ascii_path(job.export_picker.ansi)) goto invalid;
    }

    job.java.app = get_controller();
    job.doc = (Id)slot->doc_ptr;
    job.source_lock = INVALID_HANDLE_VALUE;
    job.changes = -1;
    job.stage = exporting ? "binding_original_aeplan_export_worksheet" : "binding_original_aeplan_save_worksheet";
    __try {
        if (!g_fingerprinted || !legacy_infrastructure_editor_mode(job.java.app, 1) ||
            !legacy_infrastructure_normal_loop() || !slot->retained_worksheet ||
            !observe_exact_class(job.doc, doc_class) || CHAR0(job.doc, "isDirty") ||
            SEND0(job.java.app, "currentDocument") != job.doc ||
            observe_document(slot->source_path) != job.doc) __leave;
        view = SEND0(job.doc, "documentView");
        if (!view || SEND0(job.java.app, "currentDocView") != view || SEND0(view, "document") != job.doc) __leave;
        if (!aeplan_save_matches_path(SEND0(job.doc, "docFileName"), worksheet_ansi) ||
            !aeplan_save_matches_path(SEND0(job.doc, "importFileName"), source_ansi) ||
            !simon_string_equals(SEND0(job.doc, "importSource"), "AePlan")) __leave;

        job.stage = "sealing_original_aeplan_save_methods";
        railml_engine = g_get_ivar(app_class, "railMLEngine");
        job.console_panel = g_get_ivar(railml_class, "consolePanel");
        job.console_view = g_get_ivar(railml_class, "consoleTextView");
        job.answer = g_get_ivar(railml_class, "aePlanExportAnswer");
        if (!transrapid_import_ivar(railml_engine, 424, "@") ||
            !transrapid_import_ivar(job.console_panel, 84, "@") || !transrapid_import_ivar(job.console_view, 88, "@") ||
            !transrapid_import_ivar(job.answer, 24, "i") ||
            !protim_method(app_class, exporting ? "exportNetworkDataAeplan:" : "saveNetworkDataAeplan:",
                           "v12@0:4@8", exporting ? 0x4309bcu : 0x430954u) ||
            !protim_method(app_class, "javaExeFileName", "@8@0:4", 0x42ec44u) ||
            !protim_method(railml_class, exporting ? "exportNetworkDataAeplan" : "saveNetworkDataAeplan",
                           "v8@0:4", exporting ? 0x596e8cu : 0x596db0u) ||
            !protim_method(railml_class, "exportNetworkDataAeplanToFileName:withAePlanFileName:", "v16@0:4@8@12", 0x5971dcu) ||
            !protim_method(railml_class, "importConsoleAcceptPressed:", "v12@0:4@8", 0x597f90u) ||
            !protim_method(railml_class, "importConsoleCancelPressed:", "v12@0:4@8", 0x597fd0u) ||
            !protim_method(doc_class, "saveAs_plist", "c8@0:4", 0x49db80u)) __leave;
        job.railml = aeplan_save_object(job.java.app, railml_engine);
        if (!observe_exact_class(job.railml, railml_class) ||
            CHAR0(aeplan_save_object(job.railml, job.console_panel), "isVisible")) __leave;

        job.stage = "sealing_aeplan_save_files";
        if (!aeplan_fresh_output(job.plist) || !aeplan_fresh_output(job.candidate) || !aeplan_fresh_output(job.backup) ||
            !pref_session_file(job.source, &job.source_lock, sha)) __leave;
        job.fixture = aeplan_fixture_by_digest(sha);
        if (!job.fixture || !pref_session_file(job.map, &map_lock, sha) || strcmp(sha, map_sha) ||
            !pref_session_file(slot->source_path, &doc_lock, sha) || strcmp(sha, document_sha) ||
            !aeplan_no_java_option_overrides() || !aeplan_stock_jar_path(jar) ||
            !pref_session_file(jar, &jar_lock, sha) || strcmp(sha, g_aeplan_jar_sha) ||
            !pref_session_file(g_aeplan_java_file, &java_lock, sha) || strcmp(sha, g_aeplan_java_sha) ||
            !pref_session_file(g_aeplan_jvm_file, &jvm_lock, sha) || strcmp(sha, g_aeplan_jvm_sha)) __leave;

        if (exporting) {
            job.stage = "sealing_aeplan_export_target_and_worksheet";
            cwd_size = GetCurrentDirectoryW(_countof(cwd), cwd);
            encoder.archiver = g_lookup("NSArchiver");
            if (job.fixture->expected_save_changes != 1 || !cwd_size || cwd_size >= _countof(cwd) ||
                !live_plain_path(cwd, 1) || !live_plain_path(job.target, 0) || !aeplan_fresh_output(job.target) ||
                !export_db_live_digest(&encoder, job.doc, before)) __leave;
        }

        if (rb_exception_invoke(aeplan_stock_save_action, &job, NULL) != 1 || !job.invoked) __leave;
        job.stage = exporting ? "reading_original_aeplan_export_files" : "reading_original_aeplan_save_files";
        if (!live_regular_digest(job.source, actual)) __leave;
        source_preserved = !strcmp(actual, job.fixture->sha256);
        backup_present = live_regular_digest(job.backup, backup);
        candidate_removed = aeplan_fresh_output(job.candidate);
        sidecars_preserved = live_regular_digest(job.map, sha) && !strcmp(sha, map_sha) &&
            live_regular_digest(slot->source_path, sha) && !strcmp(sha, document_sha);
        if (!candidate_removed || !sidecars_preserved || g_alert_triggered || !legacy_infrastructure_normal_loop()) __leave;
        if (exporting) {
            worksheet_live_preserved = observe_document(slot->source_path) == job.doc && !CHAR0(job.doc, "isDirty") &&
                export_db_live_digest(&encoder, job.doc, after) && !strcmp(before, after);
            if (!source_preserved || !worksheet_live_preserved || !job.export_picker.verified ||
                !job.export_picker.restored || !aeplan_fresh_output(job.backup)) __leave;
            if (!job.proceed) {
                verified = !job.export_picker.accepted && !job.export_picker.file_ok &&
                    !job.java.java_handed_off && !job.modal_entered &&
                    aeplan_fresh_output(job.plist) && aeplan_fresh_output(job.target);
                __leave;
            }
        }
        if (!live_regular_digest(job.plist, plist) ||
            !job.java_restored || !job.modal_restored || !job.java.java_handed_off || !job.modal_entered ||
            !job.console_verified || !job.answer_verified || !job.close_verified) __leave;
        if (exporting) {
            verified = job.answered == 2 && live_regular_digest(job.target, target_hash) &&
                !strcmp(target_hash, job.candidate_hash);
        } else {
            verified = job.proceed
                ? job.answered == 2 && backup_present && !strcmp(backup, job.fixture->sha256) && !strcmp(actual, job.candidate_hash)
                : job.answered == 3 && aeplan_fresh_output(job.backup) && source_preserved;
        }
    } __finally {
        if (exporting && cwd_size && cwd_size < _countof(cwd)) {
            DWORD size = GetCurrentDirectoryW(_countof(current), current);
            if (size && size < _countof(current) && wcscmp(cwd, current) && SetCurrentDirectoryW(cwd))
                size = GetCurrentDirectoryW(_countof(current), current);
            cwd_preserved = size && size < _countof(current) && !wcscmp(cwd, current);
        }
        if (jvm_lock != INVALID_HANDLE_VALUE) CloseHandle(jvm_lock);
        if (java_lock != INVALID_HANDLE_VALUE) CloseHandle(java_lock);
        if (jar_lock != INVALID_HANDLE_VALUE) CloseHandle(jar_lock);
        if (map_lock != INVALID_HANDLE_VALUE) CloseHandle(map_lock);
        if (doc_lock != INVALID_HANDLE_VALUE) CloseHandle(doc_lock);
        if (job.source_lock != INVALID_HANDLE_VALUE) CloseHandle(job.source_lock);
    }
    if (exporting && verified && !cwd_preserved) {
        job.stage = "restoring_original_aeplan_export_working_directory";
        verified = 0;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0);
    rb_jbuf_str(out, verified ? (job.proceed ? (exporting ? "exported" : "saved") : "cancelled") :
                (exporting ? "export_unverified" : "save_unverified"));
    export_db_put_string(out, "stage", verified ? (exporting ? "original_aeplan_export_verified" :
                         "original_aeplan_save_verified") : job.stage);
    export_db_put_string(out, "candidate_sha256", *job.candidate_hash ? job.candidate_hash : NULL);
    export_db_put_string(out, "fixture_sha256", job.fixture ? job.fixture->sha256 : NULL);
    export_db_put_string(out, "source_sha256", *actual ? actual : NULL);
    export_db_put_string(out, "first_backup_sha256", *backup ? backup : NULL);
    export_db_put_string(out, "working_gmodel_sha256", *plist ? plist : NULL);
    rb_jbuf_key(out, "original_console_answer", 1); rb_jbuf_int(out, job.answered);
    rb_jbuf_key(out, "expected_native_change_count", 1); rb_jbuf_int(out, job.fixture ? job.fixture->expected_save_changes : -1);
    rb_jbuf_key(out, "native_change_count", 1); rb_jbuf_int(out, job.changes);
    rb_jbuf_key(out, "original_console_verified", 1); rb_jbuf_bool(out, job.console_verified);
    rb_jbuf_key(out, "original_answer_verified", 1); rb_jbuf_bool(out, job.answer_verified);
    rb_jbuf_key(out, "original_console_closed", 1); rb_jbuf_bool(out, job.close_verified);
    rb_jbuf_key(out, "java_callsite_restored", 1); rb_jbuf_bool(out, job.java_restored);
    rb_jbuf_key(out, "modal_dispatch_restored", 1); rb_jbuf_bool(out, job.modal_restored);
    rb_jbuf_key(out, "candidate_removed_by_original", 1); rb_jbuf_bool(out, candidate_removed);
    rb_jbuf_key(out, "mapping_and_worksheet_unchanged", 1); rb_jbuf_bool(out, sidecars_preserved);
    if (exporting) {
        export_db_put_string(out, "target_sha256", *target_hash ? target_hash : NULL);
        export_db_put_string(out, "original_save_picker_stage", job.export_picker.stage);
        rb_jbuf_key(out, "original_save_picker_verified", 1); rb_jbuf_bool(out, job.export_picker.verified);
        rb_jbuf_key(out, "original_save_picker_accepted", 1); rb_jbuf_bool(out, job.export_picker.accepted);
        rb_jbuf_key(out, "original_save_picker_file_ok", 1); rb_jbuf_bool(out, job.export_picker.file_ok);
        rb_jbuf_key(out, "original_save_picker_dialog_error", 1); rb_jbuf_uint(out, job.export_picker.dialog_error);
        rb_jbuf_key(out, "original_save_picker_restored", 1); rb_jbuf_bool(out, job.export_picker.restored);
        rb_jbuf_key(out, "original_source_unchanged", 1); rb_jbuf_bool(out, source_preserved);
        rb_jbuf_key(out, "original_live_worksheet_unchanged", 1); rb_jbuf_bool(out, worksheet_live_preserved);
        rb_jbuf_key(out, "process_directory_preserved", 1); rb_jbuf_bool(out, cwd_preserved);
        rb_jbuf_key(out, "stock_java_lookup_reached", 1); rb_jbuf_bool(out, job.java.java_handed_off);
    }
    end_ok_json(out);
    return;

invalid:
    write_error_json(out, ctx->id_val, "INVALID_PARAMS",
                     exporting ? "Use the reviewed AePlan worksheet, adjacent Fixture.aeplan and fresh AePlanExported.xml" :
                     "Use the reviewed AePlanSaveWork worksheet and adjacent Fixture.aeplan in the staged AePlan test directory");
}

static void handle_native_aeplan_stock_save(RbExecCtx *ctx)
{
    handle_native_aeplan_stock_output(ctx, 0);
}

static void handle_native_aeplan_stock_export(RbExecCtx *ctx)
{
    handle_native_aeplan_stock_output(ctx, 1);
}
