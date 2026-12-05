/* Owned-session Preferences with original native reads and an original export panel. */
#define RB_PREF_SESSION_CATALOGS 6u
#define RB_PREF_SESSION_TEXT (4u * RB_MAX_PATH_LEN)
#define RB_PREF_SESSION_LINE 1023u

typedef struct {
    const char *family, *record, *getter, *setter, *root_class;
    const WCHAR *suffix;
} RbPrefCatalogSpec;

static const RbPrefCatalogSpec g_pref_catalogs[RB_PREF_SESSION_CATALOGS] = {
    {"dest", "DestInfoFile", "destInfoFileName", "setDestInfoFileName:", "OTDestInfoList", L".dest"},
    {"depot", "DepotFile", "depotFileName", "setDepotFileName:", "OTEngineList", L".depot"},
    {"trains", "TrainFile", "trainFileName", "setTrainFileName:", "OTTrainList", L".trains"},
    {"courses", "CourseFile", "courseFileName", "setCourseFileName:", "OTCourseList", L".courses"},
    {"stations", "StationFile", "stationFileName", "setStationFileName:", "NSDictionary", L".stations"},
    {"timetable", "TimetableFile", "timetableFileName", "setTimetableFileName:", "NSDictionary", L".timetable"}
};

typedef struct {
    char current[RB_PREF_SESSION_TEXT], resulting[RB_PREF_SESSION_TEXT], sha[65], new_sha[65], result_sha[65];
    char before_memory[65], expected_memory[65], after_memory[65];
    WCHAR old_path[RB_MAX_PATH_LEN], new_path[RB_MAX_PATH_LEN];
    Id old_name, new_name;
    HANDLE old_lock, new_lock;
    unsigned records, written_records;
} RbPrefCatalog;

typedef struct {
    unsigned id;
    UINT_PTR timer;
    int state, consumed, panel_managed;
    Id app, prefs;
    WCHAR path[RB_MAX_PATH_LEN];
    char target[RB_PREF_SESSION_TEXT];
    char catalog_before[RB_PREF_SESSION_CATALOGS][65];
    RbPrefSavePanel panel;
} RbPrefPendingExport;

static RbPrefPendingExport g_pref_export;
static unsigned g_pref_next_export;

typedef struct {
    RbExecCtx *ctx;
    const RbJsonValue *bindings, *project_review;
    struct RbPrefProjectEffects *project;
    const char *action, *source, *source_sha, *directory, *output, *panel_decision;
    unsigned export_id;
    Id app, prefs, sim, output_name, imported_name;
    WCHAR prefs_path[RB_MAX_PATH_LEN];
    HANDLE prefs_lock;
    RbExportDbRun encoding;
    RbPrefCatalog catalog[RB_PREF_SESSION_CATALOGS];
    char requested_output[RB_PREF_SESSION_TEXT], result_output[RB_PREF_SESSION_TEXT];
    char export_sha[65], alert[192], rebind_failure[192];
    double expected[4], observed[4];
    unsigned pref_mask, records_seen;
    int recognized_export, exact_export_file, attempted, complete, restored;
    const char *status;
} RbPrefSession;

static const char *const g_pref_scalar_keys[4] = {"Step", "Delay Scenario", "Mean Delay", "Performance"};
static const char *const g_pref_scalar_readers[4] = {"step", "delayScenario", "meanDelay_s", "factor"};

static int pref_session_path(const char *utf8, WCHAR path[RB_MAX_PATH_LEN], Id *name)
{
    char ansi[RB_MAX_PATH_LEN], error[96];
    if (!rb_policy_utf8_to_wide_and_ansi(utf8, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                       error, sizeof(error))) return 0;
    if (name) {
        *name = make_nsstring_ansi(ansi);
        if (!*name) return 0;
    }
    return 1;
}

static int pref_session_file(const WCHAR *path, HANDLE *lock, char sha[65])
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!live_plain_path(path, 1)) return 0;
    *lock = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return *lock != INVALID_HANDLE_VALUE && GetFileInformationByHandle(*lock, &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           !info.nFileSizeHigh && info.nFileSizeLow && info.nFileSizeLow <= RB_LIVE_ARCHIVE_MAX &&
           live_regular_digest(path, sha);
}

static int pref_session_directory(const char *utf8, WCHAR path[RB_MAX_PATH_LEN])
{
    DWORD attr;
    if (!pref_session_path(utf8, path, NULL) || !live_plain_path(path, 1)) return 0;
    attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) &&
           !(attr & FILE_ATTRIBUTE_REPARSE_POINT);
}

static Id pref_session_dest(Id app)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTController"), "theDestInspector");
    Id inspector = NULL;
    if (ivar) memcpy(&inspector, (BYTE *)app + ivar->offset, sizeof(inspector));
    return observe_exact_class(inspector, g_lookup("OTDestInspector")) ? inspector : NULL;
}

static Id pref_session_root(const RbPrefSession *job, unsigned index)
{
    static const unsigned export_indexes[] = {1u, 2u, 4u, 3u};
    const RbExportDbSpec *spec;
    if (index == 0u) return SEND0(pref_session_dest(job->app), "destInfoList");
    if (index == 1u) return SEND0(SEND0(job->app, "trainController"), "engineList");
    spec = &g_export_db_spec[export_indexes[index - 2u]];
    return export_db_root(export_db_controller(job->app, spec), spec);
}

static int pref_session_depot_digest(RbPrefSession *job, Id root, char digest[65])
{
    Id engines = observe_exact_class(root, g_lookup("OTEngineList")) ? SEND0(root, "embeddedArray") : root;
    Id array;
    int ok;
    if (!engines || !CHAR1(engines, "isKindOfClass:", g_lookup("NSArray"))) return 0;
    /* Stock wraps the on-disk array in OTEngineList when reading a depot. */
    array = SEND0(engines, "mutableCopy");
    if (!array) return 0;
    ok = export_db_live_digest(&job->encoding, array, digest);
    VOID0(array, "release");
    return ok;
}

static int pref_session_root_digest(RbPrefSession *job, unsigned index, Id root, char digest[65], unsigned *count)
{
    const char *cls_name = g_pref_catalogs[index].root_class;
    Class cls = g_lookup(cls_name);
    if (!root || !cls ||
        ((!strcmp(cls_name, "NSDictionary")) ? !CHAR1(root, "isKindOfClass:", cls) : !observe_exact_class(root, cls)) ||
        !(index == 1u ? pref_session_depot_digest(job, root, digest) : export_db_live_digest(&job->encoding, root, digest))) return 0;
    if (count) *count = UINT0(root, "count");
    return 1;
}

static int pref_session_archive_digest(RbPrefSession *job, unsigned index, Id filename, char digest[65])
{
    Id decoded = SEND1(g_lookup("NSUnarchiver"), "unarchiveObjectWithFile:", filename);
    if (index == 1u) return pref_session_depot_digest(job, decoded, digest);
    /* Match readTrainsFromFile's ordering on the detached copy only. */
    if (index == 2u && observe_exact_class(decoded, g_lookup("OTTrainList"))) VOID0(decoded, "sort");
    return pref_session_root_digest(job, index, decoded, digest, NULL);
}

static int pref_session_idle(RbPrefSession *job)
{
    Id active = active_simulation();
    int state = active ? observe_state(active) : 0;
    return (state == 0 || state == 3) && get_controller() == job->app &&
           SEND0(job->app, "preferencesController") == job->prefs;
}

static int pref_session_snapshot(RbPrefSession *job)
{
    unsigned i;
    job->app = get_controller();
    job->prefs = SEND0(job->app, "preferencesController");
    job->sim = SEND0(job->app, "simController");
    job->encoding.archiver = g_lookup("NSArchiver");
    if (!job->app || !observe_exact_class(job->prefs, g_lookup("OTPreferencesController")) ||
        !observe_exact_class(job->sim, g_lookup("OTSimController"))) return 0;
    read_nsstring_utf8(SEND0(job->prefs, "outputPath"), job->result_output, sizeof(job->result_output));
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        RbPrefCatalog *item = &job->catalog[i];
        Id name = SEND0(job->prefs, g_pref_catalogs[i].getter);
        read_nsstring_utf8(name, item->current, sizeof(item->current));
        if (!pref_session_path(item->current, item->old_path, NULL) ||
            !worksheet_file_suffix(item->old_path, g_pref_catalogs[i].suffix) ||
            !pref_session_file(item->old_path, &item->old_lock, item->sha)) return 0;
        item->old_name = SEND0(name, "copy");
        if (!item->old_name) return 0;
        VOID0(item->old_name, "autorelease");
    }
    return 1;
}

static int pref_session_clean_catalogs(RbPrefSession *job, char *error, size_t error_size)
{
    static const char *const controllers[] = {"trainController", "courseController", "stationController", "timetableController"};
    unsigned i;
    char decoded[65];
    for (i = 0; i < sizeof(controllers) / sizeof(controllers[0]); ++i) {
        Id controller = SEND0(job->app, controllers[i]);
        if (!controller || CHAR0(controller, "isDirty")) {
            snprintf(error, error_size, "Original %s is unavailable or has unsaved edits", controllers[i]);
            return 0;
        }
    }
    /* The stock Dest writer has no dirty check. Compare the live objects
     * against the original bytes before replacing the catalog. */
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        RbPrefCatalog *item = &job->catalog[i];
        if (!pref_session_root_digest(job, i, pref_session_root(job, i), item->before_memory, &item->records)) {
            snprintf(error, error_size, "Could not archive the live %s catalog", g_pref_catalogs[i].family);
            return 0;
        }
        if (!pref_session_archive_digest(job, i, item->old_name, decoded)) {
            snprintf(error, error_size, "Could not decode the current %s catalog", g_pref_catalogs[i].family);
            return 0;
        }
        if (strcmp(item->before_memory, decoded)) {
            snprintf(error, error_size, "The live %s catalog differs from its current archive", g_pref_catalogs[i].family);
            return 0;
        }
    }
    return 1;
}

static int pref_session_rebind_plan(RbPrefSession *job, char *error, size_t error_size)
{
    WCHAR directory[RB_MAX_PATH_LEN];
    unsigned i;
    snprintf(error, error_size, "Use a plain directory that contains all six candidate catalogs");
    if (!pref_session_directory(job->directory, directory)) return 0;
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        const RbJsonValue *row = job->bindings->items[i];
        const char *family = rb_json_as_string(rb_json_get(row, "family"));
        const char *path = rb_json_as_string(rb_json_get(row, "path"));
        const char *sha = rb_json_as_string(rb_json_get(row, "sha256"));
        unsigned role;
        RbPrefCatalog *item;
        WCHAR *parent_end;
        WCHAR parent[RB_MAX_PATH_LEN];
        snprintf(error, error_size, "Expected one path and SHA-256 for each of the six catalog families");
        if (!row || row->type != RB_JSON_OBJECT || row->count != 3u || !family || !path || !valid_sha256_text(sha)) return 0;
        for (role = 0; role < RB_PREF_SESSION_CATALOGS; ++role) if (!strcmp(family, g_pref_catalogs[role].family)) break;
        if (role == RB_PREF_SESSION_CATALOGS) return 0;
        item = &job->catalog[role];
        snprintf(error, error_size, "Could not bind the candidate %s catalog at its requested path and SHA-256", family);
        if (item->new_name || !pref_session_path(path, item->new_path, &item->new_name) ||
            !worksheet_file_suffix(item->new_path, g_pref_catalogs[role].suffix)) return 0;
        wcsncpy_s(parent, RB_MAX_PATH_LEN, item->new_path, _TRUNCATE);
        parent_end = wcsrchr(parent, L'\\');
        if (!parent_end) return 0;
        if (parent_end == parent + 2) ++parent_end;
        *parent_end = 0;
        if (_wcsicmp(parent, directory) || !pref_session_file(item->new_path, &item->new_lock, item->new_sha) ||
            strcmp(item->new_sha, sha) || !pref_session_archive_digest(job, role, item->new_name, item->expected_memory)) return 0;
    }
    return 1;
}

static int pref_session_catalog_receipt(RbPrefSession *job, int new_files, int memory)
{
    int ok = 1;
    unsigned i;
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        RbPrefCatalog *item = &job->catalog[i];
        WCHAR actual[RB_MAX_PATH_LEN];
        const WCHAR *want = new_files ? item->new_path : item->old_path;
        const char *want_memory = new_files ? item->expected_memory : item->before_memory;
        const char *want_sha = new_files ? item->new_sha : item->sha;
        read_nsstring_utf8(SEND0(job->prefs, g_pref_catalogs[i].getter), item->resulting, sizeof(item->resulting));
        item->result_sha[0] = 0;
        item->after_memory[0] = 0;
        if (!pref_session_path(item->resulting, actual, NULL) ||
            !live_regular_digest(actual, item->result_sha) || _wcsicmp(actual, want) || strcmp(item->result_sha, want_sha)) {
            if (new_files && !*job->rebind_failure)
                snprintf(job->rebind_failure, sizeof(job->rebind_failure),
                         "The reloaded %s path or file SHA-256 differs from the requested binding", g_pref_catalogs[i].family);
            ok = 0;
        }
        if (memory && (!pref_session_root_digest(job, i, pref_session_root(job, i), item->after_memory,
                                                &item->written_records) ||
                       strcmp(item->after_memory, want_memory))) {
            if (new_files && !*job->rebind_failure)
                snprintf(job->rebind_failure, sizeof(job->rebind_failure),
                         "The reloaded %s objects differ from the decoded candidate catalog", g_pref_catalogs[i].family);
            ok = 0;
        }
    }
    read_nsstring_utf8(SEND0(job->prefs, "outputPath"), job->result_output, sizeof(job->result_output));
    return ok;
}

static void pref_session_reload(void *raw)
{
    RbPrefSession *job = (RbPrefSession *)raw;
    unsigned i;
    job->attempted = 1;
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        VOID1(job->prefs, g_pref_catalogs[i].setter, job->catalog[i].new_name);
    }
    VOID0(job->app, "readAllFiles");
    job->complete = !g_alert_triggered && pref_session_catalog_receipt(job, 1, 1);
}

static void pref_session_rollback(void *raw)
{
    RbPrefSession *job = (RbPrefSession *)raw;
    unsigned i;
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        VOID1(job->prefs, g_pref_catalogs[i].setter, job->catalog[i].old_name);
    }
    VOID0(job->app, "readAllFiles");
    job->restored = !g_alert_triggered && pref_session_catalog_receipt(job, 0, 1);
}

static int pref_session_native_path(const char *raw, WCHAR path[RB_MAX_PATH_LEN], int directory)
{
    char utf8[RB_PREF_SESSION_TEXT];
    ansi_to_utf8_safe(raw, utf8, sizeof(utf8));
    return *utf8 && (directory ? pref_session_directory(utf8, path) : pref_session_path(utf8, path, NULL));
}

#include "native_preferences_project_effects.inc"

static int pref_session_line(RbPrefSession *job, char *line, int export_file)
{
    char *value, *end;
    unsigned i;
    const char *comment_file = "// File: ";
    if (!*line) return 1;
    if (!strncmp(line, "//", 2u)) {
        if (!strcmp(line, "// OpenTrack Preferences Export / Run-File")) job->recognized_export = 1;
        if (export_file && !strncmp(line, comment_file, strlen(comment_file))) {
            WCHAR recorded[RB_MAX_PATH_LEN];
            job->exact_export_file = pref_session_native_path(line + strlen(comment_file), recorded, 0) &&
                                     !_wcsicmp(recorded, g_pref_export.path);
        }
        return 1;
    }
    value = strchr(line, '#');
    if (!value) return 0;
    *value++ = '\0';
    end = strchr(value, '#');
    if (!end || end[1]) return 0;
    *end = '\0';
    if (job->project && !export_file) {
        int tag = pref_project_tag(line, value);
        if (tag < 0 || pref_project_setting_token(value)) return 0;
        if (tag) return pref_project_line(job->project, tag, value) &&
                        pref_project_plan_record(job->project, line, value, tag);
    }
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        const char *key = g_pref_catalogs[i].record;
        if (!strcmp(line, key)) {
            DWORD bit = 1u << i;
            WCHAR wanted[RB_MAX_PATH_LEN];
            const char *native_path = CSTR0(job->catalog[i].old_name);
            int equal = export_file ? pref_session_native_path(value, wanted, 0) && !_wcsicmp(wanted, job->catalog[i].old_path) :
                                      native_path && !strcmp(value, native_path);
            if (!equal || (job->records_seen & bit) || strstr(value, key)) return 0;
            job->records_seen |= bit;
            return 1;
        }
        if (strstr(line, key) || strstr(value, key)) return 0;
    }
    if (!export_file && (strstr(line, "Document Set") || strstr(value, "Document Set") ||
                        strstr(line, "Incident") || strstr(value, "Incident"))) return 0;
    if (!strcmp(line, "OutputPath")) {
        WCHAR directory[RB_MAX_PATH_LEN];
        if (*job->requested_output || !pref_session_native_path(value, directory, 1)) return 0;
        strcpy_s(job->requested_output, sizeof(job->requested_output), value);
        return 1;
    }
    if (strstr(line, "OutputPath") || strstr(value, "OutputPath")) return 0;
    for (i = 0; i < 4u; ++i) {
        if (!strcmp(line, g_pref_scalar_keys[i])) {
            unsigned bit = 1u << i;
            double number = strtod(value, &end);
            if (job->pref_mask & bit || end == value || *end || !isfinite(number)) return 0;
            if ((i == 0u && (number < 0.0001 || number > 60.0)) ||
                (i == 1u && (number < -1.0 || number > 200.0 || (double)(int)number != number)) ||
                (i == 2u && (number < 0.0 || number > 86400.0)) ||
                (i == 3u && (number < 0.5 || number > 1.0))) return 0;
            job->expected[i] = number;
            job->pref_mask |= bit;
            return 1;
        }
    }
    return *line != '\0';
}

static int pref_session_text(RbPrefSession *job, int export_file)
{
    BYTE buffer[8192];
    char line[RB_PREF_SESSION_LINE + 1u];
    DWORD got, i, size;
    unsigned used = 0;
    int saw_cr = 0;
    size = GetFileSize(job->prefs_lock, NULL);
    if (!size || size > 1048576u) return 0;
    for (;;) {
        if (!ReadFile(job->prefs_lock, buffer, (DWORD)sizeof(buffer), &got, NULL)) return 0;
        if (!got) break;
        for (i = 0; i < got; ++i) {
            BYTE ch = buffer[i];
            if (ch == '\n' && saw_cr) { saw_cr = 0; continue; }
            if (job->project && !export_file && (saw_cr || ch == 0x1au)) return 0;
            saw_cr = ch == '\r';
            if (ch == '\r' || ch == '\n') {
                line[used] = 0;
                if (!pref_session_line(job, line, export_file)) return 0;
                used = 0;
            } else if (!ch || used >= RB_PREF_SESSION_LINE - 2u) {
                return 0;
            } else {
                line[used++] = (char)ch;
            }
        }
    }
    if (saw_cr && job->project && !export_file) return 0;
    if (used) {
        line[used] = 0;
        if (!pref_session_line(job, line, export_file)) return 0;
    }
    return job->records_seen == (1u << RB_PREF_SESSION_CATALOGS) - 1u &&
           (!job->project || export_file || pref_project_review_complete(job->project));
}

static int pref_session_number_readback(RbPrefSession *job)
{
    unsigned i;
    for (i = 0; i < 4u; ++i) {
        job->observed[i] = i == 1u ? (double)INT0(job->sim, g_pref_scalar_readers[i]) :
                                    (double)FLOAT0(job->sim, g_pref_scalar_readers[i]);
        if ((job->pref_mask & (1u << i)) &&
            (!isfinite(job->observed[i]) || fabs(job->observed[i] - job->expected[i]) > 0.0005)) return 0;
    }
    return 1;
}

static int pref_session_verify_import_settings(RbPrefSession *job)
{
    Id output = SEND0(job->prefs, "outputPath");
    return !g_alert_triggered && pref_session_catalog_receipt(job, 0, 0) &&
           (!*job->requested_output || CHAR1(output, "isEqualToString:", job->output_name)) &&
           pref_session_number_readback(job);
}

static void pref_session_import_stock(void *raw)
{
    RbPrefSession *job = (RbPrefSession *)raw;
    job->attempted = 1;
    VOID1(job->prefs, "readPreferencesFromExportedPreferencesFile:", job->imported_name);
    VOID0(job->sim, "loadSimulationPanelIfNeeded");
    VOID1(job->sim, "readPreferencesFromExportedPreferencesFile:", job->imported_name);
    job->complete = pref_session_verify_import_settings(job);
    if (job->project && job->complete) {
        RbPrefProjectEffects *effects = job->project;
        VOID0(effects->course_controller, "loadCoursesPanelIfNeeded");
        job->complete = !g_alert_triggered;
        if (job->complete) {
            int applied = 1;
            if (effects->write_document_sets) {
                effects->reader_attempted = 1;
                VOID1(job->app, "readPreferencesFromExportedPreferencesFile:",
                      effects->projection_name ? effects->projection_name : job->imported_name);
            } else {
                /* The third stock reader always persists its collection, even without set records. */
                applied = pref_project_apply_session_only(job, effects);
            }
            effects->verified = applied && !g_alert_triggered && pref_project_verify(job, effects);
            job->complete = effects->verified && pref_session_verify_import_settings(job);
        }
    }
}

static void pref_session_export_original(void *raw)
{
    RbPrefPendingExport *pending = (RbPrefPendingExport *)raw;
    VOID1(pending->prefs, "exportPressed:", NULL);
}

static VOID CALLBACK pref_session_export_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    int invocation = -1;
    DWORD attr, path_error;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (g_pref_export.state != 1 || g_pref_export.timer != timer) return;
    g_pref_export.timer = 0;
    attr = GetFileAttributesW(g_pref_export.path);
    path_error = GetLastError();
    if (!rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) || g_in_rpc_call ||
        attr != INVALID_FILE_ATTRIBUTES || path_error != ERROR_FILE_NOT_FOUND ||
        get_controller() != g_pref_export.app ||
        SEND0(g_pref_export.app, "preferencesController") != g_pref_export.prefs) {
        g_pref_export.state = -1;
        return;
    }
    g_pref_export.state = 2;
    if (g_pref_export.panel_managed && !pref_save_begin(&g_pref_export.panel)) {
        g_pref_export.state = -1;
        return;
    }
    __try {
        invocation = rb_exception_invoke(pref_session_export_original, &g_pref_export, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_pref_export.panel_managed) {
        pref_save_end(&g_pref_export.panel);
        if (!g_pref_export.panel.verified || !g_pref_export.panel.restored) invocation = -1;
    }
    g_pref_export.state = invocation == 1 ? 3 : -1;
}

static int pref_session_schedule_export(RbPrefSession *job)
{
    char ansi[RB_MAX_PATH_LEN], error[96];
    unsigned i;
    RbPrefPendingExport pending = {0};
    if ((g_pref_export.state && !g_pref_export.consumed) || !pref_session_idle(job) || !CHAR0(job->app, "versionAllowsSaving") ||
        !rb_policy_validate_fresh_save_path(&g_policy, job->output, pending.path, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(pending.path, L".txt") || !live_plain_path(pending.path, 0)) return 0;
    pending.id = g_pref_next_export >= 0x7ffffffeu ? 1u : g_pref_next_export + 1u;
    pending.app = job->app;
    pending.prefs = job->prefs;
    pending.panel_managed = job->panel_decision != NULL;
    if (pending.panel_managed && !pref_save_prepare(&pending.panel, pending.id, job->output, pending.path,
                                                    !strcmp(job->panel_decision, "cancel"))) return 0;
    strcpy_s(pending.target, sizeof(pending.target), job->output);
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        strcpy_s(pending.catalog_before[i], sizeof(pending.catalog_before[i]), job->catalog[i].sha);
    }
    pending.state = 1;
    pending.timer = SetTimer(NULL, 0, 1, pref_session_export_timer);
    if (!pending.timer) return 0;
    g_pref_export = pending;
    g_pref_next_export = job->export_id = pending.id;
    return 1;
}

static const char *pref_session_export_result(RbPrefSession *job)
{
    unsigned i;
    if (g_pref_export.state == 1 || g_pref_export.state == 2) return "waiting_for_native_save_panel";
    g_pref_export.consumed = 1;
    if (g_pref_export.state == -1) return "native_export_unverified";
    if (g_pref_export.panel_managed && g_pref_export.panel.cancel)
        return pref_save_fresh(&g_pref_export.panel) ? "no_export_at_target" : "native_export_unverified";
    if (GetFileAttributesW(g_pref_export.path) == INVALID_FILE_ATTRIBUTES) return "no_export_at_target";
    if (!pref_session_file(g_pref_export.path, &job->prefs_lock, job->export_sha) ||
        !pref_session_text(job, 1) || !job->recognized_export || !job->exact_export_file ||
        get_controller() != g_pref_export.app ||
        SEND0(job->app, "preferencesController") != g_pref_export.prefs) return "native_export_unverified";
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        if (strcmp(g_pref_export.catalog_before[i], job->catalog[i].sha)) return "native_export_unverified";
    }
    return "exported";
}

static void pref_session_alert(RbPrefSession *job)
{
    if (!g_alert_triggered) return;
    strncpy_s(job->alert, sizeof(job->alert), g_alert_summary, _TRUNCATE);
    g_alert_triggered = 0;
}

static void pref_session_receipt(RbPrefSession *job)
{
    RbJsonBuf *out = &job->ctx->response;
    unsigned i;
    begin_ok_json(out, job->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, job->action);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, job->status);
    rb_jbuf_key(out, "complete", 1); rb_jbuf_bool(out, job->complete);
    rb_jbuf_key(out, "output_directory", 1); rb_jbuf_str(out, job->result_output);
    rb_jbuf_key(out, "catalogs", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        const RbPrefCatalog *item = &job->catalog[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "family", 0); rb_jbuf_str(out, g_pref_catalogs[i].family);
        rb_jbuf_key(out, "prior_path", 1); rb_jbuf_str(out, item->current);
        rb_jbuf_key(out, "prior_sha256", 1); rb_jbuf_str(out, item->sha);
        rb_jbuf_key(out, "path", 1);
        if (*item->resulting || !job->attempted) rb_jbuf_str(out, *item->resulting ? item->resulting : item->current);
        else rb_jbuf_null(out);
        rb_jbuf_key(out, "sha256", 1);
        if (*item->result_sha || !job->attempted) rb_jbuf_str(out, *item->result_sha ? item->result_sha : item->sha);
        else rb_jbuf_null(out);
        rb_jbuf_key(out, "live_archive_sha256", 1);
        if (*item->after_memory) rb_jbuf_str(out, item->after_memory); else rb_jbuf_null(out);
        rb_jbuf_key(out, "live_records", 1);
        if (*item->after_memory) rb_jbuf_uint(out, item->written_records); else rb_jbuf_null(out);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "native_alert", 1);
    if (*job->alert) rb_jbuf_str(out, job->alert); else rb_jbuf_null(out);
    if (!strcmp(job->action, "import")) {
        rb_jbuf_key(out, "source_sha256", 1); rb_jbuf_str(out, job->source_sha);
        if (job->project) pref_project_receipt(out, job->project);
        rb_jbuf_key(out, "verified_simulation_fields", 1); rb_jbuf_char(out, '{');
        {
            unsigned copied = 0;
            for (i = 0; i < 4u; ++i) {
                if (!(job->pref_mask & (1u << i)) || !job->complete) continue;
                rb_jbuf_key(out, g_pref_scalar_keys[i], copied++ != 0);
                write_observe_time(out, (float)job->observed[i]);
            }
        }
        rb_jbuf_char(out, '}');
    }
    if (!strcmp(job->action, "rebind")) {
        rb_jbuf_key(out, "restored_prior_catalogs", 1); rb_jbuf_bool(out, job->restored);
        if (*job->rebind_failure) {
            rb_jbuf_key(out, "rebind_failure", 1); rb_jbuf_str(out, job->rebind_failure);
        }
    }
    if (job->export_id) {
        rb_jbuf_key(out, "export_id", 1); rb_jbuf_uint(out, job->export_id);
        rb_jbuf_key(out, "output_path", 1); rb_jbuf_str(out, g_pref_export.target);
        rb_jbuf_key(out, "output_sha256", 1);
        if (*job->export_sha) rb_jbuf_str(out, job->export_sha); else rb_jbuf_null(out);
        if (g_pref_export.panel_managed) pref_save_receipt(out, &g_pref_export.panel);
    }
    end_ok_json(out);
}

static int pref_session_invoke(RbExceptionAction action, RbPrefSession *job)
{
    int invoked = -1;
    __try {
        invoked = rb_exception_invoke(action, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = -1;
    }
    pref_session_alert(job);
    return invoked == 1;
}

static void pref_session_dispatch(void *raw)
{
    RbPrefSession *job = (RbPrefSession *)raw;
    RbExecCtx *ctx = job->ctx;
    if (!pref_session_snapshot(job)) {
        write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_SESSION_UNBOUND",
                         "The original preferences and six readable catalog bindings are required");
        return;
    }
    if (!strcmp(job->action, "rebind")) {
        char error[192] = "Wait for an idle original session with saving enabled and no pending Preferences export";
        if (g_pref_export.state == 1 || g_pref_export.state == 2 ||
            !pref_session_idle(job) || !CHAR0(job->app, "versionAllowsSaving") ||
            !pref_session_clean_catalogs(job, error, sizeof(error)) || !pref_session_rebind_plan(job, error, sizeof(error))) {
            write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_REBIND_REJECTED", error);
            return;
        }
        if (!pref_session_invoke(pref_session_reload, job)) job->complete = 0;
        if (!job->complete && job->attempted) (void)pref_session_invoke(pref_session_rollback, job);
        job->status = job->complete ? "rebound" : "rebind_unverified";
    } else if (!strcmp(job->action, "import")) {
        char digest[65];
        if (g_pref_export.state == 1 || g_pref_export.state == 2 ||
            !pref_session_idle(job) || !CHAR0(job->app, "versionAllowsSaving") ||
            !pref_session_path(job->source, job->prefs_path, &job->imported_name) ||
            (!worksheet_file_suffix(job->prefs_path, L".txt") && !worksheet_file_suffix(job->prefs_path, L".run")) ||
            !pref_session_file(job->prefs_path, &job->prefs_lock, digest) || strcmp(digest, job->source_sha) ||
            (job->project && !pref_project_prepare(job, job->project, job->project_review)) ||
            !pref_session_text(job, 0) || (job->project && !pref_project_prepare_projection(job->project)) ||
            (*job->requested_output && !(job->output_name = make_nsstring_ansi(job->requested_output)))) {
            write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_IMPORT_REJECTED",
                             "Bind the stock text, six current catalogs and every approved project-side effect");
            return;
        }
        if (!pref_session_invoke(pref_session_import_stock, job)) job->complete = 0;
        job->status = job->complete ? "imported" : "import_unverified";
    } else if (!strcmp(job->action, "export")) {
        if (!pref_session_schedule_export(job)) {
            write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_EXPORT_REJECTED",
                             "Choose a fresh local .txt target and complete any previous original export");
            return;
        }
        job->status = "waiting_for_native_save_panel";
    } else if (!strcmp(job->action, "export_result")) {
        if (!g_pref_export.state || job->export_id != g_pref_export.id) {
            write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_EXPORT_TOKEN_UNKNOWN",
                             "Use the export_id from the pending original Preferences export");
            return;
        }
        job->status = pref_session_export_result(job);
        job->complete = !strcmp(job->status, "exported");
    } else {
        job->status = "inspected";
        job->complete = 1;
    }
    if (job->project) pref_project_clean_projection(job->project);
    pref_session_receipt(job);
    if (!strcmp(job->action, "export_result") && g_pref_export.state != 1 && g_pref_export.state != 2) {
        memset(&g_pref_export, 0, sizeof(g_pref_export));
    }
}

static void handle_native_preferences_session(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *directory = rb_json_as_string(rb_json_get(ctx->params, "directory"));
    const char *output = rb_json_as_string(rb_json_get(ctx->params, "output_path"));
    const RbJsonValue *bindings = rb_json_get(ctx->params, "catalogs");
    const RbJsonValue *project_review = rb_json_get(ctx->params, "project_effects");
    const RbJsonValue *panel_arg = rb_json_get(ctx->params, "panel_decision");
    const char *panel_decision = rb_json_as_string(panel_arg);
    int export_id = 0, invoke_result = -1;
    unsigned i;
    RbPrefSession *job;
    if (!ctx->params || !action || (project_review && strcmp(action, "import")) ||
        (panel_arg && (strcmp(action, "export") || !panel_decision ||
                       (strcmp(panel_decision, "save") && strcmp(panel_decision, "cancel"))))) goto invalid;
    if (!strcmp(action, "rebind")) {
        if (ctx->params->count != 3u || !directory || !bindings || bindings->type != RB_JSON_ARRAY ||
            bindings->count != RB_PREF_SESSION_CATALOGS) goto invalid;
    } else if (!strcmp(action, "import")) {
        if (ctx->params->count != (project_review ? 4u : 3u) || !source || !valid_sha256_text(source_sha) ||
            (project_review && project_review->type != RB_JSON_OBJECT)) goto invalid;
    } else if (!strcmp(action, "export")) {
        if (ctx->params->count != 2u + (panel_arg != NULL) || !output) goto invalid;
    } else if (!strcmp(action, "export_result")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "export_id"), &export_id) ||
            export_id <= 0) goto invalid;
    } else if (strcmp(action, "inspect") || ctx->params->count != 1u) goto invalid;
    job = (RbPrefSession *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_SESSION_UNAVAILABLE", "Preferences job allocation failed");
        return;
    }
    job->ctx = ctx;
    job->action = action;
    job->source = source;
    job->source_sha = source_sha;
    job->directory = directory;
    job->output = output;
    job->panel_decision = panel_decision;
    job->bindings = bindings;
    job->project_review = project_review;
    job->export_id = (unsigned)export_id;
    if (project_review) {
        job->project = (RbPrefProjectEffects *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job->project));
        if (!job->project) {
            HeapFree(GetProcessHeap(), 0, job);
            write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_SESSION_UNAVAILABLE", "Project effects allocation failed");
            return;
        }
    }
    __try {
        invoke_result = rb_exception_invoke(pref_session_dispatch, job, NULL);
    } __finally {
        for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
            HANDLE old_lock = job->catalog[i].old_lock, new_lock = job->catalog[i].new_lock;
            if (old_lock && old_lock != INVALID_HANDLE_VALUE) CloseHandle(old_lock);
            if (new_lock && new_lock != INVALID_HANDLE_VALUE) CloseHandle(new_lock);
        }
        if (job->project) {
            for (i = 0; i < job->project->file_count; ++i) {
                HANDLE lock = job->project->files[i].lock;
                if (lock && lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
            }
            pref_project_clean_projection(job->project);
            HeapFree(GetProcessHeap(), 0, job->project);
        }
        if (job->prefs_lock && job->prefs_lock != INVALID_HANDLE_VALUE) CloseHandle(job->prefs_lock);
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (invoke_result != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "PREFERENCES_RESULT_UNVERIFIED",
                         "Inspect the original session and target before retrying");
    }
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use inspect, rebind, import, export, or export_result with explicit original session inputs");
}
