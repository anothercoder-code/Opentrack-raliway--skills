/* Export the selected stock train category through its original Save dialog.
   Reuse only the audited AppKit thunk, dialog reads and button primitives. */
#define RB_DELAY_SAVE_BIND (WM_APP + 0x316u)
#define RB_DELAY_SAVE_SUBMIT (WM_APP + 0x317u)
#define RB_DELAY_SAVE_TIMEOUT 0x6e62a11u

typedef struct {
    Id app, train, category, menu, axis, button;
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN];
    char source_sha[65], output_sha[65], target_ansi[MAX_PATH];
    const char *stage;
    unsigned intervals;
    int axis_tag, observed, posted, accepted, file_ok, verified;
} RbDelayDistributionExport;

typedef struct {
    RbDelayDistributionExport *job;
    BYTE *appkit;
    PVOID volatile *slot;
    RbCorridorNativeSave native;
    DWORD thread;
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous;
    HWND hook_window;
    int attempted;
} RbDelaySaveBinding;

static RbDelaySaveBinding g_delay_save;

static int delay_export_fresh(const RbDelayDistributionExport *job)
{
    return live_plain_path(job->target, 0) && native_otml_absent(job->target);
}

static int delay_save_matches(const char *text, const RbDelayDistributionExport *job)
{
    char canonical[MAX_PATH];
    DWORD length;
    if (strlen(text) < 3u || text[1] != ':' || (text[2] != '\\' && text[2] != '/')) return 0;
    length = GetFullPathNameA(text, _countof(canonical), canonical, NULL);
    return length && length < _countof(canonical) && !_stricmp(canonical, job->target_ansi);
}

static int delay_save_reviewed_path(HWND dialog, const RbDelayDistributionExport *job)
{
    char path[MAX_PATH], name[MAX_PATH], folder[MAX_PATH];
    int length;
    if (!delay_export_fresh(job)) return 0;
    course_corridor_panel_read(dialog, CDM_GETFILEPATH, path);
    if (delay_save_matches(path, job)) return 1;
    course_corridor_panel_read(dialog, CDM_GETSPEC, name);
    if (delay_save_matches(name, job)) return 1;
    if (!name[0] || strpbrk(name, "\\/:")) return 0;
    course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, folder);
    if (!folder[0]) return 0;
    length = snprintf(path, sizeof(path), "%s\\%s", folder, name);
    return length > 0 && length < (int)sizeof(path) && delay_save_matches(path, job);
}

static HWND delay_save_dialog(HWND window, const RbDelaySaveBinding *binding)
{
    HWND dialog = window == binding->hook_window ? GetParent(window) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == binding->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK delay_save_hook(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbDelaySaveBinding *binding = &g_delay_save;
    RbDelayDistributionExport *job = binding->job;
    UINT_PTR original = binding->previous(window, message, wparam, lparam);
    HWND dialog;
    if (!job || !binding->frame || GetCurrentThreadId() != binding->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == binding->frame) {
        binding->hook_window = window;
        if (!SetTimer(window, RB_DELAY_SAVE_TIMEOUT, 10000, NULL)) {
            dialog = delay_save_dialog(window, binding);
            if (dialog) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    }
    dialog = delay_save_dialog(window, binding);
    if (!dialog) return original;
    if (message == RB_DELAY_SAVE_BIND && job->observed && !job->posted) {
        SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)job->target_ansi);
        if (!PostMessageW(window, RB_DELAY_SAVE_SUBMIT, 0, 0))
            course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == RB_DELAY_SAVE_SUBMIT && job->observed && !job->posted) {
        job->posted = delay_save_reviewed_path(dialog, job) && course_corridor_panel_command(dialog, IDOK);
        if (!job->posted) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_TIMER && wparam == RB_DELAY_SAVE_TIMEOUT) {
        KillTimer(window, RB_DELAY_SAVE_TIMEOUT);
        course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_NOTIFY && lparam) {
        OFNOTIFYA *notify = (OFNOTIFYA *)lparam;
        if (notify->lpOFN != binding->frame || (notify->hdr.hwndFrom != dialog && notify->hdr.hwndFrom != window))
            return original;
        if (notify->hdr.code == (UINT)CDN_INITDONE && !job->observed) {
            job->observed = 1;
            if (!PostMessageW(window, RB_DELAY_SAVE_BIND, 0, 0))
                course_corridor_panel_command(dialog, IDCANCEL);
        } else if (notify->hdr.code == (UINT)CDN_FILEOK) {
            job->file_ok = !original && job->posted && delay_save_reviewed_path(dialog, job);
            if (!job->file_ok) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, 1);
                course_corridor_panel_command(dialog, IDCANCEL);
                return 1;
            }
        }
    }
    return original;
}

static BOOL WINAPI delay_native_save(LPOPENFILENAMEA frame)
{
    RbDelaySaveBinding *binding = &g_delay_save;
    RbDelayDistributionExport *job = binding->job;
    OPENFILENAMEA request = {0};
    char filename[MAX_PATH], directory[MAX_PATH], *separator;
    if (!job || GetCurrentThreadId() != binding->thread ||
        _ReturnAddress() != binding->appkit + RB_CORRIDOR_SAVE_RETURN_RVA) return binding->native(frame);
    job->stage = "validating_appkit_save_call";
    /* +savePanel allocates afresh on every call. The original exporter creates
       its own panel, so bind the actual first frame reached by that callback. */
    if (binding->attempted++ || !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(binding->appkit + RB_CORRIDOR_SAVE_EXPLORER_HOOK_RVA) ||
        !observe_exact_class((Id)frame->lCustData, g_lookup("NSSavePanel")) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !delay_export_fresh(job) || strcpy_s(directory, _countof(directory), job->target_ansi) ||
        strcpy_s(filename, _countof(filename), job->target_ansi)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = delay_save_hook;
    binding->previous = frame->lpfnHook;
    binding->frame = &request;
    job->stage = "waiting_for_original_dialog";
    job->accepted = binding->native(&request) != FALSE;
    binding->frame = NULL;
    job->stage = "checking_original_dialog_return";
    if (!job->accepted || !job->file_ok || _stricmp(filename, job->target_ansi) || !delay_export_fresh(job) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    job->verified = 1;
    job->stage = "original_dialog_path_verified";
    return TRUE;
}

static int delay_save_begin(RbDelayDistributionExport *job)
{
    RbDelaySaveBinding *binding = &g_delay_save;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    if (!g_fingerprinted || binding->job || !appkit || !dialogs) return 0;
    ZeroMemory(binding, sizeof(*binding));
    binding->appkit = (BYTE *)appkit;
    binding->slot = (PVOID volatile *)(binding->appkit + RB_CORRIDOR_SAVE_IAT_RVA);
    binding->native = (RbCorridorNativeSave)GetProcAddress(dialogs, "GetSaveFileNameA");
    binding->thread = GetCurrentThreadId();
    if (!binding->native || !course_corridor_panel_swap(binding->slot, (PVOID)binding->native,
                                                        (PVOID)delay_native_save)) return 0;
    binding->job = job;
    return 1;
}

static int delay_save_end(void)
{
    RbDelaySaveBinding *binding = &g_delay_save;
    int restored;
    if (!binding->job) return 1;
    binding->job = NULL;
    binding->frame = NULL;
    restored = course_corridor_panel_swap(binding->slot, (PVOID)delay_native_save, (PVOID)binding->native);
    if (restored) ZeroMemory(binding, sizeof(*binding));
    return restored;
}

static int delay_export_source_current(const RbDelayDistributionExport *job)
{
    Id preferences;
    char path[RB_SAVE_ALL_TEXT], native[RB_MAX_PATH_LEN], error[96], sha[65];
    WCHAR wide[RB_MAX_PATH_LEN];
    if (get_controller() != job->app || SEND0(job->app, "trainController") != job->train ||
        !CHAR0(job->app, "isLicensed") || CHAR0(job->train, "isDirty")) return 0;
    preferences = SEND0(job->app, "preferencesController");
    if (!observe_exact_class(preferences, g_lookup("OTPreferencesController"))) return 0;
    read_nsstring_utf8(SEND0(preferences, "trainFileName"), path, sizeof(path));
    return rb_policy_utf8_to_wide_and_ansi(path, wide, _countof(wide), native, sizeof(native), error, sizeof(error)) &&
           !_wcsicmp(wide, job->source) && live_regular_digest(wide, sha) && !strcmp(sha, job->source_sha);
}

static int delay_export_selection(RbDelayDistributionExport *job, const char *name, int cumulative)
{
    char category_ansi[RB_MAX_NAME_LEN + 1u], category_text[RB_MAX_NAME_LEN + 1u];
    Id selected, intervals, candidates[2];
    int tags[2], index;
    if (!train_controller_ensure_nib(job->train) || !utf8_to_ansi_text(name, category_ansi, sizeof(category_ansi)) ||
        !train_controller_outlet(job->train, "trainCategoryTableView")) return 0;
    selected = make_nsstring_ansi(category_ansi);
    if (!selected || !CHAR1(job->train, "selectTrainCategoryWithName:", selected)) return 0;
    job->category = SEND0(job->train, "selectedTrainCategoryInTrainCategoryTableView");
    if (!observe_exact_class(job->category, g_lookup("OTTrainCategory")) ||
        !CHAR0(job->category, "useInitialDelay") || INT0(job->category, "initialDelayDistributionFunction") != 1)
        return 0;
    read_nsstring_utf8(SEND0(job->category, "categoryName"), category_text, sizeof(category_text));
    if (strcmp(category_text, name)) return 0;
    intervals = SEND0(job->category, "initalLinearDelayIntervalArray");
    if (!observe_exact_class(intervals, g_lookup("OTDelayIntervalArray"))) return 0;
    job->intervals = UINT0(intervals, "count");
    job->menu = train_controller_outlet(job->train, "trainCategoryExportDistributionMenu");
    job->button = train_controller_outlet(job->train, "trainCategoryInitialDelayExportButton");
    if (!job->intervals || !job->menu || UINT0(job->menu, "numberOfItems") != 2u ||
        !job->button || !CHAR0(job->button, "isEnabled")) return 0;
    candidates[0] = SEND_UINT(job->menu, "itemAtIndex:", 0);
    candidates[1] = SEND_UINT(job->menu, "itemAtIndex:", 1);
    if (!candidates[0] || !candidates[1] || candidates[0] == candidates[1]) return 0;
    tags[0] = INT0(candidates[0], "tag");
    tags[1] = INT0(candidates[1], "tag");
    if ((tags[0] == 0) == (tags[1] == 0)) return 0;
    index = (tags[0] == 0) == cumulative ? 0 : 1;
    job->axis = candidates[index];
    job->axis_tag = tags[index];
    VOID_INT(job->menu, "selectItemAtIndex:", index);
    return SEND0(job->menu, "selectedItem") == job->axis;
}

static void delay_distribution_export_original(void *raw)
{
    RbDelayDistributionExport *job = raw;
    VOID1(job->train, "trainCategoryDistributionExportPressed:", job->button);
}

static void handle_native_delay_distribution_export(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *category = rb_json_as_string(rb_json_get(ctx->params, "category"));
    const char *axes = rb_json_as_string(rb_json_get(ctx->params, "axes"));
    RbDelayDistributionExport job = {0};
    char ansi[RB_MAX_PATH_LEN], error[96];
    HANDLE source_lock;
    Id sim;
    int cumulative = axes && !strcmp(axes, "time_by_cumulative_percent"), invoked = -1, restored = 1;
    if (!ctx->params || ctx->params->count != 5u || !path || !sha || strlen(sha) != 64u ||
        !category || !*category || (!cumulative && (!axes || strcmp(axes, "percent_by_time"))) || !target ||
        !rb_policy_validate_open_path(path, job.source, _countof(job.source), ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job.source, L".trains") || !live_plain_path(job.source, 1) ||
        !rb_policy_utf8_to_wide_and_ansi(target, job.target, _countof(job.target), job.target_ansi,
                                      sizeof(job.target_ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job.target, L".txt") || !delay_export_fresh(&job)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Bind the active .trains hash, exact category, one export axis and a fresh .txt target");
        return;
    }
    job.app = get_controller();
    job.train = SEND0(job.app, "trainController");
    sim = active_simulation();
    if (!job.app || !observe_exact_class(job.train, g_lookup("OTTrainController")) ||
        !CHAR0(job.app, "isLicensed") || !CHAR0(job.app, "versionAllowsSaving") || (sim && observe_state(sim) != 0)) {
        write_error_json(&ctx->response, ctx->id_val, "DELAY_DISTRIBUTION_EXPORT_UNAVAILABLE",
                         "The original Train Categories export requires an idle licensed editor");
        return;
    }
    strcpy_s(job.source_sha, sizeof(job.source_sha), sha);
    source_lock = CreateFileW(job.source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (source_lock == INVALID_HANDLE_VALUE) {
        write_error_json(&ctx->response, ctx->id_val, "DELAY_DISTRIBUTION_SOURCE_UNBOUND", "Could not lock the native TrainFile");
        return;
    }
    job.stage = "binding_original_selection";
    __try {
        if (delay_export_source_current(&job) && delay_export_selection(&job, category, cumulative) &&
            delay_export_source_current(&job) && delay_export_fresh(&job)) {
            job.stage = "binding_appkit_save_call";
            if (delay_save_begin(&job)) {
                job.stage = "invoking_original_export";
                invoked = rb_exception_invoke(delay_distribution_export_original, &job, NULL);
            }
        }
    } __finally {
        restored = delay_save_end();
        CloseHandle(source_lock);
    }
    if (invoked == 1 && restored && !g_alert_triggered && job.verified && delay_export_source_current(&job) &&
        SEND0(job.train, "selectedTrainCategoryInTrainCategoryTableView") == job.category &&
        SEND0(job.menu, "selectedItem") == job.axis) live_regular_digest(job.target, job.output_sha);
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, *job.output_sha ? "saved" : "native_export_unverified");
    rb_jbuf_key(&ctx->response, "native_stage", 1); rb_jbuf_str(&ctx->response, job.stage);
    rb_jbuf_key(&ctx->response, "native_callback_returned", 1); rb_jbuf_bool(&ctx->response, invoked == 1);
    rb_jbuf_key(&ctx->response, "category", 1); rb_jbuf_str(&ctx->response, category);
    rb_jbuf_key(&ctx->response, "axes", 1); rb_jbuf_str(&ctx->response, axes);
    rb_jbuf_key(&ctx->response, "axis_tag", 1); rb_jbuf_int(&ctx->response, job.axis_tag);
    rb_jbuf_key(&ctx->response, "interval_count", 1); rb_jbuf_uint(&ctx->response, job.intervals);
    rb_jbuf_key(&ctx->response, "native_panel_observed", 1); rb_jbuf_bool(&ctx->response, job.observed);
    rb_jbuf_key(&ctx->response, "native_panel_accepted", 1); rb_jbuf_bool(&ctx->response, job.accepted);
    rb_jbuf_key(&ctx->response, "native_path_verified", 1); rb_jbuf_bool(&ctx->response, job.verified);
    rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, restored);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, sha);
    rb_jbuf_key(&ctx->response, "target_path", 1); rb_jbuf_str(&ctx->response, target);
    rb_jbuf_key(&ctx->response, "output_sha256", 1);
    if (*job.output_sha) rb_jbuf_str(&ctx->response, job.output_sha); else rb_jbuf_null(&ctx->response);
    end_ok_json(&ctx->response);
}
