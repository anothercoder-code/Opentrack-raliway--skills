/* The fingerprinted x86 AppKit delegates this Save panel to GetSaveFileNameA.
 * Bind both the actual AppKit call site and the current original NSSavePanel. */
#include <commdlg.h>
#include <dlgs.h>
#include <intrin.h>

#define RB_CORRIDOR_SAVE_IAT_RVA 0x2cefe4u
#define RB_CORRIDOR_SAVE_RETURN_RVA 0x1a765du
#define RB_CORRIDOR_SAVE_EXPLORER_HOOK_RVA 0x13ac90u
#define RB_CORRIDOR_SAVE_REQUIRED_TYPE_RVA 0x13a878u
#define RB_CORRIDOR_PANEL_BIND (WM_APP + 0x311u)
#define RB_CORRIDOR_PANEL_SUBMIT (WM_APP + 0x312u)

typedef BOOL (WINAPI *RbCorridorNativeSave)(LPOPENFILENAMEA);
typedef DWORD (WINAPI *RbCorridorNativeDialogError)(void);

typedef struct {
    RbCourseCorridorJob *job;
    BYTE *appkit;
    PVOID volatile *slot;
    RbCorridorNativeSave original;
    RbCorridorNativeDialogError extended_error;
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous_hook;
    HWND hook_window;
    DWORD thread;
    int attempted, posted, file_ok;
} RbCorridorSavePanel;

static RbCorridorSavePanel g_corridor_panel;

static int course_corridor_panel_read(HWND dialog, UINT message, char name[MAX_PATH])
{
    union { WCHAR wide[MAX_PATH]; char ansi[2 * MAX_PATH]; } buffer = {0};
    int count = (int)SendMessageA(dialog, message, MAX_PATH, (LPARAM)&buffer);
    name[0] = '\0';
    if (count <= 0 || count > MAX_PATH) return count;
    buffer.wide[MAX_PATH - 1] = L'\0';
    if (count > 2 && !buffer.ansi[1] && !buffer.ansi[3]) {
        WideCharToMultiByte(CP_ACP, 0, buffer.wide, -1, name, MAX_PATH, NULL, NULL);
    } else {
        buffer.ansi[MAX_PATH - 1] = '\0';
        strcpy_s(name, MAX_PATH, buffer.ansi);
    }
    return count;
}

static void course_corridor_panel_probe(HWND dialog, RbCorridorPanelProbe *probe)
{
    probe->path_result = course_corridor_panel_read(dialog, CDM_GETFILEPATH, probe->path);
    probe->spec_result = course_corridor_panel_read(dialog, CDM_GETSPEC, probe->spec);
    probe->folder_result = course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, probe->folder);
}

static int course_corridor_panel_absolute_target(const char *name, const RbCourseCorridorJob *job)
{
    char absolute[MAX_PATH];
    DWORD length;
    if (!name[0] || name[1] != ':' || (name[2] != '\\' && name[2] != '/')) return 0;
    length = GetFullPathNameA(name, _countof(absolute), absolute, NULL);
    return length && length < _countof(absolute) && !_stricmp(absolute, job->target_ansi);
}

static int course_corridor_panel_path(const RbCorridorPanelProbe *probe, const RbCourseCorridorJob *job)
{
    char combined[MAX_PATH];
    int match = course_corridor_panel_absolute_target(probe->path, job) ||
                course_corridor_panel_absolute_target(probe->spec, job);
    if (!match && probe->folder[0] && probe->spec[0] && !strpbrk(probe->spec, "\\/:")) {
        int length = snprintf(combined, sizeof(combined), "%s\\%s", probe->folder, probe->spec);
        if (length > 0 && length < (int)sizeof(combined)) match = course_corridor_panel_absolute_target(combined, job);
    }
    return match && live_plain_path(job->target, 0) && native_otml_absent(job->target);
}

static int course_corridor_panel_command(HWND dialog, unsigned id)
{
    HWND button = GetDlgItem(dialog, (int)id);
    return button && IsWindowEnabled(button) &&
           PostMessageW(dialog, WM_COMMAND, MAKEWPARAM(id, BN_CLICKED), (LPARAM)button);
}

static HWND course_corridor_panel_dialog(HWND window, const RbCorridorSavePanel *panel)
{
    HWND dialog = window == panel->hook_window ? GetParent(window) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == panel->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK course_corridor_panel_hook(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbCorridorSavePanel *panel = &g_corridor_panel;
    RbCourseCorridorJob *job = panel->job;
    UINT_PTR original = panel->previous_hook(window, message, wparam, lparam);
    if (!job || job->state != RB_COURSE_CORRIDOR_PANEL || GetCurrentThreadId() != panel->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == panel->frame) {
        panel->hook_window = window;
    } else if ((message == RB_CORRIDOR_PANEL_BIND || message == RB_CORRIDOR_PANEL_SUBMIT) &&
               wparam == job->id && panel->frame && job->panel_observed) {
        HWND dialog = course_corridor_panel_dialog(window, panel);
        if (!dialog) return original;
        if (message == RB_CORRIDOR_PANEL_BIND) {
            job->panel_stage = "writing_native_filename";
            if (job->panel_decision == RB_CORRIDOR_PANEL_SAVE)
                SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)job->target_ansi);
            if (!PostMessageW(window, RB_CORRIDOR_PANEL_SUBMIT, job->id, 0)) {
                job->panel_stage = "submit_message_rejected";
                course_corridor_panel_command(dialog, IDCANCEL);
            }
        } else {
            unsigned button = IDCANCEL;
            course_corridor_panel_probe(dialog, &job->panel_ready);
            if (job->panel_decision == RB_CORRIDOR_PANEL_SAVE) {
                if (!course_corridor_panel_path(&job->panel_ready, job)) {
                    job->panel_stage = "native_filename_readback_mismatch";
                    course_corridor_panel_command(dialog, IDCANCEL);
                    return original;
                }
                button = IDOK;
            }
            panel->posted = job->panel_command_posted = course_corridor_panel_command(dialog, button);
            job->panel_stage = panel->posted ? "native_button_posted" : "native_button_rejected";
            if (!panel->posted) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    } else if (message == WM_NOTIFY && window == panel->hook_window && lparam) {
        OFNOTIFYA *notify = (OFNOTIFYA *)lparam;
        HWND dialog = course_corridor_panel_dialog(window, panel);
        if (!dialog || notify->lpOFN != panel->frame ||
            (notify->hdr.hwndFrom != dialog && notify->hdr.hwndFrom != window) ||
            !panel->frame) return original;
        if (notify->hdr.code == (UINT)CDN_INITDONE && !job->panel_observed) {
            job->panel_observed = 1;
            job->panel_stage = "native_dialog_initialized";
            course_corridor_panel_probe(dialog, &job->panel_initial);
            if (!PostMessageW(window, RB_CORRIDOR_PANEL_BIND, job->id, 0)) {
                job->panel_stage = "bind_message_rejected";
                course_corridor_panel_command(dialog, IDCANCEL);
            }
        } else if (notify->hdr.code == (UINT)CDN_FILEOK) {
            job->panel_file_ok_seen = 1;
            course_corridor_panel_probe(dialog, &job->panel_file_ok);
            panel->file_ok = !original && panel->posted && job->panel_decision == RB_CORRIDOR_PANEL_SAVE &&
                             course_corridor_panel_path(&job->panel_file_ok, job);
            job->panel_stage = panel->file_ok ? "native_file_ok_verified" : "native_file_ok_vetoed";
            if (!panel->file_ok) {
                SetWindowLongPtrW(window, DWLP_MSGRESULT, 1);
                course_corridor_panel_command(dialog, IDCANCEL);
                return 1;
            }
        }
    }
    return original;
}

static BOOL WINAPI course_corridor_native_save(LPOPENFILENAMEA original)
{
    RbCorridorSavePanel *panel = &g_corridor_panel;
    RbCourseCorridorJob *job = panel->job;
    OPENFILENAMEA request = {0};
    char type[24], filename[MAX_PATH], directory[MAX_PATH], *separator;
    Id cocoa_panel;
    Method *required_type;
    BOOL accepted;
    if (!job || job->state != RB_COURSE_CORRIDOR_PANEL || GetCurrentThreadId() != panel->thread ||
        _ReturnAddress() != panel->appkit + RB_CORRIDOR_SAVE_RETURN_RVA) return panel->original(original);
    job->panel_stage = "appkit_save_call_observed";
    if (panel->attempted++ || !original || original->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (original->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        original->lpfnHook != (LPOFNHOOKPROC)(panel->appkit + RB_CORRIDOR_SAVE_EXPLORER_HOOK_RVA) ||
        !original->lpstrFile || original->nMaxFile != MAX_PATH ||
        !live_plain_path(job->target, 0) || !native_otml_absent(job->target)) return FALSE;
    cocoa_panel = (Id)original->lCustData;
    if (!observe_exact_class(cocoa_panel, g_lookup("NSSavePanel"))) return FALSE;
    required_type = g_get_method(g_lookup("NSSavePanel"), SEL("requiredFileType"));
    if (!required_type || required_type->imp != panel->appkit + RB_CORRIDOR_SAVE_REQUIRED_TYPE_RVA ||
        strcmp(required_type->types, "@8@0:4")) return FALSE;
    read_nsstring_utf8(SEND0(cocoa_panel, "requiredFileType"), type, sizeof(type));
    if (strcmp(type, "otsimcor")) return FALSE;
    if (strcpy_s(directory, _countof(directory), job->target_ansi) ||
        strcpy_s(filename, _countof(filename), job->target_ansi)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';

    memcpy(&request, original, original->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = course_corridor_panel_hook;
    panel->previous_hook = original->lpfnHook;
    panel->frame = &request;
    accepted = panel->original(&request);
    job->panel_dialog_returned = 1;
    job->panel_dialog_accepted = accepted != FALSE;
    if (!accepted) job->panel_dialog_error = panel->extended_error();
    panel->frame = NULL;
    if (!accepted) {
        job->panel_response_verified = job->panel_decision == RB_CORRIDOR_PANEL_CANCEL &&
                                       panel->posted && !job->panel_dialog_error;
        if (job->panel_response_verified) job->panel_stage = "native_cancel_verified";
        return FALSE;
    }
    strcpy_s(job->panel_native_filename, _countof(job->panel_native_filename), filename);
    if (!panel->file_ok) {
        job->panel_stage = "native_return_without_verified_file_ok";
        return FALSE;
    }
    job->panel_stage = "native_return_path_mismatch";
    if (_stricmp(filename, job->target_ansi) ||
        !live_plain_path(job->target, 0) || !native_otml_absent(job->target) ||
        strcpy_s(original->lpstrFile, original->nMaxFile, filename)) return FALSE;
    original->nFilterIndex = request.nFilterIndex;
    original->nFileOffset = request.nFileOffset;
    original->nFileExtension = request.nFileExtension;
    job->panel_response_verified = 1;
    job->panel_stage = "native_save_path_verified";
    return TRUE;
}

static int course_corridor_panel_swap(PVOID volatile *slot, PVOID old, PVOID replacement)
{
    DWORD protection, ignored;
    int swapped;
    if (!VirtualProtect((PVOID)slot, sizeof(*slot), PAGE_READWRITE, &protection)) return 0;
    swapped = InterlockedCompareExchangePointer(slot, replacement, old) == old;
    VirtualProtect((PVOID)slot, sizeof(*slot), protection, &ignored);
    return swapped;
}

static int course_corridor_panel_begin(RbCourseCorridorJob *job)
{
    RbCorridorSavePanel *panel = &g_corridor_panel;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    HMODULE dialogs = GetModuleHandleW(L"comdlg32.dll");
    job->panel_stage = "validating_appkit_save_call";
    if (!g_fingerprinted || panel->job || !appkit || !dialogs) return 0;
    ZeroMemory(panel, sizeof(*panel));
    panel->appkit = (BYTE *)appkit;
    panel->slot = (PVOID volatile *)(panel->appkit + RB_CORRIDOR_SAVE_IAT_RVA);
    panel->original = (RbCorridorNativeSave)GetProcAddress(dialogs, "GetSaveFileNameA");
    panel->extended_error = (RbCorridorNativeDialogError)GetProcAddress(dialogs, "CommDlgExtendedError");
    panel->thread = GetCurrentThreadId();
    if (!panel->original || !panel->extended_error || !course_corridor_panel_swap(
        panel->slot, (PVOID)panel->original, (PVOID)course_corridor_native_save)) return 0;
    panel->job = job;
    job->panel_stage = "awaiting_appkit_save_call";
    return 1;
}

static int course_corridor_panel_end(RbCourseCorridorJob *job)
{
    RbCorridorSavePanel *panel = &g_corridor_panel;
    int restored;
    if (panel->job != job) return 1;
    panel->job = NULL;
    restored = course_corridor_panel_swap(panel->slot, (PVOID)course_corridor_native_save, (PVOID)panel->original);
    panel->frame = NULL;
    return restored;
}

static void course_corridor_panel_write_text(RbJsonBuf *out, const char *value)
{
    const unsigned char *byte = (const unsigned char *)value;
    while (*byte >= 32u && *byte <= 126u) ++byte;
    if (*byte) rb_jbuf_null(out);
    else rb_jbuf_str(out, value);
}

static void course_corridor_panel_write_probe(RbJsonBuf *out, const RbCorridorPanelProbe *probe)
{
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "file_path_result", 0); rb_jbuf_int(out, probe->path_result);
    rb_jbuf_key(out, "file_path", 1); course_corridor_panel_write_text(out, probe->path);
    rb_jbuf_key(out, "file_spec_result", 1); rb_jbuf_int(out, probe->spec_result);
    rb_jbuf_key(out, "file_spec", 1); course_corridor_panel_write_text(out, probe->spec);
    rb_jbuf_key(out, "folder_result", 1); rb_jbuf_int(out, probe->folder_result);
    rb_jbuf_key(out, "folder", 1); course_corridor_panel_write_text(out, probe->folder);
    rb_jbuf_char(out, '}');
}

static void course_corridor_panel_diagnostics(RbJsonBuf *out, const RbCourseCorridorJob *job)
{
    rb_jbuf_key(out, "panel_diagnostics", 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "stage", 0); rb_jbuf_str(out, job->panel_stage ? job->panel_stage : "queued");
    rb_jbuf_key(out, "command_posted", 1); rb_jbuf_bool(out, job->panel_command_posted);
    rb_jbuf_key(out, "file_ok_seen", 1); rb_jbuf_bool(out, job->panel_file_ok_seen);
    rb_jbuf_key(out, "dialog_returned", 1); rb_jbuf_bool(out, job->panel_dialog_returned);
    rb_jbuf_key(out, "dialog_accepted", 1); rb_jbuf_bool(out, job->panel_dialog_accepted);
    rb_jbuf_key(out, "dialog_error", 1); rb_jbuf_uint(out, job->panel_dialog_error);
    rb_jbuf_key(out, "dialog_filename", 1); course_corridor_panel_write_text(out, job->panel_native_filename);
    rb_jbuf_key(out, "initial", 1); course_corridor_panel_write_probe(out, &job->panel_initial);
    rb_jbuf_key(out, "ready", 1); course_corridor_panel_write_probe(out, &job->panel_ready);
    rb_jbuf_key(out, "file_ok", 1); course_corridor_panel_write_probe(out, &job->panel_file_ok);
    rb_jbuf_char(out, '}');
}
