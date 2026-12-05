/* Stock Treno Course XML body, with an isolated fresh destination and cold structural readback. */
#define RB_TRENO_MAX_COURSES 16000u
#define RB_TRENO_MAX_ITINERARIES 128u
#define RB_TRENO_XML_LINE 8192u
#define RB_TRENO_PATH_TEXT (4u * RB_MAX_PATH_LEN)
#define RB_TRENO_NAME_TEXT (4u * RB_MAX_NAME_LEN + 1u)

static const char g_treno_header[] = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\r\n"
                                     "<!DOCTYPE treno SYSTEM \"treno.dtd\">\r\n<treno>\r\n";
static const char g_treno_footer[] = "</treno>\r\n";

typedef struct {
    RbExecCtx *ctx;
    RbExportDbRun sources;
    Id app, output_controller, courses, timetable;
    Id course_root, timetable_root, stage_name;
    HANDLE staged_read;
    const char *output, *expected[4];
    WCHAR target[RB_MAX_PATH_LEN], stage_directory[RB_MAX_PATH_LEN], stage[RB_MAX_PATH_LEN];
    char retained_stage[RB_TRENO_PATH_TEXT], output_sha[65], alert[192];
    unsigned course_count, itineraries, distributions;
    int export, actual_writer, verified, published;
    const char *status;
} RbTrenoCourses;

static unsigned g_treno_stage_number;

static int treno_course_source(RbTrenoCourses *job, unsigned index, const WCHAR *suffix)
{
    RbExportDbEntry *source = &job->sources.db[index];
    const RbExportDbSpec *spec = &g_export_db_spec[index];
    Id pathname = SEND0(job->sources.preferences, spec->preference);
    char ansi[RB_MAX_PATH_LEN], error[96];
    source->spec = spec;
    read_nsstring_utf8(pathname, source->source_path, sizeof(source->source_path));
    if (!rb_policy_utf8_to_wide_and_ansi(source->source_path, source->source, RB_MAX_PATH_LEN,
                                        ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(source->source, suffix) || !export_db_lock_source(source)) return 0;
    source->controller = export_db_controller(job->app, spec);
    source->root = export_db_root(source->controller, spec);
    return source->controller && source->root && export_db_live_digest(&job->sources, source->root, source->live_sha);
}

static int treno_course_idle(Id app)
{
    Id simulation = active_simulation();
    int state = simulation ? observe_state(simulation) : 0;
    return (state == 0 || state == 3) && get_controller() == app;
}

static int treno_course_bind(RbTrenoCourses *job)
{
    unsigned i;
    Class course_class = g_lookup("OTCourse");
    job->app = get_controller();
    job->sources.app = job->app;
    job->sources.preferences = SEND0(job->app, "preferencesController");
    job->sources.archiver = g_lookup("NSArchiver");
    job->output_controller = SEND0(job->app, "outputController");
    if (!job->app || !treno_course_idle(job->app) ||
        !observe_exact_class(job->sources.preferences, g_lookup("OTPreferencesController")) ||
        !observe_exact_class(job->output_controller, g_lookup("OTOutputController")) ||
        !treno_course_source(job, 2u, L".courses") || !treno_course_source(job, 3u, L".timetable")) return 0;
    job->courses = job->sources.db[2].controller;
    job->course_root = job->sources.db[2].root;
    job->timetable = job->sources.db[3].controller;
    job->timetable_root = job->sources.db[3].root;
    if (!observe_exact_class(job->course_root, g_lookup("OTCourseList"))) return 0;
    job->course_count = UINT0(job->course_root, "count");
    if (job->course_count > RB_TRENO_MAX_COURSES || !course_class) return 0;
    for (i = 0; i < job->course_count; ++i) {
        Id course = AT(job->course_root, i), name, itineraries, distribution;
        unsigned count;
        if (!observe_exact_class(course, course_class)) return 0;
        name = SEND0(course, "courseID");
        itineraries = SEND0(course, "destNameArray");
        if (!name || !UINT0(name, "length")) return 0;
        count = UINT0(itineraries, "count");
        if (count > RB_TRENO_MAX_ITINERARIES) return 0;
        job->itineraries += count;
        distribution = SEND1(job->timetable, "firstDistributionNameForCourseID:", name);
        if (UINT0(distribution, "length")) ++job->distributions;
    }
    return 1;
}

static int treno_expected_names(const RbTrenoCourses *job)
{
    return !strcmp(job->expected[0], job->sources.db[2].source_sha) &&
           !strcmp(job->expected[1], job->sources.db[2].live_sha) &&
           !strcmp(job->expected[2], job->sources.db[3].source_sha) &&
           !strcmp(job->expected[3], job->sources.db[3].live_sha);
}

static int treno_course_sources_unchanged(RbTrenoCourses *job)
{
    unsigned i;
    char sha[65];
    if (!treno_course_idle(job->app) || SEND0(job->app, "outputController") != job->output_controller ||
        SEND0(job->app, "preferencesController") != job->sources.preferences) return 0;
    for (i = 2u; i <= 3u; ++i) {
        const RbExportDbEntry *entry = &job->sources.db[i];
        Id current = export_db_controller(job->app, entry->spec);
        char uri[RB_TRENO_PATH_TEXT];
        read_nsstring_utf8(SEND0(job->sources.preferences, entry->spec->preference), uri, sizeof(uri));
        if (strcmp(uri, entry->source_path) || current != entry->controller ||
            export_db_root(current, entry->spec) != entry->root ||
            !live_regular_digest(entry->source, sha) || strcmp(sha, entry->source_sha) ||
            !export_db_live_digest(&job->sources, entry->root, sha) || strcmp(sha, entry->live_sha)) return 0;
    }
    return 1;
}

static int treno_write_bytes(HANDLE file, const char *bytes, DWORD length)
{
    DWORD written;
    return WriteFile(file, bytes, length, &written, NULL) && written == length;
}

static int treno_course_stage(RbTrenoCourses *job)
{
    WCHAR *slash, parent[RB_MAX_PATH_LEN], roundtrip[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[96];
    HANDLE stage;
    unsigned count;
    if (!rb_policy_validate_fresh_save_path(&g_policy, job->output, job->target, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->target, L".xml") || !live_plain_path(job->target, 0)) return 0;
    wcsncpy_s(parent, RB_MAX_PATH_LEN, job->target, _TRUNCATE);
    slash = wcsrchr(parent, L'\\');
    if (!slash) return 0;
    slash[1] = 0;
    for (count = 0; count < 32u; ++count) {
        if (_snwprintf_s(job->stage_directory, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls.otr-treno-%lu-%u",
                          parent, GetCurrentProcessId(), ++g_treno_stage_number) < 0) return 0;
        if (CreateDirectoryW(job->stage_directory, NULL)) break;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    if (count == 32u) return 0;
    if (_snwprintf_s(job->stage, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Courses.xml", job->stage_directory) < 0 ||
        !WideCharToMultiByte(CP_UTF8, 0, job->stage, -1, job->retained_stage,
                             (int)sizeof(job->retained_stage), NULL, NULL) ||
        !rb_policy_utf8_to_wide_and_ansi(job->retained_stage, roundtrip, RB_MAX_PATH_LEN,
                                        ansi, sizeof(ansi), error, sizeof(error)) ||
        _wcsicmp(roundtrip, job->stage) || !live_plain_path(job->stage, 0)) return 0;
    job->stage_name = make_nsstring_ansi(ansi);
    if (!job->stage_name) return 0;
    stage = CreateFileW(job->stage, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (stage == INVALID_HANDLE_VALUE) return 0;
    count = (unsigned)(treno_write_bytes(stage, g_treno_header, (DWORD)(sizeof(g_treno_header) - 1u)) &&
                       FlushFileBuffers(stage));
    CloseHandle(stage);
    return count != 0;
}

static int treno_xml_codepoint(unsigned long code, char result[4])
{
    if (!code || code > 0x10fffful || (code >= 0xd800u && code <= 0xdfffu) ||
        (code < 0x20u && code != 9u && code != 10u && code != 13u) ||
        code == 0xfffeu || code == 0xffffu) return 0;
    if (code <= 0x7fu) {
        result[0] = (char)code;
        return 1;
    }
    if (code <= 0x7ffu) {
        result[0] = (char)(0xc0u | (code >> 6));
        result[1] = (char)(0x80u | (code & 0x3fu));
        return 2;
    }
    if (code <= 0xffffu) {
        result[0] = (char)(0xe0u | (code >> 12));
        result[1] = (char)(0x80u | ((code >> 6) & 0x3fu));
        result[2] = (char)(0x80u | (code & 0x3fu));
        return 3;
    }
    result[0] = (char)(0xf0u | (code >> 18));
    result[1] = (char)(0x80u | ((code >> 12) & 0x3fu));
    result[2] = (char)(0x80u | ((code >> 6) & 0x3fu));
    result[3] = (char)(0x80u | (code & 0x3fu));
    return 4;
}

static int treno_xml_reference(const char **text, char decoded[4])
{
    const char *p = *text + 1, *end = strchr(p, ';');
    size_t length;
    unsigned long character;
    if (!end || end - p > 16) return 0;
    length = (size_t)(end - p);
    if (length == 3u && !memcmp(p, "amp", 3u)) character = '&';
    else if (length == 4u && !memcmp(p, "quot", 4u)) character = '"';
    else if (length == 4u && !memcmp(p, "apos", 4u)) character = '\'';
    else if (length == 2u && !memcmp(p, "lt", 2u)) character = '<';
    else if (length == 2u && !memcmp(p, "gt", 2u)) character = '>';
    else if (*p == '#') {
        unsigned base = 10;
        ++p;
        if (*p == 'x') { ++p; base = 16; }
        if (p == end) return 0;
        character = 0;
        while (p < end) {
            unsigned digit;
            if (*p >= '0' && *p <= '9') digit = (unsigned)(*p - '0');
            else if (base == 16u && *p >= 'a' && *p <= 'f') digit = (unsigned)(*p - 'a') + 10u;
            else if (base == 16u && *p >= 'A' && *p <= 'F') digit = (unsigned)(*p - 'A') + 10u;
            else return 0;
            character = character * base + digit;
            if (character > 0x10fffful) return 0;
            ++p;
        }
    } else {
        return 0;
    }
    *text = end + 1;
    return treno_xml_codepoint(character, decoded);
}

static int treno_attribute_value(const char **text, char *output, size_t cap)
{
    const char *p = *text;
    size_t used = 0;
    if (*p++ != '"') return 0;
    while (*p && *p != '"') {
        char decoded[4];
        int length;
        if (*p == '&') {
            length = treno_xml_reference(&p, decoded);
            if (!length) return 0;
        } else {
            if ((unsigned char)*p < 0x20u || *p == '<') return 0;
            decoded[0] = *p++;
            length = 1;
        }
        if (output) {
            if (used + (size_t)length >= cap) return 0;
            memcpy(output + used, decoded, (size_t)length);
            used += (size_t)length;
        }
    }
    if (*p != '"') return 0;
    if (output) output[used] = '\0';
    *text = p + 1;
    return 1;
}

static int treno_attribute_id(const char *key, size_t size, int itinerary)
{
    static const char *const course_keys[] = {"courseID", "description", "comment", "kind", "train", "speedType",
                                               "entrySpeed", "onTimePerf", "delayedPerf", "routeReservation", "startDistribution"};
    static const char *const itinerary_keys[] = {"name", "priority"};
    const char *const *keys = itinerary ? itinerary_keys : course_keys;
    unsigned i, count = itinerary ? 2u : 11u;
    for (i = 0; i < count; ++i) {
        if (strlen(keys[i]) == size && !memcmp(key, keys[i], size)) return (int)i;
    }
    return -1;
}

static int treno_xml_attrs(const char *p, int itinerary, char name[RB_TRENO_NAME_TEXT],
                            char auxiliary[RB_TRENO_NAME_TEXT])
{
    unsigned seen = 0;
    char number[48];
    name[0] = auxiliary[0] = '\0';
    while (*p == ' ') {
        const char *key;
        char *output = NULL, *end;
        size_t cap = 0;
        int id;
        while (*p == ' ') ++p;
        key = p;
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')) ++p;
        if (p == key || *p != '=') return 0;
        id = treno_attribute_id(key, (size_t)(p - key), itinerary);
        if (id < 0 || (seen & (1u << (unsigned)id))) return 0;
        ++p;
        if (id == 0) { output = name; cap = RB_TRENO_NAME_TEXT; }
        else if ((itinerary && id == 1) || (!itinerary && id == 10)) {
            output = auxiliary; cap = RB_TRENO_NAME_TEXT;
        } else if (!itinerary && id >= 6 && id <= 8) {
            output = number; cap = sizeof(number);
        }
        if (!treno_attribute_value(&p, output, cap)) return 0;
        if (output == number) {
            double val = strtod(number, &end);
            if (end == number || *end || !isfinite(val)) return 0;
        }
        seen |= 1u << (unsigned)id;
    }
    return name[0] && (itinerary ? (seen == 3u && !strcmp(p, "/>")) :
                                     ((seen & 1023u) == 1023u && !strcmp(p, ">")));
}

typedef struct {
    RbTrenoCourses *job;
    unsigned phase, course_index, itinerary_index;
    Id course;
    int trafit;
} RbTrenoXmlRead;

static int treno_native_name_matches(Id original, const char *xml)
{
    char current[RB_TRENO_NAME_TEXT];
    if (!original || !UINT0(original, "length")) return !*xml;
    read_nsstring_utf8(original, current, sizeof(current));
    return *current && !strcmp(current, xml);
}

static int treno_xml_line(RbTrenoXmlRead *read, char *line)
{
    static const char *const treno_outer[] = {"<?xml version=\"1.0\" encoding=\"UTF-8\"?>",
                                             "<!DOCTYPE treno SYSTEM \"treno.dtd\">", "<treno>", "<courses>"};
    static const char *const trafit_outer[] = {"<?xml version=\"1.0\" encoding=\"UTF-8\"?>",
                                              "<!DOCTYPE trafit SYSTEM \"trafit.dtd\">", "<trafIT>", "<courses>"};
    const char *const *outer = read->trafit ? trafit_outer : treno_outer;
    char name[RB_TRENO_NAME_TEXT], auxiliary[RB_TRENO_NAME_TEXT];
    RbTrenoCourses *job = read->job;
    while (*line == '\t' || *line == ' ') ++line;
    if (!*line || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    if (read->phase < 4u) {
        if (strcmp(line, outer[read->phase])) return 0;
        ++read->phase;
        return 1;
    }
    if (read->phase >= 5u) {
        /* The Treno body writer leaves the root close to its caller. */
        if (!read->trafit || read->phase != 5u || strcmp(line, "</trafIT>")) return 0;
        read->phase = 6u;
        return 1;
    }
    if (!read->course) {
        Id course_id, distribution;
        if (!strcmp(line, "</courses>") && read->course_index == job->course_count) {
            read->phase = 5u;
            return 1;
        }
        if (read->course_index >= job->course_count || strncmp(line, "<course ", 8u) ||
            !treno_xml_attrs(line + 7, 0, name, auxiliary) ||
            (read->trafit && strstr(line, " startDistribution="))) return 0;
        read->course = AT(job->course_root, read->course_index);
        course_id = SEND0(read->course, "courseID");
        distribution = read->trafit ? NULL : SEND1(job->timetable, "firstDistributionNameForCourseID:", course_id);
        read->itinerary_index = 0;
        return treno_native_name_matches(course_id, name) && treno_native_name_matches(distribution, auxiliary);
    } else {
        Id itineraries = SEND0(read->course, "destNameArray");
        unsigned count = UINT0(itineraries, "count");
        char *end;
        long priority;
        if (!strcmp(line, "</course>") && read->itinerary_index == count) {
            ++read->course_index;
            read->course = NULL;
            return 1;
        }
        if (read->itinerary_index >= count || strncmp(line, "<itinerary ", 11u) ||
            !treno_xml_attrs(line + 10, 1, name, auxiliary) ||
            !treno_native_name_matches(AT(itineraries, read->itinerary_index), name)) return 0;
        priority = strtol(auxiliary, &end, 10);
        if (end == auxiliary || *end || priority != (long)(read->itinerary_index + 1u)) return 0;
        ++read->itinerary_index;
        return 1;
    }
}

static int treno_xml_read_stream(HANDLE file, RbTrenoXmlRead *read)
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
                if (!treno_xml_line(read, line)) return 0;
                used = 0;
            } else if (!byte || used + 1u >= sizeof(line)) {
                return 0;
            } else {
                line[used++] = (char)byte;
            }
        }
    }
    return !used && read->phase == (read->trafit ? 6u : 5u) &&
           !read->course && read->course_index == read->job->course_count;
}

static int treno_course_verify_file(RbTrenoCourses *job)
{
    RbTrenoXmlRead read = {0};
    HANDLE file;
    int ok;
    read.job = job;
    if (!live_plain_path(job->stage, 1)) return 0;
    file = CreateFileW(job->stage, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ, NULL,
                       OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    job->staged_read = file;
    ok = treno_xml_read_stream(file, &read) &&
         treno_write_bytes(file, g_treno_footer, (DWORD)(sizeof(g_treno_footer) - 1u)) && FlushFileBuffers(file);
    CloseHandle(file);
    job->staged_read = NULL;
    return ok && live_regular_digest(job->stage, job->output_sha);
}

static void treno_course_write_stock(void *raw)
{
    RbTrenoCourses *job = (RbTrenoCourses *)raw;
    if (live_plain_path(job->stage, 1)) {
        VOID1(job->output_controller, "addCourseDataTrenoToFileName:", job->stage_name);
        job->actual_writer = 1;
    }
}

static void treno_course_receipt(RbTrenoCourses *job)
{
    RbJsonBuf *out = &job->ctx->response;
    unsigned index;
    begin_ok_json(out, job->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, job->export ? "export" : "inspect");
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, job->status);
    rb_jbuf_key(out, "course_count", 1); rb_jbuf_uint(out, job->course_count);
    rb_jbuf_key(out, "itinerary_count", 1); rb_jbuf_uint(out, job->itineraries);
    rb_jbuf_key(out, "start_distribution_count", 1); rb_jbuf_uint(out, job->distributions);
    for (index = 2u; index <= 3u; ++index) {
        const RbExportDbEntry *entry = &job->sources.db[index];
        rb_jbuf_key(out, index == 2u ? "courses" : "timetable", 1);
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "path", 0); rb_jbuf_str(out, entry->source_path);
        rb_jbuf_key(out, "sha256", 1); rb_jbuf_str(out, entry->source_sha);
        rb_jbuf_key(out, "live_archive_sha256", 1); rb_jbuf_str(out, entry->live_sha);
        rb_jbuf_char(out, '}');
    }
    if (job->export) {
        rb_jbuf_key(out, "output_path", 1); rb_jbuf_str(out, job->output);
        rb_jbuf_key(out, "output_sha256", 1);
        if (*job->output_sha) rb_jbuf_str(out, job->output_sha); else rb_jbuf_null(out);
        rb_jbuf_key(out, "native_body_writer_completed", 1); rb_jbuf_bool(out, job->actual_writer);
        rb_jbuf_key(out, "native_identities_verified", 1); rb_jbuf_bool(out, job->verified);
        rb_jbuf_key(out, "published", 1); rb_jbuf_bool(out, job->published);
        rb_jbuf_key(out, "retained_stage", 1);
        if (*job->retained_stage && !job->published) rb_jbuf_str(out, job->retained_stage); else rb_jbuf_null(out);
        rb_jbuf_key(out, "native_alert", 1);
        if (*job->alert) rb_jbuf_str(out, job->alert); else rb_jbuf_null(out);
    }
    end_ok_json(out);
}

static void treno_course_dispatch(void *raw)
{
    RbTrenoCourses *job = (RbTrenoCourses *)raw;
    RbExecCtx *ctx = job->ctx;
    int invocation = -1;
    if (!treno_course_bind(job)) {
        write_error_json(&ctx->response, ctx->id_val, "TRENO_COURSES_UNBOUND",
                         "The original live course and timetable catalogs could not be bound");
        return;
    }
    if (!job->export) {
        job->status = "inspected";
        treno_course_receipt(job);
        return;
    }
    if (!treno_expected_names(job) || !CHAR0(job->app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "TRENO_COURSES_SOURCE_CHANGED",
                         "The approved original catalog and live archive identities, or save permission, differ");
        return;
    }
    if (!treno_course_stage(job)) {
        job->status = "staging_unverified";
        treno_course_receipt(job);
        return;
    }
    __try {
        invocation = rb_exception_invoke(treno_course_write_stock, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_alert_triggered) {
        strncpy_s(job->alert, sizeof(job->alert), g_alert_summary, _TRUNCATE);
        g_alert_triggered = 0;
    }
    job->verified = invocation == 1 && job->actual_writer && !*job->alert &&
                    treno_course_sources_unchanged(job) && treno_course_verify_file(job);
    if (!job->verified) {
        job->status = "native_xml_unverified";
    } else if (!live_plain_path(job->target, 0) || !MoveFileExW(job->stage, job->target, MOVEFILE_WRITE_THROUGH)) {
        job->status = "publication_unverified";
    } else {
        char digest[65];
        job->published = live_regular_digest(job->target, digest) && !strcmp(digest, job->output_sha);
        job->status = job->published ? "exported" : "publication_unverified";
        (void)RemoveDirectoryW(job->stage_directory); /* empty directory created solely for this output */
    }
    treno_course_receipt(job);
}

static void handle_native_treno_courses(RbExecCtx *ctx)
{
    static const char *const keys[] = {"courses_sha256", "courses_live_archive_sha256",
                                       "timetable_sha256", "timetable_live_archive_sha256"};
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *output = rb_json_as_string(rb_json_get(ctx->params, "output_path"));
    int export = action && !strcmp(action, "export"), invocation = -1;
    const char *expected[4];
    unsigned i;
    RbTrenoCourses *job;
    if (!ctx->params || !action ||
        (export ? (ctx->params->count != 6u || !output) : (strcmp(action, "inspect") || ctx->params->count != 1u))) {
        goto invalid;
    }
    for (i = 0; i < 4u; ++i) {
        expected[i] = rb_json_as_string(rb_json_get(ctx->params, keys[i]));
        if (export && !valid_sha256_text(expected[i])) goto invalid;
    }
    job = (RbTrenoCourses *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "TRENO_COURSES_UNAVAILABLE", "Treno export allocation failed");
        return;
    }
    job->ctx = ctx;
    job->export = export;
    job->output = output;
    memcpy((void *)job->expected, expected, sizeof(expected));
    __try {
        invocation = rb_exception_invoke((RbExceptionAction)treno_course_dispatch, job, NULL);
    } __finally {
        if (job->staged_read && job->staged_read != INVALID_HANDLE_VALUE) CloseHandle(job->staged_read);
        for (i = 2u; i <= 3u; ++i) {
            HANDLE lock = job->sources.db[i].source_lock;
            if (lock && lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        }
        HeapFree(GetProcessHeap(), 0, job);
    }
    if (invocation != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "TRENO_COURSES_RESULT_UNVERIFIED",
                         "Inspect the original source bindings and target before retrying");
    }
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use inspect, or export with the inspected disk and live archive hashes and a fresh XML target");
}
