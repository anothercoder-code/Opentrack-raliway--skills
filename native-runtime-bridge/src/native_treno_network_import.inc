/* Stock Treno Itineraries in an isolated worksheet set and one Dest catalog. */
#define RB_TNI_MAX_ITEMS 256u
#define RB_TNI_MAX_REFS 4096u
#define RB_TNI_DRAFT_OFFSET 604
#define RB_TNI_REPLACE_ALL_OFFSET 621

typedef enum {
    RB_TNI_CONFLICT_UNREVIEWED, RB_TNI_CONFLICT_KEEP, RB_TNI_CONFLICT_REPLACE, RB_TNI_CONFLICT_REPLACE_ALL
} RbTniConflictPolicy;

static const char *const g_treno_conflict_policy_names[] = {"", "keep", "replace", "replace_all"};

typedef struct {
    Id name, description;
    unsigned first, count, owner_index;
    int first_end, has_description, skip, source_name;
} RbTniItinerary;

typedef struct {
    unsigned incoming, previous;
    Id source_definition, source_index, source_first, source_description, source_members, seen;
} RbTniConflict;

typedef struct {
    Id doc, definitions;
    unsigned handle, epoch, graphics, definitions_before;
    int expected_dirty, save_attempted, saved;
    HANDLE source_lock, copy_lock;
    WCHAR source_path[RB_MAX_PATH_LEN], path[RB_MAX_PATH_LEN];
    char sha[65], output_sha[65], text[RB_TRENO_PATH_TEXT];
} RbTniDependency;

typedef struct {
    RbExecCtx *ctx;
    RbExportDbRun encoding;
    Id app, prefs, inspector, doc, definitions, index, global_dests, ordinary_paths;
    unsigned handle, epoch, item_count, references, rebind_count;
    unsigned definitions_before, index_before, global_before, graphics_before;
    int import_called, memory_verified, worksheet_called, worksheet_saved, dest_called, dest_saved, originals_ok;
    const char *status, *preflight_error;
    HANDLE source_worksheet, source_dest, source_xml, candidate_directory, stage_file, stage_lock;
    WCHAR source_ws_path[RB_MAX_PATH_LEN], source_dest_path[RB_MAX_PATH_LEN], xml_path[RB_MAX_PATH_LEN];
    WCHAR worksheet_path[RB_MAX_PATH_LEN], dest_path[RB_MAX_PATH_LEN], backup_path[RB_MAX_PATH_LEN];
    WCHAR parent[RB_MAX_PATH_LEN], stage[RB_MAX_PATH_LEN];
    char worksheet_text[RB_TRENO_PATH_TEXT], dest_text[RB_TRENO_PATH_TEXT], stem[RB_TRENO_NAME_TEXT];
    char source_ws_sha[65], source_dest_sha[65], source_xml_sha[65], worksheet_sha[65], dest_sha[65];
    RbTniItinerary items[RB_TNI_MAX_ITEMS];
    Id paths[RB_TNI_MAX_REFS], rebind_rows[16000];
    BYTE rebind_documents[16000];
    RbTniDependency *dependencies;
    unsigned dependency_count, handoffs;
    const RbJsonValue *expected_spans, *itinerary_owners;
    const RbJsonValue *shunting_reviews[RB_TNI_MAX_REFS];
    unsigned shunting_references;
    unsigned itinerary_additions[RB_MAX_DOCS];
    unsigned itinerary_removals[RB_MAX_DOCS], itinerary_replaced, itinerary_skips;
    int itineraries_applied, worksheet_unchanged;
    Id previous_path_last, previous_path_document;
    RbTniConflictPolicy conflict_policy;
    const RbJsonValue *conflict_names;
    unsigned conflict_count, conflict_prompts, source_replacements, source_conflicts;
    RbTniConflict conflicts[RB_TNI_MAX_ITEMS];
    Id preserved_definitions[RB_MAX_DOCS], preserved_index;
    Id course_list, course_memberships;
} RbTni;

static RbTni *g_treno_itinerary_prompt;

static int tni_convert(const char *text, WCHAR path[RB_MAX_PATH_LEN])
{
    char ansi[RB_MAX_PATH_LEN], error[96];
    return rb_policy_validate_open_path(text, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) &&
           live_plain_path(path, 1);
}

static int tni_file(const WCHAR *path, const char *expected, HANDLE *lock, BY_HANDLE_FILE_INFORMATION *info)
{
    char sha[65];
    *lock = INVALID_HANDLE_VALUE;
    if (!live_plain_path(path, 1)) return 0;
    *lock = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return *lock != INVALID_HANDLE_VALUE && GetFileInformationByHandle(*lock, info) && info->nNumberOfLinks == 1u &&
           !(info->dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           save_all_existing_digest(path, sha) && !strcmp(sha, expected);
}

static int tni_distinct(const BY_HANDLE_FILE_INFORMATION *left, const BY_HANDLE_FILE_INFORMATION *right)
{
    return left->dwVolumeSerialNumber != right->dwVolumeSerialNumber ||
           left->nFileIndexHigh != right->nFileIndexHigh || left->nFileIndexLow != right->nFileIndexLow;
}

static int tni_match_name(Id left, Id right)
{
    return left && right && CHAR1(SEND0(left, "uppercaseString"), "isEqualToString:", SEND0(right, "uppercaseString"));
}

static int tni_conflict_fingerprint(void)
{
    static const struct {
        const char *cls, *selector, *type;
        DWORD rva;
        BYTE prefix[16];
    } methods[] = {
        {"OTController", "askItineraryReplaceAllForName:", "i12@0:4@8", 0x23c78u,
         {0x55,0x89,0xe5,0x57,0x56,0x53,0x6a,0x00,0x68,0xf0,0xa4,0x84,0x00,0x68,0x0c,0xc6}},
        {"OTDestInspector", "xmlStartElement:", "v12@0:4@8", 0x8fac8u,
         {0x55,0x89,0xe5,0x57,0x56,0x53,0x8b,0x7d,0x08,0x8b,0x5d,0x10,0x68,0x20,0x23,0x86}},
        {"OTDestInspector", "xmlEndElement:", "v12@0:4@8", 0x90300u,
         {0x55,0x89,0xe5,0x57,0x56,0x53,0x8b,0x75,0x08,0x8b,0x7d,0x10,0x68,0x20,0x23,0x86}},
        {"OTDestInspector", "deleteDestWithName:", "v12@0:4@8", 0x8abc0u,
         {0x55,0x89,0xe5,0x57,0x56,0x53,0x8b,0x5d,0x08,0x8b,0x7d,0x10,0x57,0xff,0x35,0x74}},
        {"OTDestInspector", "createDestWithDest:", "v12@0:4@8", 0x8d40cu,
         {0x55,0x89,0xe5,0x57,0x56,0x53,0x8b,0x7d,0x10,0x85,0xff,0x0f,0x84,0x96,0x02,0x00}},
    };
    static const BYTE alert_call[] = {0xff,0xd0,0x83,0xf8,0x01,0x75,0x08};
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    Class inspector = g_lookup("OTDestInspector");
    const Ivar *draft = inspector ? g_get_ivar(inspector, "xmlImportDest") : NULL;
    const Ivar *replace_all = inspector ? g_get_ivar(inspector, "xmlReplaceAllFlag") : NULL;
    unsigned i;
    if (!g_fingerprinted || !base || memcmp(base + 0x23e3du, alert_call, sizeof(alert_call)) ||
        !draft || !draft->types || strcmp(draft->types, "@\"OTDest\"") || draft->offset != RB_TNI_DRAFT_OFFSET ||
        !replace_all || !replace_all->types || strcmp(replace_all->types, "c") ||
        replace_all->offset != RB_TNI_REPLACE_ALL_OFFSET) return 0;
    for (i = 0; i < _countof(methods); ++i) {
        Class cls = g_lookup(methods[i].cls);
        Method *method = cls ? g_get_method(cls, SEL(methods[i].selector)) : NULL;
        if (!method || !method->types || strcmp(method->types, methods[i].type) ||
            (const BYTE *)method->imp != base + methods[i].rva ||
            memcmp(method->imp, methods[i].prefix, sizeof(methods[i].prefix))) return 0;
    }
    return 1;
}

static int tni_idle_parser(Id inspector)
{
    static const char *const names[] = {"xmlDestImportIsActive", "xmlItineraryImportIsActive",
        "xmlPathImportIsActive", "xmlTrafitPathImportIsActive", "xmlEntryIsReady", "xmlRouteRuleImportIsActive"};
    Class cls = g_lookup("OTDestInspector");
    unsigned i;
    for (i = 0; i < _countof(names); ++i) {
        const Ivar *flag = g_get_ivar(cls, names[i]);
        if (!flag || *((const BYTE *)inspector + flag->offset)) return 0;
    }
    return 1;
}

static int tni_document_index(const RbTni *job, Id doc)
{
    unsigned i;
    if (!doc) return -1;
    if (doc == job->doc) return 0;
    for (i = 0; i < job->dependency_count; ++i) {
        if (job->dependencies[i].doc == doc) return (int)i + 1;
    }
    return -1;
}

static int tni_documents_bound(const RbTni *job, Id documents)
{
    BYTE seen[RB_MAX_DOCS] = {0};
    unsigned i;
    if (!documents || UINT0(documents, "count") != job->dependency_count + 1u) return 0;
    for (i = 0; i <= job->dependency_count; ++i) {
        int index = tni_document_index(job, AT(documents, i));
        if (index < 0 || seen[index]) return 0;
        seen[index] = 1u;
    }
    for (i = 0; i < job->dependency_count; ++i) {
        const RbTniDependency *row = &job->dependencies[i];
        RbDocSlot *slot = rb_policy_find_doc(&g_policy, row->handle);
        if (!slot || slot->doc_ptr != row->doc || slot->doc_epoch != row->epoch ||
            _wcsicmp(slot->source_path, row->path) || observe_document(row->path) != row->doc ||
            (CHAR0(row->doc, "isDirty") != 0) != row->expected_dirty ||
            SEND0(row->doc, "destList") != row->definitions ||
            UINT0(row->definitions, "count") + (job->itineraries_applied ? job->itinerary_removals[i + 1u] : 0u) !=
                row->definitions_before + (job->itineraries_applied ? job->itinerary_additions[i + 1u] : 0u) ||
            UINT0(SEND0(row->doc, "graphicArray"), "count") != row->graphics) return 0;
    }
    return 1;
}

static int tni_bound(const RbTni *job)
{
    Id documents;
    dismiss_startup_empty_untitled_docs(job->app);
    documents = SEND0(g_lookup("OTDocument"), "documentList");
    RbDocSlot *slot = rb_policy_find_doc(&g_policy, job->handle);
    WCHAR current[RB_MAX_PATH_LEN];
    char path[RB_TRENO_PATH_TEXT];
    if (!treno_course_idle(job->app) || SEND0(job->app, "preferencesController") != job->prefs ||
        SEND0(job->app, "getDestInspector") != job->inspector ||
        !slot || slot->doc_ptr != job->doc || slot->doc_epoch != job->epoch || _wcsicmp(slot->source_path, job->worksheet_path) ||
        !tni_documents_bound(job, documents) ||
        observe_document(job->worksheet_path) != job->doc ||
        SEND0(job->doc, "destList") != job->definitions ||
        SEND0(job->inspector, "destList") != job->global_dests ||
        SEND0(job->inspector, "destInfoList") != job->index ||
        UINT0(SEND0(job->doc, "graphicArray"), "count") != job->graphics_before) return 0;
    read_nsstring_utf8(SEND0(job->prefs, "destInfoFileName"), path, sizeof(path));
    return tni_convert(path, current) && !_wcsicmp(current, job->dest_path);
}

static int protim_method(Class cls, const char *selector, const char *types, DWORD va);

static int tni_refresh_global_itineraries(RbTni *job)
{
    /* A hidden inspector does not automatically collect the open worksheet definitions. */
    if (!protim_method(g_lookup("OTDestInspector"), "updateDestList", "v8@0:4", 0x487bb4u)) return 0;
    VOID0(job->inspector, "updateDestList");
    if (g_alert_triggered || !tni_bound(job)) return 0;
    job->global_before = UINT0(job->global_dests, "count");
    return job->global_before <= 16000u;
}

static int tni_backup_safe(const RbTni *job)
{
    return !CHAR0(job->prefs, "createBackupFiles") || treno_import_absent(job->backup_path);
}

static int tni_disk_baselines(const RbTni *job)
{
    char read[65];
    return save_all_existing_digest(job->worksheet_path, read) && !strcmp(read, job->source_ws_sha) &&
           save_all_existing_digest(job->dest_path, read) && !strcmp(read, job->source_dest_sha);
}

static int tni_dependency_files_unchanged(const RbTni *job)
{
    char read[65];
    unsigned i;
    for (i = 0; i < job->dependency_count; ++i) {
        const RbTniDependency *row = &job->dependencies[i];
        if (!save_all_existing_digest(row->source_path, read) || strcmp(read, row->sha) ||
            !save_all_existing_digest(row->path, read) || strcmp(read, row->saved ? row->output_sha : row->sha))
            return 0;
    }
    return 1;
}

static int tni_originals_unchanged(const RbTni *job)
{
    char read[65];
    return save_all_existing_digest(job->source_ws_path, read) && !strcmp(read, job->source_ws_sha) &&
           save_all_existing_digest(job->source_dest_path, read) && !strcmp(read, job->source_dest_sha) &&
           save_all_existing_digest(job->xml_path, read) && !strcmp(read, job->source_xml_sha) &&
           tni_dependency_files_unchanged(job);
}

static Id tni_find(Id list, const char *getter, Id name)
{
    unsigned i, count = UINT0(list, "count");
    for (i = 0; i < count; ++i) {
        Id item = AT(list, i);
        if (tni_match_name(SEND0(item, getter), name)) return item;
    }
    return NULL;
}

static int tni_row_path(Id row, WCHAR actual[RB_MAX_PATH_LEN])
{
    char path[RB_TRENO_PATH_TEXT], ansi[RB_MAX_PATH_LEN], error[96];
    read_nsstring_utf8(SEND0(row, "docFileName"), path, sizeof(path));
    return rb_policy_utf8_to_wide_and_ansi(path, actual, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error));
}

static void tni_put(Id dictionary, Id key, Id value)
{
    ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(dictionary, SEL("setObject:forKey:"), value, key);
}

static Id tni_snapshot_rows(Id list, const char *getter, unsigned count)
{
    Id snapshot = SEND0(g_lookup("NSMutableDictionary"), "dictionary");
    unsigned i;
    if (!snapshot) return NULL;
    for (i = 0; i < count; ++i) {
        Id item = AT(list, i);
        Id key = SEND0(SEND0(item, getter), "uppercaseString");
        if (!UINT0(key, "length") || SEND1(snapshot, "objectForKey:", key)) return NULL;
        tni_put(snapshot, key, item);
    }
    return snapshot;
}

static int tni_preserved_rows(Id snapshot, Id list, const char *getter)
{
    unsigned i, seen = 0, count = UINT0(list, "count");
    if (!snapshot || count > 16000u + RB_TNI_MAX_ITEMS) return 0;
    for (i = 0; i < count; ++i) {
        Id item = AT(list, i);
        Id key = SEND0(SEND0(item, getter), "uppercaseString");
        Id old = key ? SEND1(snapshot, "objectForKey:", key) : NULL;
        if (!key || (old && old != item)) return 0;
        if (old) ++seen;
    }
    return seen == UINT0(snapshot, "count");
}

static int tni_preserve_original_rows(RbTni *job)
{
    unsigned i;
    job->preserved_index = tni_snapshot_rows(job->index, "itemName", job->index_before);
    job->preserved_definitions[0] = tni_snapshot_rows(job->definitions, "arrayName", job->definitions_before);
    if (!job->preserved_index || !job->preserved_definitions[0]) return 0;
    for (i = 0; i < job->dependency_count; ++i) {
        const RbTniDependency *row = &job->dependencies[i];
        job->preserved_definitions[i + 1u] = tni_snapshot_rows(row->definitions, "arrayName", row->definitions_before);
        if (!job->preserved_definitions[i + 1u]) return 0;
    }
    return 1;
}

static int tni_plan_document_rows(RbTni *job, Id definitions, unsigned definition_count,
                                  const WCHAR *source_path, const WCHAR *candidate_path, unsigned document_index)
{
    Class dictionaries = g_lookup("NSMutableDictionary");
    Id locals = SEND0(dictionaries, "dictionary"), seen = SEND0(dictionaries, "dictionary");
    unsigned i, bound = 0;
    if (!locals || !seen) return 0;
    for (i = 0; i < definition_count; ++i) {
        Id item = AT(definitions, i);
        Id key = SEND0(SEND0(item, "arrayName"), "uppercaseString");
        if (!observe_exact_class(item, g_lookup("OTDest")) || !UINT0(key, "length") ||
            SEND1(locals, "objectForKey:", key)) return 0;
        tni_put(locals, key, item);
    }
    for (i = 0; i < job->index_before; ++i) {
        Id row = AT(job->index, i), name, key, local;
        WCHAR path[RB_MAX_PATH_LEN];
        int origin, candidate, resolved;
        if (!observe_exact_class(row, g_lookup("OTDestInfo"))) return 0;
        name = SEND0(row, "itemName");
        key = SEND0(name, "uppercaseString");
        if (!UINT0(key, "length")) return 0;
        local = SEND1(locals, "objectForKey:", key);
        resolved = tni_row_path(row, path);
        origin = resolved && !_wcsicmp(path, source_path);
        candidate = resolved && !_wcsicmp(path, candidate_path);
        if (!local) {
            if (origin || candidate) return 0;
            continue;
        }
        if (!CHAR1(SEND0(local, "arrayName"), "isEqualToString:", name) ||
            (!origin && !candidate) || SEND1(seen, "objectForKey:", key)) return 0;
        tni_put(seen, key, row);
        ++bound;
        if (origin) {
            if (job->rebind_count >= _countof(job->rebind_rows)) return 0;
            job->rebind_documents[job->rebind_count] = (BYTE)document_index;
            job->rebind_rows[job->rebind_count++] = row;
        }
    }
    return bound == definition_count;
}

static int tni_plan_old_rows(RbTni *job)
{
    unsigned i, definitions = job->definitions_before;
    if (!tni_plan_document_rows(job, job->definitions, job->definitions_before,
                                job->source_ws_path, job->worksheet_path, 0u)) return 0;
    if (!job->dependency_count) return !job->itinerary_owners || definitions == job->index_before;
    for (i = 0; i < job->dependency_count; ++i) {
        const RbTniDependency *row = &job->dependencies[i];
        if (definitions > job->index_before || row->definitions_before > job->index_before - definitions ||
            !tni_plan_document_rows(job, row->definitions, row->definitions_before, row->source_path, row->path, i + 1u))
            return 0;
        definitions += row->definitions_before;
    }
    return definitions == job->index_before;
}

static int tni_rebind_old_rows(RbTni *job)
{
    unsigned i;
    for (i = 0; i < job->rebind_count; ++i) {
        unsigned index = job->rebind_documents[i];
        const RbTniDependency *dependency = index ? &job->dependencies[index - 1u] : NULL;
        Id row = job->rebind_rows[i], candidate = SEND0(dependency ? dependency->doc : job->doc, "docFileName");
        const WCHAR *original = dependency ? dependency->source_path : job->source_ws_path;
        const WCHAR *output = dependency ? dependency->path : job->worksheet_path;
        WCHAR path[RB_MAX_PATH_LEN];
        if (!candidate || !tni_row_path(row, path) || _wcsicmp(path, original)) return 0;
        VOID1(row, "setDocFileName:", candidate);
        if (!tni_row_path(row, path) || _wcsicmp(path, output)) return 0;
    }
    return 1;
}

static int tni_stage(RbTni *job)
{
    BY_HANDLE_FILE_INFORMATION info;
    unsigned i;
    job->candidate_directory = CreateFileW(job->parent, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                            NULL);
    if (job->candidate_directory == INVALID_HANDLE_VALUE ||
        !GetFileInformationByHandle(job->candidate_directory, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return 0;
    for (i = 0; i < 32u; ++i) {
        WCHAR target[RB_MAX_PATH_LEN];
        if (_snwprintf_s(target, _countof(target), _TRUNCATE, L"%ls\\otr-treno-itinerary-%lu-%u.xml",
                          job->parent, GetCurrentProcessId(), ++g_treno_stage_number) < 0) return 0;
        job->stage_file = CreateFileW(target, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
        if (job->stage_file != INVALID_HANDLE_VALUE) {
            wcscpy_s(job->stage, _countof(job->stage), target);
            return 1;
        }
        if (GetLastError() != ERROR_FILE_EXISTS && GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    return 0;
}

static int tni_itinerary(RbTni *job, const char *line, int reviewed_conflict)
{
    char name[RB_TRENO_NAME_TEXT], description[RB_TRENO_NAME_TEXT] = {0};
    RbTniItinerary *item;
    Id native;
    unsigned i;
    int has_description = 0, owner = 0;
    if (job->item_count >= RB_TNI_MAX_ITEMS || strncmp(line, "<itinerary name=", 16u)) return 0;
    line += 16;
    if (!treno_attribute_value(&line, name, sizeof(name)) || !name[strspn(name, " ")]) return 0;
    if (!strncmp(line, " description=", 13u)) {
        line += 13;
        has_description = 1;
        if (!treno_attribute_value(&line, description, sizeof(description))) return 0;
    }
    if (strcmp(line, ">")) return 0;
    native = treno_import_ns_name(name);
    if (!native || (!reviewed_conflict && !job->conflict_names && (tni_find(job->definitions, "arrayName", native) ||
        tni_find(job->global_dests, "arrayName", native) || tni_find(job->index, "itemName", native)))) return 0;
    if (!job->conflict_names) {
        for (i = 0; i < job->item_count; ++i)
            if (tni_match_name(job->items[i].name, native)) return 0;
    }
    if (job->itinerary_owners && (job->item_count >= job->itinerary_owners->count ||
        !rb_json_as_int(job->itinerary_owners->items[job->item_count], &owner) || owner < 0 ||
        (unsigned)owner > job->dependency_count)) return 0;
    item = &job->items[job->item_count++];
    item->owner_index = (unsigned)owner;
    item->name = native;
    item->description = *description ? treno_import_ns_name(description) : make_nsstring_ansi("");
    item->has_description = has_description;
    item->first = job->references;
    return item->description != NULL;
}

static Id tni_itinerary_document(const RbTni *job, const RbTniItinerary *item);

static const char *tni_source_definition_problem(const RbTni *job, const RbTniItinerary *item,
                                                 const RbTniConflict *conflict)
{
    Id old = conflict->source_definition, row = conflict->source_index;
    const RbTniDependency *dep = item->owner_index ? &job->dependencies[item->owner_index - 1u] : NULL;
    const WCHAR *source = dep ? dep->source_path : job->source_ws_path;
    const WCHAR *candidate = dep ? dep->path : job->worksheet_path;
    WCHAR path[RB_MAX_PATH_LEN];
    unsigned i, count = UINT0(conflict->source_members, "count");
    if (!observe_exact_class(old, g_lookup("OTDest")) || !observe_exact_class(row, g_lookup("OTDestInfo")))
        return "The colliding source definition and DestInfo record were not both available";
    if (tni_find(dep ? dep->definitions : job->definitions, "arrayName", item->name) != old ||
        tni_find(job->global_dests, "arrayName", item->name) != old || tni_find(job->index, "itemName", item->name) != row)
        return "The colliding source definition did not match the live worksheet and global Itinerary list";
    if (!CHAR1(SEND0(old, "arrayName"), "isEqualToString:", item->name) ||
        !CHAR1(SEND0(row, "itemName"), "isEqualToString:", item->name))
        return "The colliding source definition name did not exactly match its DestInfo record";
    if (SEND0(old, "firstEnd") != conflict->source_first ||
        SEND0(conflict->source_first, "document") != tni_itinerary_document(job, item) ||
        INT0(conflict->source_first, "identification") != INT0(row, "endIdentification"))
        return "The colliding source first End did not match its worksheet and DestInfo record";
    if (!tni_row_path(row, path) || (_wcsicmp(path, source) && _wcsicmp(path, candidate)))
        return "The colliding source DestInfo record named a different worksheet file";
    if (SEND0(old, "arrayDescription") != conflict->source_description || !count || UINT0(old, "count") != count)
        return "The colliding source Path count or description changed";
    for (i = 0; i < count; ++i)
        if (AT(old, i) != AT(conflict->source_members, i)) return "The colliding source Path objects changed";
    return NULL;
}

/* A source collision must already exist in both bound catalogs and in the incoming owner's worksheet. */
static int tni_bind_source_definition(RbTni *job, const RbTniItinerary *item, RbTniConflict *conflict)
{
    Id key = SEND0(item->name, "uppercaseString"), old, row, members;
    const char *problem;
    unsigned i, count;
    old = SEND1(job->preserved_definitions[item->owner_index], "objectForKey:", key);
    row = SEND1(job->preserved_index, "objectForKey:", key);
    if (!old && !row && !tni_find(job->global_dests, "arrayName", item->name)) return 0;
    job->preflight_error = "The colliding source definition and DestInfo record were not both available";
    if (!observe_exact_class(old, g_lookup("OTDest")) || !observe_exact_class(row, g_lookup("OTDestInfo"))) return -1;
    count = UINT0(old, "count");
    job->preflight_error = "The colliding source Itinerary did not contain a bound Path sequence";
    if (!count || count > 1000u || !(members = SEND0(g_lookup("NSMutableArray"), "array"))) return -1;
    for (i = 0; i < count; ++i) {
        Id path = AT(old, i);
        if (!observe_exact_class(path, g_lookup("OTPath"))) return -1;
        VOID1(members, "addObject:", path);
    }
    conflict->source_definition = old;
    conflict->source_index = row;
    conflict->source_first = SEND0(old, "firstEnd");
    conflict->source_description = SEND0(old, "arrayDescription");
    conflict->source_members = members;
    problem = observe_exact_class(conflict->source_first, g_lookup("OTEndModel")) ?
        tni_source_definition_problem(job, item, conflict) : "The colliding source Itinerary did not resolve its first End";
    if (problem) {
        job->preflight_error = problem;
        conflict->source_definition = conflict->source_index = NULL;
        return -1;
    }
    conflict->source_definition = SEND0(old, "retain");
    conflict->source_index = SEND0(row, "retain");
    return 1;
}

static int tni_course_memberships(RbTni *job, int snapshot)
{
    Id controller = SEND0(job->app, "courseController");
    Id list = SEND0(controller, "courseList");
    Id current = SEND0(g_lookup("NSMutableDictionary"), "dictionary");
    unsigned i, count = UINT0(list, "count");
    if (!observe_exact_class(controller, g_lookup("OTCourseController")) ||
        !observe_exact_class(list, g_lookup("OTCourseList")) || !current || count > 16000u) return 0;
    if (snapshot) {
        job->course_list = list;
        job->course_memberships = current;
    } else if (list != job->course_list || count != UINT0(job->course_memberships, "count")) {
        return 0;
    }
    for (i = 0; i < count; ++i) {
        Id course = AT(list, i), key, names;
        if (!observe_exact_class(course, g_lookup("OTCourse"))) return 0;
        key = SEND0(course, "courseID");
        names = SEND0(course, "destNameArray");
        if (!names) names = SEND0(g_lookup("NSArray"), "array");
        if (!UINT0(key, "length") || !names || SEND1(current, "objectForKey:", key)) return 0;
        if (snapshot) {
            Id copy = SEND0(names, "copy");
            if (!copy) return 0;
            tni_put(current, key, copy);
            VOID0(copy, "release");
        } else {
            Id old = SEND1(job->course_memberships, "objectForKey:", key);
            if (!old || !CHAR1(names, "isEqualToArray:", old)) return 0;
            tni_put(current, key, names);
        }
    }
    return 1;
}

static int tni_plan_itineraries(RbTni *job)
{
    unsigned i, retained = 0;
    if (job->conflict_names) {
        job->preflight_error = "The original Treno conflict callback did not verify";
        if (!tni_conflict_fingerprint()) return 0;
        job->preflight_error = "Could not snapshot the original Treno definitions and index";
        if (!tni_preserve_original_rows(job)) return 0;
    }
    for (i = 0; i < job->item_count; ++i) {
        RbTniItinerary *incoming = &job->items[i];
        if (job->conflict_names) {
            RbTniConflict *conflict = &job->conflicts[job->conflict_count];
            RbTniItinerary *previous = NULL;
            int source = 0;
            unsigned j;
            for (j = 0; j < i; ++j) {
                if (!job->items[j].skip && tni_match_name(job->items[j].name, incoming->name)) {
                    previous = &job->items[j];
                    break;
                }
            }
            if (!previous) {
                job->preflight_error = "A colliding original Itinerary did not match its worksheet, index and Path objects";
                source = tni_bind_source_definition(job, incoming, conflict);
                if (source < 0) return 0;
            }
            if (previous || source) {
                char name[RB_TRENO_NAME_TEXT];
                unsigned event = job->conflict_count;
                ++job->conflict_count;
                job->preflight_error = "Treno conflicts did not match the reviewed names and order";
                if (event >= job->conflict_names->count ||
                    (previous && (!CHAR1(previous->name, "isEqualToString:", incoming->name) ||
                     (previous->source_name && previous->owner_index != incoming->owner_index)))) return 0;
                read_nsstring_utf8(incoming->name, name, sizeof(name));
                if (strcmp(name, rb_json_as_string(job->conflict_names->items[event]))) return 0;
                conflict->incoming = i;
                conflict->previous = j;
                incoming->source_name = source || (previous && previous->source_name);
                if (source) ++job->source_conflicts;
                if (job->conflict_policy == RB_TNI_CONFLICT_KEEP) {
                    incoming->skip = 1;
                    ++job->itinerary_skips;
                } else {
                    ++job->itinerary_replaced;
                    if (previous) {
                        previous->skip = 1;
                        ++job->itinerary_removals[previous->owner_index];
                    } else {
                        Id key = SEND0(incoming->name, "uppercaseString");
                        ++job->source_replacements;
                        ++job->itinerary_removals[incoming->owner_index];
                        VOID1(job->preserved_definitions[incoming->owner_index], "removeObjectForKey:", key);
                        VOID1(job->preserved_index, "removeObjectForKey:", key);
                    }
                }
            }
        }
        if (!incoming->skip) ++job->itinerary_additions[incoming->owner_index];
    }
    if (!job->conflict_names) return 1;
    job->preflight_error = "Treno conflicts did not match the reviewed names and order";
    if (job->conflict_count != job->conflict_names->count) return 0;
    job->preflight_error = "Could not snapshot the original Course itinerary memberships";
    if (job->source_conflicts && !tni_course_memberships(job, 1)) return 0;
    if (!job->source_replacements) return 1;
    for (i = 0; i < job->rebind_count; ++i) {
        unsigned j;
        for (j = 0; j < job->conflict_count; ++j)
            if (job->rebind_rows[i] == job->conflicts[j].source_index) break;
        if (j != job->conflict_count) continue;
        job->rebind_rows[retained] = job->rebind_rows[i];
        job->rebind_documents[retained++] = job->rebind_documents[i];
    }
    job->rebind_count = retained;
    return 1;
}

static int tni_verify_shunting_body(Id path, const RbJsonValue *review)
{
    const char *sha;
    Id first, last, document, body, infos, info, name;
    RbJsonBuf ordered;
    unsigned i, count;
    int start_id, body_id, body_start_id, matched = 0;
    char stem[RB_TRENO_NAME_TEXT], digest[65];
    if (!review || review->type != RB_JSON_ARRAY || (review->count != 2u && review->count != 3u) ||
        !rb_json_as_int(review->items[0], &body_id) || body_id < -1) return 0;
    sha = rb_json_as_string(review->items[review->count - 1u]);
    if (!valid_sha256_text(sha) ||
        !observe_exact_class(path, g_lookup("OTPath")) || !CHAR0(path, "isShuntingPath") ||
        UINT0(path, "count") != 1u) return 0;
    first = SEND0(path, "firstEnd");
    last = SEND0(path, "lastEnd");
    document = SEND0(first, "document");
    body = AT(path, 0);
    infos = SEND0(path, "routeInfoArray");
    name = SEND0(path, "arrayName");
    start_id = INT0(first, "identification");
    body_start_id = body_id == -1 ? -1 : start_id;
    if (review->count == 3u &&
        (!rb_json_as_int(review->items[1], &body_start_id) ||
         (body_start_id != -1 && body_start_id != start_id))) return 0;
    if (!observe_exact_class(first, g_lookup("OTEndModel")) || !doc_is_live(document) ||
        start_id < 0 || INT0(path, "arrayStartID") != start_id ||
        !itinerary_documents_open_shunting_owner(first, path) ||
        !observe_exact_class(body, g_lookup("OTShunting")) || CHAR0(body, "isDummyShunting") ||
        INT0(body, "indexOfFirstEndInOtherDoc") != -1 ||
        INT0(body, "arrayID") != body_id || INT0(body, "arrayStartID") != body_start_id ||
        !CHAR1(SEND0(body, "arrayName"), "isEqualToString:", name) ||
        UINT0(infos, "count") != 1u) return 0;
    info = AT(infos, 0);
    count = UINT0(body, "count");
    if (!observe_exact_class(info, g_lookup("OTArrayInfo")) ||
        INT0(info, "arrayID") != body_id || INT0(info, "arrayStartID") != body_start_id ||
        !CHAR1(SEND0(info, "arrayName"), "isEqualToString:", name) ||
        count < 2u || count > 10000u || AT(body, 0) != first || AT(body, count - 1u) != last) return 0;
    read_nsstring_utf8(SEND0(document, "fileNameWithoutPathAndExtension"), stem, sizeof(stem));
    if (!*stem) return 0;
    rb_jbuf_init(&ordered);
    __try {
        rb_jbuf_char(&ordered, '[');
        for (i = 0; i < count; ++i) {
            Id end = AT(body, i);
            int id = INT0(end, "identification");
            if (!observe_exact_class(end, g_lookup("OTEndModel")) || SEND0(end, "document") != document || id < 0)
                __leave;
            if (i) rb_jbuf_char(&ordered, ',');
            rb_jbuf_char(&ordered, '['); rb_jbuf_str(&ordered, stem);
            rb_jbuf_char(&ordered, ','); rb_jbuf_int(&ordered, id); rb_jbuf_char(&ordered, ']');
        }
        rb_jbuf_char(&ordered, ']');
        matched = !ordered.failed && export_db_sha_bytes((const BYTE *)ordered.data, (DWORD)ordered.len, digest) &&
                  !strcmp(digest, sha);
    } __finally {
        rb_jbuf_free(&ordered);
    }
    return matched;
}

static int tni_path(RbTni *job, const char *line, int member)
{
    char name[RB_TRENO_NAME_TEXT], document[RB_TRENO_NAME_TEXT], number[24], *end;
    Id path, document_object, native_name, native_document, first;
    unsigned i, found = 0, count;
    int document_index;
    unsigned long id;
    RbTniItinerary *item;
    if (strncmp(line, "<path name=", 11u)) return 0;
    line += 11;
    if (!treno_attribute_value(&line, name, sizeof(name)) || !*name || strncmp(line, " documentname=", 14u)) return 0;
    line += 14;
    if (!treno_attribute_value(&line, document, sizeof(document)) || !*document || strncmp(line, " id=", 4u)) return 0;
    line += 4;
    if (!treno_attribute_value(&line, number, sizeof(number)) || strcmp(line, "/>") ||
        !*number || strspn(number, "0123456789") != strlen(number) || strlen(number) > 10u) return 0;
    id = strtoul(number, &end, 10);
    if (*end || id > 0x7fffffffUL || (number[0] == '0' && number[1])) return 0;
    if (!member) return 1;
    if (job->references >= RB_TNI_MAX_REFS || (!job->dependency_count && strcmp(document, job->stem))) return 0;
    native_name = treno_import_ns_name(name);
    native_document = treno_import_ns_name(document);
    if (!native_name || !native_document) return 0;
    document_object = SEND1(g_lookup("OTDocument"), "docWithName:", native_document);
    document_index = tni_document_index(job, document_object);
    if (document_index < 0) return 0;
    path = ((Id (__cdecl *)(Id, Sel, Id, int))g_objc_send)(
        document_object, SEL("findPathWithName:startingAtEndWithID:"), native_name, (int)id);
    if (!observe_exact_class(path, g_lookup("OTPath"))) return 0;
    first = SEND0(path, "firstEnd");
    if (!first || SEND0(first, "document") != document_object || INT0(first, "identification") != (int)id) return 0;
    count = UINT0(job->ordinary_paths, "count");
    for (i = 0; i < count; ++i) {
        Id other = AT(job->ordinary_paths, i);
        if (SEND0(other, "firstEnd") == first && CHAR1(SEND0(other, "arrayName"), "isEqualToString:", native_name)) {
            if (other != path) return 0;
            ++found;
        }
    }

    item = &job->items[job->item_count - 1u];
    if (item->count >= 1000u) return 0;
    if (job->expected_spans) {
        const RbJsonValue *span, *shunting;
        Id last = SEND0(path, "lastEnd"), last_document;
        int array_id, last_id, last_index;
        if (!last || !CHAR0(last, "isEndModel") ||
            job->references >= job->expected_spans->count) return 0;
        last_document = SEND0(last, "document");
        span = job->expected_spans->items[job->references];
        if (!span || span->type != RB_JSON_ARRAY || (span->count != 3u && span->count != 4u) ||
            !rb_json_as_int(span->items[0], &array_id) || array_id < 0 ||
            !rb_json_as_int(span->items[1], &last_id) || last_id < 0 ||
            !rb_json_as_int(span->items[2], &last_index) || last_index < 0 ||
            last_index != tni_document_index(job, last_document) ||
            INT0(last, "identification") != last_id || INT0(path, "arrayID") != array_id ||
            INT0(path, "arrayStartID") != (int)id ||
            (item->count ? job->previous_path_last != first : (unsigned)document_index != item->owner_index)) return 0;
        shunting = span->count == 4u ? span->items[3] : NULL;
        if (shunting) {
            if (!job->itinerary_owners || found || !tni_verify_shunting_body(path, shunting)) return 0;
            job->shunting_reviews[job->references] = shunting;
            ++job->shunting_references;
        } else if (found != 1u || CHAR0(path, "isShuntingPath")) {
            return 0;
        }
        if (item->count && job->previous_path_document != document_object) ++job->handoffs;
        job->previous_path_last = last;
        job->previous_path_document = document_object;
    } else if (found != 1u || CHAR0(path, "isShuntingPath")) {
        return 0;
    }
    if (!item->count) item->first_end = (int)id;
    ++item->count;
    job->paths[job->references++] = path;
    return 1;
}

static int tni_xml_line(RbTni *job, const char *line, unsigned *phase, int *dtd)
{
    while (*line == ' ' || *line == '\t') ++line;
    if (!*line) return 1;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    switch (*phase) {
    case 0:
        if (strcmp(line, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>")) return 0;
        break;
    case 1:
        if (!strcmp(line, "<!DOCTYPE treno SYSTEM \"treno.dtd\">") && !*dtd) {
            *dtd = 1;
            return 1;
        }
        if (strcmp(line, "<treno>")) return 0;
        break;
    case 2:
        if (strcmp(line, "<itineraries>")) return 0;
        break;
    case 3:
        if (!strcmp(line, "</itineraries>")) {
            if (!job->item_count) return 0;
            *phase = 5u;
            return treno_write_bytes(job->stage_file, line, (DWORD)strlen(line)) &&
                   treno_write_bytes(job->stage_file, "\n", 1u);
        }
        if (!tni_itinerary(job, line, 0)) return 0;
        if (!job->items[job->item_count - 1u].has_description) {
            static const char empty_description[] = " description=\"\">\n";
            *phase = 4u;
            return treno_write_bytes(job->stage_file, line, (DWORD)(strlen(line) - 1u)) &&
                   treno_write_bytes(job->stage_file, empty_description, (DWORD)(sizeof(empty_description) - 1u));
        }
        break;
    case 4:
        if (!strcmp(line, "</itinerary>")) {
            if (!job->items[job->item_count - 1u].count) return 0;
            *phase = 2u;
        } else {
            if (!tni_path(job, line, 1)) return 0;
            *phase = 3u;
        }
        break;
    case 5:
        if (!strcmp(line, "<paths>")) {
            *phase = 6u;
            return 1;
        }
        if (strcmp(line, "</treno>")) return 0;
        *phase = 7u;
        break;
    case 6:
        if (!strcmp(line, "</paths>")) *phase = 7u;
        else if (!tni_path(job, line, 0)) return 0;
        return 1;
    case 7:
        if (strcmp(line, "</treno>")) return 0;
        break;
    default:
        return 0;
    }
    ++*phase;
    return treno_write_bytes(job->stage_file, line, (DWORD)strlen(line)) &&
           treno_write_bytes(job->stage_file, "\n", 1u);
}

static int tni_stage_xml(RbTni *job)
{
    BYTE buffer[8192];
    char line[RB_TRENO_XML_LINE];
    unsigned used = 0, phase = 0;
    DWORD got, i;
    int dtd = 0;
    for (;;) {
        if (!ReadFile(job->source_xml, buffer, (DWORD)sizeof(buffer), &got, NULL)) return 0;
        if (!got) break;
        for (i = 0; i < got; ++i) {
            BYTE ch = buffer[i];
            if (ch == '\n') {
                if (used && line[used - 1u] == '\r') --used;
                line[used] = '\0';
                if (!tni_xml_line(job, line, &phase, &dtd)) return 0;
                used = 0;
            } else if (!ch || used + 1u >= sizeof(line)) {
                return 0;
            } else {
                line[used++] = (char)ch;
            }
        }
    }
    if (used) {
        line[used] = '\0';
        if (!tni_xml_line(job, line, &phase, &dtd)) return 0;
    }
    return phase == 8u && FlushFileBuffers(job->stage_file);
}

static int tni_bind_dependencies(RbTni *job)
{
    Id owner_name = SEND0(job->doc, "fileNameWithoutPathAndExtension");
    unsigned i, j;
    if (!job->dependency_count) return 1;
    if (!UINT0(owner_name, "length") ||
        SEND1(g_lookup("OTDocument"), "docWithName:", owner_name) != job->doc) return 0;
    for (i = 0; i < job->dependency_count; ++i) {
        RbTniDependency *row = &job->dependencies[i];
        RbDocSlot *slot = rb_policy_find_doc(&g_policy, row->handle);
        BY_HANDLE_FILE_INFORMATION original, candidate;
        const WCHAR *source_leaf, *candidate_leaf;
        Id name;
        char ansi[RB_MAX_PATH_LEN];
        if (!slot || tni_document_index(job, slot->doc_ptr) >= 0 ||
            !worksheet_file_suffix(slot->source_path, L".opentrack") ||
            !observe_exact_class(slot->doc_ptr, g_lookup("OTDocument"))) return 0;
        wcscpy_s(row->path, _countof(row->path), slot->source_path);
        source_leaf = wcsrchr(row->source_path, L'\\');
        candidate_leaf = wcsrchr(row->path, L'\\');
        if (!source_leaf || !candidate_leaf || _wcsicmp(source_leaf + 1, candidate_leaf + 1) ||
            (size_t)(candidate_leaf - row->path) != wcslen(job->parent) ||
            _wcsnicmp(row->path, job->parent, wcslen(job->parent)) ||
            !_wcsicmp(row->path, job->worksheet_path)) return 0;
        for (j = 0; j < i; ++j) {
            if (!_wcsicmp(job->dependencies[j].path, row->path) ||
                !_wcsicmp(job->dependencies[j].source_path, row->source_path)) return 0;
        }
        row->doc = slot->doc_ptr;
        row->epoch = slot->doc_epoch;
        row->definitions = SEND0(row->doc, "destList");
        row->definitions_before = UINT0(row->definitions, "count");
        row->graphics = UINT0(SEND0(row->doc, "graphicArray"), "count");
        name = SEND0(row->doc, "fileNameWithoutPathAndExtension");
        if (!row->definitions || !row->graphics || row->definitions_before > 16000u ||
            !UINT0(name, "length") || tni_match_name(owner_name, name) ||
            SEND1(g_lookup("OTDocument"), "docWithName:", name) != row->doc ||
            !tni_file(row->source_path, row->sha, &row->source_lock, &original) ||
            !tni_file(row->path, row->sha, &row->copy_lock, &candidate) ||
            !tni_distinct(&original, &candidate) ||
            !treno_import_path_text(row->path, row->text, sizeof(row->text), ansi)) return 0;
        for (j = 0; j < i; ++j) {
            if (tni_match_name(name, SEND0(job->dependencies[j].doc, "fileNameWithoutPathAndExtension"))) return 0;
        }
    }
    return 1;
}

static int tni_bind_inputs(RbTni *job)
{
    const RbJsonValue *p = job->ctx->params;
    char error[192], code[64], path[RB_TRENO_PATH_TEXT];
    BY_HANDLE_FILE_INFORMATION original_ws, original_dest, xml, copy_ws, copy_dest;
    HANDLE candidate = NULL;
    WCHAR *worksheet_leaf;
    const WCHAR *dest_leaf, *source_leaf, *source_dest_leaf;
    Id decoded_index, candidate_ns;
    char live[65], cold[65], ansi[RB_MAX_PATH_LEN];
    RbDocSlot *slot = resolve_live_doc(p, code, sizeof(code), error, sizeof(error));
    if (!slot || !slot->source_path[0] || !worksheet_file_suffix(slot->source_path, L".opentrack")) return 0;
    job->app = get_controller();
    job->prefs = SEND0(job->app, "preferencesController");
    job->inspector = SEND0(job->app, "getDestInspector");
    job->doc = slot->doc_ptr;
    job->handle = slot->handle_id;
    job->epoch = slot->doc_epoch;
    job->encoding.archiver = g_lookup("NSArchiver");
    if (!observe_exact_class(job->doc, g_lookup("OTDocument")) ||
        !observe_exact_class(job->prefs, g_lookup("OTPreferencesController")) ||
        !observe_exact_class(job->inspector, g_lookup("OTDestInspector")) ||
        !CHAR0(job->app, "isLicensed") || !CHAR0(job->app, "versionAllowsSaving") ||
        CHAR0(job->doc, "isDirty") || !tni_idle_parser(job->inspector)) return 0;
    job->definitions = SEND0(job->doc, "destList");
    job->global_dests = SEND0(job->inspector, "destList");
    job->index = SEND0(job->inspector, "destInfoList");
    job->graphics_before = UINT0(SEND0(job->doc, "graphicArray"), "count");
    job->definitions_before = UINT0(job->definitions, "count");
    job->global_before = UINT0(job->global_dests, "count");
    job->index_before = UINT0(job->index, "count");
    if (!job->graphics_before || !job->definitions || !job->global_dests ||
        !observe_exact_class(job->index, g_lookup("OTDestInfoList")) ||
        job->definitions_before > 16000u || job->global_before > 16000u || job->index_before > 16000u) return 0;

    wcscpy_s(job->worksheet_path, _countof(job->worksheet_path), slot->source_path);
    wcscpy_s(job->parent, _countof(job->parent), job->worksheet_path);
    worksheet_leaf = wcsrchr(job->parent, L'\\');
    if (!worksheet_leaf || worksheet_leaf == job->parent + 2) return 0;
    *worksheet_leaf++ = 0;
    dest_leaf = wcsrchr(job->dest_path, L'\\');
    source_leaf = wcsrchr(job->source_ws_path, L'\\');
    source_dest_leaf = wcsrchr(job->source_dest_path, L'\\');
    if (!dest_leaf || !source_leaf || !source_dest_leaf ||
        (size_t)(dest_leaf - job->dest_path) != wcslen(job->parent) ||
        _wcsnicmp(job->dest_path, job->parent, wcslen(job->parent)) ||
        _wcsicmp(source_leaf + 1, worksheet_leaf) || _wcsicmp(source_dest_leaf + 1, dest_leaf + 1)) return 0;
    if (!tni_bind_dependencies(job) || !tni_bound(job)) return 0;
    if (!tni_file(job->source_ws_path, job->source_ws_sha, &job->source_worksheet, &original_ws) ||
        !tni_file(job->source_dest_path, job->source_dest_sha, &job->source_dest, &original_dest) ||
        !tni_file(job->xml_path, job->source_xml_sha, &job->source_xml, &xml)) return 0;
    if (!tni_file(job->worksheet_path, job->source_ws_sha, &candidate, &copy_ws)) {
        treno_import_close(&candidate);
        return 0;
    }
    treno_import_close(&candidate);
    if (!tni_file(job->dest_path, job->source_dest_sha, &candidate, &copy_dest)) {
        treno_import_close(&candidate);
        return 0;
    }
    treno_import_close(&candidate);
    if (!tni_distinct(&original_ws, &copy_ws) || !tni_distinct(&original_dest, &copy_dest) ||
        !treno_import_path_text(job->worksheet_path, job->worksheet_text, sizeof(job->worksheet_text), ansi) ||
        !treno_import_path_text(job->dest_path, job->dest_text, sizeof(job->dest_text), ansi)) return 0;

    candidate_ns = make_nsstring_ansi(ansi);
    decoded_index = SEND1(g_lookup("NSUnarchiver"), "unarchiveObjectWithFile:", candidate_ns);
    if (!observe_exact_class(decoded_index, g_lookup("OTDestInfoList")) ||
        !export_db_live_digest(&job->encoding, decoded_index, cold) ||
        !export_db_live_digest(&job->encoding, job->index, live) || strcmp(cold, live)) return 0;
    read_nsstring_utf8(SEND0(job->doc, "fileNameWithoutPathAndExtension"), job->stem, sizeof(job->stem));
    if (!*job->stem || _snwprintf_s(job->backup_path, _countof(job->backup_path), _TRUNCATE, L"%ls~", job->dest_path) < 0 ||
        !tni_backup_safe(job)) return 0;
    job->ordinary_paths = SEND_UINT(SEND0(g_lookup("OTPathList"), "alloc"), "initWithCapacity:", 100u);
    if (!job->ordinary_paths) return 0;
    VOID1(g_lookup("OTDocument"), "fillAllPathInList:", job->ordinary_paths);
    if (UINT0(job->ordinary_paths, "count") > 16000u) return 0;
    read_nsstring_utf8(SEND0(job->doc, "docFileName"), path, sizeof(path));
    return *path && tni_bound(job) && tni_plan_old_rows(job);
}

static Id tni_itinerary_document(const RbTni *job, const RbTniItinerary *item)
{
    return item->owner_index ? job->dependencies[item->owner_index - 1u].doc : job->doc;
}

static int tni_verify_itinerary_body(const RbTni *job, const RbTniItinerary *item, Id itinerary)
{
    Id first;
    unsigned j;
    if (!observe_exact_class(itinerary, g_lookup("OTDest")) ||
        !CHAR1(SEND0(itinerary, "arrayName"), "isEqualToString:", item->name) ||
        !CHAR1(SEND0(itinerary, "arrayDescription"), "isEqualToString:", item->description) ||
        UINT0(itinerary, "count") != item->count) return 0;
    first = SEND0(itinerary, "firstEnd");
    if (!first || SEND0(first, "document") != tni_itinerary_document(job, item) ||
        first != SEND0(job->paths[item->first], "firstEnd")) return 0;
    for (j = 0; j < item->count; ++j) {
        unsigned ordinal = item->first + j;
        Id path = AT(itinerary, j);
        const RbJsonValue *shunting = job->shunting_reviews[ordinal];
        if (path != job->paths[ordinal] || (shunting && !tni_verify_shunting_body(path, shunting))) return 0;
    }
    return 1;
}

static Id tni_verify_live_itinerary(const RbTni *job, const RbTniItinerary *item)
{
    const RbTniDependency *dependency = item->owner_index ? &job->dependencies[item->owner_index - 1u] : NULL;
    const WCHAR *expected_path = dependency ? dependency->path : job->worksheet_path;
    Id itinerary = tni_find(dependency ? dependency->definitions : job->definitions, "arrayName", item->name);
    Id row = tni_find(job->index, "itemName", item->name);
    WCHAR actual_path[RB_MAX_PATH_LEN];
    if (!tni_verify_itinerary_body(job, item, itinerary) || !observe_exact_class(row, g_lookup("OTDestInfo")) ||
        tni_find(job->global_dests, "arrayName", item->name) != itinerary ||
        !CHAR1(SEND0(row, "itemName"), "isEqualToString:", item->name) ||
        INT0(row, "endIdentification") != item->first_end ||
        !tni_row_path(row, actual_path) || _wcsicmp(actual_path, expected_path)) return NULL;
    return itinerary;
}

static int native_treno_itinerary_alert(const void *caller, Id title, Id message,
                                       Id default_button, Id alternate_button, Id other_button, int *answer)
{
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    RbTni *job = g_treno_itinerary_prompt;
    char name[RB_TRENO_NAME_TEXT], expected[RB_TRENO_NAME_TEXT + 65], text[sizeof(expected)];
    char title_text[96], keep[16], replace[16], replace_all[16];
    unsigned event;
    if (!job || !base || caller != base + 0x23e3fu) return 0;
    *answer = 1; /* Stock default response is Skip, including on an unreviewed same-site prompt. */
    event = job->conflict_prompts;
    read_nsstring_utf8(title, title_text, sizeof(title_text));
    read_nsstring_utf8(message, text, sizeof(text));
    if (event < job->conflict_count && !g_alert_triggered && g_in_rpc_call &&
        rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) &&
        (job->conflict_policy != RB_TNI_CONFLICT_REPLACE_ALL || !event)) {
        RbTniConflict *conflict = &job->conflicts[event];
        const RbTniItinerary *incoming = &job->items[conflict->incoming];
        Id draft = *(Id *)((BYTE *)job->inspector + RB_TNI_DRAFT_OFFSET);
        Id old = NULL;
        read_nsstring_utf8(incoming->name, name, sizeof(name));
        _snprintf_s(expected, sizeof(expected), _TRUNCATE, "An Itinerary with the following Name exists: %s", name);
        read_nsstring_utf8(default_button, keep, sizeof(keep));
        read_nsstring_utf8(alternate_button, replace, sizeof(replace));
        read_nsstring_utf8(other_button, replace_all, sizeof(replace_all));
        if (!strcmp(title_text, "OpenTrack") && !strcmp(text, expected) && !strcmp(keep, "Skip") &&
            !strcmp(replace, "Replace") && !strcmp(replace_all, "Replace All") && tni_verify_itinerary_body(job, incoming, draft)) {
            if (conflict->source_definition) {
                if (!tni_source_definition_problem(job, incoming, conflict)) old = conflict->source_definition;
            } else {
                old = tni_verify_live_itinerary(job, &job->items[conflict->previous]);
            }
        }
        if (old) {
            conflict->seen = SEND0(old, "retain");
            ++job->conflict_prompts;
            if (job->conflict_policy != RB_TNI_CONFLICT_KEEP)
                *answer = job->conflict_policy == RB_TNI_CONFLICT_REPLACE_ALL ? -1 : 0;
            return 1;
        }
    }
    g_alert_triggered = 1;
    ++g_policy.alert_block_count;
    _snprintf_s(g_alert_summary, sizeof(g_alert_summary), _TRUNCATE, "%s: %s", title_text, text);
    return 1;
}

static int tni_verify_conflicts(const RbTni *job)
{
    unsigned i;
    int replace_all;
    if (!job->conflict_names) return 1;
    replace_all = job->conflict_policy == RB_TNI_CONFLICT_REPLACE_ALL;
    if (job->conflict_prompts != (replace_all ? 1u : job->conflict_count) ||
        ((const BYTE *)job->inspector)[RB_TNI_REPLACE_ALL_OFFSET] != replace_all ||
        !tni_preserved_rows(job->preserved_index, job->index, "itemName") ||
        !tni_preserved_rows(job->preserved_definitions[0], job->definitions, "arrayName")) return 0;
    for (i = 0; i < job->dependency_count; ++i)
        if (!tni_preserved_rows(job->preserved_definitions[i + 1u], job->dependencies[i].definitions, "arrayName")) return 0;
    for (i = 0; i < job->conflict_count; ++i) {
        const RbTniConflict *conflict = &job->conflicts[i];
        const RbTniItinerary *incoming = &job->items[conflict->incoming];
        Id current = tni_find(job->global_dests, "arrayName", incoming->name);
        int keep = job->conflict_policy == RB_TNI_CONFLICT_KEEP;
        if (!current || (i < job->conflict_prompts && (!conflict->seen || (conflict->seen == current) != keep))) return 0;
        if (!conflict->source_definition) continue;
        if (keep) {
            if (tni_source_definition_problem(job, incoming, conflict)) return 0;
        } else {
            Id definitions = SEND0(tni_itinerary_document(job, incoming), "destList");
            if (current == conflict->source_definition ||
                tni_find(definitions, "arrayName", incoming->name) == conflict->source_definition ||
                tni_find(job->index, "itemName", incoming->name) == conflict->source_index) return 0;
        }
    }
    return 1;
}

static int tni_verify_memory(RbTni *job)
{
    unsigned i;
    unsigned new_count = job->item_count - job->itinerary_replaced - job->itinerary_skips;
    if (!tni_bound(job) || !tni_idle_parser(job->inspector) ||
        UINT0(job->definitions, "count") + job->itinerary_removals[0] !=
            job->definitions_before + job->itinerary_additions[0] ||
        UINT0(job->global_dests, "count") != job->global_before + new_count ||
        UINT0(job->index, "count") != job->index_before + new_count) return 0;
    for (i = 0; i < job->item_count; ++i) {
        const RbTniItinerary *item = &job->items[i];
        if (!item->skip && !tni_verify_live_itinerary(job, item)) return 0;
    }
    return tni_verify_conflicts(job) && (!job->source_conflicts || tni_course_memberships(job, 0));
}

/* The Treno and trafIT leaves are included in the same translation unit.
 * Reuse the stock dependency save with its disk lock and native digest checks. */
static int tfni_save_dependency(RbTni *base, RbTniDependency *row);

static int tni_worksheet_changes(const RbTni *job, unsigned i)
{
    return job->itinerary_additions[i] || job->itinerary_removals[i];
}

static int tni_save_worksheets(RbTni *job)
{
    unsigned i;
    char expected[65];
    job->status = "worksheet_save_unverified";
    if (tni_worksheet_changes(job, 0)) {
        job->worksheet_called = 1;
        if (!((signed char (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
                job->doc, SEL("save:asGModel:"), 0, 0) || g_alert_triggered ||
            !tni_bound(job) || CHAR0(job->doc, "isDirty") ||
            !export_db_live_digest(&job->encoding, job->doc, expected) ||
            !save_all_existing_digest(job->worksheet_path, job->worksheet_sha) ||
            strcmp(job->worksheet_sha, expected)) return 0;
        job->worksheet_saved = 1;
    } else {
        if (CHAR0(job->doc, "isDirty") || !save_all_existing_digest(job->worksheet_path, job->worksheet_sha) ||
            strcmp(job->worksheet_sha, job->source_ws_sha)) return 0;
        job->worksheet_unchanged = 1;
    }
    job->status = "dependency_save_unverified";
    for (i = 0; i < job->dependency_count; ++i) {
        if (tni_worksheet_changes(job, i + 1u) && !tfni_save_dependency(job, &job->dependencies[i])) return 0;
    }
    return 1;
}

static void tni_run(void *raw)
{
    RbTni *job = raw;
    Id xml_name;
    char path[RB_TRENO_PATH_TEXT], ansi[RB_MAX_PATH_LEN], expected[65], indexed[65], stage_sha[65];
    unsigned i;
    job->preflight_error = "Could not bind the clean candidate worksheet and original input files";
    if (!tni_bind_inputs(job)) return;
    job->preflight_error = "Could not refresh the original Itinerary list from the bound candidate worksheets";
    if (job->conflict_names && !tni_refresh_global_itineraries(job)) return;
    job->preflight_error = "Could not stage the reviewed Treno XML and bind its original Path spans";
    if (!tni_stage(job) || !tni_stage_xml(job) ||
        (job->expected_spans && job->references != job->expected_spans->count) ||
        (job->dependency_count && !job->itinerary_owners && !job->handoffs) ||
        (job->itinerary_owners && job->item_count != job->itinerary_owners->count) ||
        !tni_plan_itineraries(job)) return;
    job->preflight_error = "The isolated candidate or its reviewed inputs changed before original import";
    treno_import_close(&job->stage_file);
    job->stage_lock = CreateFileW(job->stage, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                 FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (job->stage_lock == INVALID_HANDLE_VALUE || !save_all_existing_digest(job->stage, stage_sha) ||
        !treno_import_path_text(job->stage, path, sizeof(path), ansi) ||
        !(xml_name = make_nsstring_ansi(ansi)) || !tni_disk_baselines(job) ||
        !tni_bound(job) || CHAR0(job->doc, "isDirty") || !tni_idle_parser(job->inspector) ||
        g_treno_itinerary_prompt) return;

    job->status = "native_import_unverified";
    job->import_called = 1;
    if (job->conflict_names) g_treno_itinerary_prompt = job;
    __try {
        VOID1(job->inspector, "importNetworkDataTrenoFromFileName:", xml_name);
    } __finally {
        g_treno_itinerary_prompt = NULL;
    }
    job->itineraries_applied = 1;
    for (i = 0; i < job->dependency_count; ++i)
        job->dependencies[i].expected_dirty = tni_worksheet_changes(job, i + 1u);
    if (g_alert_triggered || !tni_verify_memory(job) ||
        (CHAR0(job->doc, "isDirty") != 0) != tni_worksheet_changes(job, 0) ||
        !tni_disk_baselines(job) || !tni_originals_unchanged(job) || !tni_rebind_old_rows(job) ||
        !export_db_live_digest(&job->encoding, job->index, indexed)) return;
    job->memory_verified = 1;
    if (!tni_save_worksheets(job)) return;

    job->status = "dest_save_unverified";
    if (!save_all_existing_digest(job->dest_path, expected) || strcmp(expected, job->source_dest_sha) ||
        !tni_backup_safe(job) ||
        !export_db_live_digest(&job->encoding, job->index, expected) || strcmp(expected, indexed)) return;
    job->dest_called = 1;
    VOID0(job->inspector, "writeDestInfoToFile");
    if (g_alert_triggered || !save_all_existing_digest(job->dest_path, job->dest_sha) ||
        strcmp(job->dest_sha, indexed) || !tni_verify_memory(job)) return;
    job->dest_saved = 1;
    if (!tni_originals_unchanged(job)) return;
    job->originals_ok = 1;
    job->status = "imported_and_saved_pair";
}

static void tni_receipt_dependencies(RbTni *job, RbJsonBuf *out, int proven)
{
    unsigned i;
    int unchanged = proven;
    for (i = 0; i < job->dependency_count; ++i)
        if (job->dependencies[i].saved) unchanged = 0;
    rb_jbuf_key(out, "native_cross_document_handoffs", 1);
    rb_jbuf_uint(out, job->memory_verified ? job->handoffs : 0u);
    rb_jbuf_key(out, "worksheet_dependencies_unchanged", 1); rb_jbuf_bool(out, unchanged);
    rb_jbuf_key(out, "worksheet_dependencies_verified", 1); rb_jbuf_bool(out, proven);
    rb_jbuf_key(out, "candidate_worksheet_dependencies", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job->dependency_count; ++i) {
        const RbTniDependency *row = &job->dependencies[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "document_index", 0); rb_jbuf_uint(out, i + 1u);
        export_db_put_string(out, "path", *row->text ? row->text : NULL);
        export_db_put_string(out, "source_sha256", row->sha);
        export_db_put_string(out, "sha256", row->saved ? row->output_sha : proven ? row->sha : NULL);
        rb_jbuf_key(out, "save_attempted", 1); rb_jbuf_bool(out, row->save_attempted);
        rb_jbuf_key(out, "saved", 1); rb_jbuf_bool(out, row->saved);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    if (job->dependency_count == 1u) {
        const RbTniDependency *only = &job->dependencies[0];
        rb_jbuf_key(out, "companion_worksheet_unchanged", 1); rb_jbuf_bool(out, unchanged);
        export_db_put_string(out, "candidate_companion_worksheet_path", only->text);
        export_db_put_string(out, "candidate_companion_worksheet_sha256", only->saved ? only->output_sha : proven ? only->sha : NULL);
    }
}

static void tni_receipt(RbTni *job, int invocation)
{
    RbExecCtx *ctx = job->ctx;
    RbJsonBuf *out = &ctx->response;
    int originals_unchanged;
    unsigned i, additions = job->item_count - job->itinerary_replaced - job->itinerary_skips;
    if (!job->status && invocation == 1) {
        write_error_json(out, ctx->id_val, "NATIVE_TRENO_NETWORK_IMPORT_UNAVAILABLE",
          job->preflight_error ? job->preflight_error : "Could not bind the original Treno import");
        return;
    }
    if (job->worksheet_called && !*job->worksheet_sha) (void)save_all_existing_digest(job->worksheet_path, job->worksheet_sha);
    if (job->dest_called && !*job->dest_sha) (void)save_all_existing_digest(job->dest_path, job->dest_sha);
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, invocation == 1 && job->status ? job->status : "native_import_unverified");
    rb_jbuf_key(out, "original_import_called", 1); rb_jbuf_bool(out, job->import_called);
    rb_jbuf_key(out, "native_itineraries_verified", 1); rb_jbuf_bool(out, job->memory_verified);
    rb_jbuf_key(out, "worksheet_saved", 1); rb_jbuf_bool(out, job->worksheet_saved);
    rb_jbuf_key(out, "dest_saved", 1); rb_jbuf_bool(out, job->dest_saved);
    if (job->itinerary_owners || job->conflict_names) {
        rb_jbuf_key(out, "owner_worksheet_unchanged", 1); rb_jbuf_bool(out, job->worksheet_unchanged);
    }
    if (job->itinerary_owners) {
        rb_jbuf_key(out, "native_shunting_path_references", 1);
        rb_jbuf_uint(out, job->memory_verified ? job->shunting_references : 0u);
        rb_jbuf_key(out, "itinerary_additions_by_document", 1); rb_jbuf_char(out, '[');
        for (i = 0; i <= job->dependency_count; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_uint(out, job->memory_verified ? job->itinerary_additions[i] - job->itinerary_removals[i] : 0u);
        }
        rb_jbuf_char(out, ']');
    }
    originals_unchanged = job->originals_ok || (job->import_called && tni_originals_unchanged(job));
    rb_jbuf_key(out, "original_sources_unchanged", 1); rb_jbuf_bool(out, originals_unchanged);
    rb_jbuf_key(out, "itinerary_count", 1);
    rb_jbuf_uint(out, additions);
    if (job->conflict_names) {
        export_db_put_string(out, "source_xml_sha256", job->source_xml_sha);
        export_db_put_string(out, "itinerary_conflict_policy", g_treno_conflict_policy_names[job->conflict_policy]);
        rb_jbuf_key(out, "native_conflict_prompt_count", 1); rb_jbuf_uint(out, job->conflict_prompts);
        rb_jbuf_key(out, "itinerary_input_count", 1); rb_jbuf_uint(out, job->item_count);
        rb_jbuf_key(out, "itinerary_write_count", 1);
        rb_jbuf_uint(out, job->memory_verified ? additions + job->source_replacements : 0u);
        rb_jbuf_key(out, "itinerary_addition_count", 1);
        rb_jbuf_uint(out, job->memory_verified ? additions : 0u);
        rb_jbuf_key(out, "itinerary_replaced_count", 1);
        rb_jbuf_uint(out, job->memory_verified ? job->itinerary_replaced : 0u);
        rb_jbuf_key(out, "itinerary_kept_conflict_count", 1);
        rb_jbuf_uint(out, job->memory_verified ? job->itinerary_skips : 0u);
        rb_jbuf_key(out, "existing_itinerary_conflict_count", 1);
        rb_jbuf_uint(out, job->memory_verified ? job->source_conflicts : 0u);
        if (job->source_conflicts) {
            rb_jbuf_key(out, "native_course_memberships_unchanged", 1);
            rb_jbuf_bool(out, job->memory_verified);
        }
        rb_jbuf_key(out, "itinerary_conflict_names", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < job->conflict_count; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_str(out, rb_json_as_string(job->conflict_names->items[i]));
        }
        rb_jbuf_char(out, ']');
    }
    rb_jbuf_key(out, "path_references", 1); rb_jbuf_uint(out, job->references);
    rb_jbuf_key(out, "rebound_existing_dest_rows", 1); rb_jbuf_uint(out, job->memory_verified ? job->rebind_count : 0u);
    if (job->dependency_count || job->itinerary_owners)
        tni_receipt_dependencies(job, out, job->memory_verified && originals_unchanged);
    export_db_put_string(out, "candidate_worksheet_path", job->worksheet_text);
    export_db_put_string(out, "candidate_worksheet_sha256", job->worksheet_sha);
    export_db_put_string(out, "candidate_dest_path", job->dest_text);
    export_db_put_string(out, "candidate_dest_sha256", job->dest_sha);
    export_db_put_string(out, "native_alert", g_alert_triggered ? g_alert_summary : NULL);
    g_alert_triggered = 0;
    end_ok_json(out);
}

static int tni_read_dependency(const RbJsonValue *value, RbTniDependency *row, int legacy)
{
    const char *sha = rb_json_as_string(rb_json_get(value, "source_sha256"));
    int handle;
    if (!value || value->type != RB_JSON_OBJECT || value->count != (legacy ? 4u : 3u) ||
        !rb_json_as_int(rb_json_get(value, "doc_handle"), &handle) || handle <= 0 ||
        !valid_sha256_text(sha) ||
        !tni_convert(rb_json_as_string(rb_json_get(value, "source_path")), row->source_path) ||
        !worksheet_file_suffix(row->source_path, L".opentrack")) return 0;
    row->handle = (unsigned)handle;
    strcpy_s(row->sha, sizeof(row->sha), sha);
    return 1;
}

static void tni_close_dependencies(RbTni *job)
{
    unsigned i;
    for (i = 0; i < job->dependency_count; ++i) {
        treno_import_close(&job->dependencies[i].copy_lock);
        treno_import_close(&job->dependencies[i].source_lock);
    }
    if (job->dependencies) HeapFree(GetProcessHeap(), 0, job->dependencies);
}

static void handle_native_treno_network_import(RbExecCtx *ctx)
{
    const RbJsonValue *p = ctx->params;
    const char *ws_sha = rb_json_as_string(rb_json_get(p, "source_worksheet_sha256"));
    const char *dest_sha = rb_json_as_string(rb_json_get(p, "source_dest_sha256"));
    const char *xml_sha = rb_json_as_string(rb_json_get(p, "xml_sha256"));
    const RbJsonValue *companion = rb_json_get(p, "companion_worksheet");
    const RbJsonValue *manifest = rb_json_get(p, "worksheet_dependencies");
    const RbJsonValue *documents = rb_json_get(manifest, "worksheets");
    const RbJsonValue *owners = rb_json_get(manifest, "itinerary_owner_indices");
    const RbJsonValue *spans = rb_json_get(companion ? companion : manifest, "expected_path_spans");
    const RbJsonValue *conflicts = rb_json_get(p, "itinerary_conflicts");
    const RbJsonValue *names = rb_json_get(conflicts, "names");
    RbTniConflictPolicy policy = RB_TNI_CONFLICT_UNREVIEWED;
    RbTni *job;
    unsigned i, dependencies = 0;
    int invocation = -1;
    if (!p || p->count != 8u + (companion != NULL || manifest != NULL) + (conflicts != NULL) || (companion && manifest) ||
        !valid_sha256_text(ws_sha) || !valid_sha256_text(dest_sha) || !valid_sha256_text(xml_sha) ||
        ((companion || manifest) && (!spans || spans->type != RB_JSON_ARRAY ||
          !spans->count || spans->count > RB_TNI_MAX_REFS))) goto invalid;
    if (manifest && (manifest->type != RB_JSON_OBJECT || manifest->count != 2u + (owners != NULL) || !documents ||
                     documents->type != RB_JSON_ARRAY || documents->count >= RB_MAX_DOCS ||
                     (!documents->count && !owners) ||
                     (owners && (owners->type != RB_JSON_ARRAY || !owners->count || owners->count > RB_TNI_MAX_ITEMS))))
        goto invalid;
    if (conflicts) {
        const char *decision = rb_json_as_string(rb_json_get(conflicts, "policy"));
        if (conflicts->type != RB_JSON_OBJECT || conflicts->count != 2u || !decision ||
            !names || names->type != RB_JSON_ARRAY || !names->count || names->count >= RB_TNI_MAX_ITEMS) goto invalid;
        for (i = 1u; i < _countof(g_treno_conflict_policy_names); ++i) {
            if (!strcmp(decision, g_treno_conflict_policy_names[i])) {
                policy = (RbTniConflictPolicy)i;
                break;
            }
        }
        if (policy == RB_TNI_CONFLICT_UNREVIEWED) goto invalid;
        for (i = 0; i < names->count; ++i) {
            const char *name = rb_json_as_string(names->items[i]);
            if (!name || !name[strspn(name, " ")] || strlen(name) >= RB_TRENO_NAME_TEXT) goto invalid;
        }
    }
    dependencies = companion ? 1u : manifest ? (unsigned)documents->count : 0u;
    job = (RbTni *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRENO_NETWORK_IMPORT_UNAVAILABLE", "Allocation failed");
        return;
    }
    if (!tni_convert(rb_json_as_string(rb_json_get(p, "source_worksheet_path")), job->source_ws_path) ||
        !tni_convert(rb_json_as_string(rb_json_get(p, "source_dest_path")), job->source_dest_path) ||
        !tni_convert(rb_json_as_string(rb_json_get(p, "candidate_dest_path")), job->dest_path) ||
        !tni_convert(rb_json_as_string(rb_json_get(p, "xml_path")), job->xml_path) ||
        !worksheet_file_suffix(job->source_ws_path, L".opentrack") || !worksheet_file_suffix(job->source_dest_path, L".dest") ||
        !worksheet_file_suffix(job->dest_path, L".dest") || !worksheet_file_suffix(job->xml_path, L".xml")) {
        HeapFree(GetProcessHeap(), 0, job);
        goto invalid;
    }
    job->ctx = ctx;
    strcpy_s(job->source_ws_sha, sizeof(job->source_ws_sha), ws_sha);
    strcpy_s(job->source_dest_sha, sizeof(job->source_dest_sha), dest_sha);
    strcpy_s(job->source_xml_sha, sizeof(job->source_xml_sha), xml_sha);
    job->dependency_count = dependencies;
    job->expected_spans = spans;
    job->itinerary_owners = owners;
    job->conflict_names = names;
    job->conflict_policy = policy;
    if (dependencies) {
        job->dependencies = (RbTniDependency *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                        dependencies * sizeof(*job->dependencies));
        if (!job->dependencies) {
            HeapFree(GetProcessHeap(), 0, job);
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRENO_NETWORK_IMPORT_UNAVAILABLE",
                             "Worksheet dependency allocation failed");
            return;
        }
        for (i = 0; i < dependencies; ++i) {
            if (!tni_read_dependency(companion ? companion : documents->items[i], &job->dependencies[i],
                                     companion != NULL)) {
                tni_close_dependencies(job);
                HeapFree(GetProcessHeap(), 0, job);
                goto invalid;
            }
        }
    }
    __try {
        invocation = rb_exception_invoke(tni_run, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_treno_itinerary_prompt == job) g_treno_itinerary_prompt = NULL;
    tni_receipt(job, invocation);
    treno_import_close(&job->stage_lock);
    treno_import_close(&job->stage_file);
    if (*job->stage) (void)DeleteFileW(job->stage);
    treno_import_close(&job->candidate_directory);
    treno_import_close(&job->source_xml);
    treno_import_close(&job->source_dest);
    treno_import_close(&job->source_worksheet);
    tni_close_dependencies(job);
    if (job->ordinary_paths) VOID0(job->ordinary_paths, "release");
    for (i = 0; i < job->conflict_count; ++i) {
        RbTniConflict *conflict = &job->conflicts[i];
        if (conflict->seen) VOID0(conflict->seen, "release");
        if (conflict->source_index) VOID0(conflict->source_index, "release");
        if (conflict->source_definition) VOID0(conflict->source_definition, "release");
    }
    HeapFree(GetProcessHeap(), 0, job);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
        "Supply the anchor candidate, source bindings and any complete worksheet dependencies, Path spans, Itinerary owners or reviewed conflict decisions");
}
