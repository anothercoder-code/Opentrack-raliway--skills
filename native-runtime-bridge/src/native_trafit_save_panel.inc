/* The licensed trafIT Network and Course writers each call a new XML NSSavePanel.
 * Bind the original stage file only around the fingerprinted exporter invocation. */
#define RB_TRAFIT_SAVE_BIND (WM_APP + 0x32au)
#define RB_TRAFIT_SAVE_SUBMIT (WM_APP + 0x32bu)
#define RB_TRAFIT_SAVE_TIMEOUT 0x6e14a11u

typedef struct {
    RbOtMlPanelDecision decision;
    unsigned id;
    const WCHAR *staged, *target;
    char ansi[MAX_PATH];
    const char *stage;
    int observed, posted, accepted, file_ok, verified, restored, timed_out;
    DWORD dialog_error;
} RbTrafitSavePanel;

typedef struct {
    RbTrafitSavePanel *panel;
    BYTE *appkit;
    PVOID volatile *slot;
    RbOtMlNativeSave original;
    RbOtMlExtendedError extended_error;
    DWORD thread;
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous;
    HWND window;
    int attempted;
} RbTrafitSaveBinding;

static RbTrafitSaveBinding g_trafit_save_binding;

static int trafit_panel_prepare(RbTrafitSavePanel *panel, const WCHAR *bound, const char *staged)
{
    WCHAR wide[RB_MAX_PATH_LEN];
    char error[96];
    const unsigned char *ch;
    if (panel->decision == RB_OTML_PANEL_OPERATOR) return 1;
    if (!rb_policy_utf8_to_wide_and_ansi(staged, wide, _countof(wide), panel->ansi, sizeof(panel->ansi),
                                        error, sizeof(error)) || _wcsicmp(wide, bound) ||
        !worksheet_file_suffix(wide, L".xml")) return 0;
    for (ch = (const unsigned char *)panel->ansi; *ch; ++ch) if (*ch < 32u || *ch > 126u) return 0;
    panel->stage = "queued_original_trafit_xml_panel";
    return 1;
}

static int trafit_panel_fresh(const RbTrafitSavePanel *panel)
{
    return live_plain_path(panel->staged, 0) && treno_import_absent(panel->staged) &&
           live_plain_path(panel->target, 0) && treno_import_absent(panel->target);
}

static int trafit_panel_matches(const RbTrafitSavePanel *panel, const char *candidate)
{
    char canonical[MAX_PATH];
    DWORD size;
    if (strlen(candidate) < 3u || candidate[1] != ':' || (candidate[2] != '\\' && candidate[2] != '/')) return 0;
    size = GetFullPathNameA(candidate, _countof(canonical), canonical, NULL);
    return size && size < _countof(canonical) && !_stricmp(canonical, panel->ansi);
}

static int trafit_panel_reviewed_path(const RbTrafitSavePanel *panel, HWND dialog)
{
    char path[MAX_PATH], name[MAX_PATH], folder[MAX_PATH];
    int length;
    if (!trafit_panel_fresh(panel)) return 0;
    course_corridor_panel_read(dialog, CDM_GETFILEPATH, path);
    if (trafit_panel_matches(panel, path)) return 1;
    course_corridor_panel_read(dialog, CDM_GETSPEC, name);
    if (trafit_panel_matches(panel, name)) return 1;
    if (!name[0] || strpbrk(name, "\\/:")) return 0;
    course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, folder);
    if (!folder[0]) return 0;
    length = snprintf(path, sizeof(path), "%s\\%s", folder, name);
    return length > 0 && length < (int)sizeof(path) && trafit_panel_matches(panel, path);
}

static HWND trafit_panel_dialog(const RbTrafitSaveBinding *binding, HWND child)
{
    HWND dialog = child == binding->window ? GetParent(child) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == binding->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK trafit_panel_callback(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbTrafitSaveBinding *binding = &g_trafit_save_binding;
    RbTrafitSavePanel *panel = binding->panel;
    UINT_PTR original = binding->previous(window, message, wparam, lparam);
    HWND dialog;
    if (!panel || !binding->frame || GetCurrentThreadId() != binding->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == binding->frame) {
        binding->window = window;
        if (!SetTimer(window, RB_TRAFIT_SAVE_TIMEOUT, 10000u, NULL)) {
            panel->stage = "native_trafit_dialog_timer_unavailable";
            dialog = trafit_panel_dialog(binding, window);
            if (dialog) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    }
    dialog = trafit_panel_dialog(binding, window);
    if (!dialog) return original;
    if (message == RB_TRAFIT_SAVE_BIND && wparam == panel->id && panel->observed && !panel->posted) {
        if (panel->decision == RB_OTML_PANEL_SAVE)
            SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)panel->ansi);
        if (!PostMessageW(window, RB_TRAFIT_SAVE_SUBMIT, panel->id, 0))
            course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == RB_TRAFIT_SAVE_SUBMIT && wparam == panel->id && panel->observed && !panel->posted) {
        if (panel->decision == RB_OTML_PANEL_CANCEL)
            panel->posted = course_corridor_panel_command(dialog, IDCANCEL);
        else
            panel->posted = trafit_panel_reviewed_path(panel, dialog) && course_corridor_panel_command(dialog, IDOK);
        panel->stage = panel->posted ? "native_trafit_button_posted" : "native_trafit_path_or_button_rejected";
        if (!panel->posted) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_TIMER && wparam == RB_TRAFIT_SAVE_TIMEOUT) {
        KillTimer(window, RB_TRAFIT_SAVE_TIMEOUT);
        panel->timed_out = 1;
        panel->stage = "native_trafit_dialog_timed_out";
        course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_NOTIFY && lparam) {
        OFNOTIFYA *notice = (OFNOTIFYA *)lparam;
        if (notice->lpOFN != binding->frame || (notice->hdr.hwndFrom != dialog && notice->hdr.hwndFrom != window))
            return original;
        if (notice->hdr.code == (UINT)CDN_INITDONE && !panel->observed) {
            panel->observed = 1;
            if (!PostMessageW(window, RB_TRAFIT_SAVE_BIND, panel->id, 0))
                course_corridor_panel_command(dialog, IDCANCEL);
        } else if (notice->hdr.code == (UINT)CDN_FILEOK) {
            panel->file_ok = !original && panel->posted && !panel->timed_out &&
                             panel->decision == RB_OTML_PANEL_SAVE && trafit_panel_reviewed_path(panel, dialog);
            panel->stage = panel->file_ok ? "native_trafit_file_ok_verified" : "native_trafit_file_ok_vetoed";
            if (!panel->file_ok) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, 1);
                course_corridor_panel_command(dialog, IDCANCEL);
                return 1;
            }
        }
    }
    return original;
}

static BOOL WINAPI trafit_panel_native_save(LPOPENFILENAMEA frame)
{
    RbTrafitSaveBinding *binding = &g_trafit_save_binding;
    RbTrafitSavePanel *panel = binding->panel;
    OPENFILENAMEA request = {0};
    Class cls = g_lookup("NSSavePanel");
    Method *required_type;
    char type[24], filename[MAX_PATH], directory[MAX_PATH], *separator;
    if (!panel || GetCurrentThreadId() != binding->thread ||
        _ReturnAddress() != binding->appkit + RB_OTML_SAVE_RETURN_RVA) return binding->original(frame);
    panel->stage = "validating_trafit_appkit_save_call";
    if (binding->attempted++ || !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(binding->appkit + RB_OTML_SAVE_EXPLORER_HOOK_RVA) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !observe_exact_class((Id)frame->lCustData, cls) || !trafit_panel_fresh(panel)) return FALSE;
    required_type = g_get_method(cls, SEL("requiredFileType"));
    if (!required_type || required_type->imp != binding->appkit + RB_OTML_SAVE_REQUIRED_TYPE_RVA ||
        strcmp(required_type->types, "@8@0:4")) return FALSE;
    read_nsstring_utf8(SEND0((Id)frame->lCustData, "requiredFileType"), type, sizeof(type));
    if (strcmp(type, "xml") || strcpy_s(directory, _countof(directory), panel->ansi) ||
        strcpy_s(filename, _countof(filename), panel->ansi)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = trafit_panel_callback;
    binding->previous = frame->lpfnHook;
    binding->frame = &request;
    panel->stage = "waiting_for_original_trafit_xml_dialog";
    panel->accepted = binding->original(&request) != FALSE;
    if (!panel->accepted) panel->dialog_error = binding->extended_error();
    binding->frame = NULL;
    if (!panel->accepted) {
        if (panel->decision == RB_OTML_PANEL_CANCEL && panel->observed && panel->posted &&
            !panel->dialog_error && !panel->timed_out && trafit_panel_fresh(panel)) {
            panel->verified = 1;
            panel->stage = "native_trafit_cancel_verified";
        }
        return FALSE;
    }
    panel->stage = "checking_original_trafit_xml_dialog_return";
    if (panel->decision != RB_OTML_PANEL_SAVE || !panel->file_ok || panel->timed_out ||
        !trafit_panel_matches(panel, filename) || !trafit_panel_fresh(panel) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    panel->verified = 1;
    panel->stage = "native_trafit_stage_path_verified";
    return TRUE;
}

static int trafit_panel_dispatch(RbTrafitSavePanel *panel, unsigned id, const WCHAR *staged, const WCHAR *target,
                                 Id receiver, const char *selector, int *original_called)
{
    RbTrafitSaveBinding *binding = &g_trafit_save_binding;
    HMODULE appkit, dialogs;
    if (panel->decision == RB_OTML_PANEL_OPERATOR) {
        *original_called = 1;
        VOID1(receiver, selector, NULL);
        return 1;
    }
    panel->id = id;
    panel->staged = staged;
    panel->target = target;
    panel->stage = "binding_trafit_appkit_save_call";
    appkit = GetModuleHandleW(L"AppKit.dll");
    dialogs = GetModuleHandleW(L"comdlg32.dll");
    if (!g_fingerprinted || binding->panel || !appkit || !dialogs || !trafit_panel_fresh(panel)) return 0;
    if (binding->slot && *binding->slot == (PVOID)trafit_panel_native_save) return 0;
    ZeroMemory(binding, sizeof(*binding));
    binding->appkit = (BYTE *)appkit;
    binding->slot = (PVOID volatile *)(binding->appkit + RB_OTML_SAVE_IAT_RVA);
    binding->original = (RbOtMlNativeSave)GetProcAddress(dialogs, "GetSaveFileNameA");
    binding->extended_error = (RbOtMlExtendedError)GetProcAddress(dialogs, "CommDlgExtendedError");
    binding->thread = GetCurrentThreadId();
    if (!binding->original || !binding->extended_error ||
        !course_corridor_panel_swap(binding->slot, (PVOID)binding->original, (PVOID)trafit_panel_native_save)) return 0;
    binding->panel = panel;
    panel->stage = "awaiting_original_trafit_xml_save_call";
    __try {
        *original_called = 1;
        VOID1(receiver, selector, NULL);
    } __finally {
        binding->panel = NULL;
        binding->frame = NULL;
        panel->restored = course_corridor_panel_swap(binding->slot, (PVOID)trafit_panel_native_save, (PVOID)binding->original);
        if (panel->restored) ZeroMemory(binding, sizeof(*binding));
    }
    return panel->restored && panel->verified;
}

static int trafit_panel_decision(const RbJsonValue *value, RbOtMlPanelDecision *decision)
{
    const char *text;
    if (!value) {
        *decision = RB_OTML_PANEL_OPERATOR;
        return 1;
    }
    text = rb_json_as_string(value);
    if (!text || (strcmp(text, "save") && strcmp(text, "cancel"))) return 0;
    *decision = !strcmp(text, "save") ? RB_OTML_PANEL_SAVE : RB_OTML_PANEL_CANCEL;
    return 1;
}

static void trafit_panel_receipt(RbJsonBuf *out, const RbTrafitSavePanel *panel)
{
    if (panel->decision == RB_OTML_PANEL_OPERATOR) return;
    export_db_put_string(out, "panel_decision", panel->decision == RB_OTML_PANEL_SAVE ? "save" : "cancel");
    export_db_put_string(out, "panel_stage", panel->stage);
    rb_jbuf_key(out, "native_panel_observed", 1); rb_jbuf_bool(out, panel->observed);
    rb_jbuf_key(out, "native_panel_button_posted", 1); rb_jbuf_bool(out, panel->posted);
    rb_jbuf_key(out, "native_panel_accepted", 1); rb_jbuf_bool(out, panel->accepted);
    rb_jbuf_key(out, "native_panel_file_ok", 1); rb_jbuf_bool(out, panel->file_ok);
    rb_jbuf_key(out, "native_panel_response_verified", 1); rb_jbuf_bool(out, panel->verified);
    rb_jbuf_key(out, "native_panel_dialog_error", 1); rb_jbuf_uint(out, panel->dialog_error);
    rb_jbuf_key(out, "panel_hook_restored", 1); rb_jbuf_bool(out, panel->restored);
}
