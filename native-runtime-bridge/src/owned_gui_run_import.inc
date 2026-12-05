/* Load the reviewed job into the existing non-script simulation controllers.
 * The exported-preferences importers save the user's catalog and document-set bindings. */
#define RB_GUI_RUN_FILE_LIMIT 1000u
#define RB_GUI_RUN_INCIDENT_LIMIT 10000u
#define RB_GUI_RUN_BYTES (1024u * 1024u)
#define RB_GUI_RUN_MEMBER_BYTES (20u * 1024u * 1024u)
#define RB_GUI_RUN_PROJECT_BYTES (256u * 1024u * 1024u)

static int live_plain_path(const WCHAR *path, int leaf_is_present);

typedef enum {
    RB_GUI_RUN_SETTING,
    RB_GUI_RUN_TRAIN_TYPE,
    RB_GUI_RUN_THREADS,
    RB_GUI_RUN_CATALOG,
    RB_GUI_RUN_OUTPUT,
    RB_GUI_RUN_WORKSHEET,
    RB_GUI_RUN_CORRIDOR,
    RB_GUI_RUN_INCIDENT
} RbGuiRunKind;

typedef struct {
    const char *key;
    RbGuiRunKind kind;
    const char *getter;
    const WCHAR *suffix;
} RbGuiRunKey;

/* Use the prepared-run contract's whole-line token groups. The run byte
 * stream itself is passed unchanged to the two original option readers. */
static const RbGuiRunKey g_owned_gui_run_settings[] = {
    {"Start Day Offset"}, {"Start Time"}, {"Stop Day Offset"}, {"Stop Time"},
    {"Break Day Offset"}, {"Break Time"}, {"Step"}, {"Time Ratio"},
    {"Adhesion Outside"}, {"Adhesion Tunnel"}, {"Delay Scenario"}, {"Mean Delay"},
    {"Performance"}, {"Multithreaded", RB_GUI_RUN_THREADS}, {"Keep Occupations"},
    {"Optimize Dispatching"}, {"Show Train ID"}, {"Show Train Descr."},
    {"Show Train Delay"}, {"Show Train"}, {"Label Size"}, {"Delay Format"},
    {"Show Current Time"}, {"Show Messages"}, {"Show Instruments"},
    {"Output Train Diagram"}, {"Output Timetable (Text)"},
    {"Output Distance/Time Rev. Dir."}, {"Output Distance/Time"},
    {"Output Speed/Distance Rev. Dir."}, {"Output Speed/Distance"}, {"Output Speed/Time"},
    {"Output Acc./Distance"}, {"Output Acc./Time"}, {"Output Tract.Effort/Dist."},
    {"Output Resistance/Dist."}, {"Power/Dist. & Energy/Dist."},
    {"Output Time/Dist./Speed/Power"}, {"Output Braking Actions"}, {"Output Route Occ."},
    {"Output Instruments"}, {"Output Altitude, Gradient & Radius"},
    {"Output Station- & Signalpositions"}, {"Output Messages (Text)"},
    {"Output Course & Station Statistics"}, {"Output Timetable & Delay Statistics"},
    {"Output Simulation Protocol"}
};

static const RbGuiRunKey g_owned_gui_run_preferences[] = {
    {"DestInfoFile", RB_GUI_RUN_CATALOG, "destInfoFileName", L".dest"},
    {"DepotFile", RB_GUI_RUN_CATALOG, "depotFileName", L".depot"},
    {"TrainFile", RB_GUI_RUN_CATALOG, "trainFileName", L".trains"},
    {"CourseFile", RB_GUI_RUN_CATALOG, "courseFileName", L".courses"},
    {"StationFile", RB_GUI_RUN_CATALOG, "stationFileName", L".stations"},
    {"TimetableFile", RB_GUI_RUN_CATALOG, "timetableFileName", L".timetable"},
    {"OutputPath", RB_GUI_RUN_OUTPUT, "outputPath", NULL},
    {"TrainType", RB_GUI_RUN_TRAIN_TYPE},
    {"Use Curve Resistance"}, {"Use Switch Time and Route Res. Time"},
    {"Communication Period"}, {"Optimization Period"}, {"Optimize Train Sequence"},
    {"Safety Margin"}
};

static const RbGuiRunKey g_owned_gui_run_documents[] = {
    {"Infrastructure Document", RB_GUI_RUN_WORKSHEET, NULL, L".opentrack"},
    {"Train Diagram Document", RB_GUI_RUN_CORRIDOR, NULL, L".otsimcor"},
    {"Incident", RB_GUI_RUN_INCIDENT}
};

typedef struct {
    WCHAR path[RB_MAX_PATH_LEN];
    HANDLE lock;
    const RbGuiRunKey *key;
    char sha[65];
} RbGuiRunFile;

typedef struct {
    RbGuiRunKind kind;
    const char *value;
    const RbGuiRunFile *file;
    Id incident;
} RbGuiRunAction;

typedef struct {
    Id controller;
    Id sim_controller;
    WCHAR project[RB_MAX_PATH_LEN];
    WCHAR evidence[RB_MAX_PATH_LEN];
    WCHAR output[RB_MAX_PATH_LEN];
    WCHAR runfile[RB_MAX_PATH_LEN];
    HANDLE output_lock;
    char *bytes;
    unsigned long total_bytes;
    RbGuiRunFile files[RB_GUI_RUN_FILE_LIMIT];
    unsigned file_count;
    unsigned worksheet_count;
    unsigned corridor_count;
    unsigned incident_count;
    RbGuiRunAction actions[RB_GUI_RUN_FILE_LIMIT + RB_GUI_RUN_INCIDENT_LIMIT];
    unsigned action_count;
    int imported;
} RbGuiRunImport;

static const char *g_owned_gui_run_import_stage;

static int owned_gui_run_project(RbGuiRunImport *job)
{
    WCHAR candidate[RB_MAX_PATH_LEN], *slash;
    char ansi[RB_MAX_PATH_LEN], error[80];
    if (!rb_policy_utf8_to_wide_and_ansi(g_gui_runfile, job->runfile, RB_MAX_PATH_LEN,
                                        ansi, sizeof(ansi), error, sizeof(error))) return 0;
    wcscpy_s(candidate, RB_MAX_PATH_LEN, job->runfile);
    slash = wcsrchr(candidate, L'\\');
    if (!slash) return 0;
    *slash = 0;
    if (_wcsicmp(candidate, g_observe_root)) return 0;
    while ((slash = wcsrchr(candidate, L'\\')) != NULL && slash > candidate + 2) {
        if (!_wcsicmp(slash, L"\\project")) {
            WCHAR trial[RB_MAX_PATH_LEN], *trial_name, *runs_name;
            size_t trial_len = (size_t)(slash - candidate);
            wcsncpy_s(trial, RB_MAX_PATH_LEN, candidate, trial_len);
            trial_name = wcsrchr(trial, L'\\');
            if (!trial_name || trial_name <= trial + 2) return 0;
            *trial_name = 0;
            runs_name = wcsrchr(trial, L'\\');
            if (runs_name && !_wcsicmp(runs_name, L"\\runs")) {
                WCHAR *part;
                int in_workspace = 0;
                for (part = trial + 2; (part = wcschr(part, L'\\')) != NULL; ++part) {
                    if (!_wcsnicmp(part, L"\\OTAI\\workspaces\\", 17u) &&
                        part + 17u < runs_name) {
                        in_workspace = 1;
                        break;
                    }
                }
                if (job->project[0] || !in_workspace) return 0;
                wcscpy_s(job->project, RB_MAX_PATH_LEN, candidate);
                if (_snwprintf_s(job->evidence, RB_MAX_PATH_LEN, _TRUNCATE,
                                 L"%.*ls\\evidence\\inputs", (int)trial_len, candidate) < 0 ||
                    _snwprintf_s(job->output, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\output", candidate) < 0) return 0;
            }
        }
        *slash = 0;
    }
    return job->project[0] && live_plain_path(job->project, 1) && live_plain_path(job->evidence, 1);
}

static HANDLE owned_gui_run_lock(const WCHAR *path, int directory)
{
    WCHAR final_path[RB_MAX_PATH_LEN + 4];
    BY_HANDLE_FILE_INFORMATION info;
    DWORD length;
    HANDLE lock;
    if (!live_plain_path(path, 1)) return INVALID_HANDLE_VALUE;
    lock = CreateFileW(path, directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                       directory ? FILE_SHARE_READ | FILE_SHARE_WRITE : FILE_SHARE_READ,
                       NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT |
                       (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0u), NULL);
    if (lock == INVALID_HANDLE_VALUE) return lock;
    length = GetFinalPathNameByHandleW(lock, final_path, _countof(final_path), FILE_NAME_NORMALIZED);
    if (length >= _countof(final_path) || length < 7u || wcsncmp(final_path, L"\\\\?\\", 4) ||
        _wcsicmp(path, final_path + 4) || !GetFileInformationByHandle(lock, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        !!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != directory) {
        CloseHandle(lock);
        return INVALID_HANDLE_VALUE;
    }
    return lock;
}

static int owned_gui_run_output_is_empty(const WCHAR *path)
{
    WCHAR pattern[RB_MAX_PATH_LEN];
    WIN32_FIND_DATAW entry;
    HANDLE search;
    int empty = 1;
    if (_snwprintf_s(pattern, _countof(pattern), _TRUNCATE, L"%ls\\*", path) < 0) return 0;
    search = FindFirstFileW(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
    do {
        if (wcscmp(entry.cFileName, L".") && wcscmp(entry.cFileName, L"..")) {
            empty = 0;
            break;
        }
    } while (FindNextFileW(search, &entry));
    if (empty && GetLastError() != ERROR_NO_MORE_FILES) empty = 0;
    FindClose(search);
    return empty;
}

static int owned_gui_run_append_file(RbGuiRunImport *job, const WCHAR *path, const RbGuiRunKey *key)
{
    WCHAR snapshot[RB_MAX_PATH_LEN];
    char snapshot_sha[65];
    LARGE_INTEGER size;
    size_t root_len = wcslen(job->project);
    size_t output_len = wcslen(job->output);
    unsigned i;
    RbGuiRunFile *entry;
    HANDLE snapshot_lock;
    int matches;
    if (job->file_count == RB_GUI_RUN_FILE_LIMIT || _wcsnicmp(path, job->project, root_len) ||
        path[root_len] != L'\\' ||
        (!_wcsnicmp(path, job->output, output_len) && (!path[output_len] || path[output_len] == L'\\'))) return 0;
    for (i = 0; i < job->file_count; ++i) {
        if (!_wcsicmp(job->files[i].path, path)) return 0;
    }
    entry = &job->files[job->file_count];
    entry->lock = owned_gui_run_lock(path, 0);
    if (entry->lock == INVALID_HANDLE_VALUE) return 0;
    ++job->file_count;
    entry->key = key;
    wcscpy_s(entry->path, RB_MAX_PATH_LEN, path);
    if (!GetFileSizeEx(entry->lock, &size) || size.QuadPart <= 0 ||
        size.QuadPart > (LONGLONG)(key ? RB_GUI_RUN_MEMBER_BYTES : RB_GUI_RUN_BYTES) ||
        size.QuadPart > (LONGLONG)(RB_GUI_RUN_PROJECT_BYTES - job->total_bytes) ||
        _snwprintf_s(snapshot, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls%ls", job->evidence, path + root_len) < 0) return 0;
    job->total_bytes += (unsigned long)size.QuadPart;
    snapshot_lock = owned_gui_run_lock(snapshot, 0);
    if (snapshot_lock == INVALID_HANDLE_VALUE) return 0;
    matches = rb_hash_file(path, entry->sha) && rb_hash_file(snapshot, snapshot_sha) &&
              !strcmp(entry->sha, snapshot_sha);
    CloseHandle(snapshot_lock);
    return matches;
}

static int owned_gui_run_match_group(const char *line, size_t key_len, const RbGuiRunKey *keys,
                                     size_t count, const RbGuiRunKey **selected, BYTE *seen)
{
    size_t index;
    for (index = 0; index < count; ++index) {
        const RbGuiRunKey *key = &keys[index];
        if (!strstr(line, key->key)) continue;
        if (*selected || key_len != strlen(key->key) || memcmp(line, key->key, key_len) ||
            (seen[index] && key->kind != RB_GUI_RUN_TRAIN_TYPE && key->kind != RB_GUI_RUN_WORKSHEET &&
             key->kind != RB_GUI_RUN_CORRIDOR && key->kind != RB_GUI_RUN_INCIDENT)) return 0;
        *selected = key;
        seen[index] = 1;
        break;
    }
    return 1;
}

static int owned_gui_run_load_records(RbGuiRunImport *job)
{
    BYTE settings_seen[_countof(g_owned_gui_run_settings)] = {0};
    BYTE preferences_seen[_countof(g_owned_gui_run_preferences)] = {0};
    BYTE documents_seen[_countof(g_owned_gui_run_documents)] = {0};
    DWORD size = (DWORD)job->total_bytes, read = 0;
    char *line, *end;
    unsigned i;
    job->bytes = (char *)malloc(size + 1u);
    if (!job->bytes || !ReadFile(job->files[0].lock, job->bytes, size, &read, NULL) ||
        size != read || job->bytes[size - 1u] != '\n') return 0;
    end = job->bytes + size;
    *end = 0;
    for (line = job->bytes; line < end;) {
        char *next = (char *)memchr(line, '\n', (size_t)(end - line));
        char *finish, *separator, *value;
        const RbGuiRunKey *key = NULL;
        WCHAR path[RB_MAX_PATH_LEN];
        char ansi[RB_MAX_PATH_LEN], error[80];
        if (!next || next - line >= 1023) return 0;
        finish = next > line && next[-1] == '\r' ? next - 1 : next;
        for (value = line; value < finish; ++value) {
            if ((unsigned char)*value < 32u || (unsigned char)*value > 127u) return 0;
        }
        *finish = 0;
        if (*line && !(line[0] == '/' && line[1] == '/')) {
            separator = strchr(line, '#');
            value = separator ? separator + 1 : NULL;
            if (!value || finish - value < 2 || finish[-1] != '#' || *value == ' ' ||
                finish[-2] == ' ' || strpbrk(value, "%$") || strchr(value, '#') != finish - 1 ||
                strstr(line, "Document Set Name") || strstr(line, "Document Set Document") ||
                !owned_gui_run_match_group(line, (size_t)(separator - line), g_owned_gui_run_settings,
                                           _countof(g_owned_gui_run_settings), &key, settings_seen) ||
                !owned_gui_run_match_group(line, (size_t)(separator - line), g_owned_gui_run_preferences,
                                           _countof(g_owned_gui_run_preferences), &key, preferences_seen) ||
                !owned_gui_run_match_group(line, (size_t)(separator - line), g_owned_gui_run_documents,
                                           _countof(g_owned_gui_run_documents), &key, documents_seen) || !key) return 0;
            finish[-1] = 0;
            if (key->kind == RB_GUI_RUN_THREADS && strcmp(value, "1")) return 0;
            if (key->kind >= RB_GUI_RUN_CATALOG && key->kind <= RB_GUI_RUN_CORRIDOR) {
                if (!rb_policy_utf8_to_wide_and_ansi(value, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                                     error, sizeof(error))) return 0;
                if (key->kind == RB_GUI_RUN_OUTPUT) {
                    if (_wcsicmp(path, job->output)) return 0;
                } else {
                    const WCHAR *suffix = wcsrchr(path, L'.');
                    if (!suffix || wcscmp(suffix, key->suffix) || !owned_gui_run_append_file(job, path, key)) return 0;
                }
            }
            if (key->kind == RB_GUI_RUN_WORKSHEET || key->kind == RB_GUI_RUN_CORRIDOR ||
                key->kind == RB_GUI_RUN_INCIDENT) {
                RbGuiRunAction *action;
                if (key->kind == RB_GUI_RUN_WORKSHEET && ++job->worksheet_count > RB_GUI_IMPORTED_DOCUMENT_LIMIT) return 0;
                if (key->kind == RB_GUI_RUN_CORRIDOR) ++job->corridor_count;
                if (key->kind == RB_GUI_RUN_INCIDENT && ++job->incident_count > RB_GUI_RUN_INCIDENT_LIMIT) return 0;
                action = &job->actions[job->action_count++];
                action->kind = key->kind;
                action->value = value;
                if (key->kind != RB_GUI_RUN_INCIDENT) action->file = &job->files[job->file_count - 1u];
            }
        }
        line = next + 1;
    }
    for (i = 0; i <= 7u; ++i) {
        if (!preferences_seen[i]) return 0;
    }
    return settings_seen[0] && settings_seen[1] && settings_seen[2] && settings_seen[3] &&
           settings_seen[6] && settings_seen[13] && job->worksheet_count != 0;
}

static int owned_gui_run_live_path(Id native_path, const WCHAR *expected)
{
    WCHAR actual[RB_MAX_PATH_LEN];
    char path[RB_MAX_PATH_LEN], ansi[RB_MAX_PATH_LEN], error[80];
    read_nsstring_utf8(native_path, path, sizeof(path));
    return rb_policy_utf8_to_wide_and_ansi(path, actual, RB_MAX_PATH_LEN,
                                           ansi, sizeof(ansi), error, sizeof(error)) && !_wcsicmp(actual, expected);
}

static Id owned_gui_run_incidents(Id course_controller)
{
    Id courses = SEND0(course_controller, "courseList");
    if (!observe_exact_class(courses, g_lookup("OTCourseList"))) return NULL;
    return SEND0(courses, "incidentArray");
}

static int owned_gui_run_bind_incidents(RbGuiRunImport *job, Id incidents)
{
    unsigned i, j, count = incidents ? UINT0(incidents, "count") : 0u;
    if (count < job->incident_count || count > RB_GUI_RUN_INCIDENT_LIMIT) return 0;
    for (i = 0; i < job->action_count; ++i) {
        RbGuiRunAction *action = &job->actions[i];
        Id name;
        if (action->kind != RB_GUI_RUN_INCIDENT) continue;
        name = make_nsstring_ansi(action->value);
        if (!name) return 0;
        for (j = 0; j < count; ++j) {
            Id incident = AT(incidents, j);
            if (!observe_exact_class(incident, g_lookup("OTIncident"))) return 0;
            if (!CHAR1(SEND0(incident, "incidentName"), "isEqualToString:", name)) continue;
            if (action->incident) return 0;
            action->incident = incident;
        }
        if (!action->incident) return 0;
        for (j = 0; j < i; ++j) {
            if (job->actions[j].incident == action->incident) return 0;
        }
    }
    return 1;
}

static int owned_gui_run_verify_documents(RbGuiRunImport *job, Id corridors)
{
    Id worksheets = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i, j, count = 0;
    if (!worksheets || UINT0(worksheets, "count") != job->worksheet_count ||
        (corridors ? UINT0(corridors, "count") : 0u) != job->corridor_count) return 0;
    for (i = 0; i < job->action_count; ++i) {
        const RbGuiRunAction *action = &job->actions[i];
        const RbGuiRunFile *file = action->file;
        if (action->kind == RB_GUI_RUN_WORKSHEET) {
            Id doc = observe_document(file->path);
            RbGuiImportedWorksheet *entry = &g_gui_imported_worksheets[count];
            if (!observe_exact_class(doc, g_lookup("OTDocument"))) return 0;
            entry->document = doc;
            wcscpy_s(entry->path, RB_MAX_PATH_LEN, file->path);
            strcpy_s(entry->source_sha256, sizeof(entry->source_sha256), file->sha);
            ++count;
        } else if (action->kind == RB_GUI_RUN_CORRIDOR) {
            unsigned matches = 0;
            for (j = 0; j < job->corridor_count; ++j) {
                Id doc = AT(corridors, j);
                if (observe_exact_class(doc, g_lookup("OTCorridorDocument")) &&
                    owned_gui_run_live_path(SEND0(doc, "docFileName"), file->path)) ++matches;
            }
            if (matches != 1u) return 0;
        }
    }
    return count == job->worksheet_count;
}

static void owned_gui_run_import_native(void *raw)
{
    RbGuiRunImport *job = (RbGuiRunImport *)raw;
    Id controller = job->controller;
    Id prefs = SEND0(controller, "preferencesController");
    Id ott = SEND0(controller, "oTTTimeTableController");
    Id sheet_list;
    Id corridors = SEND0(ott, "documents");
    Id runfile = make_nsstring_ansi(g_gui_runfile);
    Id course_controller = NULL, incidents = NULL;
    unsigned i, active = 0;
    g_owned_gui_run_import_stage = "Original launch controllers or document lists are unavailable";
    if (!runfile || !observe_exact_class(prefs, g_lookup("OTPreferencesController")) ||
        !observe_exact_class(job->sim_controller, g_lookup("OTSimController")) ||
        (job->corridor_count && !observe_exact_class(ott, g_lookup("OTTController"))) ||
        (corridors && UINT0(corridors, "count"))) return;
    dismiss_startup_empty_untitled_docs(controller);
    sheet_list = SEND0(g_lookup("OTDocument"), "documentList");
    if (g_alert_triggered || (sheet_list && UINT0(sheet_list, "count"))) return;

    g_owned_gui_run_import_stage = "Original RunFile reader did not bind the reviewed catalog and output paths";
    VOID1(prefs, "readPreferencesFromRunFile:", runfile);
    if (g_alert_triggered || !owned_gui_run_live_path(SEND0(prefs, "outputPath"), job->output)) return;
    for (i = 1; i < job->file_count; ++i) {
        const RbGuiRunFile *file = &job->files[i];
        if (file->key->getter && !owned_gui_run_live_path(SEND0(prefs, file->key->getter), file->path)) return;
    }
    g_owned_gui_run_import_stage = "Original catalog reload rejected the reviewed bindings";
    VOID0(controller, "readAllFiles");
    if (g_alert_triggered) return;
    if (job->incident_count) {
        g_owned_gui_run_import_stage = "The original course catalog did not resolve each requested incident uniquely";
        course_controller = SEND0(controller, "courseController");
        incidents = owned_gui_run_incidents(course_controller);
        if (!owned_gui_run_bind_incidents(job, incidents)) return;
    }

    g_owned_gui_run_import_stage = "Original worksheet, corridor or incident application failed";
    for (i = 0; i < job->action_count; ++i) {
        const RbGuiRunAction *action = &job->actions[i];
        Id name = make_nsstring_ansi(action->value);
        if (!name) return;
        if (action->kind == RB_GUI_RUN_INCIDENT) {
            if (!active++) VOID0(course_controller, "unuseAllIncidents");
            VOID1(course_controller, "useIncidentWithName:", name);
            if (!CHAR0(action->incident, "use")) return;
        } else if (!CHAR1(controller, "tryToOpenDocumentWithName:", name)) return;
        if (g_alert_triggered) return;
    }
    if (incidents) {
        unsigned matched = 0, count = UINT0(incidents, "count");
        if (owned_gui_run_incidents(course_controller) != incidents) return;
        for (i = 0; i < count; ++i) {
            if (CHAR0(AT(incidents, i), "use")) ++matched;
        }
        if (matched != job->incident_count) return;
    }
    if (!owned_gui_run_verify_documents(job, SEND0(ott, "documents"))) return;

    g_owned_gui_run_import_stage = "Original non-script simulation settings were rejected";
    VOID1(controller, "simulation:", NULL);
    if (g_alert_triggered) return;
    VOID1(job->sim_controller, "readPreferencesFromExportedPreferencesFile:", runfile);
    if (g_alert_triggered) return;
    if (g_gui_ott_run) {
        Id inspector = SEND0(controller, "getDestInspector");
        if (!observe_exact_class(inspector, g_lookup("OTDestInspector"))) return;
        VOID0(inspector, "updateDestList");
        if (g_alert_triggered) return;
    }
    job->imported = 1;
}

static int import_owned_gui_run(Id controller, Id sim_controller)
{
    RbGuiRunImport *job;
    unsigned i;
    int ok = 0;
    g_owned_gui_run_import_stage = "The owned run or its frozen input bindings are invalid";
    if (!g_gui_runfile[0] || !g_observe_root[0] ||
        !observe_exact_class(controller, g_lookup("OTController")) ||
        CHAR0(controller, "scriptInitOrScriptMode")) return 0;
    job = (RbGuiRunImport *)calloc(1, sizeof(*job));
    if (!job) return 0;
    job->controller = controller;
    job->sim_controller = sim_controller;
    job->output_lock = INVALID_HANDLE_VALUE;
    __try {
        if (!owned_gui_run_project(job) || !owned_gui_run_append_file(job, job->runfile, NULL) ||
            !owned_gui_run_load_records(job)) __leave;
        job->output_lock = owned_gui_run_lock(job->output, 1);
        if (job->output_lock == INVALID_HANDLE_VALUE || !owned_gui_run_output_is_empty(job->output) ||
            rb_exception_invoke(owned_gui_run_import_native, job, NULL) != 1 || !job->imported) __leave;
        wcscpy_s(g_observe_root, RB_MAX_PATH_LEN, job->project);
        g_gui_imported_worksheet_count = job->worksheet_count;
        g_owned_gui_run_import_stage = NULL;
        ok = 1;
    } __finally {
        if (job->output_lock != INVALID_HANDLE_VALUE) CloseHandle(job->output_lock);
        for (i = 0; i < job->file_count; ++i) CloseHandle(job->files[i].lock);
        free(job->bytes);
        free(job);
    }
    return ok;
}
