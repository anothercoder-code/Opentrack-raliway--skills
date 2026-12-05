/* Optional automation for the actual Preferences .txt save panel. Include
 * after native_otml_export.inc so the reviewed AppKit primitives are available. */
#define RB_PREF_SAVE_IAT_RVA 0x2cefe4u
#define RB_PREF_SAVE_RETURN_RVA 0x1a765du
#define RB_PREF_SAVE_EXPLORER_HOOK_RVA 0x13ac90u
#define RB_PREF_SAVE_REQUIRED_TYPE_RVA 0x13a878u
#define RB_PREF_SAVE_BIND (WM_APP + 0x326u)
#define RB_PREF_SAVE_SUBMIT (WM_APP + 0x327u)
#define RB_PREF_SAVE_TIMEOUT 0x6e80a11u

typedef struct {
    WCHAR path[RB_MAX_PATH_LEN];
    char ansi[MAX_PATH];
    const char *stage;
    unsigned id;
    int cancel, observed, posted, accepted, file_ok, verified, restored;
    DWORD dialog_error;
} RbPrefSavePanel;

typedef struct {
    RbPrefSavePanel *job;
    BYTE *appkit;
    PVOID volatile *slot;
    BOOL (WINAPI *original)(LPOPENFILENAMEA);
    DWORD (WINAPI *extended_error)(void);
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous;
    HWND hook_window;
    DWORD thread;
    int attempted;
} RbPrefSaveHook;

static RbPrefSaveHook g_pref_save_hook;

static int pref_save_prepare(RbPrefSavePanel *panel, unsigned id, const char *target, const WCHAR *bound, int cancel)
{
    const unsigned char *byte;
    char error[96];
    if (!rb_policy_utf8_to_wide_and_ansi(target, panel->path, _countof(panel->path), panel->ansi,
                                        sizeof(panel->ansi), error, sizeof(error)) ||
        _wcsicmp(panel->path, bound)) return 0;
    for (byte = (const unsigned char *)panel->ansi; *byte; ++byte) {
        if (*byte < 32u || *byte > 126u) return 0;
    }
    panel->id = id;
    panel->cancel = cancel;
    panel->stage = "queued_original_txt_panel";
    return 1;
}

static int pref_save_fresh(const RbPrefSavePanel *panel)
{
    return live_plain_path(panel->path, 0) && native_otml_absent(panel->path);
}

static int pref_save_matches(const RbPrefSavePanel *panel, const char *candidate)
{
    char path[MAX_PATH];
    DWORD len;
    if (strlen(candidate) < 3u || candidate[1] != ':' || (candidate[2] != '\\' && candidate[2] != '/')) return 0;
    len = GetFullPathNameA(candidate, _countof(path), path, NULL);
    return len && len < _countof(path) && !_stricmp(path, panel->ansi);
}

static int pref_save_dialog_path(const RbPrefSavePanel *panel, HWND dialog)
{
    char path[MAX_PATH], name[MAX_PATH], folder[MAX_PATH];
    int len;
    if (!pref_save_fresh(panel)) return 0;
    course_corridor_panel_read(dialog, CDM_GETFILEPATH, path);
    if (pref_save_matches(panel, path)) return 1;
    course_corridor_panel_read(dialog, CDM_GETSPEC, name);
    if (pref_save_matches(panel, name)) return 1;
    if (!name[0] || strpbrk(name, "\\/:")) return 0;
    course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, folder);
    if (!folder[0]) return 0;
    len = snprintf(path, sizeof(path), "%s\\%s", folder, name);
    return len > 0 && len < (int)sizeof(path) && pref_save_matches(panel, path);
}

static HWND pref_save_dialog_window(HWND hook_window, const RbPrefSaveHook *hook)
{
    HWND dialog = hook_window == hook->hook_window ? GetParent(hook_window) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == hook->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK pref_save_panel_callback(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbPrefSaveHook *hook = &g_pref_save_hook;
    RbPrefSavePanel *panel = hook->job;
    UINT_PTR original = hook->previous(window, message, wparam, lparam);
    HWND dialog;
    if (!panel || !hook->frame || GetCurrentThreadId() != hook->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == hook->frame) {
        hook->hook_window = window;
        if (!SetTimer(window, RB_PREF_SAVE_TIMEOUT, 10000u, NULL)) {
            dialog = pref_save_dialog_window(window, hook);
            if (dialog) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    }
    dialog = pref_save_dialog_window(window, hook);
    if (!dialog) return original;
    if (message == RB_PREF_SAVE_BIND && wparam == panel->id && panel->observed && !panel->posted) {
        if (!panel->cancel) SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)panel->ansi);
        if (!PostMessageW(window, RB_PREF_SAVE_SUBMIT, panel->id, 0))
            course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == RB_PREF_SAVE_SUBMIT && wparam == panel->id && panel->observed && !panel->posted) {
        panel->posted = panel->cancel ? course_corridor_panel_command(dialog, IDCANCEL) :
                        pref_save_dialog_path(panel, dialog) && course_corridor_panel_command(dialog, IDOK);
        panel->stage = panel->posted ? "native_button_posted" : "native_path_or_button_rejected";
        if (!panel->posted) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_TIMER && wparam == RB_PREF_SAVE_TIMEOUT) {
        KillTimer(window, RB_PREF_SAVE_TIMEOUT);
        panel->stage = "native_dialog_timed_out";
        course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_NOTIFY && lparam) {
        OFNOTIFYA *notice = (OFNOTIFYA *)lparam;
        if (notice->lpOFN != hook->frame || (notice->hdr.hwndFrom != dialog && notice->hdr.hwndFrom != window))
            return original;
        if (notice->hdr.code == (UINT)CDN_INITDONE && !panel->observed) {
            panel->observed = 1;
            if (!PostMessageW(window, RB_PREF_SAVE_BIND, panel->id, 0))
                course_corridor_panel_command(dialog, IDCANCEL);
        } else if (notice->hdr.code == (UINT)CDN_FILEOK) {
            panel->file_ok = !original && panel->posted && !panel->cancel && pref_save_dialog_path(panel, dialog);
            panel->stage = panel->file_ok ? "native_file_ok_verified" : "native_file_ok_vetoed";
            if (!panel->file_ok) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, 1);
                course_corridor_panel_command(dialog, IDCANCEL);
                return 1;
            }
        }
    }
    return original;
}

static BOOL WINAPI pref_save_native_txt(LPOPENFILENAMEA frame)
{
    RbPrefSaveHook *hook = &g_pref_save_hook;
    RbPrefSavePanel *panel = hook->job;
    OPENFILENAMEA request = {0};
    Class panel_class;
    Method *required_type;
    char type[24], filename[MAX_PATH], directory[MAX_PATH], *separator;
    if (!panel || GetCurrentThreadId() != hook->thread ||
        _ReturnAddress() != hook->appkit + RB_PREF_SAVE_RETURN_RVA) return hook->original(frame);
    panel->stage = "validating_appkit_save_call";
    if (hook->attempted++ || !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(hook->appkit + RB_PREF_SAVE_EXPLORER_HOOK_RVA) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH || !pref_save_fresh(panel)) return FALSE;
    panel_class = g_lookup("NSSavePanel");
    if (!observe_exact_class((Id)frame->lCustData, panel_class)) return FALSE;
    required_type = g_get_method(panel_class, SEL("requiredFileType"));
    if (!required_type || required_type->imp != hook->appkit + RB_PREF_SAVE_REQUIRED_TYPE_RVA ||
        strcmp(required_type->types, "@8@0:4")) return FALSE;
    read_nsstring_utf8(SEND0((Id)frame->lCustData, "requiredFileType"), type, sizeof(type));
    if (strcmp(type, "txt") || strcpy_s(directory, _countof(directory), panel->ansi) ||
        strcpy_s(filename, _countof(filename), panel->ansi)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = pref_save_panel_callback;
    hook->previous = frame->lpfnHook;
    hook->frame = &request;
    panel->stage = "waiting_for_original_txt_dialog";
    panel->accepted = hook->original(&request) != FALSE;
    if (!panel->accepted) panel->dialog_error = hook->extended_error();
    hook->frame = NULL;
    if (!panel->accepted) {
        if (panel->cancel && panel->observed && panel->posted && !panel->dialog_error && pref_save_fresh(panel)) {
            panel->verified = 1;
            panel->stage = "native_cancel_verified";
        }
        return FALSE;
    }
    panel->stage = "checking_original_txt_dialog_return";
    if (panel->cancel || !panel->file_ok || !pref_save_matches(panel, filename) || !pref_save_fresh(panel) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    panel->verified = 1;
    panel->stage = "native_txt_path_verified";
    return TRUE;
}

static int pref_save_begin(RbPrefSavePanel *panel)
{
    RbPrefSaveHook *hook = &g_pref_save_hook;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    panel->stage = "binding_appkit_save_call";
    if (!g_fingerprinted || hook->job || !appkit || !dialogs) return 0;
    if (hook->slot && *hook->slot == (PVOID)pref_save_native_txt) return 0;
    ZeroMemory(hook, sizeof(*hook));
    hook->appkit = (BYTE *)appkit;
    hook->slot = (PVOID volatile *)(hook->appkit + RB_PREF_SAVE_IAT_RVA);
    hook->original = (BOOL (WINAPI *)(LPOPENFILENAMEA))GetProcAddress(dialogs, "GetSaveFileNameA");
    hook->extended_error = (DWORD (WINAPI *)(void))GetProcAddress(dialogs, "CommDlgExtendedError");
    hook->thread = GetCurrentThreadId();
    if (!hook->original || !hook->extended_error || !course_corridor_panel_swap(
        hook->slot, (PVOID)hook->original, (PVOID)pref_save_native_txt)) return 0;
    hook->job = panel;
    panel->stage = "awaiting_original_txt_save_call";
    return 1;
}

static void pref_save_end(RbPrefSavePanel *panel)
{
    RbPrefSaveHook *hook = &g_pref_save_hook;
    if (hook->job != panel) return;
    hook->job = NULL;
    hook->frame = NULL;
    panel->restored = course_corridor_panel_swap(hook->slot, (PVOID)pref_save_native_txt, (PVOID)hook->original);
    if (panel->restored) ZeroMemory(hook, sizeof(*hook));
}

static void pref_save_receipt(RbJsonBuf *out, const RbPrefSavePanel *panel)
{
    export_db_put_string(out, "panel_decision", panel->cancel ? "cancel" : "save");
    export_db_put_string(out, "panel_stage", panel->stage);
    rb_jbuf_key(out, "native_panel_observed", 1); rb_jbuf_bool(out, panel->observed);
    rb_jbuf_key(out, "native_panel_button_posted", 1); rb_jbuf_bool(out, panel->posted);
    rb_jbuf_key(out, "native_panel_accepted", 1); rb_jbuf_bool(out, panel->accepted);
    rb_jbuf_key(out, "native_panel_file_ok", 1); rb_jbuf_bool(out, panel->file_ok);
    rb_jbuf_key(out, "native_panel_response_verified", 1); rb_jbuf_bool(out, panel->verified);
    rb_jbuf_key(out, "native_panel_dialog_error", 1); rb_jbuf_uint(out, panel->dialog_error);
    rb_jbuf_key(out, "panel_hook_restored", 1); rb_jbuf_bool(out, panel->restored);
}
