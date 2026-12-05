/* Original Timetable > Sync on a reviewed, isolated catalog pair. */
#define RB_TIMETABLE_SYNC_LIMIT 4096u

typedef struct {
    Id key, row;
    int remove;
} RbTimetableSyncRow;

typedef struct {
    Id app, preferences, keys, reviewed_keys;
    RbExportDbRun archives;
    RbTimetableSyncRow rows[RB_TIMETABLE_SYNC_LIMIT];
    unsigned row_count, remove_count, prompt_count, startup_worksheets;
    int saw_orphan, confirm, prompt_matched;
} RbTimetableSync;

static RbTimetableSync *g_timetable_sync_prompt;
static int g_timetable_sync_tainted;

static int native_timetable_sync_alert(const void *caller, Id title, Id message,
                                       Id default_button, Id alternate_button, Id other_button, int *answer)
{
    RbTimetableSync *job = g_timetable_sync_prompt;
    const BYTE *base;
    char label[32], text[96], no[16], yes[16];
    if (!job) return 0;
    base = (const BYTE *)GetModuleHandleW(NULL);
    if (!base || caller != base + 0x24cd8u) return 0;
    /* No is the default in this stock dialog. A mismatched prompt must also
     * return No here: the generic alert guard's 0 would activate Yes. */
    *answer = 1;
    if (++job->prompt_count != 1u || other_button) return 1;
    read_nsstring_utf8(title, label, sizeof(label));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, no, sizeof(no));
    read_nsstring_utf8(alternate_button, yes, sizeof(yes));
    if (strcmp(label, "OpenTrack") || strcmp(text, "Delete all Timetable Entries without a Course Entry?") ||
        strcmp(no, "No") || strcmp(yes, "Yes")) return 1;
    job->prompt_matched = 1;
    *answer = job->confirm ? 0 : 1;
    return 1;
}

static Id timetable_sync_keys(Id timetable)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTimetableController"), "timetableKeys");
    Id keys = NULL;
    if (ivar && timetable) memcpy(&keys, (const BYTE *)timetable + ivar->offset, sizeof(keys));
    return keys;
}

static int timetable_sync_catalog(RbTimetableSync *job, const RbJsonValue *entry, unsigned index,
                                 const WCHAR *suffix)
{
    RbExportDbEntry *source = &job->archives.db[index];
    const RbExportDbSpec *spec = &g_export_db_spec[index];
    const char *path = rb_json_as_string(rb_json_get(entry, "source_path"));
    const char *family = rb_json_as_string(rb_json_get(entry, "family"));
    const char *sha = rb_json_as_string(rb_json_get(entry, "source_sha256"));
    const char *live = rb_json_as_string(rb_json_get(entry, "live_archive_sha256"));
    WCHAR current[RB_MAX_PATH_LEN];
    source->spec = spec;
    if (!entry || entry->type != RB_JSON_OBJECT || entry->count != 4u || !family ||
        strcmp(family, spec->family) || !path || !valid_sha256_text(sha) || !valid_sha256_text(live) ||
        !pref_session_path(path, source->source, NULL) || !worksheet_file_suffix(source->source, suffix)) return 0;
    source->native_path = SEND0(job->preferences, spec->preference);
    if (!document_set_wide_path(source->native_path, current) || _wcsicmp(source->source, current) ||
        !pref_session_file(source->source, &source->source_lock, source->source_sha) ||
        strcmp(sha, source->source_sha)) return 0;
    source->controller = export_db_controller(job->app, spec);
    source->root = export_db_root(source->controller, spec);
    if (!source->root || CHAR0(source->controller, "isDirty") ||
        !export_db_live_digest(&job->archives, source->root, source->live_sha) || strcmp(live, source->live_sha)) return 0;
    return 1;
}

static int timetable_sync_catalog_current(const RbTimetableSync *job, const RbExportDbEntry *source)
{
    WCHAR current[RB_MAX_PATH_LEN];
    char digest[65];
    return export_db_controller(job->app, source->spec) == source->controller &&
           export_db_root(source->controller, source->spec) == source->root &&
           document_set_wide_path(SEND0(job->preferences, source->spec->preference), current) &&
           !_wcsicmp(source->source, current) && live_regular_digest(current, digest) &&
           !strcmp(digest, source->source_sha);
}

static const char *timetable_sync_binding_error(const RbTimetableSync *job)
{
    Id docs = SEND0(g_lookup("OTDocument"), "documentList");
    Id simulation = active_simulation();
    if (g_alert_triggered || get_controller() != job->app ||
        SEND0(job->app, "preferencesController") != job->preferences)
        return "The original editor or Preferences changed, or an unexpected alert appeared";
    if (simulation && (!observe_exact_class(simulation, g_lookup("OTSim")) || observe_state(simulation) != 0))
        return "The original simulation is not idle (state 0)";
    if (rb_policy_active_doc_count(&g_policy))
        return "The original editor already owns a worksheet handle";
    if (UINT0(docs, "count") != job->startup_worksheets)
        return "The original editor worksheet count changed during Sync";
    if (!timetable_sync_catalog_current(job, &job->archives.db[2]))
        return "The original Courses catalog binding changed";
    if (!timetable_sync_catalog_current(job, &job->archives.db[3]))
        return "The original Timetable catalog binding changed";
    if (timetable_sync_keys(job->archives.db[3].controller) != job->keys)
        return "The original Timetable key list object changed";
    return NULL;
}

static int timetable_sync_review(RbTimetableSync *job, const RbJsonValue *expected)
{
    Id dict = SEND_UINT(g_lookup("NSMutableDictionary"), "dictionaryWithCapacity:", (unsigned)expected->count);
    size_t i;
    if (!dict) return 0;
    for (i = 0; i < expected->count; ++i) {
        const char *key = rb_json_as_string(expected->items[i]);
        Id name;
        if (!key || !*key || strlen(key) > RB_OBSERVE_MAX_COURSE_ID + 11u) return 0;
        name = make_nsstring_ansi(key);
        if (!name || SEND1(dict, "objectForKey:", name)) return 0;
        ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(dict, SEL("setObject:forKey:"), name, name);
    }
    job->reviewed_keys = dict;
    return 1;
}

static int timetable_sync_inventory(RbTimetableSync *job)
{
    Id courses = job->archives.db[2].controller, dictionary = job->archives.db[3].root;
    Class item_class = g_lookup("OTTimetable"), string_class = g_lookup("NSString");
    Id seen = SEND_UINT(g_lookup("NSMutableDictionary"), "dictionaryWithCapacity:", job->row_count);
    unsigned i;
    if (!seen || !item_class || !string_class) return 0;
    for (i = 0; i < job->row_count; ++i) {
        RbTimetableSyncRow *row = &job->rows[i];
        Id course, first;
        char id[RB_OBSERVE_MAX_COURSE_ID + 2u], actual[sizeof(id) + 12u], key[sizeof(actual)];
        int index, max;
        row->key = AT(job->keys, i);
        if (!CHAR1(row->key, "isKindOfClass:", string_class) || SEND1(seen, "objectForKey:", row->key)) return 0;
        ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(seen, SEL("setObject:forKey:"), row->key, row->key);
        row->row = SEND1(dictionary, "objectForKey:", row->key);
        if (!observe_exact_class(row->row, item_class)) return 0;
        course = SEND0(row->row, "courseID");
        if (!CHAR1(course, "isKindOfClass:", string_class)) return 0;
        read_nsstring_utf8(course, id, sizeof(id));
        read_nsstring_utf8(row->key, actual, sizeof(actual));
        index = INT0(row->row, "index");
        if (!valid_observe_course_id(id) || strchr(id, '#') || index < 0 ||
            _snprintf_s(key, sizeof(key), _TRUNCATE, "%s#%d", id, index) < 0 || strcmp(actual, key)) return 0;
        if (CHAR1(courses, "testCourseID:", course)) continue;
        job->saw_orphan = 1;
        _snprintf_s(key, sizeof(key), _TRUNCATE, "%s#0", id);
        first = SEND1(dictionary, "objectForKey:", make_nsstring_ansi(key));
        if (!first) continue;
        if (!observe_exact_class(first, item_class)) return 0;
        max = INT0(first, "maxIndex");
        if (max >= (int)RB_TIMETABLE_SYNC_LIMIT) return 0;
        if (index <= max) {
            row->remove = 1;
            ++job->remove_count;
        }
    }
    return 1;
}

static int timetable_sync_matches_review(const RbTimetableSync *job)
{
    unsigned i;
    if (job->remove_count != UINT0(job->reviewed_keys, "count")) return 0;
    for (i = 0; i < job->row_count; ++i)
        if (job->rows[i].remove && !SEND1(job->reviewed_keys, "objectForKey:", job->rows[i].key)) return 0;
    return 1;
}

static int timetable_sync_survivors(const RbTimetableSync *job, int after, char digest[65])
{
    Id dictionary = job->archives.db[3].root;
    int apply = after && job->confirm;
    unsigned i, position = 0, count = job->row_count - (apply ? job->remove_count : 0u);
    Id survivors = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    if (!survivors || UINT0(dictionary, "count") != count || UINT0(job->keys, "count") != count) return 0;
    for (i = 0; i < job->row_count; ++i) {
        const RbTimetableSyncRow *row = &job->rows[i];
        Id current = SEND1(dictionary, "objectForKey:", row->key);
        if (apply && row->remove) {
            if (current) return 0;
            continue;
        }
        if (current != row->row || !CHAR1(AT(job->keys, position++), "isEqualToString:", row->key)) return 0;
        if (!job->confirm || !row->remove) VOID1(survivors, "addObject:", current);
    }
    return export_db_live_digest(&job->archives, survivors, digest);
}

static void timetable_sync_press(void *raw)
{
    RbTimetableSync *job = (RbTimetableSync *)raw;
    VOID1(job->archives.db[3].controller, "syncPressed:", NULL);
}

static void handle_native_timetable_sync(RbExecCtx *ctx)
{
    const RbJsonValue *catalogs = rb_json_get(ctx->params, "catalogs");
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_removed_keys");
    const char *failure = "TIMETABLE_SYNC_UNAVAILABLE";
    const char *detail = "Use one licensed idle editor and the exact two clean original catalogs";
    RbTimetableSync *job;
    RbExportDbEntry *courses, *timetable;
    Id held_keys = NULL;
    int confirm, invoked, dirty;
    char before[65], after[65], courses_digest[65], timetable_digest[65], key_detail[160];
    if (!ctx->params || ctx->params->count != 3u || !catalogs || catalogs->type != RB_JSON_ARRAY ||
        catalogs->count != 2u || !expected || expected->type != RB_JSON_ARRAY ||
        expected->count > RB_TIMETABLE_SYNC_LIMIT || !rb_json_as_bool(rb_json_get(ctx->params, "confirm"), &confirm)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Review the original Courses and Timetable archives, removal keys and confirmation");
        return;
    }
    if (g_timetable_sync_prompt || g_timetable_sync_tainted) {
        write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_SYNC_UNVERIFIED",
                         "Discard the owned editor after the unverified original Sync");
        return;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, failure, "Could not allocate the original Sync review");
        return;
    }
    courses = &job->archives.db[2];
    timetable = &job->archives.db[3];
    courses->source_lock = timetable->source_lock = INVALID_HANDLE_VALUE;
    job->confirm = confirm;
    __try {
        job->app = get_controller();
        job->preferences = SEND0(job->app, "preferencesController");
        job->archives.archiver = g_lookup("NSArchiver");
        if (!job->app || !CHAR0(job->app, "isLicensed") || !CHAR0(job->app, "versionAllowsSaving") ||
            !observe_exact_class(job->preferences, g_lookup("OTPreferencesController"))) __leave;
        detail = "The original Courses catalog does not match the reviewed clean source and live archive";
        if (!timetable_sync_catalog(job, catalogs->items[0], 2u, L".courses") ||
            !observe_exact_class(courses->root, g_lookup("OTCourseList")) ||
            UINT0(courses->root, "count") > RB_TIMETABLE_SYNC_LIMIT) __leave;
        detail = "The original Timetable catalog does not match the reviewed clean source and live archive";
        if (!timetable_sync_catalog(job, catalogs->items[1], 3u, L".timetable") ||
            !CHAR1(timetable->root, "isKindOfClass:", g_lookup("NSMutableDictionary"))) __leave;
        job->keys = timetable_sync_keys(timetable->controller);
        job->row_count = UINT0(timetable->root, "count");
        detail = "The original Timetable key list is missing or is not mutable";
        if (!CHAR1(job->keys, "isKindOfClass:", g_lookup("NSMutableArray"))) __leave;
        if (job->row_count > RB_TIMETABLE_SYNC_LIMIT || UINT0(job->keys, "count") != job->row_count) {
            _snprintf_s(key_detail, sizeof(key_detail), _TRUNCATE,
                        "The original Timetable dictionary has %u rows and the ordered key list has %u (limit %u)",
                        job->row_count, UINT0(job->keys, "count"), RB_TIMETABLE_SYNC_LIMIT);
            detail = key_detail;
            __leave;
        }
        failure = "INVALID_PARAMS";
        detail = "Review unique original Timetable row keys";
        if (!timetable_sync_review(job, expected)) __leave;
        failure = "TIMETABLE_SYNC_UNAVAILABLE";
        detail = "The original Timetable row keys, owning Courses or orphan index bounds could not be verified";
        held_keys = SEND0(job->keys, "copy");
        if (!held_keys || !timetable_sync_inventory(job)) __leave;
        failure = "TIMETABLE_SYNC_REVIEW_CHANGED";
        detail = "The original orphan row keys differ from the reviewed Sync selection";
        if (!timetable_sync_matches_review(job)) __leave;
        failure = "TIMETABLE_SYNC_UNAVAILABLE";
        /* Stock startup creates an untitled worksheet. Preserve it: closing
         * the last worksheet can invalidate the app's Preferences context. */
        job->startup_worksheets = UINT0(SEND0(g_lookup("OTDocument"), "documentList"), "count");
        if ((detail = timetable_sync_binding_error(job)) != NULL) __leave;
        detail = "The reviewed original catalog payloads could not be verified immediately before Sync";
        if (!timetable_sync_survivors(job, 0, before) ||
            !export_db_live_digest(&job->archives, courses->root, courses_digest) ||
            strcmp(courses_digest, courses->live_sha) || CHAR0(courses->controller, "isDirty") ||
            !export_db_live_digest(&job->archives, timetable->root, timetable_digest) ||
            strcmp(timetable_digest, timetable->live_sha) || CHAR0(timetable->controller, "isDirty")) __leave;
        g_timetable_sync_tainted = 1;
        g_timetable_sync_prompt = job;
        invoked = rb_exception_invoke(timetable_sync_press, job, NULL);
        g_timetable_sync_prompt = NULL;
        failure = "TIMETABLE_SYNC_UNVERIFIED";
        detail = "The original Sync confirmation did not match the reviewed prompt. Discard the owned editor";
        if (invoked != 1 || job->prompt_count != 1u || !job->prompt_matched) __leave;
        if ((detail = timetable_sync_binding_error(job)) != NULL) __leave;
        detail = "The original Sync survivors or catalogs changed outside the reviewed action. Discard the owned editor";
        dirty = CHAR0(timetable->controller, "isDirty") != 0;
        if (CHAR0(courses->controller, "isDirty") ||
            dirty != (job->confirm && job->saw_orphan) ||
            !timetable_sync_survivors(job, 1, after) || strcmp(after, before) ||
            !export_db_live_digest(&job->archives, courses->root, courses_digest) ||
            strcmp(courses_digest, courses->live_sha) ||
            !export_db_live_digest(&job->archives, timetable->root, timetable_digest) ||
            (strcmp(timetable_digest, timetable->live_sha) != 0) != (job->confirm && job->remove_count)) __leave;
        g_timetable_sync_tainted = 0;
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "original_action", 0); rb_jbuf_str(&ctx->response, "syncPressed:");
        rb_jbuf_key(&ctx->response, "original_confirmation_verified", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "confirmation_rendered", 1); rb_jbuf_bool(&ctx->response, 0);
        rb_jbuf_key(&ctx->response, "confirmed", 1); rb_jbuf_bool(&ctx->response, job->confirm);
        rb_jbuf_key(&ctx->response, "rows_before", 1); rb_jbuf_uint(&ctx->response, job->row_count);
        rb_jbuf_key(&ctx->response, "rows_after", 1); rb_jbuf_uint(&ctx->response, UINT0(timetable->root, "count"));
        rb_jbuf_key(&ctx->response, "reviewed_removals", 1); rb_jbuf_uint(&ctx->response, job->remove_count);
        rb_jbuf_key(&ctx->response, "startup_worksheet_count", 1); rb_jbuf_uint(&ctx->response, job->startup_worksheets);
        rb_jbuf_key(&ctx->response, "timetable_dirty", 1); rb_jbuf_bool(&ctx->response, dirty);
        rb_jbuf_key(&ctx->response, "timetable_before_sha256", 1); rb_jbuf_str(&ctx->response, timetable->live_sha);
        rb_jbuf_key(&ctx->response, "timetable_after_sha256", 1); rb_jbuf_str(&ctx->response, timetable_digest);
        end_ok_json(&ctx->response);
        failure = NULL;
    } __finally {
        if (g_timetable_sync_prompt == job) g_timetable_sync_prompt = NULL;
        if (held_keys) VOID0(held_keys, "release");
        if (timetable->source_lock != INVALID_HANDLE_VALUE) CloseHandle(timetable->source_lock);
        if (courses->source_lock != INVALID_HANDLE_VALUE) CloseHandle(courses->source_lock);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (failure) write_error_json(&ctx->response, ctx->id_val, failure, detail);
}
