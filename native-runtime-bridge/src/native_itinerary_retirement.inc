/* Original Itinerary Inspector Select Unused and Delete. Delete has no stock
 * confirmation, so the caller confirms one reviewed selection before invoking it. */
#define RB_RETIRE_ITINERARY_ROWS 128u

typedef struct {
    const char *name;
    Id info, itinerary, owner, native_name;
    unsigned handle;
    int start, unused, row;
    char info_sha[65];
} RbRetireItinerary;

static int retire_itinerary_local_matches(Id owner, Id dest, Id name, unsigned expected, const char **problem)
{
    Id list = SEND0(owner, "destList");
    Class item_class = g_lookup("OTDest");
    unsigned i, count, objects = 0u, names = 0u;
    /* OTDocument decodes its own array and normally stores an OTMutableArray.
     * The Inspector's OTDestList aggregates the same pointers from each worksheet. */
    *problem = "worksheet itinerary array class";
    if (!name || (!observe_exact_class(list, g_lookup("OTMutableArray")) &&
                  !observe_exact_class(list, g_lookup("OTDestList")))) return 0;
    *problem = "worksheet itinerary array bounds";
    count = UINT0(list, "count");
    if (count > RB_ITINERARY_DOC_MAX_ROWS) return 0;
    for (i = 0; i < count; ++i) {
        Id item = AT(list, i);
        *problem = "worksheet itinerary entry class";
        if (!observe_exact_class(item, item_class)) return 0;
        if (item == dest) ++objects;
        if (CHAR1(name, "isEqualToString:", SEND0(item, "arrayName"))) ++names;
    }
    *problem = "worksheet itinerary object identity";
    if (objects != expected) return 0;
    *problem = "worksheet itinerary name uniqueness";
    return names == expected;
}

static int retire_itinerary_binding(RbRetireItinerary *row, const RbJsonValue *entry, const RbCourseCorridorJob *scope,
                                    Id infos, Id destinations, unsigned count, const char **problem)
{
    Id name, first;
    RbDocSlot *slot;
    WCHAR path[RB_MAX_PATH_LEN];
    int handle;
    unsigned i, paths;
    row->name = rb_json_as_string(rb_json_get(entry, "name"));
    *problem = "reviewed request";
    if (!entry || entry->type != RB_JSON_OBJECT || entry->count != 4u || !row->name || !*row->name ||
        strlen(row->name) > RB_MAX_NAME_LEN || !rb_json_as_int(rb_json_get(entry, "doc_handle"), &handle) || handle < 1 ||
        !rb_json_as_int(rb_json_get(entry, "start_end_id"), &row->start) || row->start < 0 ||
        !rb_json_as_bool(rb_json_get(entry, "unused"), &row->unused)) return 0;
    row->handle = (unsigned)handle;
    *problem = "reviewed worksheet handle";
    slot = rb_policy_find_doc(&g_policy, row->handle);
    if (!slot) return 0;
    row->owner = (Id)slot->doc_ptr;
    for (i = 0; i < scope->document_count && scope->documents[i].object != row->owner; ++i) {}
    if (i == scope->document_count) return 0;
    row->row = -1;
    *problem = "unique serialized row";
    for (i = 0; i < count; ++i) {
        Id item = AT(infos, i);
        if (!observe_exact_class(item, g_lookup("OTDestInfo"))) return 0;
        if (!itinerary_documents_name_matches(SEND0(item, "itemName"), row->name)) continue;
        if (row->row >= 0) return 0;
        row->row = (int)i;
        row->info = item;
    }
    *problem = "serialized row or owner path";
    if (row->row < 0 || INT0(row->info, "endIdentification") != row->start ||
        !tni_row_path(row->info, path) || _wcsicmp(path, slot->source_path) ||
        !itinerary_documents_info_sha(row->info, row->info_sha)) return 0;
    name = SEND0(row->info, "itemName");
    *problem = "original live itinerary identity";
    row->native_name = SEND0(SEND0(name, "copy"), "autorelease");
    if (!row->native_name) return 0;
    row->itinerary = SEND1(destinations, "getDestWithName:", name);
    if (!observe_exact_class(row->itinerary, g_lookup("OTDest"))) return 0;
    first = SEND0(row->itinerary, "firstEnd");
    paths = UINT0(SEND0(row->info, "pathInfoExtArray"), "count");
    *problem = "live start identity or worksheet";
    if (!observe_exact_class(first, g_lookup("OTEndModel")) || SEND0(first, "document") != row->owner ||
        INT0(first, "identification") != row->start || find_graphic_by_id(row->owner, row->start) != first) return 0;
    if (!retire_itinerary_local_matches(row->owner, row->itinerary, row->native_name, 1u, problem)) return 0;
    *problem = "resolved original paths";
    return paths && paths <= RB_ITINERARY_DOC_MAX_PATHS && itinerary_documents_all_paths_resolved(row->itinerary, paths);
}

static int retire_itinerary_selection(Id table, const RbRetireItinerary *rows, unsigned count, unsigned unused)
{
    Id selection = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    unsigned i, previous = 0u;
    if (!selection || UINT0(selection, "count") != unused) return 0;
    for (i = 0; i < unused; ++i) {
        int index = INT0(AT(selection, i), "intValue");
        unsigned j;
        if (index < 0 || (unsigned)index >= count || (i && previous >= (unsigned)index)) return 0;
        previous = (unsigned)index;
        for (j = 0; j < count && rows[j].row != index; ++j) {}
        if (j == count || !rows[j].unused) return 0;
    }
    return 1;
}

static int retire_itinerary_documents_after(const RbCourseCorridorJob *scope, const RbRetireItinerary *rows, unsigned count)
{
    Id docs = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i, j;
    if (UINT0(docs, "count") != scope->document_count) return 0;
    for (i = 0; i < scope->document_count; ++i) {
        const RbCourseCorridorDocument *document = &scope->documents[i];
        RbDocSlot *slot = rb_policy_find_doc(&g_policy, document->handle);
        char sha[65];
        int changed = 0;
        for (j = 0; j < count; ++j) if (rows[j].unused && rows[j].owner == document->object) changed = 1;
        if (!slot || slot->doc_ptr != document->object || slot->doc_epoch != document->epoch ||
            !doc_is_live(document->object) || observe_document(document->path) != document->object ||
            (CHAR0(document->object, "isDirty") != 0) != changed ||
            !live_regular_digest(document->path, sha) || strcmp(sha, document->sha)) return 0;
    }
    return 1;
}

static int retire_itinerary_readback(Id infos, Id destinations, const RbRetireItinerary *rows,
                                    unsigned count, unsigned unused, const char **problem, const char **name_out)
{
    unsigned i, j, remaining = count - unused;
    *problem = "remaining original itinerary totals";
    *name_out = "";
    if (UINT0(infos, "count") != remaining || UINT0(destinations, "count") != remaining) return 0;
    for (i = 0; i < count; ++i) {
        const RbRetireItinerary *row = &rows[i];
        Id name = row->native_name;
        Id current = SEND1(destinations, "getDestWithName:", name);
        *name_out = row->name;
        if (!retire_itinerary_local_matches(row->owner, row->itinerary, name, !row->unused, problem)) return 0;
        if (row->unused) {
            *problem = "removed Inspector itinerary identity";
            if (current) return 0;
            for (j = 0; j < remaining; ++j) {
                if (itinerary_documents_name_matches(SEND0(AT(infos, j), "itemName"), row->name)) return 0;
            }
        } else {
            char sha[65];
            unsigned removed_before = 0;
            *problem = "preserved Inspector itinerary identity or serialized row";
            for (j = 0; j < count; ++j) if (rows[j].unused && rows[j].row < row->row) ++removed_before;
            if (AT(infos, (unsigned)row->row - removed_before) != row->info || current != row->itinerary ||
                !itinerary_documents_info_sha(row->info, sha) || strcmp(sha, row->info_sha)) return 0;
        }
    }
    return 1;
}

static void retire_itinerary_write_rows(RbJsonBuf *out, const RbRetireItinerary *rows, unsigned count, int filter_unused)
{
    unsigned i, j;
    int first = 1;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        const RbRetireItinerary *row = NULL;
        for (j = 0; j < count; ++j) if (rows[j].row == (int)i) { row = &rows[j]; break; }
        if (!row || (filter_unused >= 0 && row->unused != filter_unused)) continue;
        if (!first) rb_jbuf_char(out, ',');
        first = 0;
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "doc_handle", 1); rb_jbuf_uint(out, row->handle);
        rb_jbuf_key(out, "start_end_id", 1); rb_jbuf_int(out, row->start);
        rb_jbuf_key(out, "unused", 1); rb_jbuf_bool(out, row->unused);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_itinerary_retirement(RbExecCtx *ctx)
{
    const RbJsonValue *inventory = rb_json_get(ctx->params, "inventory");
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *review_sha = rb_json_as_string(rb_json_get(ctx->params, "expected_selection_archive_sha256"));
    const char *error = "Bind every clean original worksheet and the four source catalogs";
    const char *problem = NULL;
    const char *readback_name = NULL;
    RbRetireItinerary rows[RB_RETIRE_ITINERARY_ROWS] = {0};
    RbCourseCorridorJob *scope;
    RbExportDbRun encoder = {0};
    Id panel, table, infos, destinations, output;
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], path_error[128], binding_error[256], before_sha[65], output_sha[65];
    unsigned count, i, j, unused = 0u;
    int confirmed, completed = 0;
    if (!ctx->params || !inventory || inventory->type != RB_JSON_ARRAY || !inventory->count ||
        inventory->count > RB_RETIRE_ITINERARY_ROWS || !rb_json_get(ctx->params, "documents") ||
        !rb_json_get(ctx->params, "catalogs") || !rb_json_as_bool(rb_json_get(ctx->params, "confirm"), &confirmed) ||
        ctx->params->count != (confirmed ? 6u : 4u) ||
        (confirmed && (!valid_sha256_text(review_sha) || !target ||
         !rb_policy_validate_fresh_save_path(&g_policy, target, wide, _countof(wide), ansi, sizeof(ansi),
                                             path_error, sizeof(path_error)) || !worksheet_file_suffix(wide, L".dest") ||
         !live_plain_path(wide, 0)))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Bind the full reviewed inventory and use a fresh .dest path only with confirmed deletion");
        return;
    }
    scope = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*scope));
    if (!scope) {
        write_error_json(&ctx->response, ctx->id_val, "ITINERARY_RETIREMENT_UNVERIFIED", error);
        return;
    }
    count = (unsigned)inventory->count;
    __try {
        scope->app = get_controller();
        scope->preferences = SEND0(scope->app, "preferencesController");
        scope->inspector = SEND0(scope->app, "getDestInspector");
        scope->timetable = SEND0(scope->app, "timetableController");
        scope->document_controller = SEND0(scope->app, "oTTTimeTableController");
        if (!course_corridor_controller_current(scope, 1) ||
            !observe_exact_class(scope->inspector, g_lookup("OTDestInspector")) ||
            !course_corridor_bind_documents(scope, rb_json_get(ctx->params, "documents")) ||
            !course_corridor_catalogs(scope, rb_json_get(ctx->params, "catalogs"))) __leave;
        table = itinerary_documents_outlet(scope->inspector, "destTableView");
        panel = itinerary_documents_outlet(scope->inspector, "destInspectorPanel");
        infos = scope->catalogs[3].root;
        destinations = SEND0(scope->inspector, "destList");
        error = "The original Inspector table or its serialized itinerary rows are unavailable";
        if (!panel || !CHAR0(panel, "isVisible") || !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) ||
            SEND0(table, "window") != panel || INT0(table, "numberOfRows") != (int)count || UINT0(infos, "count") != count) __leave;
        error = "The original Inspector could not refresh its reviewed live itinerary references";
        if (!observe_exact_class(destinations, g_lookup("OTDestList"))) __leave;
        /* Refresh only the loaded worksheet references. The full Inspector
         * update can also reorder the separate serialized catalog. */
        VOID1(g_lookup("OTDocument"), "fillAllDestInList:", destinations);
        VOID0(destinations, "sort");
        if (g_alert_triggered || SEND0(scope->inspector, "destList") != destinations || UINT0(destinations, "count") != count ||
            !course_corridor_documents_current(scope) || !course_corridor_catalogs(scope, NULL)) __leave;
        error = "An original Inspector itinerary does not match its reviewed worksheet, start or path binding";
        for (i = 0; i < count; ++i) {
            if (!retire_itinerary_binding(&rows[i], inventory->items[i], scope, infos, destinations, count, &problem)) {
                _snprintf_s(binding_error, sizeof(binding_error), _TRUNCATE, "Original itinerary '%s' did not match %s",
                            rows[i].name ? rows[i].name : "", problem);
                error = binding_error;
                __leave;
            }
            for (j = 0; j < i; ++j) if (rows[j].info == rows[i].info || rows[j].itinerary == rows[i].itinerary) __leave;
            unused += (unsigned)rows[i].unused;
        }
        strcpy_s(before_sha, sizeof(before_sha), scope->catalogs[3].live_sha);
        error = "The original Inspector selection review is stale or empty";
        if (confirmed && (strcmp(review_sha, before_sha) || !unused)) __leave;
        VOID1(scope->inspector, "selectDestUnusedPressed:", NULL);
        error = "Original Select Unused did not select exactly the reviewed itinerary IDs";
        if (g_alert_triggered || !retire_itinerary_selection(table, rows, count, unused) ||
            !course_corridor_documents_current(scope) || !course_corridor_catalogs(scope, NULL)) __leave;
        if (confirmed) {
            output = make_nsstring_ansi(ansi);
            encoder.archiver = g_lookup("NSArchiver");
            error = "The reviewed retirement target changed before invoking the original Delete action";
            if (!output || !encoder.archiver || !live_plain_path(wide, 0) || !native_otml_absent(wide)) __leave;
            VOID1(scope->inspector, "deleteDestPressed:", NULL);
            error = "Original Delete did not refresh the original Inspector rows and selection";
            if (g_alert_triggered || SEND0(scope->inspector, "destInfoList") != infos ||
                SEND0(scope->inspector, "destList") != destinations || INT0(table, "numberOfRows") != (int)(count - unused) ||
                !retire_itinerary_selection(table, rows, count, 0u)) __leave;
            if (!retire_itinerary_readback(infos, destinations, rows, count, unused, &problem, &readback_name)) {
                _snprintf_s(binding_error, sizeof(binding_error), _TRUNCATE,
                            "Original Delete: itinerary '%s' did not match %s", readback_name, problem);
                error = binding_error;
                __leave;
            }
            error = "Original Delete did not preserve the reviewed worksheet dirty states or file hashes";
            if (!retire_itinerary_documents_after(scope, rows, count)) __leave;
            error = "Original Delete changed another reviewed catalog or could not serialize the remaining itinerary rows";
            if (!export_db_live_digest(&encoder, infos, scope->catalogs[3].live_sha) ||
                !course_corridor_catalogs(scope, NULL)) __leave;
            error = "The original serializer could not create the reviewed fresh destination catalog";
            if (!native_otml_absent(wide) || !live_plain_path(wide, 0) ||
                !BOOL2(encoder.archiver, "archiveRootObject:toFile:", infos, output) ||
                !live_regular_digest(wide, output_sha) || strcmp(output_sha, scope->catalogs[3].live_sha)) __leave;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "deleted", 0); rb_jbuf_bool(&ctx->response, confirmed);
        rb_jbuf_key(&ctx->response, "selected_archive_sha256", 1); rb_jbuf_str(&ctx->response, before_sha);
        rb_jbuf_key(&ctx->response, "inspector_before", 1); retire_itinerary_write_rows(&ctx->response, rows, count, -1);
        rb_jbuf_key(&ctx->response, "original_selected", 1); retire_itinerary_write_rows(&ctx->response, rows, count, 1);
        rb_jbuf_key(&ctx->response, "inspector_after", 1); retire_itinerary_write_rows(&ctx->response, rows, count, confirmed ? 0 : -1);
        if (confirmed) {
            export_db_put_string(&ctx->response, "target_path", target);
            export_db_put_string(&ctx->response, "output_sha256", output_sha);
        }
        end_ok_json(&ctx->response);
        completed = 1;
    } __finally {
        course_corridor_unlock(scope);
        HeapFree(GetProcessHeap(), 0, scope);
    }
    if (!completed) write_error_json(&ctx->response, ctx->id_val, "ITINERARY_RETIREMENT_UNVERIFIED", error);
}
