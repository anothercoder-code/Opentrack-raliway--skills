/* Invoke the licensed stock OTML menu action and preserve its real save panel. */
#include <commdlg.h>
#include <dlgs.h>

/* Audited AppKit dialog primitives, defined later in this translation unit. */
static int course_corridor_panel_read(HWND dialog, UINT message, char name[MAX_PATH]);
static int course_corridor_panel_command(HWND dialog, unsigned id);
static int course_corridor_panel_swap(PVOID volatile *slot, PVOID old, PVOID replacement);

#define RB_OTML_SAVE_IAT_RVA 0x2cefe4u
#define RB_OTML_SAVE_RETURN_RVA 0x1a765du
#define RB_OTML_SAVE_EXPLORER_HOOK_RVA 0x13ac90u
#define RB_OTML_SAVE_REQUIRED_TYPE_RVA 0x13a878u
#define RB_OTML_SAVE_BIND (WM_APP + 0x324u)
#define RB_OTML_SAVE_SUBMIT (WM_APP + 0x325u)
#define RB_OTML_SAVE_TIMEOUT 0x6e15a11u

typedef enum {
    RB_OTML_NONE, RB_OTML_QUEUED, RB_OTML_SAVE_PANEL, RB_OTML_NATIVE_WRITTEN,
    RB_OTML_NO_OUTPUT, RB_OTML_UNVERIFIED
} RbOtMlState;

typedef enum {
    RB_OTML_PANEL_OPERATOR, RB_OTML_PANEL_SAVE, RB_OTML_PANEL_CANCEL
} RbOtMlPanelDecision;

typedef struct {
    unsigned id, doc_handle, doc_epoch, graphics;
    UINT_PTR timer;
    RbOtMlState state;
    Id app, doc;
    HANDLE source_guard;
    int topo_dirty;
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN], dtd[RB_MAX_PATH_LEN];
    char source_text[RB_SAVE_ALL_TEXT], target_text[RB_SAVE_ALL_TEXT];
    char source_sha[65], xml_sha[65], dtd_sha[65];
} RbOtMlJob;

static int native_otml_absent(const WCHAR *path)
{
    return GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND;
}

static int native_otml_source(const RbOtMlJob *job, int require_active)
{
    RbDocSlot *slot = rb_policy_find_doc(&g_policy, job->doc_handle);
    Id docs, graphics;
    char sha[65], native_path[RB_SAVE_ALL_TEXT], ansi[RB_MAX_PATH_LEN], error[96];
    WCHAR native_wide[RB_MAX_PATH_LEN];
    if (!slot || slot->doc_ptr != job->doc || slot->doc_epoch != job->doc_epoch ||
        _wcsicmp(slot->source_path, job->source) || get_controller() != job->app ||
        !observe_exact_class(job->doc, g_lookup("OTDocument")) || !doc_is_live(job->doc) ||
        (require_active && SEND0(job->app, "currentDocument") != job->doc) ||
        !CHAR0(job->app, "isLicensed") || !CHAR0(job->app, "versionAllowsSaving") ||
        !save_all_read_path(SEND0(job->doc, "docFileName"), native_path, sizeof(native_path)) ||
        !rb_policy_utf8_to_wide_and_ansi(native_path, native_wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                        error, sizeof(error)) ||
        _wcsicmp(native_wide, job->source) || !live_regular_digest(job->source, sha) || strcmp(sha, job->source_sha) ||
        CHAR0(job->doc, "isDirty") || (CHAR0(job->doc, "isDirtyTopo") != 0) != job->topo_dirty)
        return 0;
    dismiss_startup_empty_untitled_docs(job->app);
    docs = SEND0(g_lookup("OTDocument"), "documentList");
    graphics = SEND0(job->doc, "graphicArray");
    return docs && UINT0(docs, "count") == 1u && AT(docs, 0) == job->doc &&
           graphics && UINT0(graphics, "count") == job->graphics && job->graphics > 0u;
}

typedef struct {
    unsigned handle, epoch, graphics;
    Id object;
    HANDLE lock;
    int topo_dirty;
    WCHAR path[RB_MAX_PATH_LEN];
    char path_text[RB_SAVE_ALL_TEXT], sha[65], stem[RB_MAX_PATH_LEN], otml_prefix[RB_MAX_PATH_LEN];
} RbOtMlWorksheet;

typedef struct {
    RbOtMlJob primary;
    unsigned count, connectors, internal_connectors, empty_connectors;
    int catalog_required;
    RbOtMlPanelDecision panel_decision;
    int panel_observed, panel_posted, panel_file_ok, panel_accepted, panel_verified, panel_hook_restored;
    DWORD panel_error;
    const char *panel_stage;
    char target_ansi[MAX_PATH];
    Id preferences;
    RbExportDbEntry stations;
    RbOtMlWorksheet worksheets[RB_MAX_DOCS];
} RbOtMlExport;

typedef BOOL (WINAPI *RbOtMlNativeSave)(LPOPENFILENAMEA);
typedef DWORD (WINAPI *RbOtMlExtendedError)(void);

typedef struct {
    RbOtMlExport *job;
    BYTE *appkit;
    PVOID volatile *slot;
    RbOtMlNativeSave original;
    RbOtMlExtendedError extended_error;
    DWORD thread;
    LPOPENFILENAMEA frame;
    LPOFNHOOKPROC previous;
    HWND hook_window;
    int attempted;
} RbOtMlSaveBinding;

static RbOtMlExport *g_native_otml_export;
static unsigned g_native_otml_next;
static RbOtMlSaveBinding g_otml_save;

static int native_otml_fresh_pair(const RbOtMlJob *primary)
{
    return live_plain_path(primary->target, 0) && live_plain_path(primary->dtd, 0) &&
           native_otml_absent(primary->target) && native_otml_absent(primary->dtd);
}

static int native_otml_panel_matches(const char *text, const RbOtMlExport *job)
{
    char absolute[MAX_PATH];
    DWORD length;
    if (strlen(text) < 3u || text[1] != ':' || (text[2] != '\\' && text[2] != '/')) return 0;
    length = GetFullPathNameA(text, _countof(absolute), absolute, NULL);
    return length && length < _countof(absolute) && !_stricmp(absolute, job->target_ansi);
}

static int native_otml_panel_reviewed_path(HWND dialog, const RbOtMlExport *job)
{
    char path[MAX_PATH], name[MAX_PATH], folder[MAX_PATH];
    int length;
    if (!native_otml_fresh_pair(&job->primary)) return 0;
    course_corridor_panel_read(dialog, CDM_GETFILEPATH, path);
    if (native_otml_panel_matches(path, job)) return 1;
    course_corridor_panel_read(dialog, CDM_GETSPEC, name);
    if (native_otml_panel_matches(name, job)) return 1;
    if (!name[0] || strpbrk(name, "\\/:")) return 0;
    course_corridor_panel_read(dialog, CDM_GETFOLDERPATH, folder);
    if (!folder[0]) return 0;
    length = snprintf(path, sizeof(path), "%s\\%s", folder, name);
    return length > 0 && length < (int)sizeof(path) && native_otml_panel_matches(path, job);
}

static HWND native_otml_panel_dialog(HWND window, const RbOtMlSaveBinding *binding)
{
    HWND dialog = window == binding->hook_window ? GetParent(window) : NULL;
    DWORD pid;
    return dialog && GetWindowThreadProcessId(dialog, &pid) == binding->thread &&
           pid == GetCurrentProcessId() ? dialog : NULL;
}

static UINT_PTR CALLBACK native_otml_panel_hook(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    RbOtMlSaveBinding *binding = &g_otml_save;
    RbOtMlExport *job = binding->job;
    UINT_PTR original = binding->previous(window, message, wparam, lparam);
    HWND dialog;
    if (!job || !binding->frame || GetCurrentThreadId() != binding->thread) return original;
    if (message == WM_INITDIALOG && (LPOPENFILENAMEA)lparam == binding->frame) {
        binding->hook_window = window;
        if (!SetTimer(window, RB_OTML_SAVE_TIMEOUT, 10000u, NULL)) {
            dialog = native_otml_panel_dialog(window, binding);
            if (dialog) course_corridor_panel_command(dialog, IDCANCEL);
        }
        return original;
    }
    dialog = native_otml_panel_dialog(window, binding);
    if (!dialog) return original;
    if (message == RB_OTML_SAVE_BIND && wparam == job->primary.id && job->panel_observed && !job->panel_posted) {
        if (job->panel_decision == RB_OTML_PANEL_SAVE)
            SendMessageA(dialog, CDM_SETCONTROLTEXT, edt1, (LPARAM)job->target_ansi);
        if (!PostMessageW(window, RB_OTML_SAVE_SUBMIT, job->primary.id, 0))
            course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == RB_OTML_SAVE_SUBMIT && wparam == job->primary.id && job->panel_observed && !job->panel_posted) {
        if (job->panel_decision == RB_OTML_PANEL_CANCEL) {
            job->panel_posted = course_corridor_panel_command(dialog, IDCANCEL);
        } else {
            job->panel_posted = native_otml_panel_reviewed_path(dialog, job) && course_corridor_panel_command(dialog, IDOK);
        }
        job->panel_stage = job->panel_posted ? "native_button_posted" : "native_path_or_button_rejected";
        if (!job->panel_posted) course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_TIMER && wparam == RB_OTML_SAVE_TIMEOUT) {
        KillTimer(window, RB_OTML_SAVE_TIMEOUT);
        job->panel_stage = "native_dialog_timed_out";
        course_corridor_panel_command(dialog, IDCANCEL);
    } else if (message == WM_NOTIFY && lparam) {
        OFNOTIFYA *notify = (OFNOTIFYA *)lparam;
        if (notify->lpOFN != binding->frame || (notify->hdr.hwndFrom != dialog && notify->hdr.hwndFrom != window))
            return original;
        if (notify->hdr.code == (UINT)CDN_INITDONE && !job->panel_observed) {
            job->panel_observed = 1;
            if (!PostMessageW(window, RB_OTML_SAVE_BIND, job->primary.id, 0))
                course_corridor_panel_command(dialog, IDCANCEL);
        } else if (notify->hdr.code == (UINT)CDN_FILEOK) {
            job->panel_file_ok = !original && job->panel_posted && job->panel_decision == RB_OTML_PANEL_SAVE &&
                                 native_otml_panel_reviewed_path(dialog, job);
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

static BOOL WINAPI native_otml_save_dialog(LPOPENFILENAMEA frame)
{
    RbOtMlSaveBinding *binding = &g_otml_save;
    RbOtMlExport *job = binding->job;
    OPENFILENAMEA request = {0};
    Class panel_class = g_lookup("NSSavePanel");
    Method *required_type;
    char type[24], filename[MAX_PATH], directory[MAX_PATH], *separator;
    if (!job || GetCurrentThreadId() != binding->thread ||
        _ReturnAddress() != binding->appkit + RB_OTML_SAVE_RETURN_RVA) return binding->original(frame);
    job->panel_stage = "validating_appkit_save_call";
    if (binding->attempted++ || job->primary.state != RB_OTML_SAVE_PANEL ||
        !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(binding->appkit + RB_OTML_SAVE_EXPLORER_HOOK_RVA) ||
        !observe_exact_class((Id)frame->lCustData, panel_class) || !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !native_otml_fresh_pair(&job->primary)) return FALSE;
    required_type = g_get_method(panel_class, SEL("requiredFileType"));
    if (!required_type || required_type->imp != binding->appkit + RB_OTML_SAVE_REQUIRED_TYPE_RVA ||
        strcmp(required_type->types, "@8@0:4")) return FALSE;
    read_nsstring_utf8(SEND0((Id)frame->lCustData, "requiredFileType"), type, sizeof(type));
    if (strcmp(type, "xml") || strcpy_s(directory, _countof(directory), job->target_ansi) ||
        strcpy_s(filename, _countof(filename), job->target_ansi)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';

    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = native_otml_panel_hook;
    binding->previous = frame->lpfnHook;
    binding->frame = &request;
    job->panel_stage = "waiting_for_original_xml_dialog";
    job->panel_accepted = binding->original(&request) != FALSE;
    if (!job->panel_accepted) job->panel_error = binding->extended_error();
    binding->frame = NULL;
    if (!job->panel_accepted) {
        if (job->panel_decision == RB_OTML_PANEL_CANCEL && job->panel_observed && job->panel_posted &&
            !job->panel_error && native_otml_fresh_pair(&job->primary)) {
            job->panel_verified = 1;
            job->panel_stage = "native_cancel_verified";
        }
        return FALSE;
    }
    job->panel_stage = "checking_original_xml_dialog_return";
    if (!job->panel_file_ok || job->panel_decision != RB_OTML_PANEL_SAVE ||
        !native_otml_panel_matches(filename, job) || !native_otml_fresh_pair(&job->primary) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    job->panel_verified = 1;
    job->panel_stage = "native_xml_path_verified";
    return TRUE;
}

static int native_otml_panel_begin(RbOtMlExport *job)
{
    RbOtMlSaveBinding *binding = &g_otml_save;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    if (!g_fingerprinted || binding->job || !appkit || !dialogs) return 0;
    ZeroMemory(binding, sizeof(*binding));
    binding->appkit = (BYTE *)appkit;
    binding->slot = (PVOID volatile *)(binding->appkit + RB_OTML_SAVE_IAT_RVA);
    binding->original = (RbOtMlNativeSave)GetProcAddress(dialogs, "GetSaveFileNameA");
    binding->extended_error = (RbOtMlExtendedError)GetProcAddress(dialogs, "CommDlgExtendedError");
    binding->thread = GetCurrentThreadId();
    if (!binding->original || !binding->extended_error || !course_corridor_panel_swap(
        binding->slot, (PVOID)binding->original, (PVOID)native_otml_save_dialog)) return 0;
    binding->job = job;
    job->panel_stage = "awaiting_original_xml_save_call";
    return 1;
}

static int native_otml_panel_end(RbOtMlExport *job)
{
    RbOtMlSaveBinding *binding = &g_otml_save;
    int restored;
    if (binding->job != job) return 0;
    binding->job = NULL;
    binding->frame = NULL;
    restored = course_corridor_panel_swap(binding->slot, (PVOID)native_otml_save_dialog, (PVOID)binding->original);
    if (restored) ZeroMemory(binding, sizeof(*binding));
    return restored;
}

static int native_otml_export_pending(void)
{
    const RbOtMlExport *job = g_native_otml_export;
    return job && (job->primary.state == RB_OTML_QUEUED || job->primary.state == RB_OTML_SAVE_PANEL);
}

static void native_otml_unlock(RbOtMlExport *job)
{
    unsigned i;
    for (i = 0; i < job->count; ++i) {
        HANDLE lock = job->worksheets[i].lock;
        if (lock && lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        job->worksheets[i].lock = NULL;
    }
    if (job->stations.source_lock && job->stations.source_lock != INVALID_HANDLE_VALUE)
        CloseHandle(job->stations.source_lock);
    job->stations.source_lock = NULL;
}

static int native_otml_worksheet(const RbOtMlWorksheet *entry, Id member)
{
    RbDocSlot *slot = rb_policy_find_doc(&g_policy, entry->handle);
    char digest[65], path[RB_SAVE_ALL_TEXT], stem[RB_MAX_PATH_LEN];
    Id graphics;
    if (!slot || slot->doc_ptr != entry->object || slot->doc_epoch != entry->epoch ||
        _wcsicmp(slot->source_path, entry->path) || member != entry->object ||
        !observe_exact_class(member, g_lookup("OTDocument")) || !doc_is_live(member) ||
        observe_document(entry->path) != member || CHAR0(member, "isDirty") ||
        (CHAR0(member, "isDirtyTopo") != 0) != entry->topo_dirty ||
        !save_all_read_path(SEND0(member, "docFileName"), path, sizeof(path)) || strcmp(path, entry->path_text) ||
        !save_all_existing_digest(entry->path, digest) || strcmp(digest, entry->sha)) return 0;
    read_nsstring_utf8(SEND0(member, "fileNameWithoutPathAndExtension"), stem, sizeof(stem));
    graphics = SEND0(member, "graphicArray");
    return graphics && UINT0(graphics, "count") == entry->graphics && !strcmp(stem, entry->stem);
}

static int native_otml_bind_worksheets(RbOtMlExport *job, const RbJsonValue *manifest, int normalize_otml_prefix)
{
    Id docs;
    dismiss_startup_empty_untitled_docs(get_controller());
    docs = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i, j, count = UINT0(docs, "count");
    int bound_active = 0;
    if (!docs || count < 1u || count > RB_MAX_DOCS ||
        (manifest ? (manifest->type != RB_JSON_ARRAY || manifest->count != count) : count != 1u)) return 0;
    for (i = 0; i < count; ++i) {
        const RbJsonValue *row = manifest ? manifest->items[i] : NULL;
        const char *sha = row ? rb_json_as_string(rb_json_get(row, "source_sha256")) : job->primary.source_sha;
        RbOtMlWorksheet *entry = &job->worksheets[i];
        RbDocSlot *slot;
        int handle = (int)job->primary.doc_handle;
        if (!valid_sha256_text(sha) || (manifest && (!row || row->type != RB_JSON_OBJECT || row->count != 2u ||
            !rb_json_as_int(rb_json_get(row, "doc_handle"), &handle) || handle < 1))) return 0;
        slot = rb_policy_find_doc(&g_policy, (unsigned)handle);
        if (!slot || AT(docs, i) != slot->doc_ptr || !worksheet_file_suffix(slot->source_path, L".opentrack") ||
            !live_plain_path(slot->source_path, 1)) return 0;
        entry->object = (Id)slot->doc_ptr;
        entry->handle = slot->handle_id;
        entry->epoch = slot->doc_epoch;
        entry->graphics = UINT0(SEND0(entry->object, "graphicArray"), "count");
        entry->topo_dirty = CHAR0(entry->object, "isDirtyTopo") != 0;
        wcscpy_s(entry->path, _countof(entry->path), slot->source_path);
        strcpy_s(entry->sha, sizeof(entry->sha), sha);
        read_nsstring_utf8(SEND0(entry->object, "fileNameWithoutPathAndExtension"), entry->stem, sizeof(entry->stem));
        if (!*entry->stem || !entry->graphics ||
            !save_all_read_path(SEND0(entry->object, "docFileName"), entry->path_text, sizeof(entry->path_text))) return 0;
        strcpy_s(entry->otml_prefix, sizeof(entry->otml_prefix), entry->stem);
        if (normalize_otml_prefix) {
            for (j = 0; entry->otml_prefix[j]; ++j) {
                if (entry->otml_prefix[j] == ' ') entry->otml_prefix[j] = '_';
            }
        }
        for (j = 0; j < i; ++j) {
            if (job->worksheets[j].object == entry->object ||
                !_stricmp(job->worksheets[j].otml_prefix, entry->otml_prefix)) return 0;
        }
        job->count++;
        entry->lock = CreateFileW(entry->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (entry->lock == INVALID_HANDLE_VALUE || !native_otml_worksheet(entry, entry->object)) return 0;
        if (entry->object == job->primary.doc) {
            if (bound_active || entry->handle != job->primary.doc_handle || strcmp(entry->sha, job->primary.source_sha))
                return 0;
            strcpy_s(job->primary.source_text, sizeof(job->primary.source_text), entry->path_text);
            bound_active = 1;
        }
    }
    return bound_active;
}

static int native_otml_connectors(RbOtMlExport *job, int bind)
{
    Class connector = g_lookup("OTConnModel");
    const Ivar *stored_block_topo = connector ? g_get_ivar(connector, "blockTopo") : NULL;
    unsigned sheet, count = 0u, local = 0u, empty = 0u;
    if (!stored_block_topo) return 0;
    for (sheet = 0; sheet < job->count; ++sheet) {
        const RbOtMlWorksheet *entry = &job->worksheets[sheet];
        Id graphics = SEND0(entry->object, "graphicArray");
        Id local_stem = SEND0(entry->object, "fileNameWithoutPathAndExtension");
        unsigned item;
        for (item = 0; item < entry->graphics; ++item) {
            Id end = AT(graphics, item), stem, peer, peer_stem, remote_stem;
            char name[RB_MAX_PATH_LEN];
            int end_id, peer_id, internal;
            unsigned remote;
            if (!CHAR0(end, "isConnModel")) continue;
            if (!observe_exact_class(end, connector) || SEND0(end, "document") != entry->object) return 0;
            internal = CHAR0(end, "hasInternalConnection") != 0;
            /* Even the stock blockTopo getter can rewrite an internal name.
             * Inspect the pinned stored field before either adjusting getter. */
            memcpy(&stem, (const BYTE *)end + stored_block_topo->offset, sizeof(stem));
            if (!UINT0(stem, "length")) {
                if (internal || SEND0(end, "getBlockEnd")) return 0;
                ++empty;
                continue;
            }
            read_nsstring_utf8(stem, name, sizeof(name));
            for (remote = 0; remote < job->count; ++remote) {
                if (!strcmp(job->worksheets[remote].stem, name)) break;
            }
            if (remote == job->count || internal != (remote == sheet)) return 0;
            remote_stem = SEND0(job->worksheets[remote].object, "fileNameWithoutPathAndExtension");
            end_id = INT0(end, "identification");
            peer_id = INT0(end, "blockEnd");
            if (!CHAR1(stem, "isEqualToString:", remote_stem) || end_id < 0 || peer_id < 0) return 0;
            peer = find_graphic_by_id(job->worksheets[remote].object, peer_id);
            if (!observe_exact_class(peer, connector) || peer == end ||
                SEND0(peer, "document") != job->worksheets[remote].object ||
                (CHAR0(peer, "hasInternalConnection") != 0) != internal ||
                INT0(peer, "blockEnd") != end_id) return 0;
            memcpy(&peer_stem, (const BYTE *)peer + stored_block_topo->offset, sizeof(peer_stem));
            if (!peer_stem || !CHAR1(peer_stem, "isEqualToString:", local_stem) ||
                SEND0(end, "getBlockEnd") != peer || SEND0(peer, "getBlockEnd") != end) return 0;
            if (sheet < remote || (internal && end_id < peer_id)) {
                ++count;
                local += (unsigned)internal;
            }
        }
    }
    if (!bind) return count == job->connectors && local == job->internal_connectors && empty == job->empty_connectors;
    job->connectors = count;
    job->internal_connectors = local;
    job->empty_connectors = empty;
    return 1;
}

static int native_otml_stations(RbOtMlExport *job, int bind)
{
    RbExportDbEntry *entry = &job->stations;
    RbExportDbRun encoder = {0};
    const RbExportDbSpec *spec = &g_export_db_spec[4];
    Id prefs = SEND0(job->primary.app, "preferencesController");
    Id controller = export_db_controller(job->primary.app, spec);
    Id root = export_db_root(controller, spec);
    char path[RB_SAVE_ALL_TEXT], sha[65];
    char ansi[RB_MAX_PATH_LEN], error[96];
    encoder.archiver = g_lookup("NSArchiver");
    if (!observe_exact_class(prefs, g_lookup("OTPreferencesController")) || !controller ||
        !CHAR1(root, "isKindOfClass:", g_lookup("NSDictionary")) ||
        !save_all_read_path(SEND0(prefs, spec->preference), path, sizeof(path))) return 0;
    if (!bind) {
        return prefs == job->preferences && root == entry->root && controller == entry->controller &&
               !strcmp(path, entry->source_path) && save_all_existing_digest(entry->source, sha) &&
               !strcmp(sha, entry->source_sha) && export_db_live_digest(&encoder, root, sha) &&
               !strcmp(sha, entry->live_sha);
    }
    strcpy_s(entry->source_path, sizeof(entry->source_path), path);
    if (!rb_policy_validate_open_path(path, entry->source, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                     error, sizeof(error)) || !worksheet_file_suffix(entry->source, L".stations") ||
        !export_db_lock_source(entry) || !save_all_existing_digest(entry->source, entry->source_sha) ||
        !export_db_live_digest(&encoder, root, entry->live_sha)) return 0;
    job->preferences = prefs;
    entry->controller = controller;
    entry->root = root;
    return 1;
}

static int native_otml_session(RbOtMlExport *job, int require_active)
{
    const RbOtMlJob *primary = &job->primary;
    Id docs = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i;
    if (get_controller() != primary->app || !save_all_simulation_idle() ||
        !CHAR0(primary->app, "isLicensed") || !CHAR0(primary->app, "versionAllowsSaving") ||
        (require_active && SEND0(primary->app, "currentDocument") != primary->doc) ||
        !docs || UINT0(docs, "count") != job->count) return 0;
    for (i = 0; i < job->count; ++i) {
        if (!native_otml_worksheet(&job->worksheets[i], AT(docs, i))) return 0;
    }
    return !job->catalog_required || (native_otml_stations(job, 0) && native_otml_connectors(job, 0));
}

static void native_otml_run_stock(void *raw)
{
    RbOtMlExport *job = raw;
    RbOtMlJob *primary = &job->primary;
    Id output = SEND0(primary->app, "outputController");
    if (!native_otml_session(job, 1) || !native_otml_fresh_pair(primary) ||
        !observe_exact_class(output, g_lookup("OTOutputController")) || !g_lookup("NSSavePanel")) return;
    if (job->panel_decision == RB_OTML_PANEL_OPERATOR) {
        VOID1(primary->app, "exportNetworkOTML:", NULL);
    } else {
        job->panel_stage = "binding_appkit_save_call";
        if (!native_otml_panel_begin(job)) return;
        __try {
            VOID1(primary->app, "exportNetworkOTML:", NULL);
        } __finally {
            job->panel_hook_restored = native_otml_panel_end(job);
        }
        if (!job->panel_hook_restored || !job->panel_verified) return;
    }
    if (!native_otml_session(job, 0)) return;
    if (native_otml_absent(primary->target) && native_otml_absent(primary->dtd)) {
        if (job->panel_decision != RB_OTML_PANEL_SAVE) primary->state = RB_OTML_NO_OUTPUT;
        return;
    }
    if (job->panel_decision == RB_OTML_PANEL_CANCEL || !save_all_existing_digest(primary->target, primary->xml_sha) ||
        !save_all_existing_digest(primary->dtd, primary->dtd_sha)) return;
    primary->state = RB_OTML_NATIVE_WRITTEN;
}

static VOID CALLBACK native_otml_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbOtMlExport *job = g_native_otml_export;
    RbOtMlJob *primary;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (!job) return;
    primary = &job->primary;
    if (primary->state != RB_OTML_QUEUED || primary->timer != timer) return;
    primary->timer = 0;
    primary->state = RB_OTML_SAVE_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(native_otml_run_stock, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || primary->state == RB_OTML_SAVE_PANEL) primary->state = RB_OTML_UNVERIFIED;
    native_otml_unlock(job);
}

static void native_otml_receipt(RbExecCtx *ctx, const RbOtMlExport *job)
{
    const RbOtMlJob *primary = &job->primary;
    const char *status;
    unsigned i;
    switch (primary->state) {
    case RB_OTML_NONE: status = "inspected"; break;
    case RB_OTML_QUEUED: status = "queued"; break;
    case RB_OTML_SAVE_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_OTML_NATIVE_WRITTEN: status = "native_files_written"; break;
    case RB_OTML_NO_OUTPUT: status = "no_export_at_target"; break;
    default: status = "native_export_unverified"; break;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, status);
    if (primary->id) {
        rb_jbuf_key(&ctx->response, "job_id", 1); rb_jbuf_uint(&ctx->response, primary->id);
        export_db_put_string(&ctx->response, "target_path", primary->target_text);
    }
    if (job->panel_decision != RB_OTML_PANEL_OPERATOR) {
        export_db_put_string(&ctx->response, "panel_decision", job->panel_decision == RB_OTML_PANEL_SAVE ? "save" : "cancel");
        export_db_put_string(&ctx->response, "panel_stage", job->panel_stage);
        rb_jbuf_key(&ctx->response, "native_panel_observed", 1); rb_jbuf_bool(&ctx->response, job->panel_observed);
        rb_jbuf_key(&ctx->response, "native_panel_button_posted", 1); rb_jbuf_bool(&ctx->response, job->panel_posted);
        rb_jbuf_key(&ctx->response, "native_panel_file_ok", 1); rb_jbuf_bool(&ctx->response, job->panel_file_ok);
        rb_jbuf_key(&ctx->response, "native_panel_accepted", 1); rb_jbuf_bool(&ctx->response, job->panel_accepted);
        rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1); rb_jbuf_bool(&ctx->response, job->panel_verified);
        rb_jbuf_key(&ctx->response, "native_panel_dialog_error", 1); rb_jbuf_uint(&ctx->response, job->panel_error);
        rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, job->panel_hook_restored);
    }
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, primary->doc_handle);
    export_db_put_string(&ctx->response, "source_path", primary->source_text);
    export_db_put_string(&ctx->response, "source_sha256", primary->source_sha);
    if (job->catalog_required) {
        rb_jbuf_key(&ctx->response, "documents", 1); rb_jbuf_char(&ctx->response, '[');
        for (i = 0; i < job->count; ++i) {
            const RbOtMlWorksheet *entry = &job->worksheets[i];
            if (i) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, entry->handle);
            export_db_put_string(&ctx->response, "source_path", entry->path_text);
            export_db_put_string(&ctx->response, "source_sha256", entry->sha);
            rb_jbuf_char(&ctx->response, '}');
        }
        rb_jbuf_char(&ctx->response, ']');
        export_db_put_string(&ctx->response, "stations_path", job->stations.source_path);
        export_db_put_string(&ctx->response, "stations_sha256", job->stations.source_sha);
        export_db_put_string(&ctx->response, "stations_live_archive_sha256", job->stations.live_sha);
        rb_jbuf_key(&ctx->response, "connector_pairs", 1); rb_jbuf_uint(&ctx->response, job->connectors);
        rb_jbuf_key(&ctx->response, "internal_connector_pairs", 1); rb_jbuf_uint(&ctx->response, job->internal_connectors);
        rb_jbuf_key(&ctx->response, "external_connector_pairs", 1);
        rb_jbuf_uint(&ctx->response, job->connectors - job->internal_connectors);
        rb_jbuf_key(&ctx->response, "unconnected_connectors", 1); rb_jbuf_uint(&ctx->response, job->empty_connectors);
    }
    if (primary->state == RB_OTML_NATIVE_WRITTEN) {
        export_db_put_string(&ctx->response, "xml_sha256", primary->xml_sha);
        export_db_put_string(&ctx->response, "dtd_sha256", primary->dtd_sha);
    }
    end_ok_json(&ctx->response);
}

static int native_otml_targets(RbOtMlJob *job, const char *target)
{
    WCHAR *leaf;
    char ansi[RB_MAX_PATH_LEN], error[96];
    if (!target || strlen(target) >= sizeof(job->target_text) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, job->target, RB_MAX_PATH_LEN, ansi,
            sizeof(ansi), error, sizeof(error)) || !live_plain_path(job->target, 0) ||
        !native_otml_absent(job->target)) return 0;
    wcscpy_s(job->dtd, _countof(job->dtd), job->target);
    leaf = wcsrchr(job->dtd, L'\\');
    if (!leaf || wcscmp(leaf + 1, L"otml.xml")) return 0;
    wcscpy_s(leaf + 1, _countof(job->dtd) - (size_t)(leaf + 1 - job->dtd), L"otml.dtd");
    if (!native_otml_absent(job->dtd) || !live_plain_path(job->dtd, 0)) return 0;
    strcpy_s(job->target_text, sizeof(job->target_text), target);
    return 1;
}

static void handle_native_otml_export(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *stations_sha = rb_json_as_string(rb_json_get(ctx->params, "stations_sha256"));
    const char *stations_live_sha = rb_json_as_string(rb_json_get(ctx->params, "stations_live_archive_sha256"));
    const RbJsonValue *manifest = rb_json_get(ctx->params, "documents");
    const RbJsonValue *panel_arg = rb_json_get(ctx->params, "panel_decision");
    const char *panel_decision = rb_json_as_string(panel_arg);
    const char *failure_code = "NATIVE_OTML_SOURCE_UNAVAILABLE";
    const char *failure_detail = "Supply the active saved worksheet and the complete reviewed original document set";
    char code[64], error[192];
    RbDocSlot *slot;
    RbOtMlExport *job;
    RbOtMlJob *primary;
    int id, start, finished = 0;

    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) || id < 1 ||
            !g_native_otml_export || (unsigned)id != g_native_otml_export->primary.id) goto invalid;
        native_otml_receipt(ctx, g_native_otml_export);
        return;
    }
    start = !strcmp(action, "start");
    if (!valid_sha256_text(sha) || (!start && strcmp(action, "inspect")) ||
        ctx->params->count != (start ? (manifest ? 7u : 4u) + (panel_arg != NULL) : 4u) ||
        (!start && !manifest) ||
        (panel_arg && (!start || !manifest || !panel_decision ||
                       (strcmp(panel_decision, "save") && strcmp(panel_decision, "cancel")))) ||
        (start && manifest && (!valid_sha256_text(stations_sha) || !valid_sha256_text(stations_live_sha)))) goto invalid;
    if (native_otml_export_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OTML_EXPORT_BUSY", "Finish the open original save action first");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OTML_UNAVAILABLE", "Cannot allocate the document snapshot");
        return;
    }
    primary = &job->primary;
    __try {
        primary->app = get_controller();
        primary->doc = (Id)slot->doc_ptr;
        primary->doc_handle = slot->handle_id;
        strcpy_s(primary->source_sha, sizeof(primary->source_sha), sha);
        job->catalog_required = manifest != NULL;
        if (!primary->app || !CHAR0(primary->app, "isLicensed") || !CHAR0(primary->app, "versionAllowsSaving")) {
            failure_code = "NATIVE_OPERATION_UNLICENSED";
            failure_detail = "The stock OTML menu requires the licensed export edition";
            __leave;
        }
        if (!save_all_simulation_idle() || !native_otml_bind_worksheets(job, manifest, 1) ||
            (job->catalog_required && (!native_otml_stations(job, 1) || !native_otml_connectors(job, 1))) ||
            !native_otml_session(job, 1)) __leave;
        if (!start) {
            native_otml_receipt(ctx, job);
            finished = 1;
            __leave;
        }
        if (job->catalog_required && (strcmp(stations_sha, job->stations.source_sha) ||
                                      strcmp(stations_live_sha, job->stations.live_sha))) {
            failure_code = "NATIVE_OTML_STATIONS_CHANGED";
            failure_detail = "Review the configured Stations catalog and its current live archive SHA-256";
            __leave;
        }
        if (!native_otml_targets(primary, target)) {
            failure_code = "PATH_POLICY_REJECTED";
            failure_detail = "Choose a regular local directory with both otml.xml and otml.dtd absent";
            __leave;
        }
        if (panel_decision) {
            const unsigned char *byte;
            if (!rb_policy_utf8_to_wide_and_ansi(target, primary->target, _countof(primary->target), job->target_ansi,
                                                sizeof(job->target_ansi), error, sizeof(error))) {
                failure_code = "PATH_POLICY_REJECTED";
                failure_detail = "The background OTML Save panel requires a local path shorter than MAX_PATH";
                __leave;
            }
            for (byte = (const unsigned char *)job->target_ansi; *byte; ++byte) {
                if (*byte < 32u || *byte > 126u) break;
            }
            if (*byte) {
                failure_code = "PATH_POLICY_REJECTED";
                failure_detail = "The background OTML Save panel requires an ASCII path";
                __leave;
            }
            job->panel_decision = !strcmp(panel_decision, "save") ? RB_OTML_PANEL_SAVE : RB_OTML_PANEL_CANCEL;
        }
        primary->timer = SetTimer(NULL, 0, USER_TIMER_MINIMUM, native_otml_timer);
        if (!primary->timer) __leave;
        primary->id = g_native_otml_next >= 0x7ffffffeu ? 1u : g_native_otml_next + 1u;
        primary->state = RB_OTML_QUEUED;
        g_native_otml_next = primary->id;
        if (g_native_otml_export) HeapFree(GetProcessHeap(), 0, g_native_otml_export);
        g_native_otml_export = job;
        native_otml_receipt(ctx, g_native_otml_export);
        finished = 1;
    } __finally {
        if (g_native_otml_export != job) {
            native_otml_unlock(job);
            HeapFree(GetProcessHeap(), 0, job);
        }
    }
    if (!finished) write_error_json(&ctx->response, ctx->id_val, failure_code, failure_detail);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Inspect the complete source set, start with a fresh OTML path and optional save or cancel decision, or query the job ID");
}
