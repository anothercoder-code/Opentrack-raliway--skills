/* Bind only the save call made inside the stock Netvisio Export button. */
#define RB_NETVISIO_SAVE_BIND (WM_APP + 0x328u)
#define RB_NETVISIO_SAVE_SUBMIT (WM_APP + 0x329u)
#define RB_NETVISIO_SAVE_TIMEOUT 0x6e15b11u

typedef struct {
    RbNetvisioJob *job;
    BYTE *appkit;
    PVOID volatile *slot;
    RbOtMlNativeSave original;
    RbOtMlExtendedError extended_error;
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous;
    HWND window;
    DWORD thread;
    int attempted;
} RbNetvisioSaveHook;

static RbNetvisioSaveHook g_netvisio_hook;

static int native_netvisio_panel_matches(const RbNetvisioJob *job, const char *path)
{
    char normalized[MAX_PATH];
    DWORD size;
    if (strlen(path) < 3u || path[1] != ':' || (path[2] != '\\' && path[2] != '/')) return 0;
    size = GetFullPathNameA(path, _countof(normalized), normalized, NULL);
    return size && size < _countof(normalized) && !_stricmp(normalized, job->target_ansi);
}

static int native_netvisio_panel_path(const RbNetvisioJob *job, HWND dialog)
{
    char path[MAX_PATH], name[MAX_PATH], folder[MAX_PATH];
    int size;
    if (!native_netvisio_targets(job)) return 0;
    course_corridor_panel_read(dialog, CDM_GETFILEPATH, path);
    if (native_netvisio_panel_matches(job, path)) return 1;
    course_corridor_panel_read(dialog, CDM_GETSPEC, name);
    if (native_netvisio_panel_matches(job, name)) return 1;
    if (!name[0] || strpbrk(name, "\\/:")) return 0;
    course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, folder);
    if (!folder[0]) return 0;
    size = snprintf(path, sizeof(path), "%s\\%s", folder, name);
    return size > 0 && size < (int)sizeof(path) && native_netvisio_panel_matches(job, path);
}

static HWND native_netvisio_panel_dialog(const RbNetvisioSaveHook *hook, HWND child)
{
    HWND dialog = child == hook->window ? GetParent(child) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == hook->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK native_netvisio_panel_callback(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbNetvisioSaveHook *hook = &g_netvisio_hook;
    RbNetvisioJob *job = hook->job;
    UINT_PTR original = hook->previous(window, message, wparam, lparam);
    HWND dialog;
    if (!job || !hook->frame || GetCurrentThreadId() != hook->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == hook->frame) {
        hook->window = window;
        if (!SetTimer(window, RB_NETVISIO_SAVE_TIMEOUT, 10000u, NULL)) {
            dialog = native_netvisio_panel_dialog(hook, window);
            job->panel_stage = "native_dialog_timer_unavailable";
            if (dialog) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    }
    dialog = native_netvisio_panel_dialog(hook, window);
    if (!dialog) return original;
    if (message == RB_NETVISIO_SAVE_BIND && wparam == job->source.id && job->panel_observed && !job->panel_posted) {
        if (job->panel_decision == RB_OTML_PANEL_SAVE)
            SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)job->target_ansi);
        if (!PostMessageW(window, RB_NETVISIO_SAVE_SUBMIT, job->source.id, 0))
            course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == RB_NETVISIO_SAVE_SUBMIT && wparam == job->source.id && job->panel_observed && !job->panel_posted) {
        if (job->panel_decision == RB_OTML_PANEL_CANCEL)
            job->panel_posted = course_corridor_panel_command(dialog, IDCANCEL);
        else
            job->panel_posted = native_netvisio_panel_path(job, dialog) && course_corridor_panel_command(dialog, IDOK);
        job->panel_stage = job->panel_posted ? "native_button_posted" : "native_path_or_button_rejected";
        if (!job->panel_posted) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_TIMER && wparam == RB_NETVISIO_SAVE_TIMEOUT) {
        KillTimer(window, RB_NETVISIO_SAVE_TIMEOUT);
        job->panel_timed_out = 1;
        job->panel_stage = "native_dialog_timed_out";
        course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_NOTIFY && lparam) {
        OFNOTIFYA *notice = (OFNOTIFYA *)lparam;
        if (notice->lpOFN != hook->frame || (notice->hdr.hwndFrom != dialog && notice->hdr.hwndFrom != window))
            return original;
        if (notice->hdr.code == (UINT)CDN_INITDONE && !job->panel_observed) {
            job->panel_observed = 1;
            if (!PostMessageW(window, RB_NETVISIO_SAVE_BIND, job->source.id, 0))
                course_corridor_panel_command(dialog, IDCANCEL);
        } else if (notice->hdr.code == (UINT)CDN_FILEOK) {
            job->panel_file_ok = !original && job->panel_posted && !job->panel_timed_out &&
                                 job->panel_decision == RB_OTML_PANEL_SAVE && native_netvisio_panel_path(job, dialog);
            job->panel_stage = job->panel_file_ok ? "native_file_ok_verified" : "native_file_ok_vetoed";
            if (!job->panel_file_ok) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, 1);
                course_corridor_panel_command(dialog, IDCANCEL);
                return 1;
            }
        }
    }
    return original;
}

static BOOL WINAPI native_netvisio_panel_save(LPOPENFILENAMEA frame)
{
    RbNetvisioSaveHook *hook = &g_netvisio_hook;
    RbNetvisioJob *job = hook->job;
    OPENFILENAMEA request = {0};
    Class panel = g_lookup("NSSavePanel");
    Method *required_type;
    char type[24], filename[MAX_PATH], directory[MAX_PATH], *separator;
    if (!job || GetCurrentThreadId() != hook->thread ||
        _ReturnAddress() != hook->appkit + RB_OTML_SAVE_RETURN_RVA) return hook->original(frame);
    job->panel_stage = "validating_appkit_save_call";
    if (hook->attempted++ || job->source.state != RB_OTML_SAVE_PANEL || !frame ||
        frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(hook->appkit + RB_OTML_SAVE_EXPLORER_HOOK_RVA) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !observe_exact_class((Id)frame->lCustData, panel) || !native_netvisio_targets(job)) return FALSE;
    required_type = g_get_method(panel, SEL("requiredFileType"));
    if (!required_type || required_type->imp != hook->appkit + RB_OTML_SAVE_REQUIRED_TYPE_RVA ||
        strcmp(required_type->types, "@8@0:4")) return FALSE;
    read_nsstring_utf8(SEND0((Id)frame->lCustData, "requiredFileType"), type, sizeof(type));
    if (strcmp(type, "node") || strcpy_s(directory, _countof(directory), job->target_ansi) ||
        strcpy_s(filename, _countof(filename), job->target_ansi)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = native_netvisio_panel_callback;
    hook->previous = frame->lpfnHook;
    hook->frame = &request;
    job->panel_stage = "waiting_for_original_node_dialog";
    job->panel_accepted = hook->original(&request) != FALSE;
    if (!job->panel_accepted) job->panel_error = hook->extended_error();
    hook->frame = NULL;
    if (!job->panel_accepted) {
        if (job->panel_decision == RB_OTML_PANEL_CANCEL && job->panel_observed && job->panel_posted &&
            !job->panel_error && !job->panel_timed_out && native_netvisio_targets(job)) {
            job->panel_verified = 1;
            job->panel_stage = "native_cancel_verified";
        }
        return FALSE;
    }
    job->panel_stage = "checking_original_node_dialog_return";
    if (job->panel_decision != RB_OTML_PANEL_SAVE || !job->panel_file_ok || job->panel_timed_out ||
        !native_netvisio_panel_matches(job, filename) || !native_netvisio_targets(job) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    job->panel_verified = 1;
    job->panel_stage = "native_node_path_verified";
    return TRUE;
}

static int native_netvisio_panel_begin(RbNetvisioJob *job)
{
    RbNetvisioSaveHook *hook = &g_netvisio_hook;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    job->panel_stage = "binding_appkit_save_call";
    if (!g_fingerprinted || hook->job || !appkit || !dialogs) return 0;
    if (hook->slot && *hook->slot == (PVOID)native_netvisio_panel_save) return 0;
    ZeroMemory(hook, sizeof(*hook));
    hook->appkit = (BYTE *)appkit;
    hook->slot = (PVOID volatile *)(hook->appkit + RB_OTML_SAVE_IAT_RVA);
    hook->original = (RbOtMlNativeSave)GetProcAddress(dialogs, "GetSaveFileNameA");
    hook->extended_error = (RbOtMlExtendedError)GetProcAddress(dialogs, "CommDlgExtendedError");
    hook->thread = GetCurrentThreadId();
    if (!hook->original || !hook->extended_error || !course_corridor_panel_swap(
        hook->slot, (PVOID)hook->original, (PVOID)native_netvisio_panel_save)) return 0;
    hook->job = job;
    job->panel_stage = "awaiting_original_node_save_call";
    return 1;
}

static int native_netvisio_panel_end(RbNetvisioJob *job)
{
    RbNetvisioSaveHook *hook = &g_netvisio_hook;
    int restored;
    if (hook->job != job) return 0;
    hook->job = NULL;
    hook->frame = NULL;
    restored = course_corridor_panel_swap(hook->slot, (PVOID)native_netvisio_panel_save, (PVOID)hook->original);
    if (restored) ZeroMemory(hook, sizeof(*hook));
    return restored;
}

static void native_netvisio_panel_receipt(RbJsonBuf *out, const RbNetvisioJob *job)
{
    export_db_put_string(out, "panel_decision", job->panel_decision == RB_OTML_PANEL_SAVE ? "save" : "cancel");
    export_db_put_string(out, "panel_stage", job->panel_stage);
    rb_jbuf_key(out, "native_panel_observed", 1); rb_jbuf_bool(out, job->panel_observed);
    rb_jbuf_key(out, "native_panel_button_posted", 1); rb_jbuf_bool(out, job->panel_posted);
    rb_jbuf_key(out, "native_panel_file_ok", 1); rb_jbuf_bool(out, job->panel_file_ok);
    rb_jbuf_key(out, "native_panel_accepted", 1); rb_jbuf_bool(out, job->panel_accepted);
    rb_jbuf_key(out, "native_panel_response_verified", 1); rb_jbuf_bool(out, job->panel_verified);
    rb_jbuf_key(out, "native_panel_dialog_error", 1); rb_jbuf_uint(out, job->panel_error);
    rb_jbuf_key(out, "panel_hook_restored", 1); rb_jbuf_bool(out, job->panel_hook_restored);
}
