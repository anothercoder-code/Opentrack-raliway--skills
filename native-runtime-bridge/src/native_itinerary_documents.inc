/* Select and navigate a single reviewed row in the original Itinerary Inspector. */
#define RB_ITINERARY_DOC_MAX_ROWS 16384u
#define RB_ITINERARY_DOC_MAX_PATHS 1024u

typedef enum {
    RB_ITINERARY_DOC_INSPECT, RB_ITINERARY_DOC_SHOW_FIRST, RB_ITINERARY_DOC_SHOW_LAST,
    RB_ITINERARY_DOC_OPEN_FIRST, RB_ITINERARY_DOC_OPEN_ALL, RB_ITINERARY_DOC_SELECT
} RbItineraryDocumentAction;

typedef struct {
    DWORD process_id;
    Id panel, info, live_dest, first_end, last_end;
    int row, start;
    unsigned path_count;
    char info_sha[65];
} RbItineraryDocumentFingerprint;

typedef struct {
    RbExecCtx *ctx;
    RbDocumentBatch batch, all;
    Id inspector, panel, selected_name, owner_path, path_refs;
    int row, start, first_index, last_index;
    int first_end_id, last_end_id, attempted;
    unsigned path_count;
    RbItineraryDocumentAction action;
    const char *action_name, *review, *target_path, *target_sha, *select_name;
    int select_start;
    char selection_sha[65], info_sha[65];
    HANDLE target_guard, all_guards[RB_DOCSET_MAX_MEMBERS];
    const RbJsonValue *open_plan, *select_paths;
    const char *all_labels[RB_DOCSET_MAX_MEMBERS];
    Id all_docs[RB_DOCSET_MAX_MEMBERS];
    RbJsonBuf extent;
    unsigned verified_routes, verified_shuntings;
    int all_verified, all_last_index, all_last_end_id;
} RbItineraryDocumentRun;

static Id itinerary_documents_outlet(Id inspector, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTDestInspector"), name);
    Id result = NULL;
    if (ivar) memcpy(&result, (BYTE *)inspector + ivar->offset, sizeof(result));
    return result;
}

static int itinerary_documents_selected_row(Id table)
{
    Id selection = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    int row = INT0(table, "selectedRow");
    return row >= 0 && selection && UINT0(selection, "count") == 1u &&
           INT0(AT(selection, 0), "intValue") == row ? row : -1;
}

static Id itinerary_documents_info_at(Id inspector, int row)
{
    Id list = SEND0(inspector, "destInfoList");
    unsigned count = UINT0(list, "count");
    Id info;
    if (!observe_exact_class(list, g_lookup("OTDestInfoList")) || row < 0 ||
        count > RB_ITINERARY_DOC_MAX_ROWS || (unsigned)row >= count) return NULL;
    info = AT(list, (unsigned)row);
    return observe_exact_class(info, g_lookup("OTDestInfo")) ? info : NULL;
}

static int itinerary_documents_unique_name(Id inspector, Id name)
{
    Id list = SEND0(inspector, "destInfoList");
    unsigned i, count = UINT0(list, "count"), matches = 0u;
    if (!name || !UINT0(name, "length") || count > RB_ITINERARY_DOC_MAX_ROWS) return 0;
    for (i = 0; i < count; ++i) {
        Id entry = AT(list, i);
        if (!observe_exact_class(entry, g_lookup("OTDestInfo"))) return 0;
        if (CHAR1(name, "isEqualToString:", SEND0(entry, "itemName"))) ++matches;
    }
    return matches == 1u;
}

static int itinerary_documents_info_sha(Id info, char hash[65])
{
    RbExportDbRun encoder = {0};
    encoder.archiver = g_lookup("NSArchiver");
    return export_db_live_digest(&encoder, info, hash);
}

static int itinerary_documents_candidate(RbDocumentBatch *batch, Id path)
{
    WCHAR wide[RB_MAX_PATH_LEN];
    unsigned i;
    if (!path || !document_set_wide_path(path, wide) || document_set_path_type(wide) != RB_DOCSET_INFRASTRUCTURE)
        return -1;
    for (i = 0; i < batch->count; ++i) {
        if (!_wcsicmp(wide, batch->rows[i].wide)) return (int)i;
    }
    if (!document_batch_append(batch, path, RB_DOCSET_INFRASTRUCTURE, 0)) return -1;
    return (int)batch->count - 1;
}

static int itinerary_documents_find_end(RbItineraryDocumentRun *run, Id end, const char *cell_slot,
                                        int *end_id)
{
    Id document, path, cell, cell_name, stem;
    int candidate;
    if (!observe_exact_class(end, g_lookup("OTEndModel"))) return -1;
    document = SEND0(end, "document");
    *end_id = INT0(end, "identification");
    if (*end_id < 0 || !observe_exact_class(document, g_lookup("OTDocument")) ||
        !doc_is_live(document) || find_graphic_by_id(document, *end_id) != end) return -1;
    cell = itinerary_documents_outlet(run->inspector, cell_slot);
    cell_name = SEND0(cell, "stringValue");
    stem = SEND0(document, "fileNameWithoutPathAndExtension");
    if (!cell_name || !stem || !UINT0(stem, "length") ||
        !CHAR1(stem, "isEqualToString:", cell_name) ||
        SEND1(g_lookup("OTDocument"), "docWithName:", cell_name) != document) return -1;
    path = SEND0(SEND0(SEND0(document, "docFileName"), "copy"), "autorelease");
    candidate = itinerary_documents_candidate(&run->batch, path);
    if (candidate < 0 || run->batch.rows[candidate].existing != document) return -1;
    return candidate;
}

static int itinerary_documents_all_paths_resolved(Id dest, unsigned expected)
{
    Class security_class = g_lookup("OTSecurityArray");
    unsigned i;
    if (!security_class || UINT0(dest, "count") != expected ||
        UINT0(SEND0(dest, "pathInfoArray"), "count") != expected) return 0;
    for (i = 0; i < expected; ++i) {
        Id path = AT(dest, i);
        unsigned j, refs;
        int shunting;
        if (!observe_exact_class(path, g_lookup("OTPath"))) return 0;
        refs = UINT0(SEND0(path, "routeInfoArray"), "count");
        shunting = CHAR0(path, "isShuntingPath") != 0;
        if (!refs || refs > RB_ITINERARY_DOC_MAX_PATHS || UINT0(path, "count") != refs ||
            (shunting && refs != 1u)) return 0;
        for (j = 0; j < refs; ++j) {
            Id route = AT(path, j);
            int continuation;
            if (!route || !CHAR1(route, "isKindOfClass:", security_class)) return 0;
            continuation = INT0(route, "indexOfFirstEndInOtherDoc");
            if (shunting) {
                unsigned k, count = UINT0(route, "count");
                Id owner;
                if (!observe_exact_class(route, g_lookup("OTShunting")) || CHAR0(route, "isDummyShunting") ||
                    continuation != -1 || count < 2u || count > 100000u) return 0;
                owner = SEND0(AT(route, 0), "document");
                if (!doc_is_live(owner)) return 0;
                for (k = 0; k < count; ++k) {
                    Id end = AT(route, k);
                    if (!observe_exact_class(end, g_lookup("OTEndModel")) || SEND0(end, "document") != owner) return 0;
                }
            }
            if (continuation == -1) continue;
            if (continuation < 1 || (unsigned)continuation >= UINT0(route, "count")) return 0;
            {
                Id local = SEND0(AT(route, (unsigned)continuation - 1u), "document");
                Id remote = SEND0(AT(route, (unsigned)continuation), "document");
                if (!doc_is_live(local) || !doc_is_live(remote) || local == remote) return 0;
            }
        }
    }
    return 1;
}

static int itinerary_documents_context(RbItineraryDocumentRun *run)
{
    run->batch.session.app = get_controller();
    if (!run->batch.session.app) return 0;
    run->batch.session.timetable = SEND0(run->batch.session.app, "oTTTimeTableController");
    run->inspector = SEND0(run->batch.session.app, "getDestInspector");
    return run->batch.session.timetable && observe_exact_class(run->inspector, g_lookup("OTDestInspector"));
}

static Id itinerary_documents_visible_table(RbItineraryDocumentRun *run)
{
    Class table_class = g_lookup("NSTableView"), panel_class = g_lookup("NSPanel");
    Id table = itinerary_documents_outlet(run->inspector, "destTableView");
    run->panel = itinerary_documents_outlet(run->inspector, "destInspectorPanel");
    if (!panel_class || !table_class || !run->panel || !table ||
        !CHAR1(run->panel, "isKindOfClass:", panel_class) || !CHAR1(table, "isKindOfClass:", table_class) ||
        SEND0(table, "window") != run->panel || !CHAR0(run->panel, "isVisible") ||
        CHAR0(run->panel, "isMiniaturized")) return NULL;
    return table;
}

static int itinerary_documents_observe(RbItineraryDocumentRun *run)
{
    RbItineraryDocumentFingerprint mark;
    Id table, info, dest, list;
    unsigned i;

    ZeroMemory(&mark, sizeof(mark));
    if (!itinerary_documents_context(run) || !(table = itinerary_documents_visible_table(run))) return 0;
    run->row = itinerary_documents_selected_row(table);
    info = itinerary_documents_info_at(run->inspector, run->row);
    if (!info) return 0;
    run->selected_name = SEND0(SEND0(SEND0(info, "itemName"), "copy"), "autorelease");
    run->owner_path = SEND0(SEND0(SEND0(info, "docFileName"), "copy"), "autorelease");
    run->start = INT0(info, "endIdentification");
    run->path_refs = SEND0(SEND0(SEND0(info, "pathInfoExtArray"), "copy"), "autorelease");
    run->path_count = UINT0(run->path_refs, "count");
    if (!run->path_count || run->path_count > RB_ITINERARY_DOC_MAX_PATHS || run->start < 0 ||
        !itinerary_documents_unique_name(run->inspector, run->selected_name) ||
        !document_set_collect_windows(&run->batch.session, &run->batch.before) ||
        itinerary_documents_candidate(&run->batch, run->owner_path) != 0 ||
        !itinerary_documents_info_sha(info, run->info_sha)) return 0;

    for (i = 0; i < run->path_count; ++i) {
        Id path_info = AT(run->path_refs, i);
        if (!observe_exact_class(path_info, g_lookup("OTArrayExtInfo")) ||
            !UINT0(SEND0(path_info, "docFileName"), "length") ||
            !UINT0(SEND0(path_info, "arrayName"), "length")) return 0;
    }
    dest = itinerary_documents_outlet(run->inspector, "actSelectedDest");
    list = SEND0(run->inspector, "destList");
    if (observe_exact_class(dest, g_lookup("OTDest")) &&
        observe_exact_class(list, g_lookup("OTDestList")) &&
        SEND1(list, "getDestWithName:", run->selected_name) == dest &&
        UINT0(dest, "count")) {
        mark.first_end = SEND0(dest, "firstEnd");
        run->first_index = itinerary_documents_find_end(run, mark.first_end, "destDocumentCell", &run->first_end_id);
        if (run->first_index != 0 || run->first_end_id != run->start) run->first_index = -1;
        if (run->first_index == 0 && itinerary_documents_all_paths_resolved(dest, run->path_count)) {
            mark.last_end = SEND0(dest, "lastEnd");
            run->last_index = itinerary_documents_find_end(run, mark.last_end, "destLastOpenDocumentCell",
                                                            &run->last_end_id);
        }
        mark.live_dest = dest;
    }
    mark.process_id = GetCurrentProcessId();
    mark.panel = run->panel;
    mark.info = info;
    mark.row = run->row;
    mark.start = run->start;
    mark.path_count = run->path_count;
    strcpy_s(mark.info_sha, sizeof(mark.info_sha), run->info_sha);
    return itinerary_documents_selected_row(table) == run->row &&
           itinerary_documents_info_at(run->inspector, run->row) == info &&
           export_db_sha_bytes((const BYTE *)&mark, (DWORD)sizeof(mark), run->selection_sha);
}

static int itinerary_documents_same_selection(const RbItineraryDocumentRun *run)
{
    Id table = itinerary_documents_outlet(run->inspector, "destTableView");
    Id item = itinerary_documents_info_at(run->inspector, itinerary_documents_selected_row(table));
    char hash[65];
    return item && itinerary_documents_info_sha(item, hash) && !strcmp(hash, run->info_sha);
}

static int itinerary_documents_lock_target(RbItineraryDocumentRun *run, const RbDocumentBatchRow *row)
{
    WCHAR expected[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[96], hash[65];
    BY_HANDLE_FILE_INFORMATION info;
    if (row->collision || !row->wide[0] || strcmp(row->digest, run->target_sha) ||
        !rb_policy_validate_open_path(run->target_path, expected, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                      error, sizeof(error)) || _wcsicmp(row->wide, expected) ||
        !live_plain_path(expected, 1)) return 0;
    run->target_guard = CreateFileW(expected, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    return run->target_guard != INVALID_HANDLE_VALUE &&
           GetFileInformationByHandle(run->target_guard, &info) &&
           !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
           !info.nFileSizeHigh && info.nFileSizeLow && info.nFileSizeLow <= RB_LIVE_ARCHIVE_MAX &&
           live_regular_digest(row->wide, hash) && !strcmp(hash, run->target_sha);
}

static const RbDocSetWindow *itinerary_documents_apply(RbItineraryDocumentRun *run, int index)
{
    RbDocumentBatchRow *row = &run->batch.rows[index];
    const RbDocSetWindow *before = document_batch_find(&run->batch.before, row->path);
    const RbDocSetWindow *after;
    int opening = run->action == RB_ITINERARY_DOC_OPEN_FIRST;
    char hash[65];
    if (opening ? (row->existing != NULL || before != NULL) :
                  (!before || row->existing != before->doc || !before->window || before->minimized)) return NULL;
    if (!itinerary_documents_lock_target(run, row) || !itinerary_documents_same_selection(run) || g_alert_triggered)
        return NULL;
    if (!opening) {
        const char *slot = run->action == RB_ITINERARY_DOC_SHOW_FIRST ? "destDocumentCell" : "destLastOpenDocumentCell";
        Id cell_label = SEND0(itinerary_documents_outlet(run->inspector, slot), "stringValue");
        if (!cell_label || SEND1(g_lookup("OTDocument"), "docWithName:", cell_label) != before->doc) return NULL;
    }
    run->attempted = 1;
    ++g_policy.world_epoch;
    if (opening) {
        if (!CHAR0(run->inspector, "tryToOpenFirstDocument")) return NULL;
    } else {
        VOID1(run->inspector, run->action == RB_ITINERARY_DOC_SHOW_FIRST ? "destShowDocumentPressed:" :
              "destShowLastDocumentPressed:", NULL);
    }
    if (g_alert_triggered || !document_set_collect_windows(&run->batch.session, &run->batch.after) ||
        !document_set_windows_preserved(&run->batch.before, &run->batch.after) ||
        run->batch.after.count != run->batch.before.count + (opening ? 1u : 0u) ||
        !live_regular_digest(row->wide, hash) || strcmp(hash, run->target_sha)) return NULL;
    after = document_batch_find(&run->batch.after, row->path);
    if (!after || !after->window || after->type != RB_DOCSET_INFRASTRUCTURE ||
        (opening ? after->dirty : after->doc != row->existing)) return NULL;
    if (!opening && (SEND0(run->batch.session.app, "currentDocument") != after->doc ||
                    !CHAR0(after->window, "isKeyWindow"))) return NULL;
    return after;
}

static void itinerary_documents_write_candidate(RbJsonBuf *out, const RbItineraryDocumentRun *run, int index)
{
    const RbDocumentBatchRow *row;
    if (index < 0) {
        rb_jbuf_null(out);
        return;
    }
    row = &run->batch.rows[index];
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "path", 0); document_set_write_string(out, row->path);
    rb_jbuf_key(out, "sha256", 1);
    if (*row->digest) rb_jbuf_str(out, row->digest); else rb_jbuf_null(out);
    rb_jbuf_key(out, "already_open", 1); rb_jbuf_bool(out, row->existing != NULL);
    rb_jbuf_key(out, "collision", 1);
    if (row->collision) rb_jbuf_str(out, row->collision); else rb_jbuf_null(out);
    rb_jbuf_char(out, '}');
}

static int itinerary_documents_name_matches(Id value, const char *expected)
{
    char text[RB_MAX_PATH_LEN];
    if (!value || !expected || !*expected || strlen(expected) + 1u >= sizeof(text)) return 0;
    read_nsstring_utf8(value, text, sizeof(text));
    return !strcmp(text, expected);
}

static int itinerary_documents_open_index(const RbItineraryDocumentRun *run, const char *label)
{
    unsigned i;
    if (!label || !*label) return -1;
    for (i = 0; i < run->all.count; ++i) {
        if (!strcmp(run->all_labels[i], label)) return (int)i;
    }
    return -1;
}

static int itinerary_documents_open_visit(const RbItineraryDocumentRun *run, const char *label, unsigned *visited)
{
    int index = itinerary_documents_open_index(run, label);
    if (index < 0 || (unsigned)index > *visited) return 0;
    if ((unsigned)index == *visited) ++*visited;
    return 1;
}

static int itinerary_documents_movement_ids(int array_id, int start_id, int shunting)
{
    return (array_id >= 0 && start_id >= 0) || (shunting && array_id == -1 && start_id == -1);
}

static int itinerary_documents_open_identity(Id object, const RbJsonValue *row, int shunting)
{
    int array_id, start_id;
    return object &&
           rb_json_as_int(rb_json_get(row, "array_id"), &array_id) &&
           rb_json_as_int(rb_json_get(row, "start_id"), &start_id) &&
           itinerary_documents_movement_ids(array_id, start_id, shunting) &&
           INT0(object, "arrayID") == array_id && INT0(object, "arrayStartID") == start_id &&
           itinerary_documents_name_matches(SEND0(object, "arrayName"),
                                             rb_json_as_string(rb_json_get(row, "name")));
}

static int itinerary_documents_lookup_selection(const RbItineraryDocumentRun *run, Id *target_info)
{
    Id list = SEND0(run->inspector, "destInfoList"), refs;
    unsigned i, count, paths;
    int row = -1;
    *target_info = NULL;
    if (!observe_exact_class(list, g_lookup("OTDestInfoList"))) return -1;
    count = UINT0(list, "count");
    if (count > RB_ITINERARY_DOC_MAX_ROWS) return -1;
    for (i = 0; i < count; ++i) {
        Id info = AT(list, i);
        if (!observe_exact_class(info, g_lookup("OTDestInfo"))) return -1;
        if (!itinerary_documents_name_matches(SEND0(info, "itemName"), run->select_name)) continue;
        if (row >= 0) return -1;
        row = (int)i;
        *target_info = info;
    }
    if (row < 0 || INT0(*target_info, "endIdentification") != run->select_start) return -1;
    refs = SEND0(*target_info, "pathInfoExtArray");
    paths = (unsigned)run->select_paths->count;
    if (UINT0(refs, "count") != paths) return -1;
    for (i = 0; i < paths; ++i) {
        const RbJsonValue *expected = run->select_paths->items[i];
        Id ref = AT(refs, i);
        if (!expected || expected->type != RB_JSON_OBJECT || expected->count != 4u ||
            !observe_exact_class(ref, g_lookup("OTArrayExtInfo")) ||
            !itinerary_documents_open_identity(ref, expected, 0) ||
            !itinerary_documents_name_matches(SEND0(ref, "docFileName"),
                                              rb_json_as_string(rb_json_get(expected, "document")))) return -1;
    }
    return row;
}

static int itinerary_documents_select(RbItineraryDocumentRun *run)
{
    Id info, owner_path, table, simulation = active_simulation();
    int row;
    if ((simulation && (!observe_exact_class(simulation, g_lookup("OTSim")) || observe_state(simulation) != 0)) ||
        !itinerary_documents_context(run) ||
        !document_set_collect_windows(&run->batch.session, &run->batch.before)) return 0;
    row = itinerary_documents_lookup_selection(run, &info);
    if (row < 0) return 0;
    owner_path = SEND0(SEND0(SEND0(info, "docFileName"), "copy"), "autorelease");
    if (itinerary_documents_candidate(&run->batch, owner_path) != 0 ||
        !itinerary_documents_lock_target(run, &run->batch.rows[0]) || g_alert_triggered) return 0;

    table = itinerary_documents_visible_table(run);
    if (!table) {
        run->attempted = 1;
        VOID1(run->inspector, "destInspector:", NULL);
        table = itinerary_documents_visible_table(run);
    }
    if (!table || g_alert_triggered) return 0;
    row = itinerary_documents_lookup_selection(run, &info);
    if (row < 0 || row >= INT0(table, "numberOfRows") ||
        !document_set_same_path(owner_path, SEND0(info, "docFileName"))) return 0;

    run->attempted = 1;
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        table, SEL("selectRow:byExtendingSelection:"), row, 0);
    if (itinerary_documents_selected_row(table) != row) return 0;
    VOID_INT(table, "scrollRowToVisible:", row);
    VOID1(run->inspector, "newDestSelected:", table);
    if (g_alert_triggered || itinerary_documents_selected_row(table) != row ||
        itinerary_documents_lookup_selection(run, &info) != row ||
        !document_set_same_path(owner_path, SEND0(info, "docFileName")) ||
        !document_set_collect_windows(&run->batch.session, &run->batch.after) ||
        run->batch.before.count != run->batch.after.count ||
        !document_set_windows_preserved(&run->batch.before, &run->batch.after)) return 0;

    run->batch.count = 0;
    ZeroMemory(run->batch.rows, sizeof(run->batch.rows));
    return itinerary_documents_observe(run) && run->row == row &&
           !run->batch.rows[0].collision && !strcmp(run->batch.rows[0].digest, run->target_sha) &&
           document_set_same_path(owner_path, run->owner_path);
}

static int itinerary_documents_open_plan(RbItineraryDocumentRun *run)
{
    const RbJsonValue *members = rb_json_get(run->open_plan, "members");
    const RbJsonValue *paths = rb_json_get(run->open_plan, "paths");
    unsigned i, j, visited = 0u;
    if (!run->open_plan || run->open_plan->type != RB_JSON_OBJECT || run->open_plan->count != 2u ||
        !members || members->type != RB_JSON_ARRAY || !members->count || members->count > RB_DOCSET_MAX_MEMBERS ||
        !paths || paths->type != RB_JSON_ARRAY || paths->count != run->path_count) return 0;
    run->all.session = run->batch.session;
    run->all.before = run->batch.before;
    for (i = 0; i < (unsigned)members->count; ++i) {
        const RbJsonValue *member = members->items[i];
        const char *label = rb_json_as_string(rb_json_get(member, "document"));
        const char *path = rb_json_as_string(rb_json_get(member, "path"));
        const char *sha = rb_json_as_string(rb_json_get(member, "sha256"));
        WCHAR wide[RB_MAX_PATH_LEN];
        char ansi[RB_MAX_PATH_LEN], error[96];
        Id native, stem;
        RbDocumentBatchRow *row = &run->all.rows[i];
        if (!member || member->type != RB_JSON_OBJECT || member->count != 3u || !label || !*label ||
            itinerary_documents_open_index(run, label) >= 0 || !valid_sha256_text(sha) ||
            !rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
            document_set_path_type(wide) != RB_DOCSET_INFRASTRUCTURE) return 0;
        native = make_nsstring_ansi(ansi);
        stem = SEND0(SEND0(native, "lastPathComponent"), "stringByDeletingPathExtension");
        if (!itinerary_documents_name_matches(stem, label) ||
            !document_batch_append(&run->all, native, RB_DOCSET_INFRASTRUCTURE, 0) ||
            row->collision || strcmp(row->digest, sha)) return 0;
        if (!i && _wcsicmp(run->batch.rows[0].wide, row->wide)) return 0;
        for (j = 0; j < i; ++j) {
            if (document_set_same_stem(row->wide, run->all.rows[j].wide)) return 0;
        }
        run->all_labels[i] = label;
        row->decision = row->existing ? "reuse" : "open";
    }
    for (i = 0; i < run->path_count; ++i) {
        Id info = AT(run->path_refs, i);
        const RbJsonValue *path = paths->items[i];
        const RbJsonValue *routes = rb_json_get(path, "routes");
        const char *label = rb_json_as_string(rb_json_get(path, "document"));
        if (!path || path->type != RB_JSON_OBJECT || path->count != 5u ||
            !itinerary_documents_open_identity(info, path, 0) ||
            !itinerary_documents_name_matches(SEND0(info, "docFileName"), label) ||
            !itinerary_documents_open_visit(run, label, &visited) ||
            !routes || routes->type != RB_JSON_ARRAY || !routes->count || routes->count > RB_ITINERARY_DOC_MAX_PATHS)
            return 0;
        for (j = 0; j < (unsigned)routes->count; ++j) {
            const RbJsonValue *route = routes->items[j];
            const RbJsonValue *docs = rb_json_get(route, "documents");
            const char *route_label = rb_json_as_string(rb_json_get(route, "document"));
            const char *route_name = rb_json_as_string(rb_json_get(route, "name"));
            const RbJsonValue *kind_value = rb_json_get(route, "kind");
            const char *kind = rb_json_as_string(kind_value);
            const char *head, *tail;
            int array_id, start_id;
            if (!route || route->type != RB_JSON_OBJECT || route->count != (kind_value ? 7u : 6u) || !route_label ||
                (kind_value && (!kind || strcmp(kind, "shunting"))) ||
                !route_name || !*route_name || !rb_json_as_int(rb_json_get(route, "array_id"), &array_id) ||
                !rb_json_as_int(rb_json_get(route, "start_id"), &start_id) ||
                !itinerary_documents_movement_ids(array_id, start_id, kind_value != NULL) ||
                !valid_sha256_text(rb_json_as_string(rb_json_get(route, "end_chain_sha256"))) ||
                !docs || docs->type != RB_JSON_ARRAY || docs->count < 1u || docs->count > 2u) return 0;
            if (kind_value) {
                int path_start;
                if (routes->count != 1u || docs->count != 1u || strcmp(label, route_label) ||
                    !rb_json_as_int(rb_json_get(path, "start_id"), &path_start) ||
                    (start_id >= 0 && start_id != path_start)) return 0;
            }
            head = rb_json_as_string(docs->items[0]);
            tail = docs->count == 2u ? rb_json_as_string(docs->items[1]) : NULL;
            if (!head || strcmp(head, route_label) || !itinerary_documents_open_visit(run, head, &visited) ||
                (docs->count == 2u && (!tail || !strcmp(tail, head) ||
                                      !itinerary_documents_open_visit(run, tail, &visited)))) return 0;
        }
    }
    return visited == run->all.count;
}

static int itinerary_documents_open_hold(RbItineraryDocumentRun *run)
{
    unsigned i;
    for (i = 0; i < run->all.count; ++i) {
        const RbDocumentBatchRow *row = &run->all.rows[i];
        char hash[65];
        BY_HANDLE_FILE_INFORMATION info;
        if (!live_plain_path(row->wide, 1)) return 0;
        run->all_guards[i] = CreateFileW(row->wide, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                         FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (run->all_guards[i] == INVALID_HANDLE_VALUE ||
            !GetFileInformationByHandle(run->all_guards[i], &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > RB_LIVE_ARCHIVE_MAX ||
            !live_regular_digest(row->wide, hash) || strcmp(hash, row->digest)) return 0;
    }
    return 1;
}

static int itinerary_documents_open_end_document(const RbItineraryDocumentRun *run, Id end)
{
    Id doc;
    unsigned i;
    if (!observe_exact_class(end, g_lookup("OTEndModel"))) return -1;
    doc = SEND0(end, "document");
    for (i = 0; doc && i < run->all.count; ++i) {
        if (run->all_docs[i] == doc) return (int)i;
    }
    return -1;
}

static int itinerary_documents_open_movement(RbItineraryDocumentRun *run, Id route, const RbJsonValue *plan,
                                             int shunting_path_start)
{
    const RbJsonValue *docs = rb_json_get(plan, "documents");
    unsigned count = UINT0(route, "count"), i;
    int first, start_id, second = -1, prev = -1, switched = 0, accepted = 0;
    int shunting = shunting_path_start >= 0;
    char hash[65];
    if (!observe_exact_class(route, g_lookup(shunting ? "OTShunting" : "OTRoute")) ||
        (shunting && CHAR0(route, "isDummyShunting")) || !itinerary_documents_open_identity(route, plan, shunting) ||
        !rb_json_as_int(rb_json_get(plan, "start_id"), &start_id) || count < 2u || count > 100000u) return 0;
    /* A first-save Shunting body and its OTArrayInfo may both store -1/-1.
       The automatic Path owns the real starting End regardless of the body IDs. */
    if (shunting) start_id = shunting_path_start;
    first = itinerary_documents_open_index(run, rb_json_as_string(docs->items[0]));
    if (docs->count == 2u) second = itinerary_documents_open_index(run, rb_json_as_string(docs->items[1]));
    if (first < 0 || (docs->count == 2u && second < 0)) return 0;

    rb_jbuf_free(&run->extent);
    rb_jbuf_init(&run->extent);
    rb_jbuf_char(&run->extent, '[');
    for (i = 0; i < count; ++i) {
        Id end = AT(route, i);
        int doc = itinerary_documents_open_end_document(run, end), id = INT0(end, "identification");
        if (doc < 0 || id < 0) goto done;
        if (!i) {
            if (doc != first || id != start_id) goto done;
        } else {
            if (doc != prev) {
                if (switched || doc != second || INT0(route, "indexOfFirstEndInOtherDoc") != (int)i) goto done;
                switched = 1;
            }
            rb_jbuf_char(&run->extent, ',');
        }
        prev = doc;
        rb_jbuf_char(&run->extent, '[');
        rb_jbuf_str(&run->extent, run->all_labels[doc]);
        rb_jbuf_char(&run->extent, ','); rb_jbuf_int(&run->extent, id);
        rb_jbuf_char(&run->extent, ']');
    }
    rb_jbuf_char(&run->extent, ']');
    accepted = switched == (second >= 0) &&
               (switched || INT0(route, "indexOfFirstEndInOtherDoc") == -1) && !run->extent.failed &&
               export_db_sha_bytes((const BYTE *)run->extent.data, (DWORD)run->extent.len, hash) &&
               !strcmp(hash, rb_json_as_string(rb_json_get(plan, "end_chain_sha256")));
done:
    rb_jbuf_free(&run->extent);
    return accepted;
}

static int itinerary_documents_open_shunting_owner(Id end, Id path)
{
    Id list = SEND0(end, "shuntingList");
    unsigned i, count, matches = 0u;
    if (!observe_exact_class(list, g_lookup("OTShuntingList"))) return 0;
    count = UINT0(list, "count");
    if (!count || count > RB_ITINERARY_DOC_MAX_PATHS) return 0;
    for (i = 0; i < count; ++i) {
        Id entry = AT(list, i);
        if (!observe_exact_class(entry, g_lookup("OTPath"))) return 0;
        if (entry == path || (INT0(entry, "arrayID") == INT0(path, "arrayID") &&
                              INT0(entry, "arrayStartID") == INT0(path, "arrayStartID")) ||
            CHAR1(SEND0(entry, "arrayName"), "isEqualToString:", SEND0(path, "arrayName"))) {
            if (entry != path) return 0;
            ++matches;
        }
    }
    return matches == 1u;
}

static int itinerary_documents_open_verify(RbItineraryDocumentRun *run)
{
    const RbJsonValue *paths = rb_json_get(run->open_plan, "paths");
    Id list = SEND0(run->inspector, "destList"), dest, end;
    Id shunting_terminal = NULL;
    unsigned i, j, new_windows = 0u;
    if (!observe_exact_class(list, g_lookup("OTDestList"))) return 0;
    for (i = 0; i < run->all.count; ++i) {
        const RbDocumentBatchRow *row = &run->all.rows[i];
        const RbDocSetWindow *window = document_batch_find(&run->all.after, row->path);
        if (!window || window->type != RB_DOCSET_INFRASTRUCTURE || !window->window ||
            (row->existing ? row->existing != window->doc : window->dirty)) return 0;
        run->all_docs[i] = window->doc;
        if (!row->existing) ++new_windows;
    }
    if (run->all.after.count != run->all.before.count + new_windows) return 0;
    dest = SEND1(list, "getDestWithName:", run->selected_name);
    if (!observe_exact_class(dest, g_lookup("OTDest")) ||
        !itinerary_documents_all_paths_resolved(dest, run->path_count)) return 0;
    end = SEND0(dest, "firstEnd");
    if (itinerary_documents_open_end_document(run, end) != 0 || INT0(end, "identification") != run->start) return 0;
    for (i = 0; i < run->path_count; ++i) {
        const RbJsonValue *path = paths->items[i], *routes = rb_json_get(path, "routes");
        Id live_path = AT(dest, i), first_end = SEND0(live_path, "firstEnd");
        int doc = itinerary_documents_open_index(run, rb_json_as_string(rb_json_get(path, "document")));
        int shunting = rb_json_get(routes->items[0], "kind") != NULL;
        if (!itinerary_documents_open_identity(live_path, path, 0) || UINT0(live_path, "count") != routes->count ||
            itinerary_documents_open_end_document(run, first_end) != doc ||
            (CHAR0(live_path, "isShuntingPath") != 0) != shunting) return 0;
        if (shunting) {
            Id info = AT(SEND0(live_path, "routeInfoArray"), 0);
            int path_start = INT0(live_path, "arrayStartID");
            if (!observe_exact_class(info, g_lookup("OTArrayInfo")) ||
                !itinerary_documents_open_identity(info, routes->items[0], 1) ||
                INT0(first_end, "identification") != path_start ||
                !itinerary_documents_open_shunting_owner(first_end, live_path) ||
                !itinerary_documents_open_movement(run, AT(live_path, 0), routes->items[0], path_start)) return 0;
            ++run->verified_shuntings;
            if (i + 1u == run->path_count) {
                Id body = AT(live_path, 0);
                shunting_terminal = AT(body, UINT0(body, "count") - 1u);
                if (!shunting_terminal) return 0;
            }
        } else {
            for (j = 0; j < (unsigned)routes->count; ++j) {
                if (!itinerary_documents_open_movement(run, AT(live_path, j), routes->items[j], -1)) return 0;
                ++run->verified_routes;
            }
        }
    }
    end = SEND0(dest, "lastEnd");
    if (shunting_terminal && end != shunting_terminal) return 0;
    run->all_last_index = itinerary_documents_open_end_document(run, end);
    if (run->all_last_index < 0) return 0;
    run->all_last_end_id = INT0(end, "identification");
    return run->all_last_end_id >= 0 &&
           find_graphic_by_id(run->all_docs[run->all_last_index], run->all_last_end_id) == end;
}

static void itinerary_documents_open_report(RbJsonBuf *out, const RbItineraryDocumentRun *run)
{
    unsigned i;
    rb_jbuf_key(out, "complete", 1); rb_jbuf_bool(out, run->all_verified);
    rb_jbuf_key(out, "native_open_method", 1); rb_jbuf_str(out, "OTController.tryToOpenDocumentWithName:");
    rb_jbuf_key(out, "verified_route_count", 1); rb_jbuf_uint(out, run->verified_routes);
    rb_jbuf_key(out, "verified_shunting_count", 1); rb_jbuf_uint(out, run->verified_shuntings);
    rb_jbuf_key(out, "all_members", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < run->all.count; ++i) {
        const RbDocumentBatchRow *row = &run->all.rows[i];
        const RbDocSetWindow *window = document_batch_find(&run->all.after, row->path);
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "document", 0); rb_jbuf_str(out, run->all_labels[i]);
        rb_jbuf_key(out, "path", 1); document_set_write_string(out, row->path);
        rb_jbuf_key(out, "sha256", 1); rb_jbuf_str(out, row->digest);
        rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, row->status ? row->status : "unverified");
        rb_jbuf_key(out, "window_number", 1);
        if (window && window->window) rb_jbuf_int(out, INT0(window->window, "windowNumber")); else rb_jbuf_null(out);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    if (run->all_verified) {
        rb_jbuf_key(out, "terminal_document", 1);
        rb_jbuf_str(out, run->all_labels[run->all_last_index]);
        rb_jbuf_key(out, "terminal_end_id", 1); rb_jbuf_int(out, run->all_last_end_id);
    }
}

static void itinerary_documents_write_path_refs(RbJsonBuf *out, const RbItineraryDocumentRun *run)
{
    unsigned i;
    rb_jbuf_char(out, '[');
    for (i = 0; i < run->path_count; ++i) {
        Id info = AT(run->path_refs, i);
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "document", 0); document_set_write_string(out, SEND0(info, "docFileName"));
        rb_jbuf_key(out, "name", 1); document_set_write_string(out, SEND0(info, "arrayName"));
        rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, INT0(info, "arrayID"));
        rb_jbuf_key(out, "start_id", 1); rb_jbuf_int(out, INT0(info, "arrayStartID"));
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void itinerary_documents_request(void *raw)
{
    RbItineraryDocumentRun *run = (RbItineraryDocumentRun *)raw;
    RbExecCtx *ctx = run->ctx;
    RbJsonBuf *out = &ctx->response;
    const RbDocSetWindow *window = NULL;
    int index, selection_after = 0;
    if (run->action == RB_ITINERARY_DOC_SELECT) {
        if (!itinerary_documents_select(run)) {
            write_error_json(out, ctx->id_val, run->attempted ? "ITINERARY_DOCUMENT_ACTION_UNVERIFIED" :
                             "ITINERARY_DOCUMENT_PLAN_CHANGED",
                             "Could not bind the exact checked worksheet, Path rows and original Inspector selection");
            return;
        }
    } else if (!itinerary_documents_observe(run)) {
        write_error_json(out, ctx->id_val, "ITINERARY_DOCUMENT_SELECTION_UNAVAILABLE",
                         "Keep the original Itinerary Inspector visible and select one unambiguous live row");
        return;
    }
    if (run->action == RB_ITINERARY_DOC_OPEN_ALL) {
        if (strcmp(run->review, run->selection_sha) || !itinerary_documents_open_plan(run) ||
            !itinerary_documents_open_hold(run) || !itinerary_documents_same_selection(run) || g_alert_triggered) {
            write_error_json(out, ctx->id_val, "ITINERARY_DOCUMENT_PLAN_CHANGED",
                             "Reconcile the selected native Path rows and all ordered approved worksheet hashes");
            return;
        }
        run->attempted = 1;
        ++g_policy.world_epoch;
        if (document_batch_perform(&run->all, 0) && !g_alert_triggered) {
            /* The original group action refreshes the Inspector after its last open. */
            VOID_CHAR(run->inspector, "updateWhenInvisible:", 0);
            run->all_verified = !g_alert_triggered && document_set_collect_windows(&run->all.session, &run->all.after) &&
                                document_set_windows_preserved(&run->all.before, &run->all.after) &&
                                itinerary_documents_open_verify(run);
        }
        selection_after = itinerary_documents_same_selection(run);
    } else if (run->action != RB_ITINERARY_DOC_INSPECT && run->action != RB_ITINERARY_DOC_SELECT) {
        index = run->action == RB_ITINERARY_DOC_SHOW_FIRST ? run->first_index :
                run->action == RB_ITINERARY_DOC_SHOW_LAST ? run->last_index : 0;
        if (index < 0 || strcmp(run->review, run->selection_sha) || !(window = itinerary_documents_apply(run, index))) {
            write_error_json(out, ctx->id_val, run->attempted ? "ITINERARY_DOCUMENT_ACTION_UNVERIFIED" :
                             "ITINERARY_DOCUMENT_PLAN_CHANGED", run->attempted ?
                             "The original action ran; refresh the Inspector and inspect the resulting windows" :
                             "The selected row, reviewed worksheet or exact native document state changed");
            return;
        }
        selection_after = itinerary_documents_same_selection(run);
    }

    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, run->action_name);
    rb_jbuf_key(out, "selected_row", 1); rb_jbuf_int(out, run->row);
    rb_jbuf_key(out, "itinerary_name", 1); document_set_write_string(out, run->selected_name);
    rb_jbuf_key(out, "start_end_id", 1); rb_jbuf_int(out, run->start);
    rb_jbuf_key(out, "native_path_reference_count", 1); rb_jbuf_uint(out, run->path_count);
    rb_jbuf_key(out, "path_references", 1); itinerary_documents_write_path_refs(out, run);
    rb_jbuf_key(out, "selection_sha256", 1); rb_jbuf_str(out, run->selection_sha);
    rb_jbuf_key(out, "owner_document", 1); itinerary_documents_write_candidate(out, run, 0);
    rb_jbuf_key(out, "first_document", 1); itinerary_documents_write_candidate(out, run, run->first_index);
    rb_jbuf_key(out, "last_document", 1); itinerary_documents_write_candidate(out, run, run->last_index);
    rb_jbuf_key(out, "last_end_id", 1);
    if (run->last_index >= 0) rb_jbuf_int(out, run->last_end_id); else rb_jbuf_null(out);
    if (run->action == RB_ITINERARY_DOC_OPEN_ALL) {
        itinerary_documents_open_report(out, run);
        rb_jbuf_key(out, "same_selection_observed_after", 1); rb_jbuf_bool(out, selection_after);
    } else if (run->action == RB_ITINERARY_DOC_SELECT) {
        rb_jbuf_key(out, "native_selection_method", 1); rb_jbuf_str(out, "OTDestInspector.newDestSelected:");
    } else if (window) {
        rb_jbuf_key(out, "result_path", 1); document_set_write_string(out, window->path);
        rb_jbuf_key(out, "result_sha256", 1); rb_jbuf_str(out, run->target_sha);
        rb_jbuf_key(out, "result_window_number", 1); rb_jbuf_int(out, INT0(window->window, "windowNumber"));
        rb_jbuf_key(out, "opened", 1); rb_jbuf_bool(out, run->action == RB_ITINERARY_DOC_OPEN_FIRST);
        rb_jbuf_key(out, "focused", 1); rb_jbuf_bool(out, CHAR0(window->window, "isKeyWindow"));
        rb_jbuf_key(out, "same_selection_observed_after", 1); rb_jbuf_bool(out, selection_after);
    }
    end_ok_json(out);
}

static void handle_native_itinerary_documents(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *review = rb_json_as_string(rb_json_get(ctx->params, "selection_sha256"));
    const char *target_path = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *target_sha = rb_json_as_string(rb_json_get(ctx->params, "target_sha256"));
    const char *select_name = rb_json_as_string(rb_json_get(ctx->params, "itinerary_name"));
    const RbJsonValue *open_plan = rb_json_get(ctx->params, "plan");
    const RbJsonValue *select_paths = rb_json_get(ctx->params, "path_references");
    RbItineraryDocumentAction mode;
    RbItineraryDocumentRun *run;
    int invocation = -1, select_start = -1;
    unsigned i;
    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "inspect")) mode = RB_ITINERARY_DOC_INSPECT;
    else if (!strcmp(action, "show_first")) mode = RB_ITINERARY_DOC_SHOW_FIRST;
    else if (!strcmp(action, "show_last")) mode = RB_ITINERARY_DOC_SHOW_LAST;
    else if (!strcmp(action, "open_first")) mode = RB_ITINERARY_DOC_OPEN_FIRST;
    else if (!strcmp(action, "open_all")) mode = RB_ITINERARY_DOC_OPEN_ALL;
    else if (!strcmp(action, "select")) mode = RB_ITINERARY_DOC_SELECT;
    else goto invalid;
    if (mode == RB_ITINERARY_DOC_INSPECT) {
        if (ctx->params->count != 1u) goto invalid;
    } else if (mode == RB_ITINERARY_DOC_OPEN_ALL) {
        if (ctx->params->count != 3u || !valid_sha256_text(review) || !open_plan ||
            open_plan->type != RB_JSON_OBJECT) goto invalid;
    } else if (mode == RB_ITINERARY_DOC_SELECT) {
        if (ctx->params->count != 6u || !target_path || !valid_sha256_text(target_sha) ||
            !select_name || !*select_name || strlen(select_name) + 1u >= RB_MAX_PATH_LEN ||
            !rb_json_as_int(rb_json_get(ctx->params, "start_end_id"), &select_start) || select_start < 0 ||
            !select_paths || select_paths->type != RB_JSON_ARRAY ||
            !select_paths->count || select_paths->count > RB_ITINERARY_DOC_MAX_PATHS) goto invalid;
    } else if (ctx->params->count != 4u || !target_path || !valid_sha256_text(review) ||
               !valid_sha256_text(target_sha)) {
        goto invalid;
    }

    run = (RbItineraryDocumentRun *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*run));
    if (!run) {
        write_error_json(&ctx->response, ctx->id_val, "ITINERARY_DOCUMENT_UNAVAILABLE",
                         "Could not allocate the original Itinerary Inspector plan");
        return;
    }
    run->ctx = ctx;
    run->action = mode;
    run->action_name = action;
    run->review = review;
    run->open_plan = open_plan;
    run->target_path = target_path;
    run->target_sha = target_sha;
    run->select_name = select_name;
    run->select_start = select_start;
    run->select_paths = select_paths;
    run->first_index = -1;
    run->last_index = -1;
    run->target_guard = INVALID_HANDLE_VALUE;
    __try {
        invocation = rb_exception_invoke(itinerary_documents_request, run, NULL);
        if (invocation != 1) {
            rb_jbuf_free(&ctx->response);
            write_error_json(&ctx->response, ctx->id_val, run->attempted ? "ITINERARY_DOCUMENT_ACTION_UNVERIFIED" :
                             "ITINERARY_DOCUMENT_UNAVAILABLE",
                             "The Original Itinerary Inspector request did not complete");
        }
    } __finally {
        if (run->target_guard != INVALID_HANDLE_VALUE) CloseHandle(run->target_guard);
        for (i = 0; i < RB_DOCSET_MAX_MEMBERS; ++i) {
            if (run->all_guards[i] && run->all_guards[i] != INVALID_HANDLE_VALUE) CloseHandle(run->all_guards[i]);
        }
        rb_jbuf_free(&run->extent);
        HeapFree(GetProcessHeap(), 0, run);
    }
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use inspect, an exact reviewed Inspector row or worksheet target, or the complete reviewed open_all plan");
}
