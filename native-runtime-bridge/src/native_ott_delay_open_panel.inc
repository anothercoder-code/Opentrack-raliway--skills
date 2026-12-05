/* The OTT Change callback invokes one stock TXT NSOpenPanel. Bind its exact
 * Win32 chooser invocation only while that callback owns the UI thread. */
#define RB_OTT_OPEN_IAT_RVA 0x2cefecu
#define RB_OTT_OPEN_RETURN_RVA 0x13a4ddu
#define RB_OTT_OPEN_HOOK_RVA 0x13ac90u
#define RB_OTT_OPEN_BIND (WM_APP + 0x32cu)
#define RB_OTT_OPEN_SUBMIT (WM_APP + 0x32du)
#define RB_OTT_OPEN_TIMEOUT 0x6e65a11u

typedef struct {
    const char *stage;
    DWORD dialog_error;
    int observed, posted, accepted, file_ok, verified, restored, timed_out;
} RbOttOpenReceipt;

typedef struct {
    RbOttOpenReceipt *receipt;
    BYTE *appkit;
    PVOID volatile *slot;
    RbOtMlNativeSave original;
    RbOtMlExtendedError extended_error;
    DWORD thread;
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous;
    HWND window;
    const char *path;
    int proceed, attempted;
} RbOttOpenBinding;

static RbOttOpenBinding g_ott_open_binding;

static int ott_open_path_equal(const char *candidate, const char *expected)
{
    char canonical[MAX_PATH];
    DWORD size;
    if (strlen(candidate) < 3u || candidate[1] != ':' || (candidate[2] != '\\' && candidate[2] != '/')) return 0;
    size = GetFullPathNameA(candidate, _countof(canonical), canonical, NULL);
    return size && size < _countof(canonical) && !_stricmp(canonical, expected);
}

static int ott_open_path_reviewed(const RbOttOpenBinding *binding, HWND dialog)
{
    char path[MAX_PATH], name[MAX_PATH], folder[MAX_PATH];
    int length;
    course_corridor_panel_read(dialog, CDM_GETFILEPATH, path);
    if (ott_open_path_equal(path, binding->path)) return 1;
    course_corridor_panel_read(dialog, CDM_GETSPEC, name);
    if (ott_open_path_equal(name, binding->path)) return 1;
    if (!name[0] || strpbrk(name, "\\/:")) return 0;
    course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, folder);
    if (!folder[0]) return 0;
    length = snprintf(path, sizeof(path), "%s\\%s", folder, name);
    return length > 0 && length < (int)sizeof(path) && ott_open_path_equal(path, binding->path);
}

static HWND ott_open_dialog(const RbOttOpenBinding *binding, HWND child)
{
    HWND dialog = child == binding->window ? GetParent(child) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == binding->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK ott_open_callback(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    RbOttOpenReceipt *receipt = binding->receipt;
    UINT_PTR original = binding->previous(window, message, wparam, lparam);
    HWND dialog;
    if (!receipt || !binding->frame || GetCurrentThreadId() != binding->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == binding->frame) {
        binding->window = window;
        if (!SetTimer(window, RB_OTT_OPEN_TIMEOUT, 6000u, NULL)) {
            receipt->stage = "cannot_arm_original_picker_timeout";
            dialog = ott_open_dialog(binding, window);
            if (dialog) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    }
    dialog = ott_open_dialog(binding, window);
    if (!dialog) return original;
    if (message == RB_OTT_OPEN_BIND && receipt->observed && !receipt->posted) {
        if (binding->proceed) SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)binding->path);
        if (!PostMessageW(window, RB_OTT_OPEN_SUBMIT, 0, 0)) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == RB_OTT_OPEN_SUBMIT && receipt->observed && !receipt->posted) {
        receipt->posted = binding->proceed
            ? ott_open_path_reviewed(binding, dialog) && course_corridor_panel_command(dialog, IDOK)
            : course_corridor_panel_command(dialog, IDCANCEL);
        receipt->stage = receipt->posted ? "original_picker_button_posted" : "original_picker_path_or_button_rejected";
        if (!receipt->posted) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_TIMER && wparam == RB_OTT_OPEN_TIMEOUT) {
        KillTimer(window, RB_OTT_OPEN_TIMEOUT);
        receipt->timed_out = 1;
        receipt->stage = "original_picker_timed_out";
        course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_NOTIFY && lparam) {
        OFNOTIFYA *notice = (OFNOTIFYA *)lparam;
        if (notice->lpOFN != binding->frame || (notice->hdr.hwndFrom != dialog && notice->hdr.hwndFrom != window))
            return original;
        if (notice->hdr.code == (UINT)CDN_INITDONE && !receipt->observed) {
            receipt->observed = 1;
            if (!PostMessageW(window, RB_OTT_OPEN_BIND, 0, 0)) course_corridor_panel_command(dialog, IDCANCEL);
        } else if (notice->hdr.code == (UINT)CDN_FILEOK) {
            receipt->file_ok = !original && receipt->posted && !receipt->timed_out &&
                               binding->proceed && ott_open_path_reviewed(binding, dialog);
            receipt->stage = receipt->file_ok ? "original_picker_file_ok_verified" : "original_picker_file_ok_vetoed";
            if (!receipt->file_ok) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, 1);
                course_corridor_panel_command(dialog, IDCANCEL);
                return 1;
            }
        }
    }
    return original;
}

static BOOL WINAPI ott_open_native(LPOPENFILENAMEA frame)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    RbOttOpenReceipt *receipt = binding->receipt;
    OPENFILENAMEA request = {0};
    char filename[MAX_PATH], directory[MAX_PATH], *separator;
    if (!receipt || GetCurrentThreadId() != binding->thread ||
        _ReturnAddress() != binding->appkit + RB_OTT_OPEN_RETURN_RVA) return binding->original(frame);
    receipt->stage = "validating_original_appkit_open_call";
    if (binding->attempted++ || !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK | OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT)) !=
        (OFN_EXPLORER | OFN_ENABLEHOOK | OFN_FILEMUSTEXIST) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(binding->appkit + RB_OTT_OPEN_HOOK_RVA) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !observe_exact_class((Id)frame->lCustData, g_lookup("NSOpenPanel")) ||
        strcpy_s(directory, _countof(directory), binding->path) ||
        strcpy_s(filename, _countof(filename), binding->proceed ? binding->path : "")) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = ott_open_callback;
    binding->previous = frame->lpfnHook;
    binding->frame = &request;
    receipt->stage = "waiting_for_original_open_picker";
    receipt->accepted = binding->original(&request) != FALSE;
    if (!receipt->accepted) receipt->dialog_error = binding->extended_error();
    binding->frame = NULL;
    binding->window = NULL;
    if (!receipt->accepted) {
        if (!binding->proceed && receipt->observed && receipt->posted &&
            !receipt->dialog_error && !receipt->timed_out) {
            receipt->verified = 1;
            receipt->stage = "original_picker_cancel_verified";
        }
        return FALSE;
    }
    receipt->stage = "checking_original_open_picker_return";
    if (!binding->proceed || !receipt->file_ok || receipt->timed_out ||
        !ott_open_path_equal(filename, binding->path) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    receipt->verified = 1;
    receipt->stage = "original_picker_path_verified";
    return TRUE;
}

typedef struct {
    Id receiver, sender;
    const char *selector;
} RbReviewedPickerAction;

static void reviewed_native_open_picker_action(void *context)
{
    const RbReviewedPickerAction *action = context;
    VOID1(action->receiver, action->selector, action->sender);
}

static int reviewed_native_open_picker(Id receiver, const char *selector, Id sender,
                                      const char *path, int proceed, RbOttOpenReceipt *receipt)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    RbReviewedPickerAction action = { receiver, sender, selector };
    int invoked = 0;
    receipt->stage = "binding_original_appkit_open_call";
    if (!g_fingerprinted || binding->receipt || !appkit || !dialogs) return 0;
    if (binding->slot && *binding->slot == (PVOID)ott_open_native) return 0;
    ZeroMemory(binding, sizeof(*binding));
    binding->appkit = (BYTE *)appkit;
    binding->slot = (PVOID volatile *)(binding->appkit + RB_OTT_OPEN_IAT_RVA);
    binding->original = (RbOtMlNativeSave)GetProcAddress(dialogs, "GetOpenFileNameA");
    binding->extended_error = (RbOtMlExtendedError)GetProcAddress(dialogs, "CommDlgExtendedError");
    binding->thread = GetCurrentThreadId();
    if (!binding->original || !binding->extended_error ||
        !course_corridor_panel_swap(binding->slot, (PVOID)binding->original, (PVOID)ott_open_native)) return 0;
    binding->receipt = receipt;
    binding->path = path;
    binding->proceed = proceed;
    receipt->stage = "calling_original_open_action";
    __try {
        invoked = rb_exception_invoke(reviewed_native_open_picker_action, &action, NULL);
    } __finally {
        binding->receipt = NULL;
        binding->frame = NULL;
        receipt->restored = course_corridor_panel_swap(binding->slot, (PVOID)ott_open_native, (PVOID)binding->original);
        if (receipt->restored) ZeroMemory(binding, sizeof(*binding));
    }
    if (invoked != 1) receipt->stage = "original_open_action_failed";
    return invoked == 1 && receipt->restored && receipt->verified;
}

static int ott_open_change(Id timetable, Id button, const char *path, int proceed, RbOttOpenReceipt *receipt)
{
    return reviewed_native_open_picker(timetable, "railMLChangePressed:", button, path, proceed, receipt);
}
