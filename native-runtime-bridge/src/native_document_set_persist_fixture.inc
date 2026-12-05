/* Exercise the licensed original Document Sets callbacks against isolated test storage. */
static const WCHAR g_set_persist_root[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\document-set-56-persistence-";

typedef struct {
    RbDocSetSession session;
    RbDocSetWindows before, after;
    Id group, baseline, original_last, expected_items;
    WCHAR created_path[RB_MAX_PATH_LEN], deleted_path[RB_MAX_PATH_LEN];
    const char *stage;
    int last_installed, last_replaced, created, deleted, unchanged;
} RbSetPersistFixture;

static int set_persist_paths(const char *directory, WCHAR wide[RB_MAX_PATH_LEN],
                             RbSetPersistFixture *job)
{
    const WCHAR *token, *delimiter;
    char ansi[RB_MAX_PATH_LEN], error[96], group[64], name_token[9] = {0};
    int i;
    if (!directory ||
        !rb_policy_utf8_to_wide_and_ansi(directory, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !protim_ascii_path(ansi) || _wcsnicmp(wide, g_set_persist_root, _countof(g_set_persist_root) - 1u) ||
        !live_plain_path(wide, 1)) return 0;
    token = wide + _countof(g_set_persist_root) - 1u;
    delimiter = wcschr(token, L'\\');
    if (!delimiter || delimiter - token != 8 || wcscmp(delimiter, L"\\documents")) return 0;
    for (i = 0; i < 8; ++i) {
        if (!wcschr(L"abcdefghijklmnopqrstuvwxyz0123456789_", token[i])) return 0;
        name_token[i] = (char)token[i];
    }
    if (_snprintf_s(group, sizeof(group), _TRUNCATE, "OTAI56 Test %s", name_token) < 0 ||
        _snwprintf_s(job->created_path, _countof(job->created_path), _TRUNCATE, L"%.*ls\\CreatedSet.plist",
                     (int)(delimiter - wide), wide) < 0 ||
        _snwprintf_s(job->deleted_path, _countof(job->deleted_path), _TRUNCATE, L"%.*ls\\DeletedSet.plist",
                     (int)(delimiter - wide), wide) < 0)
        return 0;
    job->group = make_nsstring_ansi(group);
    return job->group != NULL;
}

static int set_persist_exact_windows(const RbSetPersistFixture *job, const WCHAR *directory)
{
    WCHAR path[RB_MAX_PATH_LEN], expected[RB_MAX_PATH_LEN];
    const size_t wanted = _countof(g_set_open_fixture_names);
    unsigned seen = 0u, i, j;
    for (i = 0; i < job->before.count; ++i) {
        const RbDocSetWindow *window = &job->before.rows[i];
        const char *name = window->path ? CSTR0(window->path) : NULL;
        if (!name || !*name) continue;
        if (!window->window || !document_set_wide_path(window->path, path)) return 0;
        for (j = 0; j < wanted; ++j) {
            if (_snwprintf_s(expected, _countof(expected), _TRUNCATE, L"%ls\\%ls",
                             directory, g_set_open_fixture_names[j]) < 0)
                return 0;
            if (!_wcsicmp(path, expected)) break;
        }
        if (j == wanted || (seen & (1u << j)) || window->minimized != (j != 0u)) return 0;
        seen |= 1u << j;
    }
    return seen == (1u << wanted) - 1u;
}

static int set_persist_bound_files(const WCHAR *directory, HANDLE *locks)
{
    WCHAR path[RB_MAX_PATH_LEN];
    char digest[65];
    unsigned i;
    for (i = 0; i < _countof(g_set_open_fixture_names); ++i) {
        if (_snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\%ls",
                         directory, g_set_open_fixture_names[i]) < 0 ||
            !live_plain_path(path, 1) || !pref_session_file(path, &locks[i], digest) ||
            strcmp(digest, g_set_open_fixture_digests[i]))
            return 0;
    }
    return 1;
}

static int set_persist_session_matches(RbSetPersistFixture *job)
{
    return document_set_collect_windows(&job->session, &job->after) &&
           job->after.count == job->before.count &&
           document_set_windows_preserved(&job->before, &job->after);
}

static void set_persist_restore(void *raw)
{
    RbSetPersistFixture *job = raw;
    RbDocSetSession *session = &job->session;
    Id current;
    unsigned i;
    if (job->last_installed) {
        current = document_set_outlet(session->app, "lastOpenedDocumentSetName");
        memcpy((BYTE *)session->app + session->last_name->offset, &job->original_last, sizeof(job->original_last));
        if (job->last_replaced || current != job->group) VOID0(current, "release");
        VOID0(job->group, "release");
    }
    document_set_remove_menu_items(session, job->group);
    for (i = UINT0(session->rows, "count"); i > 0u; --i) {
        if (document_set_named(AT(session->rows, i - 1u), job->group))
            VOID_INT(session->rows, "removeObjectAtIndex:", (int)i - 1);
    }
    job->unchanged = !document_set_group_count(session->rows, job->group) &&
        document_set_menus_match(session, job->group, 0) &&
        document_set_untouched_rows_match(job->baseline, session->rows, NULL) &&
        document_set_catalog_matches_defaults(session) &&
        document_set_outlet(session->app, "lastOpenedDocumentSetName") == job->original_last &&
        set_persist_session_matches(job);
}

static void set_persist_menu_cycle(void *raw)
{
    RbSetPersistFixture *job = raw;
    RbDocSetSession *session = &job->session;
    RbDocumentSetStore write_scope = {0};
    Id delete_item, empty;
    unsigned original_count = UINT0(job->baseline, "count");
    unsigned added = UINT0(job->expected_items, "count");
    int captured;

    job->stage = "arming_the_isolated_save_set_writer";
    if (!document_set_store_begin_write(&write_scope, session, job->group, job->expected_items, job->created_path))
        return;
    __try {
        VOID0(job->group, "retain");
        memcpy((BYTE *)session->app + session->last_name->offset, &job->group, sizeof(job->group));
        job->last_installed = 1;
        job->stage = "running_the_original_save_set_modal";
        VOID1(session->app, "documentSetSaveAs:", NULL);
    } __finally {
        captured = document_set_store_finish(&write_scope);
        job->last_replaced = write_scope.saw_write;
    }

    job->stage = "checking_the_original_save_set_confirmation";
    if (!captured || g_alert_triggered ||
        UINT0(session->rows, "count") != original_count + added ||
        document_set_group_count(session->rows, job->group) != added ||
        !document_set_untouched_rows_match(job->baseline, session->rows, job->group) ||
        !document_set_menus_match(session, job->group, 1) ||
        !set_persist_session_matches(job))
        return;
    job->created = 1;

    job->stage = "arming_the_isolated_named_delete_writer";
    delete_item = SEND1(session->delete_menu, "itemWithTitle:", job->group);
    empty = SEND0(g_lookup("NSMutableArray"), "array");
    if (!delete_item || !empty ||
        ((Sel (__cdecl *)(Id, Sel))g_objc_send)(delete_item, SEL("action")) != SEL("documentSetDelete:") ||
        !document_set_store_begin_write(&write_scope, session, job->group, empty, job->deleted_path))
        return;
    __try {
        job->stage = "calling_the_original_named_delete_menu";
        VOID1(session->app, "documentSetDelete:", delete_item);
    } __finally {
        captured = document_set_store_finish(&write_scope);
    }
    job->stage = "checking_the_original_named_delete";
    job->deleted = captured && !g_alert_triggered &&
        !document_set_group_count(session->rows, job->group) &&
        document_set_menus_match(session, job->group, 0) &&
        document_set_untouched_rows_match(job->baseline, session->rows, NULL) &&
        set_persist_session_matches(job);
}

static int set_persist_original_session(RbSetPersistFixture *job)
{
    Class controller = g_lookup("OTController");
    return g_fingerprinted && g_bound && !g_expected_defaults_domain[0] &&
        legacy_infrastructure_normal_loop() &&
        document_set_session(&job->session) &&
        legacy_infrastructure_ordinary_editor(job->session.app) &&
        document_set_catalog_matches_defaults(&job->session) &&
        !document_set_group_count(job->session.rows, job->group) &&
        document_set_menus_match(&job->session, job->group, 0) &&
        document_set_collect_windows(&job->session, &job->before) &&
        protim_method(controller, "documentSetSaveAs:", "v12@0:4@8", 0x432918u) &&
        protim_method(controller, "documentSetOKButtonPressed:", "v12@0:4@8", 0x432bacu) &&
        protim_method(controller, "documentSetDelete:", "v12@0:4@8", 0x432a7cu);
}

static int set_persist_match_decoded(const WCHAR *directory, Id rows, RbSetOpenFixture *op)
{
    WCHAR actual[RB_MAX_PATH_LEN], expected[RB_MAX_PATH_LEN];
    unsigned seen = 0u, i, j;
    if (UINT0(rows, "count") != _countof(op->members)) return 0;
    for (i = 0; i < _countof(op->members); ++i) {
        Id item = AT(rows, i);
        if (!observe_exact_class(item, op->session.item_class) || !document_set_named(item, op->group) ||
            !document_set_wide_path(SEND0(item, "documentName"), actual))
            return 0;
        for (j = 0; j < _countof(op->members); ++j) {
            if (_snwprintf_s(expected, _countof(expected), _TRUNCATE, L"%ls\\%ls", directory,
                            g_set_open_fixture_names[j]) < 0)
                return 0;
            if (!_wcsicmp(actual, expected)) break;
        }
        if (j == _countof(op->members) || (seen & (1u << j)) ||
            (CHAR0(item, "open") != 0) != (j == 0u))
            return 0;
        seen |= 1u << j;
        op->members[j].item = item;
        op->members[j].sha256 = g_set_open_fixture_digests[j];
        op->members[j].type = j == 2u ? RB_DOCSET_CORRIDOR : RB_DOCSET_INFRASTRUCTURE;
    }
    return seen == (1u << _countof(op->members)) - 1u;
}

static Id set_persist_expected_cold_items(const RbSetPersistFixture *job, const WCHAR *directory)
{
    Id items = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", _countof(g_set_open_fixture_names));
    WCHAR path[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN];
    unsigned i;
    if (!items) return NULL;
    for (i = 0; i < _countof(g_set_open_fixture_names); ++i) {
        Id item, name;
        if (_snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\%ls", directory,
                         g_set_open_fixture_names[i]) < 0 ||
            !WideCharToMultiByte(CP_ACP, 0, path, -1, ansi, _countof(ansi), NULL, NULL))
            return NULL;
        item = SEND0(SEND0(SEND0(job->session.item_class, "alloc"), "init"), "autorelease");
        name = make_nsstring_ansi(ansi);
        if (!item || !name) return NULL;
        VOID1(item, "setName:", job->group);
        VOID1(item, "setDocumentName:", name);
        VOID_CHAR(item, "setOpen:", i == 0u);
        VOID1(items, "addObject:", item);
    }
    return items;
}

static int set_persist_cold_open(RbExecCtx *ctx, RbSetPersistFixture *job, const WCHAR *directory,
                                 const char *created_sha256, const char *deleted_sha256)
{
    RbSetOpenFixture op = {0};
    RbDocumentSetStore read_scope = {0};
    Id created = SEND0(g_lookup("NSMutableArray"), "array");
    Id deleted = SEND0(g_lookup("NSMutableArray"), "array");
    Id expected = set_persist_expected_cold_items(job, directory);
    Id empty = SEND0(g_lookup("NSMutableArray"), "array");
    unsigned i;
    int returned = 0, restored = 0;
    job->stage = "checking_the_clean_original_cold_session";
    for (i = 0; i < job->before.count; ++i) {
        const RbDocSetWindow *window = &job->before.rows[i];
        const char *path = window->path ? CSTR0(window->path) : NULL;
        if ((path && path[0]) || window->dirty || window->type != RB_DOCSET_INFRASTRUCTURE ||
            UINT0(SEND0(window->doc, "graphicArray"), "count"))
            return 0;
    }
    job->stage = "cold_reading_private_document_sets_with_the_original_reader";
    if (!created || !deleted || !expected || !empty ||
        !document_set_store_read(&read_scope, &job->session, job->group, expected,
                                 job->created_path, created_sha256, created) ||
        !document_set_store_read(&read_scope, &job->session, job->group, empty,
                                 job->deleted_path, deleted_sha256, deleted) ||
        UINT0(deleted, "count"))
        return 0;
    op.session = job->session;
    op.before = job->before;
    op.group = job->group;
    op.baseline = SEND0(SEND0(op.session.rows, "copy"), "autorelease");
    op.original_last = document_set_outlet(op.session.app, "lastOpenedDocumentSetName");
    op.original_directory = SEND0(op.session.app, "lastOpenDirectory");
    job->stage = "binding_cold_decoded_paths_and_opening_the_native_set";
    if (!op.baseline || !set_persist_match_decoded(directory, created, &op) ||
        !protim_method(g_lookup("OTController"), "documentSetOpen:", "v12@0:4@8", 0x4326c0u))
        return 0;
    __try {
        returned = rb_exception_invoke(set_open_fixture_apply, &op, NULL);
    } __finally {
        if (op.rows_added || op.menu_added) restored = rb_exception_invoke(set_open_fixture_restore, &op, NULL);
    }
    if (returned != 1 || restored != 1 || !op.verified || !op.restored) return 0;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "complete", 0); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "original_catalog_restored", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "original_reader_invoked", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "name", 1); document_set_write_string(&ctx->response, job->group);
    rb_jbuf_key(&ctx->response, "created_members", 1); document_set_write_catalog(&ctx->response, created);
    rb_jbuf_key(&ctx->response, "deleted_members", 1); document_set_write_catalog(&ctx->response, deleted);
    rb_jbuf_key(&ctx->response, "opened_members", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < _countof(op.opened); ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        document_set_write_window(&ctx->response, op.opened[i], 0);
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return 1;
}

static void handle_document_set_persist_fixture(RbExecCtx *ctx, int read_only)
{
    const char *directory = rb_json_as_string(rb_json_get(ctx->params, "directory"));
    const char *created_sha256 = rb_json_as_string(rb_json_get(ctx->params, "created_sha256"));
    const char *deleted_sha256 = rb_json_as_string(rb_json_get(ctx->params, "deleted_sha256"));
    RbSetPersistFixture job = {0};
    WCHAR wide[RB_MAX_PATH_LEN];
    HANDLE locks[_countof(g_set_open_fixture_names)];
    unsigned i;
    int returned = 0, restored = 0, read_complete = 0;
    for (i = 0; i < _countof(locks); ++i) locks[i] = INVALID_HANDLE_VALUE;
    if (!g_fingerprinted || !g_bound || !ctx->params || ctx->params->count != (read_only ? 4u : 2u) ||
        (read_only && (!valid_sha256_text(created_sha256) || !valid_sha256_text(deleted_sha256))) ||
        !set_persist_paths(directory, wide, &job)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use the reviewed private Document Set fixture directory");
        return;
    }
    job.stage = "binding_the_licensed_original_document_set_session";
    __try {
        if (!set_persist_original_session(&job) || !set_persist_bound_files(wide, locks)) __leave;
        if (read_only) {
            read_complete = set_persist_cold_open(ctx, &job, wide, created_sha256, deleted_sha256);
            __leave;
        }
        job.stage = "checking_the_exact_staged_documents_and_fresh_private_storage";
        if (!set_persist_exact_windows(&job, wide) ||
            UINT0(job.session.rows, "count") > RB_DOCSET_MAX_ROWS - _countof(locks) ||
            GetFileAttributesW(job.created_path) != INVALID_FILE_ATTRIBUTES ||
            GetFileAttributesW(job.deleted_path) != INVALID_FILE_ATTRIBUTES)
            __leave;
        job.baseline = SEND0(SEND0(job.session.rows, "copy"), "autorelease");
        job.original_last = document_set_outlet(job.session.app, "lastOpenedDocumentSetName");
        job.expected_items = document_set_capture_items(&job.session, &job.before, job.group);
        if (!job.baseline || !job.expected_items || UINT0(job.expected_items, "count") != _countof(locks))
            __leave;
        returned = rb_exception_invoke(set_persist_menu_cycle, &job, NULL);
    } __finally {
        if (job.last_installed) restored = rb_exception_invoke(set_persist_restore, &job, NULL);
        for (i = 0; i < _countof(locks); ++i) {
            if (locks[i] != INVALID_HANDLE_VALUE) CloseHandle(locks[i]);
        }
    }
    if (read_complete) return;
    if (returned != 1 || restored != 1 || !job.created || !job.deleted || !job.unchanged) {
        write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_PERSIST_FIXTURE_UNVERIFIED",
                         (job.last_installed && !job.unchanged) ? "restoring_the_original_document_set_session" : job.stage);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "complete", 0); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "original_save_confirmed", 1); rb_jbuf_bool(&ctx->response, job.created);
    rb_jbuf_key(&ctx->response, "original_named_delete_verified", 1); rb_jbuf_bool(&ctx->response, job.deleted);
    rb_jbuf_key(&ctx->response, "original_catalog_restored", 1); rb_jbuf_bool(&ctx->response, job.unchanged);
    rb_jbuf_key(&ctx->response, "name", 1); document_set_write_string(&ctx->response, job.group);
    rb_jbuf_key(&ctx->response, "created_members", 1); document_set_write_catalog(&ctx->response, job.expected_items);
    end_ok_json(&ctx->response);
}
