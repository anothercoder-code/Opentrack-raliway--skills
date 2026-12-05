/* Stock OTDocument importRoutesInfraAtlas: core, with the Open panel replaced by
 * one SHA-bound standalone XML sidecar next to the owned staged worksheet. */
#define RB_INFRAATLAS_MAX_XML (20u * 1024u * 1024u)
#define RB_INFRAATLAS_MAX_END_KEYS 4096u

typedef struct {
    Id first;
    Id last;
    Id native_name;
    Id imported;
    const char *name;
} RbInfraAtlasRoute;

typedef struct {
    RbDocSlot *slot;
    Id document;
    HANDLE lock;
    unsigned routes_before, added_routes;
} RbInfraAtlasDocument;

typedef struct {
    Id end;
    unsigned document_index;
    int id;
} RbInfraAtlasEndKey;

typedef struct {
    RbInfraAtlasRoute route;
    Id source_connector, receiving_connector;
    unsigned receiving_document, count, continuation;
    RbInfraAtlasEndKey *ends;
} RbInfraAtlasDocumentRoute;

typedef struct {
    RbInfraAtlasDocument documents[RB_MAX_DOCS];
    RbInfraAtlasDocumentRoute routes[RB_MAX_BATCH_IDS];
    RbInfraAtlasEndKey keys[RB_INFRAATLAS_MAX_END_KEYS];
    unsigned document_count, route_count, key_count;
    unsigned phase;
    Id controller, xml_name, parser, scratch, temp_owner, previous_temp, selected;
    Id previous_scratch;
    char previous_flags[3];
    const Ivar *scratch_ivar, *flags[3];
    int scratch_bound, completed;
    const char *failure;
} RbInfraAtlasDocumentImport;

static int infraatlas_open_bound_xml(RbExecCtx *ctx, const RbDocSlot *slot,
                                   const char *expected_sha, char *ansi, size_t ansi_cap)
{
    WCHAR path[RB_MAX_PATH_LEN];
    const WCHAR *separator = wcsrchr(slot->source_path, L'\\');
    size_t parent_length;
    BY_HANDLE_FILE_INFORMATION info;
    DWORD size;
    DWORD got;
    DWORD i;
    char digest[65];
    char *raw;
    BOOL replaced = FALSE;
    int valid;
    if (!separator || !expected_sha || strlen(expected_sha) != 64) return 0;
    parent_length = (size_t)(separator - slot->source_path) + 1u;
    if (parent_length + _countof(L"infraatlas-import.xml") > _countof(path)) return 0;
    memcpy(path, slot->source_path, parent_length * sizeof(WCHAR));
    if (wcscpy_s(path + parent_length, _countof(path) - parent_length, L"infraatlas-import.xml") != 0 ||
        !WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, path, -1, ansi, (int)ansi_cap, NULL, &replaced) ||
        replaced) return 0;
    ctx->infraatlas_file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (ctx->infraatlas_file == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandle(ctx->infraatlas_file, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nFileSizeHigh != 0 || info.nFileSizeLow == 0 || info.nFileSizeLow > RB_INFRAATLAS_MAX_XML ||
        !rb_hash_file(path, digest) || strcmp(digest, expected_sha) != 0) return 0;
    size = info.nFileSizeLow;
    raw = (char *)malloc(size);
    if (!raw) return 0;
    valid = ReadFile(ctx->infraatlas_file, raw, size, &got, NULL) && got == size && !memchr(raw, 0, size);
    for (i = 0; valid && i + 2u <= size; ++i) {
        if (raw[i] == '<' && raw[i + 1] == '!' &&
            ((i + 9u <= size && _strnicmp(raw + i, "<!DOCTYPE", 9) == 0) ||
             (i + 8u <= size && _strnicmp(raw + i, "<!ENTITY", 8) == 0))) valid = 0;
    }
    free(raw);
    return valid;
}

static unsigned infraatlas_route_matches_at(Id end, Id native_name, Id *match, unsigned *position)
{
    Id routes = SEND0(end, "routeList");
    unsigned n = routes ? UINT0(routes, "count") : 0;
    unsigned idx;
    unsigned matches = 0;
    for (idx = 0; idx < n; ++idx) {
        Id route = AT(routes, idx);
        Id name = route ? SEND0(route, "routeName") : NULL;
        if (name && CHAR1(name, "isEqualToString:", native_name)) {
            if (match) *match = route;
            if (position) *position = idx;
            ++matches;
        }
    }
    return matches;
}

static unsigned infraatlas_route_matches(const RbInfraAtlasRoute *spec, Id *match)
{
    return infraatlas_route_matches_at(spec->first, spec->native_name, match, NULL);
}

static int infraatlas_candidate_document(RbInfraAtlasDocument *member, RbDocSlot *slot, const WCHAR *directory,
                                         size_t directory_length)
{
    const WCHAR *separator = slot ? wcsrchr(slot->source_path, L'\\') : NULL;
    const WCHAR *suffix = separator ? wcsrchr(separator, L'.') : NULL;
    Id name;
    BY_HANDLE_FILE_INFORMATION stat;
    if (!separator || (size_t)(separator - slot->source_path) != directory_length ||
        _wcsnicmp(slot->source_path, directory, directory_length) ||
        !suffix || _wcsicmp(suffix, L".opentrack") ||
        slot->retained_worksheet || !observe_exact_class(slot->doc_ptr, g_lookup("OTDocument")) ||
        observe_document(slot->source_path) != slot->doc_ptr || CHAR0(slot->doc_ptr, "isDirty")) return 0;
    name = SEND0(slot->doc_ptr, "fileNameWithoutPathAndExtension");
    if (!name || SEND1(g_lookup("OTDocument"), "docWithName:", name) != slot->doc_ptr) return 0;
    member->slot = slot;
    member->document = slot->doc_ptr;
    member->lock = CreateFileW(slot->source_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                               FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return member->lock != INVALID_HANDLE_VALUE && GetFileInformationByHandle(member->lock, &stat) &&
           !(stat.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY));
}

static int infraatlas_bind_documents(RbInfraAtlasDocumentImport *job, RbDocSlot *owner,
                                     const RbJsonValue *companions)
{
    const WCHAR *separator = wcsrchr(owner->source_path, L'\\');
    Id documents;
    unsigned i, j, count;
    if (!separator || !companions || companions->type != RB_JSON_ARRAY || !companions->count ||
        companions->count >= RB_MAX_DOCS || rb_policy_active_doc_count(&g_policy) != companions->count + 1u ||
        g_observe_root[0] || !job->controller || !CHAR0(job->controller, "versionAllowsSaving")) return 0;
    job->document_count = (unsigned)companions->count + 1u;
    for (i = 0; i < job->document_count; ++i) {
        RbDocSlot *slot = owner;
        if (i) {
            int handle;
            if (!rb_json_as_int(companions->items[i - 1u], &handle) || handle <= 0) return 0;
            slot = rb_policy_find_doc(&g_policy, (unsigned)handle);
        }
        if (!infraatlas_candidate_document(&job->documents[i], slot, owner->source_path,
                                           (size_t)(separator - owner->source_path))) return 0;
        for (j = 0; j < i; ++j) {
            if (job->documents[j].document == job->documents[i].document ||
                !_wcsicmp(job->documents[j].slot->source_path, slot->source_path)) return 0;
        }
    }
    documents = SEND0(g_lookup("OTDocument"), "documentList");
    count = UINT0(documents, "count");
    if (count < job->document_count || count > job->document_count + 1u) return 0;
    for (i = 0; i < count; ++i) {
        Id document = AT(documents, i);
        for (j = 0; j < job->document_count && document != job->documents[j].document; ++j) { }
        if (j == job->document_count && (!live_session_worksheet_is_untitled(document) ||
            CHAR0(document, "isDirty") || UINT0(SEND0(document, "graphicArray"), "count"))) return 0;
    }
    for (i = 0; i < job->document_count; ++i) if (!doc_is_live(job->documents[i].document)) return 0;
    return 1;
}

static int infraatlas_count_routes(Id doc, unsigned *result)
{
    Id graphics = SEND0(doc, "graphicArray");
    unsigned i, count = UINT0(graphics, "count"), total = 0;
    if (!graphics) return 0;
    for (i = 0; i < count; ++i) {
        Id item = AT(graphics, i);
        if (CHAR0(item, "isEndModel")) {
            unsigned n = UINT0(SEND0(item, "routeList"), "count");
            if (n > UINT_MAX - total) return 0;
            total += n;
        }
    }
    *result = total;
    return 1;
}

static int infraatlas_origin_route(RbInfraAtlasRoute *spec, Id doc, const RbJsonValue *row,
                                  char *ansi, size_t ansi_cap, int *last_id)
{
    int first_id;
    if (!row || row->type != RB_JSON_OBJECT) return 0;
    spec->name = rb_json_as_string(rb_json_get(row, "route_name"));
    if (!rb_json_as_int(rb_json_get(row, "start_end_id"), &first_id) || first_id < 0 ||
        !rb_json_as_int(rb_json_get(row, "last_end_id"), last_id) || *last_id < 0 ||
        !spec->name || !*spec->name || !utf8_to_ansi_text(spec->name, ansi, ansi_cap)) return 0;
    spec->first = find_end_by_id(doc, first_id);
    spec->native_name = make_nsstring_ansi(ansi);
    return spec->first && spec->native_name && !infraatlas_route_matches(spec, NULL);
}

static int infraatlas_connector_pair(const RbInfraAtlasDocumentRoute *row)
{
    return row->source_connector && row->receiving_connector &&
           observe_exact_class(row->source_connector, g_lookup("OTConnModel")) &&
           observe_exact_class(row->receiving_connector, g_lookup("OTConnModel")) &&
           SEND0(row->ends[row->continuation - 1u].end, "related") == row->source_connector &&
           SEND0(row->source_connector, "getBlockEnd") == row->receiving_connector &&
           SEND0(row->receiving_connector, "getBlockEnd") == row->source_connector &&
           !CHAR0(row->source_connector, "hasInternalConnection") &&
           !CHAR0(row->receiving_connector, "hasInternalConnection");
}

static int infraatlas_bind_route(RbInfraAtlasDocumentImport *job, RbInfraAtlasDocumentRoute *row,
                                 const RbJsonValue *record, char *ansi, size_t ansi_cap)
{
    const RbJsonValue *keys = rb_json_get(record, "end_keys");
    Id owner = job->documents[0].document;
    int last_id, source_id, receiving_id;
    unsigned i, j;
    if (!infraatlas_origin_route(&row->route, owner, record, ansi, ansi_cap, &last_id)) return 0;
    if (!keys) {
        if (record->count != 3u) return 0;
        row->route.last = find_end_by_id(owner, last_id);
        return row->route.last != NULL;
    }
    if (record->count != 6u || keys->type != RB_JSON_ARRAY || keys->count < 3u ||
        keys->count > RB_MAX_BATCH_IDS || keys->count > RB_INFRAATLAS_MAX_END_KEYS - job->key_count ||
        !rb_json_as_int(rb_json_get(record, "source_connector_id"), &source_id) || source_id < 0 ||
        !rb_json_as_int(rb_json_get(record, "receiving_connector_id"), &receiving_id) || receiving_id < 0) return 0;
    row->ends = &job->keys[job->key_count];
    row->count = (unsigned)keys->count;
    job->key_count += row->count;
    for (i = 0; i < row->count; ++i) {
        const RbJsonValue *key = keys->items[i];
        RbInfraAtlasEndKey *bound = &row->ends[i];
        int index;
        Id doc;
        if (!key || key->type != RB_JSON_ARRAY || key->count != 2u ||
            !rb_json_as_int(key->items[0], &index) || index < 0 || (unsigned)index >= job->document_count ||
            !rb_json_as_int(key->items[1], &bound->id) || bound->id < 0) return 0;
        bound->document_index = (unsigned)index;
        if (index && !row->continuation) {
            row->continuation = i;
            row->receiving_document = (unsigned)index;
        }
        if ((i == 0u && index) || (row->continuation && (unsigned)index != row->receiving_document)) return 0;
        doc = job->documents[index].document;
        bound->end = find_end_by_id(doc, bound->id);
        if (!observe_exact_class(bound->end, g_lookup("OTEndModel")) ||
            SEND0(bound->end, "document") != doc) return 0;
        for (j = 0; j < i; ++j) if (bound->end == row->ends[j].end) return 0;
    }
    if (!row->continuation || row->ends[0].end != row->route.first || row->ends[row->count - 1u].id != last_id) return 0;
    row->route.last = row->ends[row->count - 1u].end;
    row->source_connector = find_end_by_id(owner, source_id);
    row->receiving_connector = find_end_by_id(job->documents[row->receiving_document].document, receiving_id);
    return infraatlas_connector_pair(row) &&
           !infraatlas_route_matches_at(row->receiving_connector, row->route.native_name, NULL, NULL);
}

static int infraatlas_exact_route(Id native, const RbInfraAtlasDocumentRoute *row)
{
    unsigned i;
    if (!observe_exact_class(native, g_lookup("OTRoute")) ||
        SEND0(native, "firstEnd") != row->route.first || SEND0(native, "lastEnd") != row->route.last ||
        INT0(native, "indexOfFirstEndInOtherDoc") != (row->continuation ? (int)row->continuation : -1)) return 0;
    if (!row->count) return 1;
    if (!infraatlas_connector_pair(row) || UINT0(native, "count") != row->count ||
        INT0(native, "countConnectorsWithDocChange") != 1) return 0;
    for (i = 0; i < row->count; ++i) if (AT(native, i) != row->ends[i].end) return 0;
    return 1;
}

static int infraatlas_has_unique_candidate(const RbInfraAtlasDocumentRoute *row)
{
    Id candidates = SEND0(row->route.first, "tempRouteList");
    unsigned i, count = UINT0(candidates, "count"), exact = 0;
    for (i = 0; i < count; ++i) {
        if (infraatlas_exact_route(AT(candidates, i), row) && ++exact > 1u) return 0;
    }
    return exact == 1u;
}

static void infraatlas_restore_temp_list(RbInfraAtlasDocumentImport *job)
{
    if (job->temp_owner) VOID1(job->temp_owner, "setTempRouteList:", job->previous_temp);
    job->temp_owner = NULL;
    if (job->previous_temp) VOID0(job->previous_temp, "release");
    job->previous_temp = NULL;
    if (job->selected) VOID0(job->selected, "release");
    job->selected = NULL;
}

static void infraatlas_restore_parser(RbInfraAtlasDocumentImport *job)
{
    Id owner = job->documents[0].document;
    unsigned i;
    if (job->scratch_bound) {
        memcpy((char *)owner + job->scratch_ivar->offset, &job->previous_scratch, sizeof(job->previous_scratch));
        for (i = 0; i < _countof(job->flags); ++i) {
            *((char *)owner + job->flags[i]->offset) = job->previous_flags[i];
        }
        job->scratch_bound = 0;
    }
    if (job->parser) VOID0(job->parser, "release");
    job->parser = NULL;
    if (job->scratch) VOID0(job->scratch, "release");
    job->scratch = NULL;
}

static int infraatlas_verify_receiving_fragment(const RbInfraAtlasDocumentRoute *row)
{
    Id fragment;
    unsigned i, tail = row->count - row->continuation;
    if (infraatlas_route_matches_at(row->receiving_connector, row->route.native_name, &fragment, NULL) != 1u ||
        !observe_exact_class(fragment, g_lookup("OTRoute")) || UINT0(fragment, "count") != tail ||
        INT0(fragment, "indexOfFirstEndInOtherDoc") != -1 ||
        INT0(fragment, "arrayID") != INT0(row->route.imported, "arrayID") ||
        INT0(fragment, "arrayStartID") != INT0(row->route.imported, "arrayStartID") ||
        UINT0(SEND0(fragment, "groupStartElems"), "count") || UINT0(SEND0(fragment, "sigIndList"), "count")) return 0;
    for (i = 0; i < tail; ++i) if (AT(fragment, i) != row->ends[row->continuation + i].end) return 0;
    return 1;
}

static int infraatlas_fetch_selected(RbInfraAtlasDocumentImport *job, RbInfraAtlasDocumentRoute *row)
{
    Id first = row->route.first, draft, fetched, routes = SEND0(first, "routeList"), installed;
    unsigned position, before;
    int assigned = INT0(first, "highestGivenRspID");
    if (assigned < -1 || assigned == INT_MAX ||
        infraatlas_route_matches_at(first, row->route.native_name, &draft, &position) != 1u ||
        draft != row->route.imported || !infraatlas_exact_route(draft, row) ||
        (row->continuation && infraatlas_route_matches_at(row->receiving_connector,
                                                         row->route.native_name, NULL, NULL))) return 0;
    job->selected = SEND_UINT(SEND0(g_lookup("OTRouteList"), "alloc"), "initWithCapacity:", 1u);
    if (!job->selected) return 0;
    VOID1(job->selected, "addObject:", draft);
    job->previous_temp = SEND0(SEND0(first, "tempRouteList"), "retain");
    job->temp_owner = first;
    VOID1(first, "setTempRouteList:", job->selected);
    installed = SEND0(first, "tempRouteList");
    if (UINT0(installed, "count") != 1u || !infraatlas_exact_route(AT(installed, 0), row)) return 0;
    before = UINT0(routes, "count");
    ((void (__cdecl *)(Id, Sel, unsigned))g_objc_send)(routes, SEL("removeObjectAtIndex:"), position);
    if (UINT0(routes, "count") + 1u != before || infraatlas_route_matches(&row->route, NULL)) return 0;
    /* Fetch only the XML-selected draft. The stock routine installs its paired fragment and allocates both IDs. */
    VOID0(first, "fetchRoutes");
    infraatlas_restore_temp_list(job);
    if (g_alert_triggered || UINT0(routes, "count") != before ||
        infraatlas_route_matches(&row->route, &fetched) != 1u || !infraatlas_exact_route(fetched, row) ||
        INT0(fetched, "arrayID") != assigned + 1 || INT0(fetched, "arrayStartID") != INT0(first, "identification")) return 0;
    row->route.imported = fetched;
    return !row->continuation || infraatlas_verify_receiving_fragment(row);
}

static void infraatlas_import_across_documents(void *raw)
{
    RbInfraAtlasDocumentImport *job = raw;
    Id owner = job->documents[0].document;
    unsigned i, n;
    job->failure = "Original route search did not return the exact unique cross-document movement";
    job->phase = 1u;
    VOID1(owner, "searchAllRoutes:", owner);
    if (g_alert_triggered) return;
    for (i = 0; i < job->route_count; ++i) {
        if (job->routes[i].continuation && !infraatlas_has_unique_candidate(&job->routes[i])) return;
    }

    job->failure = "Stock InfraAtlas XML did not produce only the reviewed Route drafts";
    job->scratch = SEND_UINT(SEND0(g_lookup("NSMutableString"), "alloc"), "initWithCapacity:", 100u);
    job->parser = SEND1(SEND0(g_lookup("OTXmlParser"), "alloc"), "initWithFile:", job->xml_name);
    if (!job->scratch || !job->parser) return;
    memcpy(&job->previous_scratch, (char *)owner + job->scratch_ivar->offset, sizeof(job->previous_scratch));
    memcpy((char *)owner + job->scratch_ivar->offset, &job->scratch, sizeof(job->scratch));
    for (i = 0; i < _countof(job->flags); ++i) {
        char *flag = (char *)owner + job->flags[i]->offset;
        job->previous_flags[i] = *flag;
        *flag = 0;
    }
    job->scratch_bound = 1;
    VOID_CHAR(job->parser, "setStandalone:", 1);
    VOID_CHAR(job->parser, "setDebug:", 0);
    VOID1(job->parser, "setImportController:", owner);
    VOID0(job->parser, "parseXML");
    infraatlas_restore_parser(job);
    if (g_alert_triggered) return;
    for (i = 0; i < job->document_count; ++i) {
        if (!infraatlas_count_routes(job->documents[i].document, &n) ||
            n != job->documents[i].routes_before + (i == 0 ? job->route_count : 0u)) return;
    }
    for (i = 0; i < job->route_count; ++i) {
        RbInfraAtlasDocumentRoute *row = &job->routes[i];
        if (infraatlas_route_matches(&row->route, &row->route.imported) != 1u ||
            !infraatlas_exact_route(row->route.imported, row)) return;
    }

    job->failure = "Original selected Route fetch did not install the verified primary and receiving fragments";
    for (i = 0; i < job->route_count; ++i) if (!infraatlas_fetch_selected(job, &job->routes[i])) return;
    for (i = 0; i < job->document_count; ++i) {
        RbInfraAtlasDocument *member = &job->documents[i];
        if (!doc_is_live(member->document) ||
            observe_document(member->slot->source_path) != member->document ||
            !infraatlas_count_routes(member->document, &n) || n != member->routes_before + member->added_routes ||
            (CHAR0(member->document, "isDirty") != 0) != (member->added_routes != 0u)) return;
    }
    job->completed = 1;
}

static void infraatlas_cleanup_document_import(void *raw)
{
    RbInfraAtlasDocumentImport *job = raw;
    infraatlas_restore_temp_list(job);
    infraatlas_restore_parser(job);
}

typedef struct {
    Id controller, document;
    int closed;
} RbInfraAtlasDiscard;

static void infraatlas_discard_document(void *raw)
{
    RbInfraAtlasDiscard *discard = raw;
    if (doc_is_live(discard->document)) BOOL_CLOSE(discard->controller, "docClose:ask:", discard->document, 0);
    discard->closed = !doc_is_live(discard->document);
}

static int infraatlas_discard_candidates(RbInfraAtlasDocumentImport *job)
{
    unsigned i;
    int discarded = 1;
    for (i = 0; i < job->document_count; ++i) {
        RbInfraAtlasDocument *member = &job->documents[i];
        unsigned handle = member->slot->handle_id;
        RbInfraAtlasDiscard discard = {job->controller, member->document, 0};
        __try {
            if (rb_exception_invoke(infraatlas_discard_document, &discard, NULL) != 1 || !discard.closed) discarded = 0;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            discarded = 0;
        }
        /* A failed native batch must never leave a writable bridge handle to a partial draft. */
        rb_policy_unregister_doc(&g_policy, handle);
    }
    return discarded;
}

static void infraatlas_write_cross_route(RbJsonBuf *out, const RbInfraAtlasDocumentRoute *row)
{
    unsigned i;
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "route_name", 0); rb_jbuf_str(out, row->route.name);
    rb_jbuf_key(out, "start_end_id", 1); rb_jbuf_int(out, INT0(row->route.first, "identification"));
    rb_jbuf_key(out, "last_end_id", 1); rb_jbuf_int(out, INT0(row->route.last, "identification"));
    rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, INT0(row->route.imported, "arrayID"));
    if (row->continuation) {
        rb_jbuf_key(out, "source_connector_id", 1); rb_jbuf_int(out, INT0(row->source_connector, "identification"));
        rb_jbuf_key(out, "receiving_connector_id", 1); rb_jbuf_int(out, INT0(row->receiving_connector, "identification"));
        rb_jbuf_key(out, "continuation_index", 1); rb_jbuf_uint(out, row->continuation);
        rb_jbuf_key(out, "end_keys", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < row->count; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_char(out, '[');
            rb_jbuf_uint(out, row->ends[i].document_index);
            rb_jbuf_char(out, ',');
            rb_jbuf_int(out, row->ends[i].id);
            rb_jbuf_char(out, ']');
        }
        rb_jbuf_char(out, ']');
    }
    rb_jbuf_char(out, '}');
}

static void handle_cross_document_infraatlas(RbExecCtx *ctx, RbDocSlot *slot, const RbJsonValue *companions)
{
    static const char *flags[] = {"xmlRouteGroupImportIsActive", "xmlRouteImportIsActive", "xmlEntryIsReady"};
    const RbJsonValue *routes = rb_json_get(ctx->params, "routes"), *codes = rb_json_get(ctx->params, "aspect_codes");
    const char *expected_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *error_code = "INVALID_PARAMS";
    const char *detail = "Use clean owned worksheet copies in one folder and exact new Route and Connector identities";
    char ansi[RB_MAX_PATH_LEN];
    int signal_id, mapped_codes[RB_MAX_BATCH_IDS], invoked = 0;
    unsigned i, j;
    Id signal;
    RbInfraAtlasDocumentImport *job = (RbInfraAtlasDocumentImport *)calloc(1, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "Could not allocate the InfraAtlas import review");
        return;
    }
    job->controller = get_controller();
    if (ctx->params->count != 6u || !routes || routes->type != RB_JSON_ARRAY || !routes->count ||
        routes->count > RB_MAX_BATCH_IDS || !codes || codes->type != RB_JSON_ARRAY || codes->count > RB_MAX_BATCH_IDS ||
        !rb_json_as_int(rb_json_get(ctx->params, "mapping_signal_id"), &signal_id) || signal_id < 0 ||
        !infraatlas_bind_documents(job, slot, companions)) goto done;
    signal = find_graphic_by_id(slot->doc_ptr, signal_id);
    if (!observe_exact_class(signal, g_lookup("OTSignalModel"))) goto done;
    for (i = 0; i < codes->count; ++i) {
        const char *code = rb_json_as_string(codes->items[i]);
        Id label;
        if (!code || !*code || !utf8_to_ansi_text(code, ansi, sizeof(ansi)) || !(label = make_nsstring_ansi(ansi))) goto done;
        mapped_codes[i] = INT1(signal, "indicationForRailMLPlusSignalAspectString:", label);
    }
    job->route_count = (unsigned)routes->count;
    job->documents[0].added_routes = job->route_count;
    for (i = 0; i < job->document_count; ++i) {
        if (!infraatlas_count_routes(job->documents[i].document, &job->documents[i].routes_before) ||
            job->documents[i].routes_before > UINT_MAX - job->route_count) goto done;
    }
    for (i = 0; i < job->route_count; ++i) {
        RbInfraAtlasDocumentRoute *row = &job->routes[i];
        if (!infraatlas_bind_route(job, row, routes->items[i], ansi, sizeof(ansi))) goto done;
        if (row->continuation) ++job->documents[row->receiving_document].added_routes;
        for (j = 0; j < i; ++j) {
            RbInfraAtlasDocumentRoute *previous = &job->routes[j];
            if (!strcmp(previous->route.name, row->route.name) && (previous->route.first == row->route.first ||
                (row->receiving_connector && previous->receiving_connector == row->receiving_connector))) goto done;
        }
    }
    if (!job->key_count) goto done;
    if (!infraatlas_open_bound_xml(ctx, slot, expected_sha, ansi, sizeof(ansi)) ||
        !(job->xml_name = make_nsstring_ansi(ansi))) {
        error_code = "INFRAATLAS_SOURCE";
        detail = "The owned SHA-bound standalone InfraAtlas XML sidecar is missing or invalid";
        goto done;
    }
    job->scratch_ivar = g_get_ivar(g_lookup("OTDocument"), "xmlImportString");
    if (!job->scratch_ivar) goto done;
    for (i = 0; i < _countof(flags); ++i) {
        job->flags[i] = g_get_ivar(g_lookup("OTDocument"), flags[i]);
        if (!job->flags[i]) goto done;
    }
    __try {
        invoked = rb_exception_invoke(infraatlas_import_across_documents, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = 0;
    }
    __try {
        if (rb_exception_invoke(infraatlas_cleanup_document_import, job, NULL) != 1) invoked = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = 0;
    }
    if (invoked != 1 || !job->completed || g_alert_triggered) {
        error_code = "INFRAATLAS_NATIVE_IMPORT";
        detail = job->failure;
        if (job->phase && !infraatlas_discard_candidates(job)) {
            error_code = "INFRAATLAS_CANDIDATE_DISCARD_UNVERIFIED";
            detail = "Discard the owned original session without saving any of its staged worksheets";
        }
        goto done;
    }

    ++g_policy.world_epoch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_sha256", 0); rb_jbuf_str(&ctx->response, expected_sha);
    rb_jbuf_key(&ctx->response, "routes", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < job->route_count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        infraatlas_write_cross_route(&ctx->response, &job->routes[i]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "aspect_codes", 1); rb_jbuf_char(&ctx->response, '{');
    for (i = 0; i < codes->count; ++i) {
        rb_jbuf_key(&ctx->response, rb_json_as_string(codes->items[i]), i != 0);
        rb_jbuf_int(&ctx->response, mapped_codes[i]);
    }
    rb_jbuf_char(&ctx->response, '}');
    end_ok_json(&ctx->response);
    if (ctx->response.failed) {
        (void)infraatlas_discard_candidates(job);
        rb_jbuf_free(&ctx->response);
        rb_jbuf_init(&ctx->response);
        error_code = "INFRAATLAS_NATIVE_IMPORT";
        detail = "Original Route receipt exceeded the bridge response limit; the staged batch was discarded";
        goto done;
    }
    error_code = NULL;

done:
    for (i = 0; i < job->document_count; ++i) {
        HANDLE file = job->documents[i].lock;
        if (file && file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    free(job);
    if (error_code) write_error_json(&ctx->response, ctx->id_val, error_code, detail);
}

static void handle_import_infraatlas_routes(RbExecCtx *ctx)
{
    static const char *flags[] = {"xmlRouteGroupImportIsActive", "xmlRouteImportIsActive", "xmlEntryIsReady"};
    char error_code[64];
    char error[192];
    char ansi[RB_MAX_PATH_LEN];
    RbDocSlot *slot = resolve_live_doc(ctx->params, error_code, sizeof(error_code), error, sizeof(error));
    const RbJsonValue *routes = rb_json_get(ctx->params, "routes");
    const RbJsonValue *codes = rb_json_get(ctx->params, "aspect_codes");
    const char *expected_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    RbInfraAtlasRoute specs[RB_MAX_BATCH_IDS];
    int mapped_codes[RB_MAX_BATCH_IDS];
    Class document_class = g_lookup("OTDocument");
    Class parser_class = g_lookup("OTXmlParser");
    Class string_class = g_lookup("NSMutableString");
    const Ivar *scratch_ivar = document_class ? g_get_ivar(document_class, "xmlImportString") : NULL;
    size_t i;
    int signal_id;
    Id signal;
    Id doc;
    Id parser;
    Id scratch;
    Id vacant = NULL;

    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, error_code, error);
        return;
    }
    if (rb_json_get(ctx->params, "cross_documents")) {
        handle_cross_document_infraatlas(ctx, slot, rb_json_get(ctx->params, "cross_documents"));
        return;
    }
    doc = (Id)slot->doc_ptr;
    if (!routes || routes->type != RB_JSON_ARRAY || routes->count > RB_MAX_BATCH_IDS ||
        !codes || codes->type != RB_JSON_ARRAY || codes->count > RB_MAX_BATCH_IDS ||
        !rb_json_as_int(rb_json_get(ctx->params, "mapping_signal_id"), &signal_id) || signal_id < 0) {
        goto invalid;
    }
    signal = find_graphic_by_id(doc, signal_id);
    if (!signal || !CHAR0(signal, "isSignalModel")) goto invalid;
    for (i = 0; i < routes->count; ++i) {
        const RbJsonValue *row = routes->items[i];
        RbInfraAtlasRoute *spec = &specs[i];
        int first_id;
        int last_id;
        spec->name = rb_json_as_string(rb_json_get(row, "route_name"));
        if (!rb_json_as_int(rb_json_get(row, "start_end_id"), &first_id) || first_id < 0 ||
            !rb_json_as_int(rb_json_get(row, "last_end_id"), &last_id) || last_id < 0 ||
            !spec->name || !*spec->name || !utf8_to_ansi_text(spec->name, ansi, sizeof(ansi))) goto invalid;
        spec->first = find_end_by_id(doc, first_id);
        spec->last = find_end_by_id(doc, last_id);
        spec->native_name = make_nsstring_ansi(ansi);
        if (!spec->first || !spec->last || !spec->native_name || infraatlas_route_matches(spec, NULL)) goto invalid;
    }
    for (i = 0; i < codes->count; ++i) {
        const char *code = rb_json_as_string(codes->items[i]);
        Id label;
        if (!code || !*code || !utf8_to_ansi_text(code, ansi, sizeof(ansi))) goto invalid;
        label = make_nsstring_ansi(ansi);
        if (!label) goto invalid;
        mapped_codes[i] = INT1(signal, "indicationForRailMLPlusSignalAspectString:", label);
    }
    if (!parser_class || !string_class || !scratch_ivar ||
        !infraatlas_open_bound_xml(ctx, slot, expected_sha, ansi, sizeof(ansi))) {
        write_error_json(&ctx->response, ctx->id_val, "INFRAATLAS_SOURCE",
                         "The owned, SHA-bound standalone InfraAtlas XML sidecar is missing or invalid");
        return;
    }
    /* Original searchAllRoutes: builds temporary candidates. Do not fetch every
     * route into the real lists. The XML document callbacks append selected routes. */
    scratch = SEND_UINT(SEND0(string_class, "alloc"), "initWithCapacity:", 100u);
    if (!scratch) goto native_failed;
    memcpy((char *)doc + scratch_ivar->offset, &scratch, sizeof(scratch));
    for (i = 0; i < _countof(flags); ++i) {
        const Ivar *flag = g_get_ivar(document_class, flags[i]);
        if (!flag) goto native_failed; /* verified at session initialization */
        *((char *)doc + flag->offset) = 0;
    }
    VOID1(doc, "searchAllRoutes:", doc);
    parser = SEND1(SEND0(parser_class, "alloc"), "initWithFile:", make_nsstring_ansi(ansi));
    if (!parser) goto native_failed;
    VOID_CHAR(parser, "setStandalone:", 1);
    VOID_CHAR(parser, "setDebug:", 0);
    VOID1(parser, "setImportController:", doc);
    VOID0(parser, "parseXML");
    VOID0(parser, "release");
    memcpy((char *)doc + scratch_ivar->offset, &vacant, sizeof(vacant));
    VOID0(scratch, "release");
    VOID0(doc, "dirty");
    ++g_policy.world_epoch;

    for (i = 0; i < routes->count; ++i) {
        RbInfraAtlasRoute *spec = &specs[i];
        if (infraatlas_route_matches(spec, &spec->imported) != 1 ||
            SEND0(spec->imported, "firstEnd") != spec->first ||
            SEND0(spec->imported, "lastEnd") != spec->last) goto native_failed;
    }
    /* XML import appends copies of temporary routes without assigning their
     * archive IDs. Finalize only the verified imports as fetchRoutes does. */
    for (i = 0; i < routes->count; ++i) {
        RbInfraAtlasRoute *spec = &specs[i];
        int assigned = INT0(spec->first, "highestGivenRspID");
        int first_id = INT0(spec->first, "identification");
        int route_id;
        if (assigned < -1 || assigned == INT_MAX) goto native_failed;
        route_id = INT0(spec->first, "createNewRspID");
        if (route_id != assigned + 1) goto native_failed;
        VOID_INT2(spec->imported, "setArrayID:andArrayStartID:", route_id, first_id);
        if (INT0(spec->imported, "arrayID") != route_id ||
            INT0(spec->imported, "arrayStartID") != first_id) goto native_failed;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_sha256", 0); rb_jbuf_str(&ctx->response, expected_sha);
    rb_jbuf_key(&ctx->response, "routes", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < routes->count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "route_name", 0); rb_jbuf_str(&ctx->response, specs[i].name);
        rb_jbuf_key(&ctx->response, "start_end_id", 1);
        rb_jbuf_int(&ctx->response, INT0(specs[i].first, "identification"));
        rb_jbuf_key(&ctx->response, "last_end_id", 1);
        rb_jbuf_int(&ctx->response, INT0(specs[i].last, "identification"));
        rb_jbuf_key(&ctx->response, "array_id", 1);
        rb_jbuf_int(&ctx->response, INT0(specs[i].imported, "arrayID"));
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "aspect_codes", 1);
    rb_jbuf_char(&ctx->response, '{');
    for (i = 0; i < codes->count; ++i) {
        rb_jbuf_key(&ctx->response, rb_json_as_string(codes->items[i]), i != 0);
        rb_jbuf_int(&ctx->response, mapped_codes[i]);
    }
    rb_jbuf_char(&ctx->response, '}');
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use exact local, new Route names with End IDs and a known Signal for native aspect conversion");
    return;

native_failed:
    write_error_json(&ctx->response, ctx->id_val, "INFRAATLAS_NATIVE_IMPORT",
                     "Stock InfraAtlas import did not produce the requested unique local Route identities");
}
