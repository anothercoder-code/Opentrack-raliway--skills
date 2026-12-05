/* Exercise the original Open Document Set menu action in an authorized editing process. */
static const WCHAR g_set_open_fixture_root[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\document-set-56-open-";
static const WCHAR *const g_set_open_fixture_names[] = {
    L"Set56OpenA.opentrack", L"Set56OpenB.opentrack", L"diagram\\Set56OpenC.otsimcor",
};
static const char *const g_set_open_fixture_digests[] = {
    "410f04baef6f217c26f482f2ab3ddd445ecfea5648787832fae57e3b8e440874",
    "410f04baef6f217c26f482f2ab3ddd445ecfea5648787832fae57e3b8e440874",
    "466ed3c59c07b195417dd3ca1b84bfbc95956922e038b5318d2f14f9cea5a8f5",
};

typedef struct {
    RbDocSetSession session;
    RbDocSetWindows before, after;
    RbDocSetMember members[_countof(g_set_open_fixture_names)];
    const RbDocSetWindow *opened[_countof(g_set_open_fixture_names)];
    Id group, baseline, original_last, original_directory;
    const char *stage;
    int rows_added, menu_added, invoked, verified, restored;
} RbSetOpenFixture;

static void set_open_fixture_restore(void *raw)
{
    RbSetOpenFixture *job = raw;
    RbDocSetSession *session = &job->session;
    Id menu_item, last = document_set_outlet(session->app, "lastOpenedDocumentSetName");
    unsigned i, count;
    if (job->menu_added) {
        menu_item = SEND1(session->open_menu, "itemWithTitle:", job->group);
        if (menu_item) VOID1(session->open_menu, "removeItem:", menu_item);
    }
    if (job->rows_added) {
        count = UINT0(session->rows, "count");
        for (i = count; i > 0u; --i) {
            if (document_set_named(AT(session->rows, i - 1u), job->group))
                VOID_INT(session->rows, "removeObjectAtIndex:", (int)i - 1);
        }
    }
    if (job->invoked) {
        if (last != job->original_last) {
            memcpy((BYTE *)session->app + session->last_name->offset, &job->original_last, sizeof(job->original_last));
            VOID0(last, "release");
        }
        VOID1(session->app, "setLastOpenDirectory:", job->original_directory);
    }
    job->restored = document_set_menus_match(session, job->group, 0) &&
        document_set_catalog_matches_defaults(session) &&
        document_set_untouched_rows_match(job->baseline, session->rows, NULL) &&
        document_set_outlet(session->app, "lastOpenedDocumentSetName") == job->original_last &&
        recent_reopen_same_value(SEND0(session->app, "lastOpenDirectory"), job->original_directory);
}

static void set_open_fixture_apply(void *raw)
{
    RbSetOpenFixture *job = raw;
    RbDocSetSession *session = &job->session;
    Id item;
    unsigned i;
    job->stage = "installing_temporary_group_rows_and_menu_item";
    job->rows_added = 1;
    for (i = 0; i < _countof(job->members); ++i) VOID1(session->rows, "addObject:", job->members[i].item);
    if (document_set_group_count(session->rows, job->group) != _countof(job->members)) return;
    job->menu_added = 1;
    document_set_add_menu_item(session->open_menu, job->group, "documentSetOpen:", session->blank);
    item = SEND1(session->open_menu, "itemWithTitle:", job->group);
    if (!item || ((Sel (__cdecl *)(Id, Sel))g_objc_send)(item, SEL("action")) != SEL("documentSetOpen:")) return;

    job->stage = "calling_original_document_set_open_menu_action";
    job->invoked = 1;
    VOID1(session->app, "documentSetOpen:", item);
    if (g_alert_triggered || !CHAR1(document_set_outlet(session->app, "lastOpenedDocumentSetName"),
                                    "isEqualToString:", job->group)) return;
    job->stage = "reading_back_original_document_set_members";
    job->verified = document_set_collect_windows(session, &job->after) &&
        job->after.count == job->before.count + _countof(job->members) &&
        document_set_windows_preserved(&job->before, &job->after) &&
        document_set_match_open_results(&job->after, job->members, _countof(job->members), job->opened);
}

static void handle_document_set_open_fixture(RbExecCtx *ctx)
{
    const char *directory = rb_json_as_string(rb_json_get(ctx->params, "directory"));
    RbSetOpenFixture job = {0};
    WCHAR wide[RB_MAX_PATH_LEN], leaf[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], sha[65], error[96];
    const WCHAR *token, *delimiter;
    HANDLE locks[_countof(g_set_open_fixture_names)];
    unsigned i, slot;
    int returned = 0, restored = 0;
    memset(locks, 0xff, sizeof(locks));
    if (!ctx->params || ctx->params->count != 2u || !directory ||
        !rb_policy_utf8_to_wide_and_ansi(directory, wide, _countof(wide), ansi, sizeof(ansi), error, sizeof(error)) ||
        !protim_ascii_path(ansi) || _wcsnicmp(wide, g_set_open_fixture_root, _countof(g_set_open_fixture_root) - 1u) ||
        !live_plain_path(wide, 1)) goto invalid;
    token = wide + _countof(g_set_open_fixture_root) - 1u;
    delimiter = wcschr(token, L'\\');
    if (!delimiter || delimiter - token != 8 || wcscmp(delimiter, L"\\documents")) goto invalid;
    for (; token < delimiter; ++token) if (!wcschr(L"abcdefghijklmnopqrstuvwxyz0123456789_", *token)) goto invalid;

    job.stage = "binding_original_document_sets";
    __try {
        if (!g_fingerprinted || !g_bound || g_expected_defaults_domain[0] ||
            !legacy_infrastructure_normal_loop() || !document_set_session(&job.session) ||
            !legacy_infrastructure_ordinary_editor(job.session.app) ||
            !protim_method(g_lookup("OTController"), "documentSetOpen:", "v12@0:4@8", 0x4326c0u) ||
            !protim_method(g_lookup("OTController"), "lastOpenDirectory", "@8@0:4", 0x435938u) ||
            !document_set_catalog_matches_defaults(&job.session) ||
            !document_set_collect_windows(&job.session, &job.before)) __leave;
        for (slot = 0; slot < job.before.count; ++slot) {
            const RbDocSetWindow *existing = &job.before.rows[slot];
            if (existing->type != RB_DOCSET_INFRASTRUCTURE || existing->dirty ||
                document_set_wide_path(existing->path, leaf) || UINT0(SEND0(existing->doc, "graphicArray"), "count")) __leave;
        }
        job.group = make_nsstring_ansi("OTAI56 Temporary Open Set");
        if (!job.group || document_set_group_count(job.session.rows, job.group) ||
            !document_set_menus_match(&job.session, job.group, 0)) __leave;
        job.baseline = SEND0(SEND0(job.session.rows, "copy"), "autorelease");
        if (!job.baseline || UINT0(job.baseline, "count") > RB_DOCSET_MAX_ROWS - _countof(job.members)) __leave;
        job.original_last = document_set_outlet(job.session.app, "lastOpenedDocumentSetName");
        job.original_directory = SEND0(job.session.app, "lastOpenDirectory");

        job.stage = "locking_exact_document_set_fixtures";
        for (i = 0; i < _countof(job.members); ++i) {
            RbDocSetMember *member = &job.members[i];
            Id path;
            if (_snwprintf_s(leaf, _countof(leaf), _TRUNCATE, L"%ls\\%ls", wide, g_set_open_fixture_names[i]) < 0 ||
                !WideCharToMultiByte(CP_ACP, 0, leaf, -1, ansi, _countof(ansi), NULL, NULL) ||
                !live_plain_path(leaf, 1) || !pref_session_file(leaf, &locks[i], sha) ||
                strcmp(sha, g_set_open_fixture_digests[i]) || !(path = make_nsstring_ansi(ansi))) __leave;
            member->item = SEND0(SEND0(SEND0(job.session.item_class, "alloc"), "init"), "autorelease");
            member->type = i == 2u ? RB_DOCSET_CORRIDOR : RB_DOCSET_INFRASTRUCTURE;
            member->sha256 = g_set_open_fixture_digests[i];
            if (!member->item) __leave;
            VOID1(member->item, "setName:", job.group);
            VOID1(member->item, "setDocumentName:", path);
            VOID_CHAR(member->item, "setOpen:", i == 0u);
        }
        returned = rb_exception_invoke(set_open_fixture_apply, &job, NULL);
    } __finally {
        if (job.rows_added || job.menu_added) restored = rb_exception_invoke(set_open_fixture_restore, &job, NULL);
        for (i = 0; i < _countof(locks); ++i) if (locks[i] != INVALID_HANDLE_VALUE) CloseHandle(locks[i]);
    }
    if (returned != 1 || restored != 1 || !job.verified || !job.restored) {
        write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_FIXTURE_UNVERIFIED",
                         (job.rows_added && !job.restored) ? "restoring_original_document_set_session" : job.stage);
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "complete", 0); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "original_action", 1); rb_jbuf_str(&ctx->response, "documentSetOpen:");
    rb_jbuf_key(&ctx->response, "original_catalog_restored", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "opened_members", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < _countof(job.opened); ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        document_set_write_window(&ctx->response, job.opened[i], 0);
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use the reviewed temporary Document Set fixture directory");
}
