/* Stock File > Export all Databases, with fixed sources and a fresh output directory. */
#include <wincrypt.h>

#define RB_EXPORT_DB_COUNT 6u
#define RB_EXPORT_DB_TEXT (4u * RB_MAX_PATH_LEN)

typedef struct {
    const char *family, *preference, *controller, *controller_class, *root_ivar, *export_method;
} RbExportDbSpec;

static const RbExportDbSpec g_export_db_spec[RB_EXPORT_DB_COUNT] = {
    {"depot",     "depotFileName",     NULL,                  NULL,                    NULL,            NULL},
    {"trains",    "trainFileName",     "trainController",     "OTTrainController",     "trainList",     "exportTrainsToFile:"},
    {"courses",   "courseFileName",    "courseController",    "OTCourseController",    "courseList",    "exportCoursesToFile:"},
    {"timetable", "timetableFileName", "timetableController", "OTTimetableController", "timetableDict", "exportTimetableToFile:"},
    {"stations",  "stationFileName",   "stationController",   "OTStationController",   "stationDict",   "exportStationsToFile:"},
    {"dest",      "destInfoFileName",  NULL,                  NULL,                    NULL,            NULL}
};

typedef struct {
    const RbExportDbSpec *spec;
    Id native_path, controller, root, target_name;
    unsigned records;
    HANDLE source_lock;
    char source_path[RB_EXPORT_DB_TEXT], output_path[RB_EXPORT_DB_TEXT];
    char source_sha[65], live_sha[65], output_sha[65];
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN];
    const char *status;
} RbExportDbEntry;

typedef struct {
    RbExecCtx *ctx;
    const RbJsonValue *manifest;
    const char *requested_directory;
    Id app, preferences;
    Class archiver;
    HANDLE output_lock;
    WCHAR output_dir[RB_MAX_PATH_LEN];
    char alert[192];
    int export, directory_created;
    RbExportDbEntry db[RB_EXPORT_DB_COUNT];
} RbExportDbRun;

static int export_db_sha_bytes(const BYTE *bytes, DWORD length, char hex[65])
{
    HCRYPTPROV provider = 0;
    HCRYPTHASH hash = 0;
    BYTE digest[32];
    DWORD digest_length = (DWORD)sizeof(digest);
    unsigned i;
    int match = 0;
    if (!bytes || !length) return 0;
    if (CryptAcquireContextW(&provider, NULL, NULL, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) &&
        CryptCreateHash(provider, CALG_SHA_256, 0, 0, &hash) &&
        CryptHashData(hash, bytes, length, 0) &&
        CryptGetHashParam(hash, HP_HASHVAL, digest, &digest_length, 0) && digest_length == sizeof(digest)) {
        static const char digits[] = "0123456789abcdef";
        for (i = 0; i < digest_length; ++i) {
            hex[i * 2u] = digits[digest[i] >> 4];
            hex[i * 2u + 1u] = digits[digest[i] & 15u];
        }
        hex[64] = '\0';
        match = 1;
    }
    if (hash) CryptDestroyHash(hash);
    if (provider) CryptReleaseContext(provider, 0);
    return match;
}

typedef struct {
    Class archiver;
    Id root;
    char *digest;
    int succeeded;
} RbExportDbEncoding;

static void export_db_digest_archive(void *raw)
{
    RbExportDbEncoding *encoding = (RbExportDbEncoding *)raw;
    Id data = SEND1(encoding->archiver, "archivedDataWithRootObject:", encoding->root);
    DWORD length = (DWORD)UINT0(data, "length");
    const BYTE *bytes;
    if (!length || length > RB_LIVE_ARCHIVE_MAX) return;
    bytes = ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(data, SEL("bytes"));
    encoding->succeeded = export_db_sha_bytes(bytes, length, encoding->digest);
}

static int export_db_live_digest(const RbExportDbRun *run, Id root, char digest[65])
{
    RbExportDbEncoding encoding;
    Id pool;
    int invocation = -1;
    if (!root || !run->archiver ||
        !CHAR1(run->archiver, "respondsToSelector:", SEL("archivedDataWithRootObject:"))) return 0;
    pool = SEND0(SEND0(g_lookup("NSAutoreleasePool"), "alloc"), "init");
    if (!pool) return 0;
    encoding.archiver = run->archiver;
    encoding.root = root;
    encoding.digest = digest;
    encoding.succeeded = 0;
    __try {
        invocation = rb_exception_invoke(export_db_digest_archive, &encoding, NULL);
    } __finally {
        VOID0(pool, "release");
    }
    return invocation == 1 && encoding.succeeded;
}

static Id export_db_controller(Id app, const RbExportDbSpec *spec)
{
    Id controller = SEND0(app, spec->controller);
    return observe_exact_class(controller, g_lookup(spec->controller_class)) ? controller : NULL;
}

static Id export_db_root(Id controller, const RbExportDbSpec *spec)
{
    Ivar *ivar = controller ? g_get_ivar(g_lookup(spec->controller_class), spec->root_ivar) : NULL;
    Id root = NULL;
    if (ivar) memcpy(&root, (const BYTE *)controller + ivar->offset, sizeof(root));
    return root;
}

static int export_db_lock_source(RbExportDbEntry *entry)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!live_plain_path(entry->source, 1)) return 0;
    entry->source_lock = CreateFileW(entry->source, GENERIC_READ, FILE_SHARE_READ, NULL,
                                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return entry->source_lock != INVALID_HANDLE_VALUE &&
           GetFileInformationByHandle(entry->source_lock, &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           !info.nFileSizeHigh && info.nFileSizeLow && info.nFileSizeLow <= RB_LIVE_ARCHIVE_MAX &&
           live_regular_digest(entry->source, entry->source_sha);
}

static int export_db_snapshot(RbExportDbRun *run)
{
    unsigned i;
    int all_bound = 1;
    run->app = get_controller();
    run->preferences = SEND0(run->app, "preferencesController");
    run->archiver = g_lookup("NSArchiver");
    if (!run->app || !observe_exact_class(run->preferences, g_lookup("OTPreferencesController"))) return 0;
    for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
        RbExportDbEntry *entry = &run->db[i];
        char ansi[RB_MAX_PATH_LEN], error[96];
        entry->spec = &g_export_db_spec[i];
        entry->native_path = SEND0(run->preferences, entry->spec->preference);
        read_nsstring_utf8(entry->native_path, entry->source_path, sizeof(entry->source_path));
        if (!rb_policy_utf8_to_wide_and_ansi(entry->source_path, entry->source, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
            !export_db_lock_source(entry)) {
            entry->status = "source_unbound";
            all_bound = 0;
            continue;
        }
        if (entry->spec->export_method) {
            entry->controller = export_db_controller(run->app, entry->spec);
            entry->root = export_db_root(entry->controller, entry->spec);
            if (!entry->root || !export_db_live_digest(run, entry->root, entry->live_sha)) {
                entry->status = "live_archive_unbound";
                all_bound = 0;
                continue;
            }
            entry->records = UINT0(entry->root, "count");
        }
        entry->status = "bound";
    }
    return all_bound;
}

static int export_db_bind_targets(RbExportDbRun *run)
{
    unsigned i, j;
    char ansi[RB_MAX_PATH_LEN], error[96];
    if (!rb_policy_validate_fresh_save_path(&g_policy, run->requested_directory, run->output_dir, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !live_plain_path(run->output_dir, 0)) return 0;
    for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
        RbExportDbEntry *entry = &run->db[i];
        const RbJsonValue *row = run->manifest->items[i];
        const char *family = rb_json_as_string(rb_json_get(row, "family"));
        const char *source_path = rb_json_as_string(rb_json_get(row, "source_path"));
        const char *source_sha = rb_json_as_string(rb_json_get(row, "source_sha256"));
        const WCHAR *leaf = wcsrchr(entry->source, L'\\');
        WCHAR checked[RB_MAX_PATH_LEN];
        int allow_empty = 0;
        if (!row || row->type != RB_JSON_OBJECT || !family || strcmp(family, entry->spec->family) ||
            !source_path || strcmp(source_path, entry->source_path) ||
            !valid_sha256_text(source_sha) || strcmp(source_sha, entry->source_sha)) return 0;
        if (entry->controller) {
            const char *live_sha = rb_json_as_string(rb_json_get(row, "live_archive_sha256"));
            if (row->count != 5u || !valid_sha256_text(live_sha) || strcmp(live_sha, entry->live_sha) ||
                !rb_json_as_bool(rb_json_get(row, "allow_empty"), &allow_empty) ||
                (!entry->records && !allow_empty)) return 0;
        } else if (row->count != 3u) {
            return 0;
        }
        if (!leaf || !leaf[1] || _snwprintf_s(entry->target, RB_MAX_PATH_LEN, _TRUNCATE,
                                              L"%ls%ls", run->output_dir, leaf) < 0) return 0;
        for (j = 0; j < i; ++j) {
            if (!_wcsicmp(entry->target, run->db[j].target)) return 0;
        }
        if (!WideCharToMultiByte(CP_UTF8, 0, entry->target, -1,
                                 entry->output_path, (int)sizeof(entry->output_path), NULL, NULL) ||
            !rb_policy_utf8_to_wide_and_ansi(entry->output_path, checked, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
            _wcsicmp(checked, entry->target)) return 0;
        entry->target_name = make_nsstring_ansi(ansi);
        if (!entry->target_name) return 0;
    }
    return 1;
}

static int export_db_output_directory(RbExportDbRun *run)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!live_plain_path(run->output_dir, 0) || !CreateDirectoryW(run->output_dir, NULL)) return 0;
    run->directory_created = 1;
    run->output_lock = CreateFileW(run->output_dir, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return run->output_lock != INVALID_HANDLE_VALUE &&
           GetFileInformationByHandle(run->output_lock, &info) &&
           (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) &&
           !(info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT);
}

typedef struct {
    RbExportDbRun *run;
    RbExportDbEntry *entry;
    int write_reported;
} RbExportDbWrite;

static void export_db_stock_write(void *raw)
{
    RbExportDbWrite *write = (RbExportDbWrite *)raw;
    RbExportDbEntry *entry = write->entry;
    if (!entry->controller) {
        Id manager = SEND0(g_lookup("NSFileManager"), "defaultManager");
        write->write_reported = manager &&
            ((signed char (__cdecl *)(Id, Sel, Id, Id, Id))g_objc_send)(
                manager, SEL("copyPath:toPath:handler:"), entry->native_path, entry->target_name, NULL);
    } else if (!entry->records) {
        /* The caller explicitly accepted the empty-database prompt branch. */
        write->write_reported = BOOL2(write->run->archiver, "archiveRootObject:toFile:",
                                      entry->root, entry->target_name) != 0;
    } else {
        /* The stock controller exporters return void. The archive digest is
         * the write receipt for this branch. */
        VOID1(entry->controller, entry->spec->export_method, entry->target_name);
        write->write_reported = 1;
    }
}

static const char *export_db_write_entry(RbExportDbRun *run, RbExportDbEntry *entry)
{
    RbExportDbWrite write;
    const char *expected = entry->controller ? entry->live_sha : entry->source_sha;
    char live_now[65] = {0};
    int invocation = -1;
    if (get_controller() != run->app ||
        SEND0(run->app, "preferencesController") != run->preferences ||
        !CHAR1(SEND0(run->preferences, entry->spec->preference), "isEqualToString:", entry->native_path)) {
        return "source_changed";
    }
    if (entry->controller &&
        (export_db_controller(run->app, entry->spec) != entry->controller ||
         export_db_root(entry->controller, entry->spec) != entry->root ||
         UINT0(entry->root, "count") != entry->records ||
         !export_db_live_digest(run, entry->root, live_now) || strcmp(live_now, entry->live_sha))) {
        return "source_changed";
    }
    if (!live_plain_path(entry->target, 0) || GetFileAttributesW(entry->target) != INVALID_FILE_ATTRIBUTES ||
        GetLastError() != ERROR_FILE_NOT_FOUND) return "target_changed";

    write.run = run;
    write.entry = entry;
    write.write_reported = 0;
    __try {
        invocation = rb_exception_invoke(export_db_stock_write, &write, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_alert_triggered) {
        strncpy_s(run->alert, sizeof(run->alert), g_alert_summary, _TRUNCATE);
        g_alert_triggered = 0; /* captured with the partial export receipt */
        write.write_reported = 0;
    }
    if (!live_regular_digest(entry->target, entry->output_sha) ||
        invocation != 1 || !write.write_reported || strcmp(entry->output_sha, expected)) return "output_unverified";
    return "exported";
}

static void export_db_put_string(RbJsonBuf *out, const char *key, const char *value)
{
    rb_jbuf_key(out, key, 1);
    if (value && *value) rb_jbuf_str(out, value); else rb_jbuf_null(out);
}

static void export_db_receipt(RbExportDbRun *run, int complete)
{
    RbJsonBuf *out = &run->ctx->response;
    unsigned i;
    begin_ok_json(out, run->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, run->export ? "export" : "inspect");
    rb_jbuf_key(out, "complete", 1); rb_jbuf_bool(out, complete);
    export_db_put_string(out, "target_directory", run->directory_created ? run->requested_directory : NULL);
    export_db_put_string(out, "native_alert", run->alert);
    rb_jbuf_key(out, "databases", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
        const RbExportDbSpec *spec = &g_export_db_spec[i];
        const RbExportDbEntry *entry = &run->db[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "family", 0); rb_jbuf_str(out, spec->family);
        export_db_put_string(out, "method", spec->export_method ? "native_controller" : "disk_copy");
        export_db_put_string(out, "status", entry->status);
        export_db_put_string(out, "source_path", entry->source_path);
        export_db_put_string(out, "source_sha256", entry->source_sha);
        export_db_put_string(out, "live_archive_sha256", entry->live_sha);
        rb_jbuf_key(out, "live_count", 1);
        if (*entry->live_sha) rb_jbuf_uint(out, entry->records); else rb_jbuf_null(out);
        if (run->export) {
            export_db_put_string(out, "output_path", entry->output_path);
            export_db_put_string(out, "output_sha256", entry->output_sha);
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static void export_db_run(void *raw)
{
    RbExportDbRun *run = (RbExportDbRun *)raw;
    RbExecCtx *ctx = run->ctx;
    int complete = export_db_snapshot(run);
    unsigned i;
    if (!run->app || !observe_exact_class(run->preferences, g_lookup("OTPreferencesController"))) {
        write_error_json(&ctx->response, ctx->id_val, "EXPORT_DATABASES_UNAVAILABLE",
                         "Current original Preferences are unavailable");
    } else if (!run->export) {
        export_db_receipt(run, complete);
    } else if (!complete || !export_db_bind_targets(run)) {
        write_error_json(&ctx->response, ctx->id_val, "EXPORT_DATABASES_PLAN_MISMATCH",
                         "Inspect all six native sources and bind their identities to a fresh directory; approve empty live databases explicitly");
    } else if (!export_db_output_directory(run)) {
        if (run->directory_created) {
            for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) run->db[i].status = "directory_unverified";
            export_db_receipt(run, 0);
        } else {
            write_error_json(&ctx->response, ctx->id_val, "EXPORT_DATABASES_DIRECTORY_UNAVAILABLE",
                             "The requested fresh output directory could not be created");
        }
    } else {
        for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
            RbExportDbEntry *entry = &run->db[i];
            entry->status = complete ? export_db_write_entry(run, entry) : "skipped_after_failure";
            complete = complete && !strcmp(entry->status, "exported");
        }
        export_db_receipt(run, complete);
    }
}

static void handle_export_all_databases(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *directory = rb_json_as_string(rb_json_get(ctx->params, "target_directory"));
    const RbJsonValue *rows = rb_json_get(ctx->params, "databases");
    int do_export = action && !strcmp(action, "export"), invocation = -1;
    unsigned i;
    RbExportDbRun *run;
    if (!ctx->params || !action ||
        (do_export ? (ctx->params->count != 3u || !directory || !rows || rows->type != RB_JSON_ARRAY ||
                      rows->count != RB_EXPORT_DB_COUNT) :
                     (strcmp(action, "inspect") || ctx->params->count != 1u))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use inspect or export with a fresh directory and the six inspected database bindings");
        return;
    }
    run = (RbExportDbRun *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*run));
    if (!run) {
        write_error_json(&ctx->response, ctx->id_val, "EXPORT_DATABASES_UNAVAILABLE", "Database export plan allocation failed");
        return;
    }
    run->ctx = ctx;
    run->manifest = rows;
    run->requested_directory = directory;
    run->export = do_export;
    __try {
        invocation = rb_exception_invoke(export_db_run, run, NULL);
        if (invocation != 1) {
            rb_jbuf_free(&ctx->response);
            if (run->directory_created) {
                for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
                    if (!strcmp(run->db[i].status, "bound")) run->db[i].status = "interrupted";
                }
                export_db_receipt(run, 0);
            } else {
                write_error_json(&ctx->response, ctx->id_val, "EXPORT_DATABASES_UNAVAILABLE",
                                 "The current native database inventory could not be read");
            }
        }
    } __finally {
        for (i = 0; i < RB_EXPORT_DB_COUNT; ++i) {
            HANDLE lock = run->db[i].source_lock;
            if (lock && lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        }
        if (run->output_lock && run->output_lock != INVALID_HANDLE_VALUE) CloseHandle(run->output_lock);
        HeapFree(GetProcessHeap(), 0, run);
    }
}
