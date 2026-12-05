/* Original Treno infrastructure catalog writer and bound XML readback. */
#define RB_TRENO_NETWORK_ITEMS 4096u
#define RB_TRENO_NETWORK_MEMBERS 65536u

typedef struct {
    Id doc, stem;
    unsigned handle, epoch;
    int topo_dirty;
    WCHAR path[RB_MAX_PATH_LEN];
    char path_text[RB_TRENO_PATH_TEXT], sha[65], stem_text[RB_TRENO_NAME_TEXT];
    HANDLE lock;
} RbTrenoNetworkDocument;

typedef struct {
    RbTrenoCourses io;
    RbTrenoNetworkDocument documents[RB_MAX_DOCS];
    Id app, itineraries, paths;
    unsigned document_count, itinerary_count, path_count, references, skipped;
    int writer_called, xml_verified, published;
    const char *status;
} RbTrenoNetworkExport;

typedef struct {
    RbTrenoNetworkExport *job;
    Id itinerary;
    unsigned phase, itinerary_index, member_index, path_index;
} RbTrenoNetworkRead;

static int treno_network_open_docs(RbTrenoNetworkExport *job, const RbJsonValue *rows)
{
    Id list;
    dismiss_startup_empty_untitled_docs(get_controller());
    list = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i, j, count = UINT0(list, "count");
    if (!rows || rows->type != RB_JSON_ARRAY || !count || count > RB_MAX_DOCS || count != rows->count) return 0;
    job->document_count = count;
    for (i = 0; i < count; ++i) {
        const RbJsonValue *row = rows->items[i];
        const char *sha = rb_json_as_string(rb_json_get(row, "source_sha256"));
        char code[64], error[160];
        RbDocSlot *slot;
        RbTrenoNetworkDocument *entry = &job->documents[i];
        if (!row || row->type != RB_JSON_OBJECT || row->count != 2u || !valid_sha256_text(sha)) return 0;
        slot = resolve_live_doc(row, code, sizeof(code), error, sizeof(error));
        if (!slot || !worksheet_file_suffix(slot->source_path, L".opentrack")) return 0;
        entry->doc = (Id)slot->doc_ptr;
        if (AT(list, i) != entry->doc || !observe_exact_class(entry->doc, g_lookup("OTDocument")) ||
            CHAR0(entry->doc, "isDirty") || observe_document(slot->source_path) != entry->doc) return 0;
        entry->handle = slot->handle_id;
        entry->epoch = slot->doc_epoch;
        entry->topo_dirty = CHAR0(entry->doc, "isDirtyTopo") != 0;
        wcscpy_s(entry->path, _countof(entry->path), slot->source_path);
        if (!live_plain_path(entry->path, 1)) return 0;
        entry->lock = CreateFileW(entry->path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (entry->lock == INVALID_HANDLE_VALUE || !save_all_existing_digest(entry->path, entry->sha) ||
            strcmp(entry->sha, sha) ||
            !save_all_read_path(SEND0(entry->doc, "docFileName"), entry->path_text, sizeof(entry->path_text))) return 0;
        entry->stem = SEND0(entry->doc, "fileNameWithoutPathAndExtension");
        read_nsstring_utf8(entry->stem, entry->stem_text, sizeof(entry->stem_text));
        if (!*entry->stem_text || !treno_native_name_matches(entry->stem, entry->stem_text)) return 0;
        for (j = 0; j < i; ++j) {
            if (entry->doc == job->documents[j].doc ||
                CHAR1(SEND0(entry->stem, "uppercaseString"), "isEqualToString:",
                      SEND0(job->documents[j].stem, "uppercaseString"))) return 0;
        }
    }
    return 1;
}

static int treno_network_documents_unchanged(RbTrenoNetworkExport *job)
{
    Id list = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i;
    char sha[65];
    if (!treno_course_idle(job->app) || SEND0(job->app, "outputController") != job->io.output_controller ||
        UINT0(list, "count") != job->document_count) return 0;
    for (i = 0; i < job->document_count; ++i) {
        const RbTrenoNetworkDocument *entry = &job->documents[i];
        RbDocSlot *slot = rb_policy_find_doc(&g_policy, entry->handle);
        if (!slot || slot->doc_ptr != entry->doc || slot->doc_epoch != entry->epoch ||
            _wcsicmp(slot->source_path, entry->path) || observe_document(entry->path) != entry->doc ||
            AT(list, i) != entry->doc || CHAR0(entry->doc, "isDirty") ||
            (CHAR0(entry->doc, "isDirtyTopo") != 0) != entry->topo_dirty ||
            !treno_native_name_matches(SEND0(entry->doc, "fileNameWithoutPathAndExtension"), entry->stem_text) ||
            !save_all_existing_digest(entry->path, sha) || strcmp(sha, entry->sha)) return 0;
    }
    return 1;
}

static int treno_network_live_lists(RbTrenoNetworkExport *job)
{
    Class docs = g_lookup("OTDocument"), path_class = g_lookup("OTPath"), dest_class = g_lookup("OTDest");
    unsigned i, j, members = 0;
    job->itineraries = SEND_UINT(SEND0(g_lookup("OTDestList"), "alloc"), "initWithCapacity:", 40u);
    job->paths = SEND_UINT(SEND0(g_lookup("OTPathList"), "alloc"), "initWithCapacity:", 100u);
    if (!docs || !path_class || !dest_class || !job->itineraries || !job->paths) return 0;
    VOID1(docs, "fillAllDestInList:", job->itineraries);
    VOID1(docs, "fillAllPathInList:", job->paths);
    if (UINT0(job->itineraries, "count") > RB_TRENO_NETWORK_ITEMS ||
        UINT0(job->paths, "count") > RB_TRENO_NETWORK_ITEMS) return 0;
    for (i = 0; i < UINT0(job->itineraries, "count"); ++i) {
        Id itinerary = AT(job->itineraries, i);
        if (!observe_exact_class(itinerary, dest_class) || !SEND0(itinerary, "arrayName") ||
            UINT0(itinerary, "count") > RB_TRENO_NETWORK_ITEMS) return 0;
        members += UINT0(itinerary, "count");
        if (members > RB_TRENO_NETWORK_MEMBERS) return 0;
        for (j = 0; j < UINT0(itinerary, "count"); ++j) {
            Id path = AT(itinerary, j);
            if (!observe_exact_class(path, path_class) || !SEND0(path, "arrayName")) return 0;
        }
    }
    for (i = 0; i < UINT0(job->paths, "count"); ++i) {
        Id path = AT(job->paths, i);
        if (!observe_exact_class(path, path_class) || !SEND0(path, "arrayName")) return 0;
    }
    VOID0(job->itineraries, "sort");
    VOID0(job->paths, "sort");
    return 1;
}

static const RbTrenoNetworkDocument *treno_network_bound_document(const RbTrenoNetworkExport *job, Id doc)
{
    unsigned i;
    for (i = 0; i < job->document_count; ++i) {
        if (job->documents[i].doc == doc) return &job->documents[i];
    }
    return NULL;
}

/* Match the writer's omission rule for a Path without a first End/worksheet. */
static int treno_network_next_path(RbTrenoNetworkExport *job, Id list, unsigned *index,
                                  Id *path, Id *end, const RbTrenoNetworkDocument **document)
{
    unsigned count = UINT0(list, "count");
    while (*index < count) {
        Id worksheet;
        *path = AT(list, (*index)++);
        *end = SEND0(*path, "firstEnd");
        worksheet = *end ? SEND0(*end, "document") : NULL;
        if (!worksheet) {
            ++job->skipped;
            continue;
        }
        *document = treno_network_bound_document(job, worksheet);
        return *document && CHAR1(*end, "isKindOfClass:", g_lookup("OTEndModel")) ? 1 : -1;
    }
    return 0;
}

static int treno_network_path_line(RbTrenoNetworkExport *job, Id list, unsigned *index, const char *line)
{
    const RbTrenoNetworkDocument *document;
    Id path, end;
    char name[RB_TRENO_NAME_TEXT], stem[RB_TRENO_NAME_TEXT], id[32], native_id[32];
    int identification;
    if (treno_network_next_path(job, list, index, &path, &end, &document) != 1 ||
        strncmp(line, "<path name=", 11u)) return 0;
    line += 11;
    if (!treno_attribute_value(&line, name, sizeof(name)) || !*name ||
        strncmp(line, " documentname=", 14u)) return 0;
    line += 14;
    if (!treno_attribute_value(&line, stem, sizeof(stem)) || strncmp(line, " id=", 4u)) return 0;
    line += 4;
    if (!treno_attribute_value(&line, id, sizeof(id)) || strcmp(line, "/>")) return 0;
    identification = INT0(end, "identification");
    return identification >= 0 &&
           _snprintf_s(native_id, sizeof(native_id), _TRUNCATE, "%d", identification) >= 0 &&
           !strcmp(id, native_id) && !strcmp(stem, document->stem_text) &&
           treno_native_name_matches(SEND0(path, "arrayName"), name);
}

static int treno_network_list_end(RbTrenoNetworkExport *job, Id list, unsigned *index)
{
    const RbTrenoNetworkDocument *document;
    Id path, end;
    return treno_network_next_path(job, list, index, &path, &end, &document) == 0;
}

static int treno_network_xml_line(RbTrenoNetworkRead *read, const char *line)
{
    static const char *const header[] = {"<?xml version=\"1.0\" encoding=\"UTF-8\"?>",
                                        "<!DOCTYPE treno SYSTEM \"treno.dtd\">", "<treno>", "<itineraries>"};
    RbTrenoNetworkExport *job = read->job;
    char name[RB_TRENO_NAME_TEXT];
    while (*line == '\t' || *line == ' ') ++line;
    if (!*line || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    if (read->phase < 4u) {
        if (strcmp(line, header[read->phase])) return 0;
        ++read->phase;
        return 1;
    }
    if (read->phase == 4u && read->itinerary) {
        if (!strcmp(line, "</itinerary>")) {
            if (!treno_network_list_end(job, read->itinerary, &read->member_index)) return 0;
            read->itinerary = NULL;
            return 1;
        }
        if (!treno_network_path_line(job, read->itinerary, &read->member_index, line)) return 0;
        ++job->references;
        return 1;
    }
    if (read->phase == 4u) {
        if (!strcmp(line, "</itineraries>")) {
            if (read->itinerary_index != UINT0(job->itineraries, "count")) return 0;
            read->phase = 5u;
            return 1;
        }
        if (read->itinerary_index >= UINT0(job->itineraries, "count") ||
            strncmp(line, "<itinerary name=", 16u)) return 0;
        line += 16;
        if (!treno_attribute_value(&line, name, sizeof(name)) || !*name || strcmp(line, ">")) return 0;
        read->itinerary = AT(job->itineraries, read->itinerary_index++);
        read->member_index = 0;
        return treno_native_name_matches(SEND0(read->itinerary, "arrayName"), name);
    }
    if (read->phase == 5u) {
        if (strcmp(line, "<paths>")) return 0;
        read->phase = 6u;
        return 1;
    }
    if (read->phase == 6u) {
        if (!strcmp(line, "</paths>")) {
            if (!treno_network_list_end(job, job->paths, &read->path_index)) return 0;
            read->phase = 7u;
            return 1;
        }
        if (!treno_network_path_line(job, job->paths, &read->path_index, line)) return 0;
        ++job->path_count;
        return 1;
    }
    return 0;
}

static int treno_network_read_body(HANDLE file, RbTrenoNetworkRead *read)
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
                if (!treno_network_xml_line(read, line)) return 0;
                used = 0;
            } else if (!byte || used + 1u >= sizeof(line)) {
                return 0;
            } else {
                line[used++] = (char)byte;
            }
        }
    }
    return !used && read->phase == 7u;
}

static int treno_network_verify_xml(RbTrenoNetworkExport *job)
{
    RbTrenoNetworkRead read = {0};
    HANDLE file;
    int ok = 0;
    read.job = job;
    if (!live_plain_path(job->io.stage, 1)) return 0;
    file = CreateFileW(job->io.stage, GENERIC_READ | FILE_APPEND_DATA, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    __try {
        ok = treno_network_read_body(file, &read) &&
             treno_write_bytes(file, g_treno_footer, (DWORD)(sizeof(g_treno_footer) - 1u)) && FlushFileBuffers(file);
    } __finally {
        CloseHandle(file);
    }
    if (ok) job->itinerary_count = read.itinerary_index;
    return ok;
}

static void treno_network_export_run(void *raw)
{
    RbTrenoNetworkExport *job = (RbTrenoNetworkExport *)raw;
    const RbJsonValue *rows = rb_json_get(job->io.ctx->params, "documents");
    char staged_sha[65];
    job->app = get_controller();
    job->io.output_controller = SEND0(job->app, "outputController");
    if (!job->app || !treno_course_idle(job->app) || !CHAR0(job->app, "isLicensed") ||
        !CHAR0(job->app, "versionAllowsSaving") ||
        !observe_exact_class(job->io.output_controller, g_lookup("OTOutputController")) ||
        !treno_network_open_docs(job, rows) || !treno_network_live_lists(job)) return;
    job->status = "output_unverified";
    if (!treno_course_stage(&job->io) || !treno_network_documents_unchanged(job)) return;
    job->writer_called = 1;
    VOID1(job->io.output_controller, "addNetworkDataTrenoToFileName:", job->io.stage_name);
    if (g_alert_triggered || !treno_network_documents_unchanged(job) || !treno_network_verify_xml(job) ||
        !save_all_existing_digest(job->io.stage, staged_sha)) return;
    job->xml_verified = 1;
    if (!treno_import_absent(job->io.target) ||
        !MoveFileExW(job->io.stage, job->io.target, MOVEFILE_WRITE_THROUGH) ||
        !save_all_existing_digest(job->io.target, job->io.output_sha) ||
        strcmp(job->io.output_sha, staged_sha)) return;
    job->published = 1;
    job->status = "exported";
}

static void treno_network_receipt(RbTrenoNetworkExport *job, int invoked)
{
    RbExecCtx *ctx = job->io.ctx;
    RbJsonBuf *out = &ctx->response;
    unsigned i;
    if (!job->status && invoked == 1) {
        write_error_json(out, ctx->id_val, "NATIVE_TRENO_NETWORK_SOURCE_UNAVAILABLE",
                         "Bind each saved open worksheet in original order with a unique filename stem and exact SHA-256");
        return;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, invoked == 1 && job->status ? job->status : "output_unverified");
    rb_jbuf_key(out, "native_writer_called", 1); rb_jbuf_bool(out, job->writer_called);
    rb_jbuf_key(out, "native_xml_verified", 1); rb_jbuf_bool(out, job->xml_verified);
    rb_jbuf_key(out, "published", 1); rb_jbuf_bool(out, invoked == 1 && job->published);
    rb_jbuf_key(out, "target_path", 1); rb_jbuf_str(out, job->io.output);
    export_db_put_string(out, "output_sha256", job->io.output_sha);
    export_db_put_string(out, "retained_stage", !job->published && *job->io.stage &&
                         GetFileAttributesW(job->io.stage) != INVALID_FILE_ATTRIBUTES ? job->io.retained_stage : NULL);
    if (g_alert_triggered) {
        export_db_put_string(out, "native_alert", g_alert_summary);
        g_alert_triggered = 0;
    } else {
        export_db_put_string(out, "native_alert", NULL);
    }
    rb_jbuf_key(out, "itinerary_count", 1); rb_jbuf_uint(out, job->itinerary_count);
    rb_jbuf_key(out, "path_count", 1); rb_jbuf_uint(out, job->path_count);
    rb_jbuf_key(out, "itinerary_path_references", 1); rb_jbuf_uint(out, job->references);
    rb_jbuf_key(out, "omitted_path_occurrences", 1); rb_jbuf_uint(out, job->skipped);
    rb_jbuf_key(out, "sources", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job->document_count && job->documents[i].handle; ++i) {
        const RbTrenoNetworkDocument *entry = &job->documents[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "doc_handle", 0); rb_jbuf_uint(out, entry->handle);
        export_db_put_string(out, "path", entry->path_text);
        export_db_put_string(out, "sha256", entry->sha);
        export_db_put_string(out, "documentname", entry->stem_text);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static void handle_native_treno_network_export(RbExecCtx *ctx)
{
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *rows = rb_json_get(ctx->params, "documents");
    WCHAR checked[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[96];
    RbTrenoNetworkExport *job;
    unsigned i;
    int invoked = -1;
    if (!ctx->params || ctx->params->count != 2u || !rows || rows->type != RB_JSON_ARRAY ||
        !rows->count || rows->count > RB_MAX_DOCS ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, checked, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                            error, sizeof(error)) ||
        !worksheet_file_suffix(checked, L".xml")) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Supply every open worksheet handle and source hash in original order and a fresh .xml target");
        return;
    }
    job = (RbTrenoNetworkExport *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRENO_NETWORK_UNAVAILABLE", "Could not allocate the export plan");
        return;
    }
    job->io.ctx = ctx;
    job->io.output = target;
    __try {
        invoked = rb_exception_invoke(treno_network_export_run, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = -1;
    }
    treno_network_receipt(job, invoked);
    for (i = 0; i < job->document_count; ++i) treno_import_close(&job->documents[i].lock);
    if (job->paths) VOID0(job->paths, "release");
    if (job->itineraries) VOID0(job->itineraries, "release");
    if (job->published && *job->io.stage_directory) (void)RemoveDirectoryW(job->io.stage_directory);
    HeapFree(GetProcessHeap(), 0, job);
}
