/* Original OpenStep font clipboard, scoped to an attestable, owned pbs process.
 * The AppKit resolver and its existing-board lookup do not fetch clipboard data. */
#define RB_FONT_SESSION_PREFIX "OTAI-F70-"
#define RB_FONT_SESSION_LENGTH 33u
#define RB_FONT_PBS_SHA "3a64766ea406406177baa3d8cc04b9abc854c0e733245d731b8453b97726def4"
#define RB_FONT_PBS_PATH L"C:\\NEXT\\NextLibrary\\Frameworks\\AppKit.framework\\Resources\\pbs.exe"

typedef Id (__cdecl *RbFontServiceResolver)(Id service, Id host, Id *selected_host, int *version);
typedef int (__cdecl *RbFontNetnameLookup)(unsigned name_server, const char *host,
                                           const char *name, unsigned *port);

typedef struct {
    HMODULE appkit;
    HANDLE process;
    unsigned port;
    Id service;
    Id font_name;
} RbFontService;

typedef struct {
    Id view;
    Id model;
    Id text;
    Id string;
} RbFontLabel;

typedef struct {
    const char *stage;
    unsigned source_flags;
    unsigned target_flags;
    unsigned private_data_bytes;
    int current_canvas_matches;
    int change_count_before;
    int change_count_after_copy;
    int change_count_after_paste;
    int source_responder;
    int target_responder;
    int responder_restored;
} RbFontDiagnostics;

static int native_font_session_name(const char *session)
{
    unsigned i;
    if (!session || strlen(session) != RB_FONT_SESSION_LENGTH ||
        strncmp(session, RB_FONT_SESSION_PREFIX, sizeof(RB_FONT_SESSION_PREFIX) - 1u)) return 0;
    for (i = sizeof(RB_FONT_SESSION_PREFIX) - 1u; i < RB_FONT_SESSION_LENGTH; ++i) {
        if (!(session[i] >= '0' && session[i] <= '9') &&
            !(session[i] >= 'a' && session[i] <= 'f')) return 0;
    }
    return 1;
}

static DWORD native_font_mapping_pid(const char *session)
{
    char name[80];
    HANDLE mapping;
    const void *view;
    DWORD pid = 0;
    if (_snprintf_s(name, sizeof(name), _TRUNCATE, "OPENSTEP_PboardServer_%s", session) < 0) return 0;
    mapping = OpenFileMappingA(FILE_MAP_READ, FALSE, name);
    if (!mapping) return 0;
    view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(pid));
    if (view) {
        memcpy(&pid, view, sizeof(pid));
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return pid;
}

static unsigned native_font_proxy_port(Id proxy)
{
    Id connection, port;
    if (!observe_exact_class(proxy, g_lookup("NSDistantObject"))) return 0;
    connection = SEND0(proxy, "connectionForProxy");
    if (!observe_exact_class(connection, g_lookup("NSConnection")) || !CHAR0(connection, "isValid")) return 0;
    port = SEND0(connection, "sendPort");
    if (!observe_exact_class(port, g_lookup("NSMachPort"))) return 0;
    return UINT0(port, "machPort");
}

static int native_font_method(HMODULE module, Class cls, const char *selector, int class_method,
                              unsigned rva, const char *types)
{
    Method *method;
    if (!module || !cls) return 0;
    method = class_method ? g_get_class_method(cls, SEL(selector)) : g_get_method(cls, SEL(selector));
    return method && method->types && !strcmp(method->types, types) &&
           method->imp == (BYTE *)module + rva;
}

static int native_font_existing_board(RbFontService *service, Id *board)
{
    Class cls = g_lookup("NSPasteboard");
    Ivar *remote = cls ? g_get_ivar(cls, "_pboard") : NULL;
    Id proxy, existing;
    if (!remote || remote->offset != 16 ||
        !native_font_method(service->appkit, cls, "_existingPasteboardWithName:host:", 1,
                            0x112abcu, "@16@0:4@8@12")) return 0;
    existing = SEND2(cls, "_existingPasteboardWithName:host:", service->font_name, NULL);
    if (existing) {
        if (!observe_exact_class(existing, cls)) return 0;
        memcpy(&proxy, (const BYTE *)existing + remote->offset, sizeof(proxy));
        if (native_font_proxy_port(proxy) != service->port) return 0;
    }
    *board = existing;
    return 1;
}

static int native_font_attest(const char *session, DWORD pid, RbFontService *scope)
{
    /* AppKit.dll is whole-file fingerprinted during normal bridge preparation. */
    static const BYTE resolver_prefix[] = {
        0x55,0x89,0xe5,0x83,0xec,0x18,0x57,0x56,0x53,0x8b,0x75,0x0c,0xc7,0x45,0xf4,0x00
    };
    HMODULE runtime = GetModuleHandleW(L"nextpdo.dll");
    RbFontNetnameLookup lookup;
    RbFontServiceResolver resolve;
    const unsigned *name_server;
    WCHAR path[RB_MAX_PATH_LEN];
    DWORD len = RB_MAX_PATH_LEN;
    char env[RB_FONT_SESSION_LENGTH + 1u], expected[80], sha[65];
    Id route, cached, existing;
    const Id *font_export;
    if (!g_fingerprinted || !g_bound || !runtime || !native_font_session_name(session) ||
        !pid || pid == GetCurrentProcessId() ||
        GetEnvironmentVariableA("NSSESSIONNAME", env, sizeof(env)) != RB_FONT_SESSION_LENGTH ||
        strcmp(session, env) || native_font_mapping_pid(session) != pid) return 0;
    scope->process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!scope->process || WaitForSingleObject(scope->process, 0) != WAIT_TIMEOUT ||
        !QueryFullProcessImageNameW(scope->process, 0, path, &len) ||
        _wcsicmp(path, RB_FONT_PBS_PATH) || !rb_hash_file(path, sha) || strcmp(sha, RB_FONT_PBS_SHA)) return 0;

    lookup = (RbFontNetnameLookup)GetProcAddress(runtime, "netname_look_up");
    name_server = (const unsigned *)(const void *)GetProcAddress(runtime, "name_server_port");
    if (!lookup || !name_server ||
        _snprintf_s(expected, sizeof(expected), _TRUNCATE, "NeXT 4.0 Pasteboard Server%s", session) < 0 ||
        lookup(*name_server, "", expected, &scope->port) != 0 || !scope->port) return 0;
    scope->appkit = GetModuleHandleW(L"AppKit.dll");
    if (!scope->appkit || memcmp((const BYTE *)scope->appkit + 0x159c48u,
                                 resolver_prefix, sizeof(resolver_prefix))) return 0;
    /* Reject an existing foreign local root before asking the AppKit resolver. */
    memcpy(&cached, (const BYTE *)scope->appkit + 0x2bbfa8u, sizeof(cached));
    if (cached && native_font_proxy_port(cached) != scope->port) return 0;
    route = make_nsstring_ansi("pasteboard");
    if (!route) return 0;
    resolve = (RbFontServiceResolver)((BYTE *)scope->appkit + 0x159c48u);
    scope->service = resolve(route, NULL, NULL, NULL);
    memcpy(&cached, (const BYTE *)scope->appkit + 0x2bbfa8u, sizeof(cached));
    if (native_font_proxy_port(scope->service) != scope->port ||
        native_font_proxy_port(cached) != scope->port) return 0;

    font_export = (const Id *)(const void *)GetProcAddress(scope->appkit, "NSFontPboard");
    if (!font_export || !*font_export) return 0;
    scope->font_name = *font_export;
    /* A cached named board can predate the current service. Only inspect its proxy. */
    return native_font_existing_board(scope, &existing) && native_font_mapping_pid(session) == pid &&
           WaitForSingleObject(scope->process, 0) == WAIT_TIMEOUT;
}

static int native_font_label(Id doc, Id canvas, int ident, const char *expected, RbFontLabel *label,
                             int require_editable, unsigned *flags)
{
    Id views = SEND0(canvas, "graphicViews"), native_expected;
    unsigned i, count = views ? UINT0(views, "count") : 0u;
    unsigned matches = 0;
    if (!expected || !*expected || strlen(expected) > 160u || count > 10000u) return 0;
    for (i = 0; i < count; ++i) {
        Id view = AT(views, i), model;
        if (!observe_exact_class(view, g_lookup("OTLabelView"))) continue;
        model = SEND0(view, "graphicModel");
        if (!observe_exact_class(model, g_lookup("OTLabelModel")) || INT0(model, "identification") != ident) continue;
        if (++matches != 1u || SEND0(view, "document") != doc ||
            INT0(model, "labelType") || SEND0(model, "owner") || SEND0(model, "label")) return 0;
        label->view = view;
        label->model = model;
        label->text = SEND0(model, "theText");
        label->string = SEND0(model, "string");
    }
    if (matches != 1u) return 0;
    *flags = 1u; /* Exact free label matched its graphic ID and document. */
    if (!observe_exact_class(label->text, g_lookup("OTText"))) return 0;
    *flags |= 2u;
    native_expected = make_nsstring_ansi(expected);
    if (native_expected && label->string && CHAR1(label->string, "isEqualToString:", native_expected)) *flags |= 4u;
    if (CHAR0(label->text, "isSelectable")) *flags |= 8u;
    if (CHAR0(label->text, "isEditable")) *flags |= 16u;
    if (CHAR0(label->text, "usesFontPanel")) *flags |= 32u;
    if (CHAR0(label->text, "isRichText")) *flags |= 64u;
    if ((*flags & 111u) != 47u || (require_editable && !(*flags & 16u))) return 0;
    label->string = native_expected;
    return 1;
}

static int native_font_label_digest(RbFontLabel *label, char sha[65])
{
    Id text;
    Id data = worksheet_clip_label_rtf(label->model, &text);
    unsigned bytes;
    const BYTE *raw = worksheet_clip_bytes(data, &bytes);
    return raw && bytes && export_db_sha_bytes(raw, bytes, sha);
}

static int native_font_apply(RbFontService *scope, RbDocSlot *slot, int source_id, int target_id,
                             const char *source_text, const char *target_text,
                             char before[65], char after[65], RbFontDiagnostics *diag)
{
    Id app = get_controller(), canvas, window, previous, board;
    RbFontLabel source = {0}, target = {0};
    RbClipboardTextRange all = {0};
    Id data, after_string, restored;
    const Id *font_type;
    char donor_before[65], donor_after[65];
    Class text_class = g_lookup("OTText");
    unsigned length;
    int applied = 0;
    diag->stage = "controller";
    if (!observe_exact_class(app, g_lookup("OTController"))) return 0;
    /* currentDocView resolves NSApp's main window. An owned hidden document
     * can have its native document view and text responder without being main. */
    diag->stage = "bound_worksheet_view";
    canvas = SEND0(slot->doc_ptr, "documentView");
    window = SEND0(slot->doc_ptr, "docWindow");
    diag->current_canvas_matches = SEND0(app, "currentDocView") == canvas;
    if (!observe_exact_class(canvas, g_lookup("OTDocView")) || !window ||
        SEND0(canvas, "document") != slot->doc_ptr || SEND0(canvas, "window") != window) return 0;
    diag->stage = "font_selectors";
    if (!native_font_method(scope->appkit, text_class, "copyFont:", 0, 0x478e8u, "v12@0:4@8") ||
        !native_font_method(scope->appkit, text_class, "pasteFont:", 0, 0x47ddcu, "v12@0:4@8")) return 0;
    diag->stage = "source_label";
    if (!native_font_label(slot->doc_ptr, canvas, source_id, source_text, &source, 0, &diag->source_flags)) return 0;
    diag->stage = "target_label";
    if (!native_font_label(slot->doc_ptr, canvas, target_id, target_text, &target, 1, &diag->target_flags)) return 0;
    diag->stage = "source_rtf_before";
    if (!native_font_label_digest(&source, donor_before)) return 0;
    diag->stage = "target_rtf_before";
    if (!native_font_label_digest(&target, before)) return 0;
    diag->stage = "font_pasteboard_selector";
    font_type = (const Id *)(const void *)GetProcAddress(scope->appkit, "NSFontPboardType");
    if (!font_type || !*font_type ||
        !native_font_method(scope->appkit, g_lookup("NSPasteboard"), "pasteboardWithName:", 1,
                            0x112668u, "@12@0:4@8")) return 0;

    /* The attested local service root is retained by AppKit and is the
     * resolver's first nil-host path. It cannot fall back during these actions. */
    diag->stage = "private_board_binding";
    board = SEND1(g_lookup("NSPasteboard"), "pasteboardWithName:", scope->font_name);
    if (!board || !native_font_existing_board(scope, &data) || data != board) return 0;
    diag->change_count_before = INT0(board, "changeCount");
    previous = SEND0(window, "firstResponder");
    all.length = UINT0(source.string, "length");
    diag->stage = "source_responder";
    if (!all.length || !CHAR1(window, "makeFirstResponder:", source.text) ||
        SEND0(window, "firstResponder") != source.text) goto restore;
    diag->source_responder = 1;
    diag->stage = "source_selection";
    ((void (__cdecl *)(Id, Sel, RbClipboardTextRange))g_objc_send)(source.text, SEL("setSelectedRange:"), all);
    diag->stage = "copy_font";
    if (WaitForSingleObject(scope->process, 0) != WAIT_TIMEOUT) goto restore;
    VOID1(source.text, "copyFont:", NULL);
    diag->stage = "copy_change_count";
    diag->change_count_after_copy = INT0(board, "changeCount");
    if (g_alert_triggered || diag->change_count_after_copy == diag->change_count_before) goto restore;
    diag->stage = "private_font_data";
    data = SEND1(board, "dataForType:", *font_type);
    if (!worksheet_clip_bytes(data, &diag->private_data_bytes) || !diag->private_data_bytes) goto restore;
    diag->stage = "target_responder";
    if (!CHAR1(window, "makeFirstResponder:", target.text) || SEND0(window, "firstResponder") != target.text)
        goto restore;
    diag->target_responder = 1;
    diag->stage = "target_selection";
    length = UINT0(target.string, "length");
    all.length = length;
    ((void (__cdecl *)(Id, Sel, RbClipboardTextRange))g_objc_send)(target.text, SEL("setSelectedRange:"), all);
    diag->stage = "paste_font";
    if (!length || WaitForSingleObject(scope->process, 0) != WAIT_TIMEOUT) goto restore;
    VOID1(target.text, "pasteFont:", NULL);
    if (g_alert_triggered) goto restore;
    applied = 1;

restore:
    if (applied) diag->stage = "restore_responder";
    if (CHAR1(window, "makeFirstResponder:", previous)) {
        restored = SEND0(window, "firstResponder");
        diag->responder_restored = restored == previous || (!previous && restored == window);
    }
    if (!applied || !diag->responder_restored) return 0;
    diag->stage = "target_text_after";
    after_string = SEND0(target.model, "string");
    if (!CHAR1(after_string, "isEqualToString:", target.string)) return 0;
    diag->stage = "paste_change_count";
    diag->change_count_after_paste = INT0(board, "changeCount");
    if (diag->change_count_after_paste != diag->change_count_after_copy) return 0;
    diag->stage = "target_rtf_after";
    if (!native_font_label_digest(&target, after)) return 0;
    diag->stage = "target_rtf_changed";
    if (!strcmp(before, after)) return 0;
    diag->stage = "source_rtf_after";
    if (!native_font_label_digest(&source, donor_after) || strcmp(donor_before, donor_after)) return 0;
    diag->stage = "complete";
    return 1;
}

typedef struct {
    RbFontService scope;
    const char *session;
    DWORD pid;
    RbDocSlot *slot;
    int source_id;
    int target_id;
    const char *source_text;
    const char *target_text;
    char before[65];
    char after[65];
    RbFontDiagnostics diagnostics;
    int attested;
    int applied;
} RbFontInvocation;

static void native_font_invoke(void *raw)
{
    RbFontInvocation *call = (RbFontInvocation *)raw;
    if (!native_font_attest(call->session, call->pid, &call->scope)) return;
    call->attested = 1;
    if (call->slot) call->applied = native_font_apply(&call->scope, call->slot, call->source_id, call->target_id,
                                                     call->source_text, call->target_text, call->before, call->after,
                                                     &call->diagnostics);
}

static void handle_native_private_font_pasteboard(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *session = rb_json_as_string(rb_json_get(ctx->params, "session"));
    const char *source_hash = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *source_text = rb_json_as_string(rb_json_get(ctx->params, "source_text"));
    const char *target_text = rb_json_as_string(rb_json_get(ctx->params, "target_text"));
    RbFontInvocation call = {0};
    RbDocSlot *slot = NULL;
    int pid, source_id = 0, target_id = 0, invoked = -1;
    int apply = action && !strcmp(action, "copy_paste");
    char native_sha[65], code[80], message[384];
    RbException exception = {0};
    if (g_observe_root[0] || !action || (!apply && strcmp(action, "attest")) ||
        !native_font_session_name(session) || !rb_json_as_int(rb_json_get(ctx->params, "pbs_pid"), &pid) ||
        pid <= 0 || ctx->params->count != (apply ? 9u : 3u)) goto invalid;
    if (apply) {
        if (!rb_json_as_int(rb_json_get(ctx->params, "source_id"), &source_id) || source_id < 0 ||
            !rb_json_as_int(rb_json_get(ctx->params, "target_id"), &target_id) || target_id < 0 ||
            target_id == source_id || !source_text || !target_text || !source_hash) goto invalid;
        slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
        if (!slot) { write_error_json(&ctx->response, ctx->id_val, code, message); return; }
        if (!live_regular_digest(slot->source_path, native_sha) || strcmp(native_sha, source_hash)) {
            write_error_json(&ctx->response, ctx->id_val, "FONT_WORKSHEET_SOURCE_CHANGED", "Expected the exact staged worksheet SHA-256");
            return;
        }
    }
    call.session = session;
    call.pid = (DWORD)pid;
    call.slot = slot;
    call.source_id = source_id;
    call.target_id = target_id;
    call.source_text = source_text;
    call.target_text = target_text;
    call.diagnostics.stage = "native_invocation";
    __try {
        invoked = rb_exception_invoke(native_font_invoke, &call, &exception);
    } __finally {
        if (call.scope.process) CloseHandle(call.scope.process);
    }
    if (!call.attested) {
        write_error_json(&ctx->response, ctx->id_val, "FONT_PASTEBOARD_UNATTESTED", "Private pbs PID, image and original AppKit service port must match");
        return;
    }
    if (invoked != 1 || (apply && !call.applied)) {
        const RbFontDiagnostics *diag = &call.diagnostics;
        _snprintf_s(message, sizeof(message), _TRUNCATE,
                    "stage=%s current_canvas=%d source_flags=%u target_flags=%u source_responder=%d target_responder=%d "
                    "responder_restored=%d board_before=%d board_after_copy=%d board_after_paste=%d font_bytes=%u "
                    "native_exception=%u",
                    diag->stage, diag->current_canvas_matches, diag->source_flags, diag->target_flags,
                    diag->source_responder, diag->target_responder, diag->responder_restored,
                    diag->change_count_before, diag->change_count_after_copy, diag->change_count_after_paste,
                    diag->private_data_bytes, exception.code);
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_FONT_TRANSFER_UNVERIFIED", message);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "private_service_attested", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "session", 1); rb_jbuf_str(&ctx->response, session);
    rb_jbuf_key(&ctx->response, "pbs_pid", 1); rb_jbuf_int(&ctx->response, pid);
    if (apply) {
        rb_jbuf_key(&ctx->response, "stage", 1); rb_jbuf_str(&ctx->response, call.diagnostics.stage);
        rb_jbuf_key(&ctx->response, "current_canvas_matches", 1); rb_jbuf_bool(&ctx->response, call.diagnostics.current_canvas_matches);
        rb_jbuf_key(&ctx->response, "private_font_bytes", 1); rb_jbuf_uint(&ctx->response, call.diagnostics.private_data_bytes);
        rb_jbuf_key(&ctx->response, "target_rtf_before_sha256", 1); rb_jbuf_str(&ctx->response, call.before);
        rb_jbuf_key(&ctx->response, "target_rtf_after_sha256", 1); rb_jbuf_str(&ctx->response, call.after);
    }
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an isolated font pasteboard attestation or exact staged label pair");
}
