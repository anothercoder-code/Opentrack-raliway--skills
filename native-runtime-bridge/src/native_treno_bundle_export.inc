/* Licensed stock Workflows > Export All Treno Data and its original XML. */
#define RB_TRENO_BUNDLE_DISTRIBUTIONS 4096u
#define RB_TRENO_BUNDLE_STEPS 65536u

typedef struct {
    RbTrenoNetworkExport network;
    RbTrafitSavePanel panel;
    RbOtMlState state;
    unsigned id, distribution_count, distribution_steps;
    UINT_PTR timer;
    HANDLE directory_lock;
    Id dest_inspector, distributions;
    int original_called, sources_verified, xml_verified;
    char expected[6][65], target_text[RB_TRENO_PATH_TEXT];
} RbTrenoBundleExport;

typedef struct {
    RbTrenoBundleExport *job;
    RbTrenoXmlRead courses;
    RbTrenoNetworkRead network;
    unsigned phase, distribution_index, step_index;
    Id distribution, intervals;
} RbTrenoBundleRead;

static const char *const g_treno_bundle_keys[] = {
    "courses_sha256", "courses_live_archive_sha256", "timetable_sha256",
    "timetable_live_archive_sha256", "dest_sha256", "dest_live_archive_sha256"
};

static RbTrenoBundleExport *g_treno_bundle_export;
static unsigned g_treno_bundle_next;

static int native_treno_bundle_export_pending(void)
{
    const RbTrenoBundleExport *job = g_treno_bundle_export;
    return job && (job->state == RB_OTML_QUEUED || job->state == RB_OTML_SAVE_PANEL);
}

static void treno_bundle_cleanup(RbTrenoBundleExport *job)
{
    RbTrenoNetworkExport *network = &job->network;
    unsigned i;
    for (i = 0; i < network->document_count; ++i) treno_import_close(&network->documents[i].lock);
    for (i = 2u; i <= 3u; ++i) treno_import_close(&network->io.sources.db[i].source_lock);
    treno_import_close(&network->io.sources.db[5].source_lock);
    treno_import_close(&job->directory_lock);
    if (network->paths) VOID0(network->paths, "release");
    if (network->itineraries) VOID0(network->itineraries, "release");
    network->paths = network->itineraries = NULL;
    if (*network->io.stage_directory) (void)RemoveDirectoryW(network->io.stage_directory);
}

static int treno_bundle_bind_dest(RbTrenoBundleExport *job)
{
    RbTrenoCourses *catalog = &job->network.io;
    RbExportDbEntry *entry = &catalog->sources.db[5];
    const RbExportDbSpec *spec = &g_export_db_spec[5];
    char ansi[RB_MAX_PATH_LEN], error[96];
    Id native_name = SEND0(catalog->sources.preferences, spec->preference);
    entry->spec = spec;
    job->dest_inspector = SEND0(catalog->app, "getDestInspector");
    if (!observe_exact_class(job->dest_inspector, g_lookup("OTDestInspector"))) return 0;
    entry->root = SEND0(job->dest_inspector, "destInfoList");
    if (!observe_exact_class(entry->root, g_lookup("OTDestInfoList"))) return 0;
    if (!save_all_read_path(native_name, entry->source_path, sizeof(entry->source_path)) ||
        !rb_policy_validate_open_path(entry->source_path, entry->source, RB_MAX_PATH_LEN,
            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(entry->source, L".dest") || !export_db_lock_source(entry) ||
        !save_all_existing_digest(entry->source, entry->source_sha)) return 0;
    return export_db_live_digest(&catalog->sources, entry->root, entry->live_sha);
}

static int treno_bundle_bind_distributions(RbTrenoBundleExport *job)
{
    Id bank = SEND0(job->network.io.course_root, "distributionArray");
    unsigned i, count;
    if (!bank || !CHAR1(bank, "isKindOfClass:", g_lookup("NSArray"))) return 0;
    count = UINT0(bank, "count");
    if (count > RB_TRENO_BUNDLE_DISTRIBUTIONS) return 0;
    for (i = 0; i < count; ++i) {
        Id row = AT(bank, i), intervals;
        unsigned n;
        if (!observe_exact_class(row, g_lookup("OTDistribution")) ||
            !UINT0(SEND0(row, "distributionName"), "length") ||
            !UINT0(SEND0(row, "distributionFunctionString"), "length")) return 0;
        intervals = SEND0(row, "delayIntervalArray");
        if (!observe_exact_class(intervals, g_lookup("OTDelayIntervalArray"))) return 0;
        n = UINT0(intervals, "count");
        if (n > RB_TRENO_BUNDLE_STEPS - job->distribution_steps) return 0;
        job->distribution_steps += n;
    }
    job->distribution_count = count;
    job->distributions = bank;
    return 1;
}

static int treno_bundle_sources_unchanged(RbTrenoBundleExport *job)
{
    RbTrenoCourses *catalog = &job->network.io;
    RbExportDbEntry *dest = &catalog->sources.db[5];
    char path[RB_EXPORT_DB_TEXT], digest[65];
    return CHAR0(catalog->app, "isLicensed") && CHAR0(catalog->app, "versionAllowsSaving") &&
           treno_course_sources_unchanged(catalog) && treno_network_documents_unchanged(&job->network) &&
           SEND0(catalog->course_root, "distributionArray") == job->distributions &&
           SEND0(catalog->app, "getDestInspector") == job->dest_inspector &&
           SEND0(job->dest_inspector, "destInfoList") == dest->root &&
           save_all_read_path(SEND0(catalog->sources.preferences, dest->spec->preference), path, sizeof(path)) &&
           !strcmp(path, dest->source_path) &&
           save_all_existing_digest(dest->source, digest) && !strcmp(digest, dest->source_sha) &&
           export_db_live_digest(&catalog->sources, dest->root, digest) && !strcmp(digest, dest->live_sha);
}

static int treno_bundle_stage(RbTrenoBundleExport *job)
{
    RbTrenoCourses *io = &job->network.io;
    WCHAR parent[RB_MAX_PATH_LEN], *leaf;
    char ansi[RB_MAX_PATH_LEN];
    unsigned attempt;
    BY_HANDLE_FILE_INFORMATION info;
    wcscpy_s(parent, _countof(parent), io->target);
    leaf = wcsrchr(parent, L'\\');
    if (!leaf) return 0;
    leaf[1] = 0;
    for (attempt = 0; attempt < 32u; ++attempt) {
        if (_snwprintf_s(io->stage_directory, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls.otr-treno-bundle-%lu-%u",
                         parent, GetCurrentProcessId(), ++g_treno_stage_number) < 0) return 0;
        if (CreateDirectoryW(io->stage_directory, NULL)) break;
        io->stage_directory[0] = 0;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    if (!*io->stage_directory) return 0;
    job->directory_lock = CreateFileW(io->stage_directory, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (job->directory_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(job->directory_lock, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    return _snwprintf_s(io->stage, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Treno.xml", io->stage_directory) >= 0 &&
           treno_import_path_text(io->stage, io->retained_stage, sizeof(io->retained_stage), ansi) &&
           treno_import_absent(io->stage);
}

/* The original C library emits one decimal place. Allow either tie result at
 * the rounding boundary since the bridge and OpenTrack use different CRTs. */
static int treno_bundle_decimal(const char *text, double original)
{
    const char *p = text;
    char *end;
    double value;
    if (*p == '-') ++p;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') ++p;
    if (*p++ != '.' || *p < '0' || *p > '9' || p[1]) return 0;
    value = strtod(text, &end);
    return !*end && isfinite(value) && isfinite(original) && fabs(value - original) <= 0.0500000001;
}

static int treno_bundle_course_line(const RbTrenoXmlRead *read, const char *line)
{
    static const char *const text_getters[] = {"courseID", "courseDescription", "courseComment", "courseKind",
                                              "trainName", "trainSpeedType"};
    static const char *const float_getters[] = {"enteringSpeed_kmh", "accelerationOnTimeFactor",
                                               "accelerationDelayFactor"};
    Id course, distribution;
    const char *p = line + 7;
    unsigned seen = 0;
    char value[RB_TRENO_XML_LINE];
    if (read->course_index >= read->job->course_count) return 0;
    course = AT(read->job->course_root, read->course_index);
    distribution = SEND1(read->job->timetable, "firstDistributionNameForCourseID:", SEND0(course, "courseID"));
    while (*p == ' ') {
        const char *key;
        int id;
        while (*p == ' ') ++p;
        key = p;
        while ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z')) ++p;
        if (p == key || *p != '=') return 0;
        id = treno_attribute_id(key, (size_t)(p - key), 0);
        ++p;
        if (id < 0 || (seen & (1u << (unsigned)id)) || !treno_attribute_value(&p, value, sizeof(value))) return 0;
        if ((unsigned)id < _countof(text_getters)) {
            if (!treno_native_name_matches(SEND0(course, text_getters[id]), value)) return 0;
        } else if (id <= 8) {
            double native_value = (double)FLOAT0(course, float_getters[id - 6]);
            if (id != 6) native_value *= 100.0;
            if (!treno_bundle_decimal(value, native_value)) return 0;
        } else if (!treno_native_name_matches(id == 9 ? SEND0(course, "resRelString") : distribution, value)) {
            return 0;
        }
        seen |= 1u << (unsigned)id;
    }
    return !strcmp(p, ">") && (seen & 1023u) == 1023u &&
           !!(seen & 1024u) == !!UINT0(distribution, "length");
}

static int treno_bundle_distribution_line(RbTrenoBundleRead *read, const char *line)
{
    if (!read->distribution) {
        char name[RB_TRENO_NAME_TEXT], function[RB_TRENO_NAME_TEXT];
        if (!strcmp(line, "</distributions>") && read->distribution_index == read->job->distribution_count) {
            read->phase++;
            return 1;
        }
        if (read->distribution_index >= read->job->distribution_count ||
            strncmp(line, "<distribution name=", 19u)) return 0;
        read->distribution = AT(read->job->distributions, read->distribution_index);
        read->intervals = SEND0(read->distribution, "delayIntervalArray");
        read->step_index = 0;
        line += 19;
        if (!treno_attribute_value(&line, name, sizeof(name)) || strncmp(line, " type=", 6u)) return 0;
        line += 6;
        return treno_attribute_value(&line, function, sizeof(function)) && !strcmp(line, ">") &&
               treno_native_name_matches(SEND0(read->distribution, "distributionName"), name) &&
               treno_native_name_matches(SEND0(read->distribution, "distributionFunctionString"), function);
    } else {
        static const char *const prefixes[] = {"<step from=", " to=", " percentage="};
        static const char *const getters[] = {"lowerTime_s", "upperTime_s", "percentage"};
        Id step;
        unsigned i, count = UINT0(read->intervals, "count");
        if (!strcmp(line, "</distribution>") && read->step_index == count) {
            read->distribution = read->intervals = NULL;
            ++read->distribution_index;
            return 1;
        }
        if (read->step_index >= count) return 0;
        step = AT(read->intervals, read->step_index++);
        if (!observe_exact_class(step, g_lookup("OTDelayInterval"))) return 0;
        for (i = 0; i < _countof(prefixes); ++i) {
            size_t length = strlen(prefixes[i]);
            char value[64];
            if (strncmp(line, prefixes[i], length)) return 0;
            line += length;
            if (!treno_attribute_value(&line, value, sizeof(value)) ||
                !treno_bundle_decimal(value, (double)FLOAT0(step, getters[i]))) return 0;
        }
        return !strcmp(line, "/>");
    }
}

static int treno_bundle_xml_line(RbTrenoBundleRead *read, char *line)
{
    while (*line == '\t' || *line == ' ') ++line;
    if (!*line || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    switch (read->phase) {
    case 0u:
        if (read->courses.phase == 4u && !read->courses.course && !strncmp(line, "<course ", 8u) &&
            !treno_bundle_course_line(&read->courses, line)) return 0;
        if (!treno_xml_line(&read->courses, line)) return 0;
        if (read->courses.phase == 5u) ++read->phase;
        return 1;
    case 1u:
        if (strcmp(line, "<distributions>")) return 0;
        ++read->phase;
        return 1;
    case 2u:
        return treno_bundle_distribution_line(read, line);
    case 3u:
        if (!treno_network_xml_line(&read->network, line)) return 0;
        if (read->network.phase == 7u) ++read->phase;
        return 1;
    case 4u:
        if (strcmp(line, "</treno>")) return 0;
        ++read->phase;
        return 1;
    default:
        return 0;
    }
}

static int treno_bundle_xml_stream(HANDLE file, RbTrenoBundleRead *read)
{
    BYTE buffer[8192];
    char line[RB_TRENO_XML_LINE];
    DWORD got, i;
    LARGE_INTEGER size;
    unsigned used = 0;
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 || size.QuadPart > (LONGLONG)RB_LIVE_ARCHIVE_MAX) return 0;
    for (;;) {
        if (!ReadFile(file, buffer, (DWORD)sizeof(buffer), &got, NULL)) return 0;
        if (!got) break;
        for (i = 0; i < got; ++i) {
            BYTE byte = buffer[i];
            if (byte == '\n') {
                if (used && line[used - 1u] == '\r') --used;
                line[used] = '\0';
                if (!treno_bundle_xml_line(read, line)) return 0;
                used = 0;
            } else if (!byte || used + 1u >= sizeof(line)) {
                return 0;
            } else {
                line[used++] = (char)byte;
            }
        }
    }
    return !used && read->phase == 5u && !read->courses.course &&
           read->courses.course_index == read->job->network.io.course_count &&
           !read->distribution && read->distribution_index == read->job->distribution_count &&
           !read->network.itinerary;
}

static int treno_bundle_validate_xml(RbTrenoBundleExport *job, char digest[65])
{
    RbTrenoBundleRead read = {0};
    RbTrenoCourses *io = &job->network.io;
    HANDLE file;
    int checked = 0;
    if (!live_plain_path(io->stage, 1)) return 0;
    read.job = job;
    read.courses.job = io;
    read.network.job = &job->network;
    read.network.phase = 3u;
    file = CreateFileW(io->stage, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    __try {
        checked = save_all_existing_digest(io->stage, digest) && treno_bundle_xml_stream(file, &read);
    } __finally {
        CloseHandle(file);
    }
    if (checked) job->network.itinerary_count = read.network.itinerary_index;
    return checked;
}

static void treno_bundle_run(void *raw)
{
    RbTrenoBundleExport *job = raw;
    RbTrenoCourses *io = &job->network.io;
    char digest[65];
    if (!treno_bundle_sources_unchanged(job) || !live_plain_path(io->stage, 0) ||
        !treno_import_absent(io->stage) || !treno_import_absent(io->target)) return;
    if (!trafit_panel_dispatch(&job->panel, job->id, io->stage, io->target, io->app,
                               "exportAllTrenoData:", &job->original_called)) return;
    job->sources_verified = treno_bundle_sources_unchanged(job);
    if (!job->sources_verified) return;
    if (treno_import_absent(io->stage)) {
        if (job->panel.decision != RB_OTML_PANEL_SAVE && treno_import_absent(io->target))
            job->state = RB_OTML_NO_OUTPUT;
        return;
    }
    if (job->panel.decision == RB_OTML_PANEL_CANCEL) return;
    job->xml_verified = treno_bundle_validate_xml(job, digest);
    if (!job->xml_verified || !live_plain_path(io->target, 0) || !treno_import_absent(io->target) ||
        !MoveFileExW(io->stage, io->target, MOVEFILE_WRITE_THROUGH) ||
        !save_all_existing_digest(io->target, io->output_sha) || strcmp(io->output_sha, digest)) return;
    job->state = RB_OTML_NATIVE_WRITTEN;
}

static VOID CALLBACK treno_bundle_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbTrenoBundleExport *job = g_treno_bundle_export;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (!job || job->state != RB_OTML_QUEUED || job->timer != timer) return;
    job->timer = 0;
    job->state = RB_OTML_SAVE_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(treno_bundle_run, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || job->state == RB_OTML_SAVE_PANEL) job->state = RB_OTML_UNVERIFIED;
    treno_bundle_cleanup(job);
}

static void treno_bundle_receipt(RbExecCtx *ctx, const RbTrenoBundleExport *job)
{
    static const unsigned catalog_indexes[] = {2u, 3u, 5u};
    const RbTrenoNetworkExport *network = &job->network;
    const RbTrenoCourses *io = &network->io;
    RbJsonBuf *out = &ctx->response;
    const char *status = job->id ? "native_export_unverified" : "inspected";
    unsigned i;
    switch (job->state) {
    case RB_OTML_QUEUED: status = "queued"; break;
    case RB_OTML_SAVE_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_OTML_NO_OUTPUT: status = "no_export_at_native_save_path"; break;
    case RB_OTML_NATIVE_WRITTEN: status = "exported"; break;
    default: break;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, status);
    rb_jbuf_key(out, "course_count", 1); rb_jbuf_uint(out, io->course_count);
    rb_jbuf_key(out, "course_itinerary_references", 1); rb_jbuf_uint(out, io->itineraries);
    rb_jbuf_key(out, "start_distribution_references", 1); rb_jbuf_uint(out, io->distributions);
    rb_jbuf_key(out, "distribution_count", 1); rb_jbuf_uint(out, job->distribution_count);
    rb_jbuf_key(out, "distribution_steps", 1); rb_jbuf_uint(out, job->distribution_steps);
    rb_jbuf_key(out, "worksheet_count", 1); rb_jbuf_uint(out, network->document_count);
    for (i = 0; i < _countof(catalog_indexes); ++i) {
        const RbExportDbEntry *entry = &io->sources.db[catalog_indexes[i]];
        rb_jbuf_key(out, entry->spec->family, 1);
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "path", 0); rb_jbuf_str(out, entry->source_path);
        export_db_put_string(out, "sha256", entry->source_sha);
        export_db_put_string(out, "live_archive_sha256", entry->live_sha);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_key(out, "documents", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < network->document_count; ++i) {
        const RbTrenoNetworkDocument *entry = &network->documents[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "doc_handle", 0); rb_jbuf_uint(out, entry->handle);
        export_db_put_string(out, "path", entry->path_text);
        export_db_put_string(out, "source_sha256", entry->sha);
        export_db_put_string(out, "documentname", entry->stem_text);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    if (job->id) {
        rb_jbuf_key(out, "job_id", 1); rb_jbuf_uint(out, job->id);
        export_db_put_string(out, "target_path", io->output);
        export_db_put_string(out, "native_save_path", io->retained_stage);
        rb_jbuf_key(out, "original_export_called", 1); rb_jbuf_bool(out, job->original_called);
        rb_jbuf_key(out, "sources_still_bound", 1); rb_jbuf_bool(out, job->sources_verified);
        rb_jbuf_key(out, "native_xml_verified", 1); rb_jbuf_bool(out, job->xml_verified);
        trafit_panel_receipt(out, &job->panel);
        export_db_put_string(out, "output_sha256", job->state == RB_OTML_NATIVE_WRITTEN ? io->output_sha : NULL);
        export_db_put_string(out, "retained_stage", job->state == RB_OTML_UNVERIFIED &&
                             GetFileAttributesW(io->stage) != INVALID_FILE_ATTRIBUTES ? io->retained_stage : NULL);
    }
    if (job->xml_verified) {
        rb_jbuf_key(out, "network_itinerary_count", 1); rb_jbuf_uint(out, network->itinerary_count);
        rb_jbuf_key(out, "network_path_count", 1); rb_jbuf_uint(out, network->path_count);
        rb_jbuf_key(out, "network_itinerary_path_references", 1); rb_jbuf_uint(out, network->references);
        rb_jbuf_key(out, "omitted_path_occurrences", 1); rb_jbuf_uint(out, network->skipped);
    }
    end_ok_json(out);
}

static int treno_bundle_bind(RbTrenoBundleExport *job, const RbJsonValue *documents)
{
    RbTrenoNetworkExport *network = &job->network;
    RbTrenoCourses *io = &network->io;
    if (!treno_course_bind(io) || !CHAR0(io->app, "isLicensed") || !CHAR0(io->app, "versionAllowsSaving")) return 0;
    network->app = io->app;
    return treno_network_open_docs(network, documents) && treno_network_live_lists(network) &&
           treno_bundle_bind_dest(job) && treno_bundle_bind_distributions(job) && treno_bundle_sources_unchanged(job);
}

static void handle_native_treno_bundle_export(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *documents = rb_json_get(ctx->params, "documents");
    const RbJsonValue *panel_value = rb_json_get(ctx->params, "panel_decision");
    const char *expected[_countof(g_treno_bundle_keys)];
    char ansi[RB_MAX_PATH_LEN], error[96];
    WCHAR checked[RB_MAX_PATH_LEN];
    RbTrenoBundleExport *job;
    RbTrenoCourses *io;
    RbOtMlPanelDecision decision;
    unsigned i;
    int id, start, finished = 0;
    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) || id < 1 ||
            !g_treno_bundle_export || (unsigned)id != g_treno_bundle_export->id) goto invalid;
        treno_bundle_receipt(ctx, g_treno_bundle_export);
        return;
    }
    if (native_treno_bundle_export_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "TRENO_BUNDLE_BUSY", "Finish the open original Save panel");
        return;
    }
    start = !strcmp(action, "start");
    if ((!start && (strcmp(action, "inspect") || panel_value)) ||
        ctx->params->count != (start ? 9u + (panel_value != NULL) : 2u) ||
        !trafit_panel_decision(panel_value, &decision) ||
        !documents || documents->type != RB_JSON_ARRAY || !documents->count || documents->count > RB_MAX_DOCS)
        goto invalid;
    if (start) {
        for (i = 0; i < _countof(expected); ++i) {
            expected[i] = rb_json_as_string(rb_json_get(ctx->params, g_treno_bundle_keys[i]));
            if (!valid_sha256_text(expected[i])) goto invalid;
        }
        if (!target || !rb_policy_validate_fresh_save_path(&g_policy, target, checked, RB_MAX_PATH_LEN,
                ansi, sizeof(ansi), error, sizeof(error)) ||
            !worksheet_file_suffix(checked, L".xml") || !live_plain_path(checked, 0) ||
            !treno_import_absent(checked) || strlen(target) >= sizeof(job->target_text)) goto invalid;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) goto unavailable;
    io = &job->network.io;
    __try {
        if (!treno_bundle_bind(job, documents)) __leave;
        if (!start) {
            treno_bundle_receipt(ctx, job);
            finished = 1;
            __leave;
        }
        wcscpy_s(io->target, _countof(io->target), checked);
        strcpy_s(job->target_text, sizeof(job->target_text), target);
        io->output = job->target_text;
        for (i = 0; i < _countof(expected); ++i) strcpy_s(job->expected[i], sizeof(job->expected[i]), expected[i]);
        for (i = 0; i < _countof(io->expected); ++i) io->expected[i] = job->expected[i];
        job->panel.decision = decision;
        if (!treno_expected_names(io) || strcmp(job->expected[4], io->sources.db[5].source_sha) ||
            strcmp(job->expected[5], io->sources.db[5].live_sha) || !treno_bundle_stage(job) ||
            !trafit_panel_prepare(&job->panel, io->stage, io->retained_stage)) __leave;
        job->id = g_treno_bundle_next >= 0x7ffffffeu ? 1u : g_treno_bundle_next + 1u;
        job->state = RB_OTML_QUEUED;
        job->timer = SetTimer(NULL, 0, USER_TIMER_MINIMUM, treno_bundle_timer);
        if (!job->timer) __leave;
        g_treno_bundle_next = job->id;
        if (g_treno_bundle_export) HeapFree(GetProcessHeap(), 0, g_treno_bundle_export);
        g_treno_bundle_export = job;
        treno_bundle_receipt(ctx, job);
        finished = 1;
    } __finally {
        if (g_treno_bundle_export != job) {
            treno_bundle_cleanup(job);
            HeapFree(GetProcessHeap(), 0, job);
        }
    }
    if (!finished) goto unavailable;
    return;

unavailable:
    write_error_json(&ctx->response, ctx->id_val, "TRENO_BUNDLE_SOURCE_UNAVAILABLE",
                     "Use an idle licensed session with every clean worksheet and exact live catalog bindings");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Supply each open worksheet in original order, and for start the six catalog hashes and a fresh XML target");
}
