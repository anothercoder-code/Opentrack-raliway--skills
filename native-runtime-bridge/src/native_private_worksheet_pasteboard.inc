/* #77 original menu actions on a nonce-named PBPasteboard. Include after
 * worksheet_clipboard.inc and native_private_font_pasteboard.inc. */
#define RB_PRIVATE_WORKSHEET_GENERAL_SLOT 0x4d35d4u

static const char g_private_worksheet_source_sha[] =
    "5886a38b63e48991f92354a9cec9dfc52de5141852b2d21e0e7c42c9d9a6fea5";
static const char g_private_worksheet_target_sha[] =
    "3c51aff0eb5d65dc6d1d682d474b8f3be3a6b810586f29cb7d2c527fab1a44b0";
static const int g_private_worksheet_mixed_ids[] = {0, 1, 4, 5, 8, 9, 10, 11};

typedef struct {
    BYTE *operand;
    DWORD protection;
    int patched;
} RbPrivateWorksheetPatch;

typedef struct {
    char session[RB_FONT_SESSION_LENGTH + 1u], sha[65];
    DWORD pbs_pid;
    Id source, board;
    int change_count;
} RbPrivateWorksheetCopy;

typedef struct {
    RbFontService service;
    RbPrivateWorksheetPatch patch[2];
    RbWorksheetClipboard sheet;
    RbDocSlot *slot;
    Id app, board, type;
    const RbJsonValue *ids;
    const char *action, *session, *stage;
    DWORD pid, sequence;
    char sha[65], survivor_sha[65];
    int paste, cut, board_before, board_after, cached_board, retained_copy, dispatched, name_bound, restored, verified;
} RbPrivateWorksheet;

static RbPrivateWorksheetCopy g_private_worksheet_copy;
static Id g_private_worksheet_name;
static Id *g_private_worksheet_name_cell = &g_private_worksheet_name;
static int g_private_worksheet_poisoned;

static void private_worksheet_forget_copy(void)
{
    RbPrivateWorksheetCopy *copy = &g_private_worksheet_copy;
    if (copy->board) VOID0(copy->board, "release");
    memset(copy, 0, sizeof(*copy));
}

static int private_worksheet_service_ok(RbPrivateWorksheet *job)
{
    Id local = NULL;
    if (!job->service.process || WaitForSingleObject(job->service.process, 0) != WAIT_TIMEOUT ||
        native_font_mapping_pid(job->session) != job->pid ||
        GetClipboardSequenceNumber() != job->sequence ||
        !native_font_existing_board(&job->service, &local)) return 0;
    return local == job->board;
}

static int private_worksheet_bind(RbPrivateWorksheet *job)
{
    HMODULE stock = GetModuleHandleW(NULL);
    Class controller = g_lookup("OTController"), cls = g_lookup("NSPasteboard");
    RbPrivateWorksheetCopy *copy = &g_private_worksheet_copy;
    const BYTE *base = (const BYTE *)stock;
    const Id *general_export;
    ULONG original;
    Id existing = NULL, private_name;
    char name[80], general[48];
    job->stage = "private_service";
    if (g_private_worksheet_poisoned || g_private_worksheet_name ||
        !job->sequence || GetClipboardSequenceNumber() != job->sequence ||
        !native_font_attest(job->session, job->pid, &job->service)) return 0;
    job->stage = "private_stock_call_sites";
    if (!native_font_method(stock, controller, "copy:", 0, 0x3442cu, "v12@0:4@8") ||
        !native_font_method(stock, controller, "cut:", 0, 0x34350u, "v12@0:4@8") ||
        !native_font_method(stock, controller, "paste:", 0, 0x34d1cu, "v12@0:4@8") ||
        !native_font_method(job->service.appkit, cls, "pasteboardWithName:", 1, 0x112668u, "@12@0:4@8"))
        return 0;

    job->patch[0].operand = (BYTE *)base + 0x34485u;
    job->patch[1].operand = (BYTE *)base + 0x34d27u;
    original = (ULONG)(ULONG_PTR)(base + RB_PRIVATE_WORKSHEET_GENERAL_SLOT);
    if (job->patch[0].operand[-1] != 0xa1u || memcmp(job->patch[0].operand + 4, "\xff\x30\xff\x35", 4) ||
        memcmp(job->patch[1].operand - 2, "\x8b\x15", 2) ||
        memcmp(job->patch[1].operand + 4, "\xff\x32\xff\x35", 4) ||
        memcmp(job->patch[0].operand, &original, sizeof(original)) ||
        memcmp(job->patch[1].operand, &original, sizeof(original))) return 0;
    job->stage = "private_board_name";
    general_export = (const Id *)(const void *)GetProcAddress(job->service.appkit, "NSGeneralPboard");
    if (!general_export || !*general_export ||
        *(const Id *const *)(base + RB_PRIVATE_WORKSHEET_GENERAL_SLOT) != general_export ||
        _snprintf_s(name, sizeof(name), _TRUNCATE, "OTAI-Worksheet-77-%s", job->session) < 0) return 0;
    /* Check the exported name object without looking up or opening its board. */
    read_nsstring_utf8(*general_export, general, sizeof(general));
    if (strcmp(general, "NeXT selection pasteboard name") || !strcmp(name, general)) return 0;
    private_name = make_nsstring_ansi(name);
    if (!private_name) return 0;
    job->service.font_name = private_name;
    job->stage = "private_board_cache";
    if (!native_font_existing_board(&job->service, &existing)) return 0;
    job->cached_board = existing != NULL;
    if (job->paste) {
        /* Push the same nonce-named board through both RPC autorelease scopes.
         * A stale or foreign local cache entry must never substitute for it. */
        job->stage = "private_board_saved_copy";
        job->retained_copy = copy->board && copy->pbs_pid == job->pid && !strcmp(copy->session, job->session);
        if (!job->retained_copy || (existing && existing != copy->board)) return 0;
    } else if (existing) return 0;
    job->stage = "private_board_proxy";
    job->board = existing ? existing : SEND1(cls, "pasteboardWithName:", private_name);
    if (!job->board || !private_worksheet_service_ok(job)) return 0;
    job->stage = "private_board_generation";
    job->type = make_nsstring_ansi("OTTypes");
    if (!job->type) return 0;
    job->board_before = INT0(job->board, "changeCount");
    if (job->board_before < 0 || job->board_before == 2147483647) return 0;
    return job->paste ? job->board_before == copy->change_count : UINT0(SEND0(job->board, "types"), "count") == 0u;
}

static int private_worksheet_patch(RbPrivateWorksheetPatch *patch, ULONG expected, ULONG replacement, int restore)
{
    DWORD old, ignored;
    int flushed, protected;
    if (!patch->operand || memcmp(patch->operand, &expected, sizeof(expected)) ||
        !VirtualProtect(patch->operand, sizeof(expected), PAGE_EXECUTE_READWRITE, &old)) return 0;
    if (!restore) patch->protection = old;
    memcpy(patch->operand, &replacement, sizeof(replacement));
    patch->patched = !restore;
    flushed = FlushInstructionCache(GetCurrentProcess(), patch->operand, sizeof(replacement)) != 0;
    protected = VirtualProtect(patch->operand, sizeof(replacement), patch->protection, &ignored) != 0;
    return flushed && protected && !memcmp(patch->operand, &replacement, sizeof(replacement));
}

static int private_worksheet_ids(const RbJsonValue *ids)
{
    unsigned seen = 0u, i, j;
    int id;
    if (!ids || ids->type != RB_JSON_ARRAY || ids->count != _countof(g_private_worksheet_mixed_ids)) return 0;
    for (i = 0; i < (unsigned)ids->count; ++i) {
        if (!rb_json_as_int(ids->items[i], &id)) return 0;
        for (j = 0; j < _countof(g_private_worksheet_mixed_ids); ++j)
            if (id == g_private_worksheet_mixed_ids[j]) break;
        if (j == _countof(g_private_worksheet_mixed_ids) || (seen & (1u << j))) return 0;
        seen |= 1u << j;
    }
    return 1;
}

static int private_worksheet_live(RbPrivateWorksheet *job)
{
    RbWorksheetClipboard *sheet = &job->sheet;
    Id simulation = active_simulation();
    int state = simulation ? observe_state(simulation) : 0;
    const WCHAR *leaf = wcsrchr(job->slot->source_path, L'\\');
    const WCHAR *folder = wcsstr(job->slot->source_path, L"\\evidence\\private-board-77-");
    const WCHAR *filename = job->paste ? L"PasteTarget.opentrack" :
                            job->cut ? L"CutDecorations.opentrack" : L"CopySource.opentrack";
    char actual[65];
    job->stage = "staged_worksheet_path";
    if (!leaf || !folder || _wcsicmp(leaf + 1, filename) ||
        wcschr(folder + _countof(L"\\evidence\\private-board-77-") - 1u, L'\\') != leaf ||
        !live_plain_path(job->slot->source_path, 1) || !live_regular_digest(job->slot->source_path, actual) ||
        strcmp(actual, job->paste ? g_private_worksheet_target_sha : g_private_worksheet_source_sha)) return 0;
    job->stage = "staged_worksheet_session";
    if (job->slot->retained_worksheet || g_gui_ott_run || (state != 0 && state != 3)) return 0;
    job->app = get_controller();
    sheet->plan.doc = (Id)job->slot->doc_ptr;
    sheet->plan.canvas = SEND0(sheet->plan.doc, "documentView");
    sheet->plan.model_class = g_lookup("OTGraphicModel");
    sheet->plan.view_class = g_lookup("OTGraphicView");
    if (!job->app || CHAR0(job->app, "scriptInitOrScriptMode") || !CHAR0(job->app, "isLicensed") ||
        !CHAR0(job->app, "versionAllowsSaving") || SEND0(job->app, "currentEngineDocument") ||
        CHAR0(sheet->plan.doc, "isDirty")) return 0;
    if (job->cut) dismiss_startup_empty_untitled_docs(job->app);
    job->stage = "staged_worksheet_focus";
    if (!worksheet_transfer_active(job->app, &sheet->plan) || !sheet->plan.model_class || !sheet->plan.view_class) return 0;
    job->stage = "staged_worksheet_inventory";
    sheet->plan.views = SEND0(sheet->plan.canvas, "graphicViews");
    sheet->graphics = SEND0(sheet->plan.doc, "graphicArray");
    sheet->view_count = UINT0(sheet->plan.views, "count");
    sheet->graphic_count = UINT0(sheet->graphics, "count");
    sheet->topology_dirty = CHAR0(sheet->plan.doc, "isDirtyTopo") != 0;
    return sheet->plan.views && sheet->graphics &&
           sheet->graphic_count == (job->paste ? 8u : 12u);
}

static int private_worksheet_dispatch(RbPrivateWorksheet *job)
{
    RbWorksheetClipboard *sheet = &job->sheet;
    RbPrivateWorksheetCopy *copy = &g_private_worksheet_copy;
    Id model_array = NULL, unused = NULL, archive;
    unsigned length;
    const BYTE *expected;
    if (!private_worksheet_service_ok(job)) return 0;
    if (job->paste) {
        Id before = worksheet_selection_snapshot(&sheet->plan);
        job->stage = "private_paste_target";
        if (!before || UINT0(before, "count") || copy->pbs_pid != job->pid ||
            strcmp(copy->session, job->session) || copy->change_count != job->board_before ||
            copy->source == sheet->plan.doc || !doc_is_live(copy->source) ||
            !CHAR1(SEND0(job->board, "types"), "containsObject:", job->type)) return 0;
        job->stage = "private_paste_archive";
        archive = SEND1(job->board, "dataForType:", job->type);
        expected = worksheet_clip_bytes(archive, &length);
        if (!export_db_sha_bytes(expected, length, job->sha) || strcmp(copy->sha, job->sha) ||
            INT0(job->board, "changeCount") != job->board_before || !private_worksheet_service_ok(job)) return 0;
        job->stage = "stock_paste_action";
        job->dispatched = 1;
        ++g_policy.world_epoch;
        VOID1(job->app, "paste:", NULL);
        return worksheet_transfer_active(job->app, &sheet->plan) && CHAR0(sheet->plan.doc, "isDirty") &&
               UINT0(SEND0(sheet->plan.doc, "graphicArray"), "count") == sheet->graphic_count + 11u &&
               INT0(job->board, "changeCount") == job->board_before;
    }
    job->stage = "private_copy_selection";
    if (!worksheet_clip_capture(job->app, sheet, job->ids, job->cut, &model_array, &unused, job->cut)) return 0;
    archive = SEND1(g_lookup("NSArchiver"), "archivedDataWithRootObject:", model_array);
    expected = worksheet_clip_bytes(archive, &length);
    if (!export_db_sha_bytes(expected, length, job->sha) || g_alert_triggered ||
        !private_worksheet_service_ok(job) || INT0(job->board, "changeCount") != job->board_before) return 0;
    private_worksheet_forget_copy();
    job->stage = job->cut ? "stock_cut_action" : "stock_copy_action";
    if (job->cut) {
        int cut = worksheet_clip_guarded_cut(job->app, sheet, job->slot, g_private_worksheet_source_sha,
                                             (unsigned)job->ids->count, job->board, job->board_before,
                                             job->survivor_sha);
        job->dispatched = cut != 0;
        if (cut != 1) return 0;
    } else {
        job->dispatched = 1;
        VOID1(job->app, "copy:", NULL);
        if (!worksheet_clip_source_unchanged(job->app, sheet, worksheet_selection_snapshot(&sheet->plan))) return 0;
    }
    return worksheet_clip_stock_read(job->board, job->type, job->board_before + 1, expected, length);
}

static void private_worksheet_restore(RbPrivateWorksheet *job)
{
    ULONG original = (ULONG)(ULONG_PTR)((BYTE *)GetModuleHandleW(NULL) + RB_PRIVATE_WORKSHEET_GENERAL_SLOT);
    ULONG replacement = (ULONG)(ULONG_PTR)&g_private_worksheet_name_cell;
    int i;
    if (!job->name_bound) return;
    job->restored = 1;
    for (i = 1; i >= 0; --i)
        if (job->patch[i].patched && !private_worksheet_patch(&job->patch[i], replacement, original, 1))
            job->restored = 0;
    job->name_bound = 0;
    if (job->restored) {
        VOID0(g_private_worksheet_name, "release");
        g_private_worksheet_name = NULL;
    } else g_private_worksheet_poisoned = 1;
}

static void private_worksheet_invoke(void *raw)
{
    RbPrivateWorksheet *job = raw;
    RbPrivateWorksheetCopy *copy = &g_private_worksheet_copy;
    ULONG original = (ULONG)(ULONG_PTR)((BYTE *)GetModuleHandleW(NULL) + RB_PRIVATE_WORKSHEET_GENERAL_SLOT);
    ULONG replacement = (ULONG)(ULONG_PTR)&g_private_worksheet_name_cell;
    char nonce[RB_FONT_SESSION_LENGTH + 1u];
    int i, verified = 0;
    job->stage = "private_nonce";
    if (GetEnvironmentVariableA("NSSESSIONNAME", nonce, sizeof(nonce)) != RB_FONT_SESSION_LENGTH ||
        strcmp(nonce, job->session)) return;
    if (!private_worksheet_live(job)) return;
    job->stage = "private_board";
    if (!private_worksheet_bind(job)) return;
    job->stage = "stock_call_sites";
    g_private_worksheet_name = SEND0(job->service.font_name, "retain");
    if (!g_private_worksheet_name) return;
    job->name_bound = 1;
    __try {
        for (i = 0; i < 2; ++i)
            if (!private_worksheet_patch(&job->patch[i], original, replacement, 0)) __leave;
        job->stage = "stock_menu_action";
        verified = private_worksheet_dispatch(job);
    } __finally {
        private_worksheet_restore(job);
    }
    if (!verified || !job->restored || g_alert_triggered || !private_worksheet_service_ok(job)) return;
    job->board_after = INT0(job->board, "changeCount");
    job->verified = job->board_after == job->board_before + (job->paste ? 0 : 1);
    if (job->verified && !job->paste) {
        job->stage = "private_archive_retained";
        copy->board = SEND0(job->board, "retain");
        job->verified = copy->board == job->board;
        if (!job->verified) { private_worksheet_forget_copy(); return; }
        job->retained_copy = 1;
        copy->pbs_pid = job->pid;
        copy->source = job->sheet.plan.doc;
        copy->change_count = job->board_after;
        strcpy_s(copy->session, sizeof(copy->session), job->session);
        strcpy_s(copy->sha, sizeof(copy->sha), job->sha);
    } else if (job->verified && job->paste) private_worksheet_forget_copy();
}

static void handle_native_private_worksheet_pasteboard(RbExecCtx *ctx)
{
    RbPrivateWorksheet job = {0};
    RbJsonBuf *out = &ctx->response;
    char code[64], message[192];
    double sequence;
    int pid, native_call = 0;
    job.action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    job.session = rb_json_as_string(rb_json_get(ctx->params, "session"));
    job.ids = rb_json_get(ctx->params, "expected_selection_ids");
    job.paste = job.action && !strcmp(job.action, "paste");
    job.cut = job.action && !strcmp(job.action, "cut");
    if (!ctx->params || ctx->params->count != (job.paste ? 5u : 6u) || !job.action ||
        (!job.paste && !job.cut && strcmp(job.action, "copy")) ||
        !native_font_session_name(job.session) ||
        !rb_json_as_int(rb_json_get(ctx->params, "pbs_pid"), &pid) || pid <= 0 ||
        !rb_json_as_double(rb_json_get(ctx->params, "clipboard_sequence"), &sequence) ||
        !(sequence >= 1.0 && sequence <= 4294967295.0) || sequence != (double)(DWORD)sequence ||
        (job.paste ? job.ids != NULL : !private_worksheet_ids(job.ids))) {
        write_error_json(out, ctx->id_val, "INVALID_PARAMS", "Use the reviewed mixed selection and owned private pasteboard");
        return;
    }
    job.slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!job.slot) { write_error_json(out, ctx->id_val, code, message); return; }
    job.sequence = (DWORD)sequence;
    job.pid = (DWORD)pid;
    __try {
        native_call = rb_exception_invoke(private_worksheet_invoke, &job, NULL);
    } __finally {
        /* Also runs when the OpenStep exception boundary catches a native throw. */
        private_worksheet_restore(&job);
        if (job.service.process) CloseHandle(job.service.process);
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, native_call == 1 && job.verified ? "verified" : "unverified");
    rb_jbuf_key(out, "stage", 1); rb_jbuf_str(out, job.stage);
    rb_jbuf_key(out, "original_action_called", 1); rb_jbuf_bool(out, job.dispatched);
    rb_jbuf_key(out, "stock_call_sites_restored", 1); rb_jbuf_bool(out, job.restored);
    rb_jbuf_key(out, "shared_sequence_unchanged", 1); rb_jbuf_bool(out, GetClipboardSequenceNumber() == job.sequence);
    rb_jbuf_key(out, "live_graphics_before", 1); rb_jbuf_uint(out, job.sheet.graphic_count);
    rb_jbuf_key(out, "live_topology_dirty_before", 1); rb_jbuf_bool(out, job.sheet.topology_dirty);
    rb_jbuf_key(out, "private_board_was_cached", 1); rb_jbuf_bool(out, job.cached_board);
    rb_jbuf_key(out, "retained_private_copy", 1); rb_jbuf_bool(out, job.retained_copy);
    rb_jbuf_key(out, "board_generation_before", 1); rb_jbuf_int(out, job.board_before);
    rb_jbuf_key(out, "board_generation_after", 1); rb_jbuf_int(out, job.board_after);
    rb_jbuf_key(out, "private_archive_sha256", 1); rb_jbuf_str(out, job.sha);
    end_ok_json(out);
}
