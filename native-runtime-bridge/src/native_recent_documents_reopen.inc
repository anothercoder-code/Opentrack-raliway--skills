/* Exercise the original Open Recent Documents action with an in-process-only fixture. */
static const WCHAR g_recent_reopen_root[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\item-82-recent-reopen-";
static const WCHAR g_recent_persisted_root[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\item-82-isolated-persistence-";
static const WCHAR *const g_recent_reopen_names[] = {
    L"Recent82A.opentrack", L"Recent82B.opentrack", L"Recent82Missing.opentrack", L"diagram\\Recent82C.otsimcor",
};
static const char *const g_recent_reopen_hashes[] = {
    "410f04baef6f217c26f482f2ab3ddd445ecfea5648787832fae57e3b8e440874",
    "410f04baef6f217c26f482f2ab3ddd445ecfea5648787832fae57e3b8e440874",
    NULL,
    "466ed3c59c07b195417dd3ca1b84bfbc95956922e038b5318d2f14f9cea5a8f5",
};

typedef struct {
    RbDocumentBatch *batch;
    Id defaults, domain, prior_domain, temporary, keys[2], prior_values[2], lists[2];
    const char *stage;
    int domain_touched, restored, opened;
} RbRecentReopen;

static int recent_reopen_method(const BYTE *foundation, Class cls, const char *name, const char *types, DWORD rva)
{
    const Method *method = g_get_method(cls, SEL(name));
    return method && method->types && !strcmp(method->types, types) && method->imp == foundation + rva;
}

static int recent_reopen_same_value(Id one, Id two)
{
    return one == two || (one && two && CHAR1(one, "isEqual:", two));
}

static void recent_reopen_restore(void *raw)
{
    RbRecentReopen *job = raw;
    if (!job->domain_touched) return;
    VOID1(job->defaults, "removeVolatileDomainForName:", job->domain);
    if (job->prior_domain)
        (void)SEND2(job->defaults, "setVolatileDomain:forName:", job->prior_domain, job->domain);
    job->restored = recent_reopen_same_value(job->prior_domain,
        SEND1(job->defaults, "volatileDomainForName:", job->domain)) &&
        recent_reopen_same_value(job->prior_values[0], SEND1(job->defaults, "objectForKey:", job->keys[0])) &&
        recent_reopen_same_value(job->prior_values[1], SEND1(job->defaults, "objectForKey:", job->keys[1]));
}

static void recent_reopen_action(void *raw)
{
    RbRecentReopen *job = raw;
    RbDocumentBatch *batch = job->batch;
    unsigned i;
    job->stage = "installing_original_volatile_recent_arrays";
    job->domain_touched = 1;
    if (job->prior_domain) VOID1(job->defaults, "removeVolatileDomainForName:", job->domain);
    (void)SEND2(job->defaults, "setVolatileDomain:forName:", job->temporary, job->domain);
    if (!recent_reopen_same_value(job->lists[0], SEND1(job->defaults, "objectForKey:", job->keys[0])) ||
        !recent_reopen_same_value(job->lists[1], SEND1(job->defaults, "objectForKey:", job->keys[1])) ||
        !document_batch_recent(batch) || batch->count != _countof(g_recent_reopen_names)) return;
    for (i = 0; i < batch->count; ++i) {
        RbDocumentBatchRow *row = &batch->rows[i];
        const char *expected = g_recent_reopen_hashes[i];
        if (row->existing || row->collision || row->restore_minimized != (i != 0u) ||
            (expected ? strcmp(row->digest, expected) : *row->digest != 0)) return;
        row->decision = expected ? "open" : "skip";
    }
    job->stage = "calling_original_open_recent_documents";
    VOID1(batch->session.app, "fileOpenRecentDocuments:", NULL);
    if (g_alert_triggered || !document_set_collect_windows(&batch->session, &batch->after) ||
        !document_set_windows_preserved(&batch->before, &batch->after) ||
        batch->after.count != batch->before.count + 3u) return;
    for (i = 0; i < batch->count; ++i) {
        RbDocumentBatchRow *row = &batch->rows[i];
        const RbDocSetWindow *native = document_batch_find(&batch->after, row->path);
        if (g_recent_reopen_hashes[i]) {
            if (!document_batch_matches_type(native, row->type) || native->minimized != row->restore_minimized) return;
            row->resolved = native->doc;
            row->status = "opened";
        } else {
            if (native) return;
            row->status = "missing_skipped";
        }
    }
    job->opened = 1;
}

static void handle_native_recent_documents_reopen_fixture(RbExecCtx *ctx)
{
    const char *directory = rb_json_as_string(rb_json_get(ctx->params, "directory"));
    Class defaults_cls = g_lookup("NSUserDefaults");
    BYTE *foundation = (BYTE *)GetModuleHandleW(L"Foundation.dll");
    const Id *argument_domain = foundation ? (const Id *)(const void *)GetProcAddress(
        (HMODULE)foundation, "NSArgumentDomain") : NULL;
    RbRecentReopen job = {0};
    RbDocumentBatch *batch = NULL;
    WCHAR wide[RB_MAX_PATH_LEN], leaf[RB_MAX_PATH_LEN];
    const WCHAR *delimiter, *token;
    char ansi[RB_MAX_PATH_LEN], error[96], sha[65];
    HANDLE locks[_countof(g_recent_reopen_names)];
    unsigned i;
    int verified = 0;
    memset(locks, 0xff, sizeof(locks));
    if (!ctx->params || ctx->params->count != 1u || !directory ||
        !rb_policy_utf8_to_wide_and_ansi(directory, wide, _countof(wide), ansi, sizeof(ansi), error, sizeof(error)) ||
        !protim_ascii_path(ansi) || !live_plain_path(wide, 1)) goto invalid;
    if (!_wcsnicmp(wide, g_recent_reopen_root, _countof(g_recent_reopen_root) - 1u))
        token = wide + _countof(g_recent_reopen_root) - 1u;
    else if (!_wcsnicmp(wide, g_recent_persisted_root, _countof(g_recent_persisted_root) - 1u))
        token = wide + _countof(g_recent_persisted_root) - 1u;
    else goto invalid;
    delimiter = wcschr(token, L'\\');
    if (!delimiter || delimiter == token || wcscmp(delimiter, L"\\documents")) goto invalid;
    for (; token < delimiter; ++token) if (!wcschr(L"abcdefghijklmnopqrstuvwxyz0123456789_", *token)) goto invalid;

    job.stage = "binding_original_recent_documents_and_defaults";
    batch = (RbDocumentBatch *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*batch));
    if (!batch) goto unverified;
    job.batch = batch;
    __try {
        batch->session.app = get_controller();
        batch->session.timetable = SEND0(batch->session.app, "oTTTimeTableController");
        if (!g_fingerprinted || !legacy_infrastructure_ordinary_editor(batch->session.app) ||
            !legacy_infrastructure_normal_loop() || !defaults_cls || !batch->session.timetable ||
            !protim_method(g_lookup("OTController"), "fileOpenRecentDocuments:", "v12@0:4@8", 0x43222cu) ||
            !foundation || !argument_domain || (const BYTE *)argument_domain != foundation + 0xc3578u || !*argument_domain ||
            !recent_reopen_method(foundation, defaults_cls, "volatileDomainForName:", "@12@0:4@8", 0x17eb4u) ||
            !recent_reopen_method(foundation, defaults_cls, "setVolatileDomain:forName:", "v16@0:4@8@12", 0x17f04u) ||
            !recent_reopen_method(foundation, defaults_cls, "removeVolatileDomainForName:", "v12@0:4@8", 0x17fd8u) ||
            !document_set_collect_windows(&batch->session, &batch->before)) __leave;
        for (i = 0; i < batch->before.count; ++i) {
            const RbDocSetWindow *window = &batch->before.rows[i];
            if (window->type != RB_DOCSET_INFRASTRUCTURE || window->dirty || document_set_wide_path(window->path, leaf) ||
                UINT0(SEND0(window->doc, "graphicArray"), "count")) __leave;
        }

        job.stage = "locking_reviewed_recent_document_copies";
        job.lists[0] = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 4u);
        job.lists[1] = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 3u);
        if (!job.lists[0] || !job.lists[1]) __leave;
        for (i = 0; i < _countof(g_recent_reopen_names); ++i) {
            const char *expected = g_recent_reopen_hashes[i];
            Id path;
            if (_snwprintf_s(leaf, _countof(leaf), _TRUNCATE, L"%ls\\%ls", wide, g_recent_reopen_names[i]) < 0 ||
                !WideCharToMultiByte(CP_ACP, 0, leaf, -1, ansi, _countof(ansi), NULL, NULL) ||
                !live_plain_path(leaf, expected != NULL) ||
                (expected ? (!pref_session_file(leaf, &locks[i], sha) || strcmp(sha, expected)) : !native_otml_absent(leaf))) __leave;
            path = make_nsstring_ansi(ansi);
            if (!path) __leave;
            VOID1(job.lists[0], "addObject:", path);
            if (i) VOID1(job.lists[1], "addObject:", path);
        }
        job.defaults = SEND0(defaults_cls, "standardUserDefaults");
        job.domain = *argument_domain;
        job.keys[0] = make_nsstring_ansi("OT_LastOpenDocumentArray");
        job.keys[1] = make_nsstring_ansi("OT_LastOpenMiniaturizedDocumentArray");
        if (!job.defaults || !job.keys[0] || !job.keys[1]) __leave;
        job.prior_domain = SEND0(SEND1(job.defaults, "volatileDomainForName:", job.domain), "retain");
        job.temporary = job.prior_domain ? SEND0(job.prior_domain, "mutableCopy") :
            SEND0(SEND0(g_lookup("NSMutableDictionary"), "dictionary"), "retain");
        if (!job.temporary) __leave;
        for (i = 0; i < _countof(job.keys); ++i) {
            job.prior_values[i] = SEND0(SEND1(job.defaults, "objectForKey:", job.keys[i]), "retain");
            (void)SEND2(job.temporary, "setObject:forKey:", job.lists[i], job.keys[i]);
        }
        verified = rb_exception_invoke(recent_reopen_action, &job, NULL) == 1 && job.opened;
    } __finally {
        (void)rb_exception_invoke(recent_reopen_restore, &job, NULL);
        for (i = 0; i < _countof(job.prior_values); ++i) VOID0(job.prior_values[i], "release");
        VOID0(job.prior_domain, "release");
        VOID0(job.temporary, "release");
        for (i = 0; i < _countof(locks); ++i) if (locks[i] != INVALID_HANDLE_VALUE) CloseHandle(locks[i]);
    }
    if (verified && job.restored && !g_alert_triggered)
        document_batch_response(ctx, batch, "original_recent_menu_reopen_from_volatile_fixture", 1, 1);
    else
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_RECENT_REOPEN_UNVERIFIED",
                         job.domain_touched && !job.restored ? "restoring_original_volatile_domain" : job.stage);
    HeapFree(GetProcessHeap(), 0, batch);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use the reviewed workspace recent-document fixture directory");
    return;
unverified:
    write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_RECENT_REOPEN_UNVERIFIED", job.stage);
}
