/* Licensed stock Treno import with the original keep/remove confirmation. */
#define RB_TRENO_IMPORT_MAX 256u

typedef enum {
    RB_TRENO_IMPORT_QUEUED, RB_TRENO_IMPORT_WAITING, RB_TRENO_IMPORT_SAVED,
    RB_TRENO_IMPORT_UNVERIFIED
} RbTrenoImportState;

typedef struct {
    RbTrenoCourses catalog;
    RbTrenoImportState state;
    unsigned id, input_count, input_itineraries, held_count, prompt_count;
    UINT_PTR timer;
    int original_called, trafit, staged_xml_created, combined, keep_existing, prepared, prompt_matched;
    unsigned baseline_distributions, baseline_timetable_rows, linked_courses, input_distribution_count;
    Id distribution_array;
    Id distribution_names[RB_TRENO_IMPORT_MAX], course_distributions[RB_TRENO_IMPORT_MAX];
    Id timetable_rows[RB_TRENO_IMPORT_MAX], unlinked_distribution_names[RB_TRENO_IMPORT_MAX];
    HANDLE source_lock, directory_lock, stage_lock, stage_write;
    Id baseline[RB_TRENO_MAX_COURSES];
    BYTE baseline_present[RB_TRENO_MAX_COURSES];
    Id input_ids[RB_TRENO_IMPORT_MAX];
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN], directory[RB_MAX_PATH_LEN];
    WCHAR staged_xml[RB_MAX_PATH_LEN], staged_output[RB_MAX_PATH_LEN], staged_timetable[RB_MAX_PATH_LEN];
    WCHAR courses_output[RB_MAX_PATH_LEN], timetable_output[RB_MAX_PATH_LEN];
    char timetable_ansi[RB_MAX_PATH_LEN], timetable_sha[65];
    char courses_output_text[RB_TRENO_PATH_TEXT], timetable_output_text[RB_TRENO_PATH_TEXT];
    char staged_timetable_text[RB_TRENO_PATH_TEXT];
    char source_text[RB_TRENO_PATH_TEXT], target_text[RB_TRENO_PATH_TEXT];
    char staged_output_text[RB_TRENO_PATH_TEXT], staged_xml_ansi[RB_MAX_PATH_LEN], output_ansi[RB_MAX_PATH_LEN];
    char source_sha[65], staged_xml_sha[65], output_sha[65], expected[4][65];
    const char *verification_phase;
} RbTrenoImport;

static RbTrenoImport *g_native_treno_import;
static RbTrenoImport *g_native_treno_import_prompt;
static unsigned g_native_treno_import_next;

static int native_treno_course_import_alert(const void *caller, Id title, Id message,
                                            Id default_button, Id alternate_button, Id other_button, int *answer)
{
    RbTrenoImport *job = g_native_treno_import_prompt;
    const BYTE *base;
    char label[32], text[96], no[16], yes[16];
    if (!job) return 0;
    base = (const BYTE *)GetModuleHandleW(NULL);
    if (!base || caller != base + 0x293d4u) return 0;
    /* askCourseRemoveAll returns false only for NSAlertDefaultReturn (No).
     * The generic guard's 0 would choose Yes at this exact call site. */
    *answer = 1;
    if (++job->prompt_count != 1u || other_button || !job->keep_existing ||
        job != g_native_treno_import || job->state != RB_TRENO_IMPORT_WAITING || !g_in_rpc_call ||
        !rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId())) return 1;
    read_nsstring_utf8(title, label, sizeof(label));
    read_nsstring_utf8(message, text, sizeof(text));
    read_nsstring_utf8(default_button, no, sizeof(no));
    read_nsstring_utf8(alternate_button, yes, sizeof(yes));
    if (strcmp(label, "OpenTrack") || strcmp(text, "Remove all existing Courses in Database?") ||
        strcmp(no, "No") || strcmp(yes, "Yes")) return 1;
    job->prompt_matched = 1;
    return 1;
}

static int native_treno_course_import_pending(void)
{
    const RbTrenoImport *job = g_native_treno_import;
    return job && (job->state == RB_TRENO_IMPORT_QUEUED || job->state == RB_TRENO_IMPORT_WAITING);
}

static void treno_import_close(HANDLE *handle)
{
    if (*handle && *handle != INVALID_HANDLE_VALUE) CloseHandle(*handle);
    *handle = NULL;
}

static void treno_import_cleanup(RbTrenoImport *job)
{
    unsigned i;
    treno_import_close(&job->stage_write);
    treno_import_close(&job->stage_lock);
    treno_import_close(&job->source_lock);
    treno_import_close(&job->catalog.sources.db[2].source_lock);
    treno_import_close(&job->catalog.sources.db[3].source_lock);
    for (i = 0; i < job->input_count; ++i) {
        if (job->input_ids[i]) VOID0(job->input_ids[i], "release");
    }
    if (job->combined) {
        for (i = 0; i < RB_TRENO_IMPORT_MAX; ++i) {
            if (job->distribution_names[i]) VOID0(job->distribution_names[i], "release");
            if (job->course_distributions[i]) VOID0(job->course_distributions[i], "release");
            if (job->timetable_rows[i]) VOID0(job->timetable_rows[i], "release");
            if (job->unlinked_distribution_names[i]) VOID0(job->unlinked_distribution_names[i], "release");
        }
    }
    for (i = 0; i < job->held_count; ++i) {
        if (job->baseline[i]) VOID0(job->baseline[i], "release");
    }
    if (job->staged_xml_created) (void)DeleteFileW(job->staged_xml);
    treno_import_close(&job->directory_lock);
    if (*job->directory) (void)RemoveDirectoryW(job->directory);
}

static int treno_import_absent(const WCHAR *path)
{
    return live_plain_path(path, 0) && GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES &&
           GetLastError() == ERROR_FILE_NOT_FOUND;
}

static int treno_import_path_text(const WCHAR *path, char *utf8, size_t cap, char ansi[RB_MAX_PATH_LEN])
{
    WCHAR normalized[RB_MAX_PATH_LEN];
    char error[96];
    return WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, (int)cap, NULL, NULL) &&
           rb_policy_utf8_to_wide_and_ansi(utf8, normalized, RB_MAX_PATH_LEN,
                                          ansi, RB_MAX_PATH_LEN, error, sizeof(error)) &&
           !_wcsicmp(path, normalized);
}

static int treno_import_stage(RbTrenoImport *job)
{
    WCHAR parent[RB_MAX_PATH_LEN], *leaf;
    unsigned attempt;
    char xml_path[RB_TRENO_PATH_TEXT], ansi[RB_MAX_PATH_LEN];
    BY_HANDLE_FILE_INFORMATION info;
    wcscpy_s(parent, _countof(parent), job->target);
    leaf = wcsrchr(parent, L'\\');
    if (!leaf) return 0;
    leaf[1] = 0;
    for (attempt = 0; attempt < 32u; ++attempt) {
        if (_snwprintf_s(job->directory, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls.otr-treno-import-%lu-%u",
                         parent, GetCurrentProcessId(), ++g_treno_stage_number) < 0) return 0;
        if (CreateDirectoryW(job->directory, NULL)) break;
        job->directory[0] = 0;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    if (!*job->directory) return 0;
    job->directory_lock = CreateFileW(job->directory, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                      NULL);
    if (job->directory_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(job->directory_lock, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    if (_snwprintf_s(job->staged_xml, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Import.xml", job->directory) < 0 ||
        _snwprintf_s(job->staged_output, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Candidate.courses", job->directory) < 0 ||
        !treno_import_path_text(job->staged_xml, xml_path, sizeof(xml_path), job->staged_xml_ansi) ||
        !treno_import_path_text(job->staged_output, job->staged_output_text, sizeof(job->staged_output_text),
                                job->output_ansi)) return 0;
    if (job->combined &&
        (_snwprintf_s(job->staged_timetable, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Candidate.timetable", job->directory) < 0 ||
         _snwprintf_s(job->courses_output, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Candidate.courses", job->target) < 0 ||
         _snwprintf_s(job->timetable_output, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls\\Candidate.timetable", job->target) < 0 ||
         !treno_import_path_text(job->staged_timetable, job->staged_timetable_text, sizeof(job->staged_timetable_text),
                                 job->timetable_ansi) ||
         !treno_import_path_text(job->courses_output, job->courses_output_text, sizeof(job->courses_output_text), ansi) ||
         !treno_import_path_text(job->timetable_output, job->timetable_output_text,
                                 sizeof(job->timetable_output_text), ansi))) return 0;
    job->stage_write = CreateFileW(job->staged_xml, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    job->staged_xml_created = job->stage_write != INVALID_HANDLE_VALUE;
    return job->staged_xml_created;
}

static Id treno_import_ns_name(const char *utf8)
{
    WCHAR wide[RB_TRENO_NAME_TEXT];
    char ansi[RB_TRENO_NAME_TEXT];
    BOOL substituted = FALSE;
    if (!*utf8 || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, _countof(wide)) ||
        !WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide, -1, ansi, sizeof(ansi), NULL, &substituted) ||
        substituted || strpbrk(ansi, "\t\r\n")) return NULL;
    return make_nsstring_ansi(ansi);
}

typedef struct {
    RbTrenoImport *job;
    Id course;
    unsigned phase, courses, itineraries, itinerary_index, distributions, steps;
    int verify, dtd, trafit, courses_seen, distributions_seen, distribution;
    Id intervals;
} RbTrenoImportXml;

#include "native_treno_course_distribution_import.inc"

static int treno_import_open_course(RbTrenoImportXml *read, const char *name, const char *distribution)
{
    RbTrenoImport *job = read->job;
    Id id = treno_import_ns_name(name), course;
    unsigned i;
    if (!id || !strcmp(name, "0") || !strcmp(name, "-1") || !name[strspn(name, " ")] ||
        read->courses >= RB_TRENO_IMPORT_MAX) return 0;
    course = SEND1(job->catalog.courses, "courseWithCourseID:", id);
    if (read->verify) {
        if (read->courses >= job->input_count || !observe_exact_class(course, g_lookup("OTCourse")) ||
            !CHAR1(job->input_ids[read->courses], "isEqualToString:", id)) return 0;
        if (job->combined && !treno_combined_course_link(read, id, distribution)) return 0;
        read->course = course;
    } else {
        if (course) return 0;
        if (job->combined) {
            if (strchr(name, '#') || !treno_combined_course_link(read, id, distribution)) return 0;
        } else {
            Id first_key = ((Id (__cdecl *)(Id, Sel, Id, Id, int))g_objc_send)(
                g_lookup("NSString"), SEL("stringWithFormat:"), make_nsstring_ansi("%@#%i"), id, 0);
            if (!first_key || SEND1(job->catalog.timetable_root, "objectForKey:", first_key)) return 0;
        }
        for (i = 0; i < read->courses; ++i) {
            if (CHAR1(job->input_ids[i], "isEqualToString:", id)) return 0;
        }
        job->input_ids[read->courses] = SEND0(id, "retain");
        if (!job->input_ids[read->courses]) return 0;
        ++job->input_count;
        read->course = id;
    }
    read->itinerary_index = 0;
    return 1;
}

static int treno_import_xml_line(RbTrenoImportXml *read, char *line)
{
    char name[RB_TRENO_NAME_TEXT], auxiliary[RB_TRENO_NAME_TEXT], priority[16];
    RbTrenoImport *job = read->job;
    int include = 1;
    while (*line == '\t' || *line == ' ') ++line;
    if (!*line) return 1;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    if (!read->phase) {
        if (strcmp(line, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>")) return 0;
        read->phase = 1u;
    } else if (read->phase == 1u) {
        if (!read->dtd && !strcmp(line, "<!DOCTYPE treno SYSTEM \"treno.dtd\">")) {
            read->dtd = 1;
            include = 0;
        } else if (!read->dtd && !strcmp(line, "<!DOCTYPE trafit SYSTEM \"trafit.dtd\">")) {
            read->dtd = 2;
            include = 0;
        } else {
            if (!strcmp(line, "<treno>") && read->dtd != 2) read->trafit = 0;
            else if (!strcmp(line, "<trafIT>") && read->dtd != 1) read->trafit = 1;
            else return 0;
            read->phase = 2u;
        }
    } else if (read->phase == 2u) {
        if (!strcmp(line, "<courses>") && !read->courses_seen) read->phase = 3u;
        else if (job->combined && !read->trafit && !read->distributions_seen &&
                 !strcmp(line, "<distributions>")) read->phase = 6u;
        else if (read->courses_seen && (!job->combined || read->distributions_seen) &&
                 !strcmp(line, read->trafit ? "</trafIT>" : "</treno>")) read->phase = 5u;
        else return 0;
    } else if (read->phase == 3u && !read->course) {
        if (!strcmp(line, "</courses>") && read->courses) {
            read->courses_seen = 1;
            read->phase = 2u;
        } else if (strncmp(line, "<course ", 8u) || !treno_xml_attrs(line + 7, 0, name, auxiliary) ||
                   (!job->combined && (*auxiliary || strstr(line, " startDistribution="))) ||
                   (job->combined && !*auxiliary && strstr(line, " startDistribution=")) ||
                   !treno_import_open_course(read, name, auxiliary)) {
            return 0;
        }
    } else if (read->phase == 3u) {
        Id itineraries = read->verify ? SEND0(read->course, "destNameArray") : NULL;
        if (!strcmp(line, "</course>")) {
            if (read->verify && read->itinerary_index != UINT0(itineraries, "count")) return 0;
            ++read->courses;
            read->course = NULL;
        } else {
            if (read->itinerary_index >= RB_TRENO_MAX_ITINERARIES ||
                strncmp(line, "<itinerary ", 11u) || !treno_xml_attrs(line + 10, 1, name, auxiliary) ||
                !treno_import_ns_name(name)) return 0;
            _snprintf_s(priority, sizeof(priority), _TRUNCATE, "%u", read->itinerary_index + 1u);
            if (strcmp(auxiliary, priority) ||
                (read->verify && (read->itinerary_index >= UINT0(itineraries, "count") ||
                 !treno_native_name_matches(AT(itineraries, read->itinerary_index), name)))) return 0;
            ++read->itinerary_index;
            ++read->itineraries;
        }
    } else if (read->phase == 6u) {
        if (!read->distribution && !strcmp(line, "</distributions>")) {
            read->distributions_seen = 1;
            read->phase = 2u;
        } else if (!treno_combined_parse_distribution(read, line)) return 0;
    } else {
        return 0;
    }
    return read->verify || !include ||
           (treno_write_bytes(job->stage_write, line, (DWORD)strlen(line)) &&
            treno_write_bytes(job->stage_write, "\n", 1u));
}

static int treno_import_xml(RbTrenoImport *job, int verify)
{
    RbTrenoImportXml read = {0};
    BYTE buffer[8192];
    char line[RB_TRENO_XML_LINE];
    LARGE_INTEGER start = {0};
    DWORD got, i;
    unsigned used = 0;
    read.job = job;
    read.verify = verify;
    if (!SetFilePointerEx(job->source_lock, start, NULL, FILE_BEGIN)) return 0;
    for (;;) {
        if (!ReadFile(job->source_lock, buffer, (DWORD)sizeof(buffer), &got, NULL)) return 0;
        if (!got) break;
        for (i = 0; i < got; ++i) {
            BYTE byte = buffer[i];
            if (byte == '\n') {
                if (used && line[used - 1u] == '\r') --used;
                line[used] = '\0';
                if (!treno_import_xml_line(&read, line)) return 0;
                used = 0;
            } else if (!byte || used + 1u >= sizeof(line)) {
                return 0;
            } else {
                line[used++] = (char)byte;
            }
        }
    }
    if (used) {
        line[used] = '\0';
        if (!treno_import_xml_line(&read, line)) return 0;
    }
    if (read.phase != 5u || read.courses != job->input_count || read.course) return 0;
    if (job->combined && (read.trafit || read.distributions != job->input_distribution_count ||
                         !treno_combined_links(job))) return 0;
    if (verify) return read.itineraries == job->input_itineraries && read.trafit == job->trafit;
    job->input_itineraries = read.itineraries;
    job->trafit = read.trafit;
    return FlushFileBuffers(job->stage_write);
}

static int treno_import_catalogs_held(RbTrenoImport *job)
{
    RbTrenoCourses *catalog = &job->catalog;
    unsigned i;
    char sha[65];
    if (!treno_course_idle(catalog->app) || SEND0(catalog->app, "preferencesController") != catalog->sources.preferences ||
        !CHAR0(catalog->app, "isLicensed") || !CHAR0(catalog->app, "versionAllowsSaving")) return 0;
    for (i = 2u; i <= 3u; ++i) {
        const RbExportDbEntry *entry = &catalog->sources.db[i];
        char path[RB_TRENO_PATH_TEXT];
        read_nsstring_utf8(SEND0(catalog->sources.preferences, entry->spec->preference), path, sizeof(path));
        if (strcmp(path, entry->source_path) || export_db_controller(catalog->app, entry->spec) != entry->controller ||
            export_db_root(entry->controller, entry->spec) != entry->root ||
            !live_regular_digest(entry->source, sha) || strcmp(sha, entry->source_sha)) return 0;
    }
    if (job->combined) {
        if (SEND0(catalog->course_root, "distributionArray") != job->distribution_array ||
            UINT0(catalog->timetable_root, "count") != job->baseline_timetable_rows ||
            UINT0(job->distribution_array, "count") != job->baseline_distributions +
                                                        (job->original_called ? job->input_distribution_count : 0u)) return 0;
        if (job->original_called && job->linked_courses) return 1;
    }
    return export_db_live_digest(&catalog->sources, catalog->timetable_root, sha) &&
           !strcmp(sha, catalog->sources.db[3].live_sha);
}

static int __cdecl treno_import_compare_pointers(const void *left, const void *right)
{
    UINT_PTR first = (UINT_PTR)*(const Id *)left, second = (UINT_PTR)*(const Id *)right;
    return (first > second) - (first < second);
}

static int treno_import_baseline_preserved(RbTrenoImport *job)
{
    unsigned i, preserved = 0;
    unsigned count = UINT0(job->catalog.course_root, "count");
    for (i = 0; i < count; ++i) {
        Id course = AT(job->catalog.course_root, i);
        const Id *found = (const Id *)bsearch(&course, job->baseline, job->held_count,
                                              sizeof(job->baseline[0]), treno_import_compare_pointers);
        size_t index;
        if (!found) continue;
        index = (size_t)(found - job->baseline);
        if (job->baseline_present[index]) return 0;
        job->baseline_present[index] = 1;
        ++preserved;
    }
    return preserved == job->held_count;
}

static int treno_combined_pair_directory(const RbTrenoImport *job)
{
    WIN32_FIND_DATAW entry;
    WCHAR pattern[RB_MAX_PATH_LEN];
    HANDLE search;
    unsigned seen = 0;
    int valid = 1;
    if (_snwprintf_s(pattern, _countof(pattern), _TRUNCATE, L"%ls\\*", job->directory) < 0) return 0;
    search = FindFirstFileW(pattern, &entry);
    if (search == INVALID_HANDLE_VALUE) return 0;
    do {
        unsigned mask;
        if (!wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L"..")) continue;
        if (!wcscmp(entry.cFileName, L"Candidate.courses")) mask = 1u;
        else if (!wcscmp(entry.cFileName, L"Candidate.timetable")) mask = 2u;
        else { valid = 0; break; }
        if ((seen & mask) || (entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))) {
            valid = 0;
            break;
        }
        seen |= mask;
    } while (FindNextFileW(search, &entry));
    if (valid && GetLastError() != ERROR_NO_MORE_FILES) valid = 0;
    FindClose(search);
    return valid && seen == 3u;
}

static int treno_combined_publish_pair(RbTrenoImport *job, const char *course_sha)
{
    RbTrenoCourses *catalog = &job->catalog;
    Id timetable = make_nsstring_ansi(job->timetable_ansi);
    char expected[65], actual[65];
    if (!timetable || !treno_import_absent(job->staged_timetable) ||
        !export_db_live_digest(&catalog->sources, catalog->timetable_root, expected)) return 0;
    VOID1(catalog->timetable, "exportTimetableToFile:", timetable);
    if (!save_all_existing_digest(job->staged_timetable, actual) || strcmp(actual, expected) ||
        !save_all_existing_digest(job->staged_output, actual) || strcmp(actual, course_sha) ||
        !treno_import_catalogs_held(job) || !treno_import_xml(job, 1) ||
        !export_db_live_digest(&catalog->sources, catalog->course_root, actual) || strcmp(actual, course_sha) ||
        !export_db_live_digest(&catalog->sources, catalog->timetable_root, actual) || strcmp(actual, expected) ||
        !treno_import_absent(job->target)) return 0;
    treno_import_close(&job->stage_lock);
    if (!DeleteFileW(job->staged_xml)) return 0;
    job->staged_xml_created = 0;
    if (!treno_combined_pair_directory(job)) return 0;
    treno_import_close(&job->directory_lock);
    if (!live_plain_path(job->directory, 1) || !treno_import_absent(job->target) ||
        !MoveFileExW(job->directory, job->target, MOVEFILE_WRITE_THROUGH) ||
        !save_all_existing_digest(job->courses_output, job->output_sha) || strcmp(job->output_sha, course_sha) ||
        !save_all_existing_digest(job->timetable_output, job->timetable_sha) || strcmp(job->timetable_sha, expected)) return 0;
    return 1;
}

typedef struct {
    Id courses, xml_name;
} RbTrenoImportParse;

static void treno_import_parse(void *raw)
{
    const RbTrenoImportParse *parse = raw;
    VOID1(parse->courses, "importCourseAndDistributionTrenoFromFileName:", parse->xml_name);
}

static int treno_import_keep_existing(RbTrenoImport *job, Id xml_name)
{
    RbTrenoImportParse parse = {job->catalog.courses, xml_name};
    int invoked = -1;
    if (!g_in_rpc_call || g_alert_triggered || g_native_treno_import_prompt) return 0;
    g_native_treno_import_prompt = job;
    __try {
        /* Bound the OpenStep exception frame inside the callback scope. */
        invoked = rb_exception_invoke(treno_import_parse, &parse, NULL);
    } __finally {
        g_native_treno_import_prompt = NULL;
    }
    return invoked == 1 && !g_alert_triggered && job->prompt_count == 1u && job->prompt_matched;
}

static void treno_import_run(void *raw)
{
    RbTrenoImport *job = (RbTrenoImport *)raw;
    RbTrenoCourses *catalog = &job->catalog;
    Id xml_name, output_name;
    char sha[65], expected_archive[65];
    job->verification_phase = "source_binding";
    if (!treno_course_sources_unchanged(catalog) || !treno_import_catalogs_held(job) ||
        CHAR0(catalog->courses, "isDirty") || CHAR0(catalog->timetable, "isDirty") ||
        !treno_import_absent(job->target) || !treno_import_absent(job->staged_output) ||
        !live_regular_digest(job->source, sha) || strcmp(sha, job->source_sha) ||
        !live_regular_digest(job->staged_xml, sha) || strcmp(sha, job->staged_xml_sha)) return;

    xml_name = make_nsstring_ansi(job->staged_xml_ansi);
    output_name = make_nsstring_ansi(job->output_ansi);
    if (!xml_name || !output_name) return;
    job->verification_phase = "original_import";
    job->original_called = 1;
    if (job->keep_existing) {
        if (!treno_import_keep_existing(job, xml_name)) return;
    } else {
        /* Manual jobs still run outside dispatch and show the stock modal. */
        VOID1(catalog->courses, "importCourseAndDistributionTrenoFromFileName:", xml_name);
    }
    job->verification_phase = "unlinked_timetable_records";
    if (job->combined && !treno_combined_preserve_unlinked_names(job)) return;
    job->verification_phase = "catalog_binding";
    if (!treno_import_catalogs_held(job)) return;
    job->verification_phase = "timetable_dirty_state";
    if (!job->linked_courses && CHAR0(catalog->timetable, "isDirty")) return;
    job->verification_phase = "imported_records";
    if (UINT0(catalog->course_root, "count") != catalog->course_count + job->input_count ||
        !treno_import_xml(job, 1) || !treno_import_baseline_preserved(job)) return;
    job->verification_phase = "exported_archives";
    if (!treno_import_absent(job->staged_output) || !treno_import_absent(job->target) ||
        !export_db_live_digest(&catalog->sources, catalog->course_root, expected_archive)) return;
    VOID1(catalog->courses, "exportCoursesToFile:", output_name);
    if (!save_all_existing_digest(job->staged_output, sha) || strcmp(sha, expected_archive) ||
        !treno_import_catalogs_held(job) || !treno_import_absent(job->target)) return;
    if (job->combined) {
        if (!treno_combined_publish_pair(job, expected_archive)) return;
    } else if (!MoveFileExW(job->staged_output, job->target, MOVEFILE_WRITE_THROUGH) ||
               !save_all_existing_digest(job->target, job->output_sha) || strcmp(job->output_sha, expected_archive)) return;
    job->state = RB_TRENO_IMPORT_SAVED;
}

static void treno_import_execute(RbTrenoImport *job)
{
    int invoked = -1;
    job->state = RB_TRENO_IMPORT_WAITING;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !!g_in_rpc_call == job->keep_existing) {
        __try {
            invoked = rb_exception_invoke(treno_import_run, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || job->state == RB_TRENO_IMPORT_WAITING) job->state = RB_TRENO_IMPORT_UNVERIFIED;
    treno_import_cleanup(job);
}

static VOID CALLBACK treno_import_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbTrenoImport *job = g_native_treno_import;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (!job || job->state != RB_TRENO_IMPORT_QUEUED || job->timer != timer) return;
    job->timer = 0;
    treno_import_execute(job);
}

static void treno_import_receipt(RbExecCtx *ctx, const RbTrenoImport *job)
{
    RbJsonBuf *out = &ctx->response;
    const char *status = "native_import_unverified";
    switch (job->state) {
    case RB_TRENO_IMPORT_QUEUED: status = "queued"; break;
    case RB_TRENO_IMPORT_WAITING: status = "waiting_for_native_keep_existing_confirmation"; break;
    case RB_TRENO_IMPORT_SAVED:
        status = job->combined ? "imported_and_saved_pair" : "imported_and_saved";
        break;
    case RB_TRENO_IMPORT_UNVERIFIED: break;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "job_id", 0); rb_jbuf_uint(out, job->id);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, status);
    if (job->state == RB_TRENO_IMPORT_UNVERIFIED)
        export_db_put_string(out, "verification_phase", job->verification_phase);
    rb_jbuf_key(out, "original_import_called", 1); rb_jbuf_bool(out, job->original_called);
    rb_jbuf_key(out, "input_format", 1); rb_jbuf_str(out, job->trafit ? "trafit" : "treno");
    rb_jbuf_key(out, "source_path", 1); rb_jbuf_str(out, job->source_text);
    rb_jbuf_key(out, "source_sha256", 1); rb_jbuf_str(out, job->source_sha);
    rb_jbuf_key(out, "target_path", 1); rb_jbuf_str(out, job->target_text);
    rb_jbuf_key(out, "input_courses", 1); rb_jbuf_uint(out, job->input_count);
    rb_jbuf_key(out, "input_itineraries", 1); rb_jbuf_uint(out, job->input_itineraries);
    rb_jbuf_key(out, "baseline_courses", 1); rb_jbuf_uint(out, job->catalog.course_count);
    export_db_put_string(out, "output_sha256", *job->output_sha ? job->output_sha : NULL);
    if (job->keep_existing) {
        rb_jbuf_key(out, "confirmation", 1); rb_jbuf_str(out, "keep_existing");
        rb_jbuf_key(out, "original_confirmation_verified", 1);
        rb_jbuf_bool(out, job->prompt_matched && job->prompt_count == 1u);
        rb_jbuf_key(out, "confirmation_rendered", 1); rb_jbuf_bool(out, 0);
    }
    if (job->combined) {
        rb_jbuf_key(out, "input_distributions", 1); rb_jbuf_uint(out, job->input_distribution_count);
        rb_jbuf_key(out, "linked_course_start_distributions", 1); rb_jbuf_uint(out, job->linked_courses);
        export_db_put_string(out, "courses_output_path", job->courses_output_text);
        export_db_put_string(out, "timetable_output_path", job->timetable_output_text);
        export_db_put_string(out, "courses_output_sha256", *job->output_sha ? job->output_sha : NULL);
        export_db_put_string(out, "timetable_output_sha256", *job->timetable_sha ? job->timetable_sha : NULL);
        export_db_put_string(out, "retained_timetable", job->state == RB_TRENO_IMPORT_UNVERIFIED &&
                             GetFileAttributesW(job->staged_timetable) != INVALID_FILE_ATTRIBUTES ?
                             job->staged_timetable_text : NULL);
    }
    export_db_put_string(out, "retained_candidate", job->state == RB_TRENO_IMPORT_UNVERIFIED &&
                         GetFileAttributesW(job->staged_output) != INVALID_FILE_ATTRIBUTES ?
                         job->staged_output_text : NULL);
    end_ok_json(out);
}

static void treno_import_preflight(void *raw)
{
    RbTrenoImport *job = (RbTrenoImport *)raw;
    RbTrenoCourses *catalog = &job->catalog;
    BY_HANDLE_FILE_INFORMATION info;
    char sha[65];
    unsigned i;
    if (!treno_course_bind(catalog) || !treno_expected_names(catalog) ||
        !CHAR0(catalog->app, "isLicensed") || !CHAR0(catalog->app, "versionAllowsSaving") ||
        CHAR0(catalog->courses, "isDirty") || CHAR0(catalog->timetable, "isDirty")) return;
    if (job->combined) {
        job->distribution_array = SEND0(catalog->course_root, "distributionArray");
        if (!job->distribution_array) return;
        job->baseline_distributions = UINT0(job->distribution_array, "count");
        job->baseline_timetable_rows = UINT0(catalog->timetable_root, "count");
        if (job->baseline_distributions > 4096u) return;
    }
    for (i = 0; i < catalog->course_count; ++i) {
        Id course = AT(catalog->course_root, i);
        job->baseline[i] = SEND0(course, "retain");
        if (!job->baseline[i]) return;
        ++job->held_count;
    }
    qsort(job->baseline, job->held_count, sizeof(job->baseline[0]), treno_import_compare_pointers);
    if (!live_plain_path(job->source, 1)) return;
    job->source_lock = CreateFileW(job->source, GENERIC_READ, FILE_SHARE_READ, NULL,
                                  OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (job->source_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(job->source_lock, &info) ||
        info.nNumberOfLinks != 1u || !live_regular_digest(job->source, sha) || strcmp(sha, job->source_sha) ||
        !treno_import_absent(job->target) || !treno_import_stage(job) || !treno_import_xml(job, 0) ||
        catalog->course_count + job->input_count > RB_TRENO_MAX_COURSES) return;
    treno_import_close(&job->stage_write);
    job->stage_lock = CreateFileW(job->staged_xml, GENERIC_READ, FILE_SHARE_READ, NULL,
                                 OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (job->stage_lock == INVALID_HANDLE_VALUE || !save_all_existing_digest(job->staged_xml, job->staged_xml_sha)) return;
    if (!job->keep_existing) job->timer = SetTimer(NULL, 0, 1, treno_import_timer);
    job->prepared = job->keep_existing || job->timer != 0;
}

static void handle_native_treno_course_import(RbExecCtx *ctx)
{
    static const char *const keys[] = {"courses_sha256", "courses_live_archive_sha256",
                                       "timetable_sha256", "timetable_live_archive_sha256"};
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *confirmation = rb_json_get(ctx->params, "confirmation");
    const char *target;
    int combined;
    char ansi[RB_MAX_PATH_LEN], error[96];
    RbTrenoImport *job;
    int id, invoked = -1;
    unsigned i;
    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) || id <= 0 ||
            !g_native_treno_import || (unsigned)id != g_native_treno_import->id) goto invalid;
        treno_import_receipt(ctx, g_native_treno_import);
        return;
    }
    combined = !strcmp(action, "start_combined");
    target = rb_json_as_string(rb_json_get(ctx->params, combined ? "target_directory" : "target_path"));
    if ((!combined && strcmp(action, "start")) || ctx->params->count != (confirmation ? 9u : 8u) || !source || !target ||
        !valid_sha256_text(source_sha)) goto invalid;
    if (confirmation) {
        const char *choice = rb_json_as_string(confirmation);
        if (!choice || strcmp(choice, "keep_existing")) goto invalid;
    }
    for (i = 0; i < _countof(keys); ++i) {
        if (!valid_sha256_text(rb_json_as_string(rb_json_get(ctx->params, keys[i])))) goto invalid;
    }
    if (native_treno_course_import_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRENO_IMPORT_BUSY",
                         "Finish the original import confirmation before starting another import");
        return;
    }
    job = (RbTrenoImport *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) goto unavailable;
    job->combined = combined;
    job->keep_existing = confirmation != NULL;
    if (!rb_policy_validate_open_path(source, job->source, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->source, L".xml") ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, job->target, RB_MAX_PATH_LEN, ansi,
                                            sizeof(ansi), error, sizeof(error)) ||
        (!job->combined && !worksheet_file_suffix(job->target, L".courses"))) {
        HeapFree(GetProcessHeap(), 0, job);
        goto invalid;
    }
    strcpy_s(job->source_text, sizeof(job->source_text), source);
    strcpy_s(job->target_text, sizeof(job->target_text), target);
    strcpy_s(job->source_sha, sizeof(job->source_sha), source_sha);
    for (i = 0; i < _countof(keys); ++i) {
        strcpy_s(job->expected[i], sizeof(job->expected[i]), rb_json_as_string(rb_json_get(ctx->params, keys[i])));
        job->catalog.expected[i] = job->expected[i];
    }
    __try {
        invoked = rb_exception_invoke(treno_import_preflight, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = -1;
    }
    if (invoked != 1 || !job->prepared) {
        if (job->timer) KillTimer(NULL, job->timer);
        treno_import_cleanup(job);
        HeapFree(GetProcessHeap(), 0, job);
        goto unavailable;
    }
    job->id = g_native_treno_import_next >= 0x7ffffffeu ? 1u : g_native_treno_import_next + 1u;
    g_native_treno_import_next = job->id;
    if (g_native_treno_import) HeapFree(GetProcessHeap(), 0, g_native_treno_import);
    g_native_treno_import = job;
    /* The existing RPC alert guard covers a synchronous keep-only call.
     * Manual imports retain the asynchronous timer and visible prompt. */
    if (job->keep_existing) treno_import_execute(job);
    treno_import_receipt(ctx, job);
    return;

unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRENO_IMPORT_UNAVAILABLE",
                     "Require matching licensed catalogs, reviewed additive Treno XML and a fresh target");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use exact XML and catalog hashes, a fresh target and optional keep_existing confirmation");
}
