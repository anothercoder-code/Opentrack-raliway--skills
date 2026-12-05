/* Query the original Messages window in an owned, stationary GUI simulation.
 * A receipt identifies the native row and displayed text at that exact step. */
#define RB_MESSAGE_SCAN_LIMIT 128
#define RB_MESSAGE_PAGE_LIMIT 32
#define RB_MESSAGE_TEXT_CAP 12289
#define RB_MESSAGE_RECEIPT_LEN 16u

typedef struct {
    const char *action, *filter, *filter_text, *text, *target, *expected_receipt;
    int severity, filter_tag, offset, scan_limit, row;
} RbMessageQuery;

typedef struct {
    Id simulation, controller, table;
    float clock;
    int state, total, shown;
} RbMessageSample;

typedef struct {
    Id message, object, course_name;
    int row, type, specification, tag;
    float time;
    char course_id[RB_MAX_NAME_LEN + 2u];
    char text[RB_MESSAGE_TEXT_CAP];
    char receipt[RB_MESSAGE_RECEIPT_LEN + 1u];
} RbMessageRow;

static int read_message_query(const RbJsonValue *params, RbMessageQuery *query)
{
    static const char *const levels[] = { "normal", "warning", "error" };
    static const char *const filters[] = {
        "none", "course_substring", "station_substring", "course_exact", "station_exact"
    };
    const RbJsonValue *value;
    const char *level;
    size_t expected = 1;
    unsigned i;
    if (!params || params->type != RB_JSON_OBJECT) return 0;
    query->action = rb_json_as_string(rb_json_get(params, "action"));
    if (!query->action) return 0;
    query->severity = 1;
    value = rb_json_get(params, "minimum_level");
    if (value) {
        level = rb_json_as_string(value);
        if (!level) return 0;
        for (i = 0; i < sizeof(levels) / sizeof(levels[0]); ++i)
            if (!strcmp(level, levels[i])) break;
        if (i == sizeof(levels) / sizeof(levels[0])) return 0;
        query->severity = (int)i + 1;
        ++expected;
    }
    query->filter = filters[0];
    value = rb_json_get(params, "filter_kind");
    if (value) {
        query->filter = rb_json_as_string(value);
        if (!query->filter) return 0;
        for (i = 0; i < sizeof(filters) / sizeof(filters[0]); ++i)
            if (!strcmp(query->filter, filters[i])) break;
        if (i == sizeof(filters) / sizeof(filters[0])) return 0;
        query->filter_tag = (int)i;
        ++expected;
    }
    if (query->filter_tag) {
        query->filter_text = rb_json_as_string(rb_json_get(params, "filter_value"));
        if (!query->filter_text || !*query->filter_text || strlen(query->filter_text) > RB_MAX_NAME_LEN)
            return 0;
        ++expected;
    }
    value = rb_json_get(params, "text_contains");
    if (value) {
        query->text = rb_json_as_string(value);
        if (!query->text || !*query->text || strlen(query->text) > RB_MAX_NAME_LEN) return 0;
        ++expected;
    }
    if (!strcmp(query->action, "search")) {
        query->scan_limit = RB_MESSAGE_PAGE_LIMIT;
        value = rb_json_get(params, "offset");
        if (value) {
            if (!rb_json_as_int(value, &query->offset) || query->offset < 0) return 0;
            ++expected;
        }
        value = rb_json_get(params, "scan_limit");
        if (value) {
            if (!rb_json_as_int(value, &query->scan_limit) || query->scan_limit < 1 ||
                query->scan_limit > RB_MESSAGE_SCAN_LIMIT) return 0;
            ++expected;
        }
    } else if (!strcmp(query->action, "locate")) {
        query->target = rb_json_as_string(rb_json_get(params, "target"));
        query->expected_receipt = rb_json_as_string(rb_json_get(params, "receipt"));
        if (!query->target || (strcmp(query->target, "graphic") && strcmp(query->target, "course")) ||
            !query->expected_receipt || strlen(query->expected_receipt) != RB_MESSAGE_RECEIPT_LEN ||
            !rb_json_as_int(rb_json_get(params, "row"), &query->row) || query->row < 0) return 0;
        expected += 3u;
    } else {
        return 0;
    }
    return params->count == expected;
}

static Id message_controller_outlet(Id controller, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTMessageController"), name);
    Id value = NULL;
    if (ivar) memcpy(&value, (const BYTE *)controller + ivar->offset, sizeof(value));
    return value;
}

static int message_popup_index(Id controller, Id popup, int tag)
{
    return ((int (__cdecl *)(Id, Sel, Id, int))g_objc_send)(
        controller, SEL("indexOfItemForPopUp:withTag:"), popup, tag);
}

static int message_popup_selected(Id popup, int tag)
{
    Id selection = SEND0(popup, "selectedItem");
    return selection && INT0(selection, "tag") == tag;
}

static int set_original_message_filter(RbMessageSample *sample, const RbMessageQuery *query, Id value)
{
    Id controller = sample->controller, level, kind, field, seen;
    int level_index, kind_index;
    VOID1(controller, "messages:", NULL);
    sample->table = message_controller_outlet(controller, "tableView");
    level = message_controller_outlet(controller, "typeMenu");
    kind = message_controller_outlet(controller, "filterMenu");
    field = message_controller_outlet(controller, "filterCell");
    if (!sample->table || !level || !kind || !field) return 0;
    level_index = message_popup_index(controller, level, query->severity);
    kind_index = message_popup_index(controller, kind, query->filter_tag);
    if (level_index < 0 || kind_index < 0) return 0;
    VOID_INT(level, "selectItemAtIndex:", level_index);
    VOID_INT(kind, "selectItemAtIndex:", kind_index);
    VOID1(field, "setStringValue:", value);
    VOID1(controller, "changedMessageType:", field);
    seen = SEND0(field, "stringValue");
    return message_popup_selected(level, query->severity) &&
           message_popup_selected(kind, query->filter_tag) &&
           seen && CHAR1(seen, "isEqualToString:", value);
}

static int same_message_sample(const RbMessageSample *sample)
{
    return active_simulation() == sample->simulation &&
           observe_state(sample->simulation) == sample->state &&
           observe_float_bits(FLOAT0(sample->simulation, "simulationTime")) == observe_float_bits(sample->clock) &&
           INT0(sample->controller, "numberOfMessages") == sample->total;
}

static ULONGLONG hash_message_bytes(ULONGLONG hash, const void *data, size_t size)
{
    const BYTE *bytes = (const BYTE *)data;
    size_t i;
    for (i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

static int read_message_text(Id text, char output[RB_MESSAGE_TEXT_CAP])
{
    const char *ansi;
    WCHAR wide[4097];
    int count;
    if (!text) return 0;
    ansi = CSTR0(text);
    if (!ansi) return 0;
    count = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, ansi, -1,
                                wide, (int)(sizeof(wide) / sizeof(wide[0])));
    return count > 0 &&
           WideCharToMultiByte(CP_UTF8, 0, wide, count, output, RB_MESSAGE_TEXT_CAP, NULL, NULL) > 0;
}

static int read_native_message(const RbMessageSample *sample, const RbMessageQuery *query,
                               int index, RbMessageRow *row)
{
    ULONGLONG hash = 14695981039346656037ull;
    unsigned values[8];
    const char *filter_value = query->filter_text ? query->filter_text : "";
    row->message = SEND_UINT(sample->controller, "shownMessageAtIndex:", (unsigned)index);
    if (!observe_exact_class(row->message, g_lookup("OTMessage"))) return 0;
    row->type = INT0(row->message, "messageType");
    if (row->type < query->severity || row->type > 3) return 0;
    row->row = index;
    row->specification = INT0(row->message, "messageSpecification");
    row->tag = INT0(row->message, "messageTag");
    row->time = FLOAT0(row->message, "messageTime");
    if (!isfinite(row->time)) return 0;
    row->object = SEND0(row->message, "messageObject");
    row->course_name = SEND0(row->message, "messageCourseID");
    read_nsstring_utf8(row->course_name, row->course_id, sizeof(row->course_id));
    if (!read_message_text(SEND1(sample->controller, "messageStringForMessage:", row->message), row->text))
        return 0;
    values[0] = (unsigned)sample->total;
    values[1] = (unsigned)sample->shown;
    values[2] = observe_float_bits(sample->clock);
    values[3] = (unsigned)sample->state;
    values[4] = (unsigned)query->severity;
    values[5] = (unsigned)query->filter_tag;
    values[6] = (unsigned)row->row;
    values[7] = observe_float_bits(row->time);
    hash = hash_message_bytes(hash, values, sizeof(values));
    hash = hash_message_bytes(hash, &sample->simulation, sizeof(sample->simulation));
    hash = hash_message_bytes(hash, &row->message, sizeof(row->message));
    hash = hash_message_bytes(hash, &row->object, sizeof(row->object));
    hash = hash_message_bytes(hash, &row->type, sizeof(row->type));
    hash = hash_message_bytes(hash, &row->specification, sizeof(row->specification));
    hash = hash_message_bytes(hash, &row->tag, sizeof(row->tag));
    hash = hash_message_bytes(hash, filter_value, strlen(filter_value) + 1u);
    hash = hash_message_bytes(hash, row->course_id, strlen(row->course_id) + 1u);
    hash = hash_message_bytes(hash, row->text, strlen(row->text) + 1u);
    return _snprintf_s(row->receipt, sizeof(row->receipt), _TRUNCATE, "%016llx",
                       (unsigned long long)hash) == (int)RB_MESSAGE_RECEIPT_LEN;
}

static void write_native_message(RbJsonBuf *out, const RbMessageRow *row)
{
    static const char *const levels[] = { "normal", "warning", "error" };
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "row", 0); rb_jbuf_int(out, row->row);
    rb_jbuf_key(out, "receipt", 1); rb_jbuf_str(out, row->receipt);
    rb_jbuf_key(out, "level", 1); rb_jbuf_str(out, levels[row->type - 1]);
    rb_jbuf_key(out, "specification", 1); rb_jbuf_int(out, row->specification);
    rb_jbuf_key(out, "tag", 1); rb_jbuf_int(out, row->tag);
    rb_jbuf_key(out, "time_s", 1); write_observe_time(out, row->time);
    rb_jbuf_key(out, "course_id", 1);
    if (*row->course_id) rb_jbuf_str(out, row->course_id); else rb_jbuf_null(out);
    rb_jbuf_key(out, "has_associated_object", 1); rb_jbuf_bool(out, row->object != NULL);
    rb_jbuf_key(out, "text", 1); rb_jbuf_str(out, row->text);
    rb_jbuf_char(out, '}');
}

/* OTMessage does not retain its associated graphic. Match the pointer against the
 * current native document arrays before calling any method on that graphic. */
static Id message_graphic_document(Id graphic, char path[RB_MAX_PATH_LEN])
{
    Id documents, result = NULL;
    unsigned doc_count, doc_index;
    size_t root_len = wcslen(g_observe_root);
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[80];
    if (!graphic || !root_len) return NULL;
    documents = SEND0(g_lookup("OTDocument"), "documentList");
    doc_count = documents ? UINT0(documents, "count") : 0;
    if (doc_count > 256u) return NULL;
    for (doc_index = 0; doc_index < doc_count; ++doc_index) {
        Id doc = AT(documents, doc_index);
        Id array = doc ? SEND0(doc, "graphicArray") : NULL;
        unsigned count = array ? UINT0(array, "count") : 0, i;
        for (i = 0; i < count; ++i) {
            if (AT(array, i) == graphic) {
                if (result) return NULL;
                result = doc;
            }
        }
    }
    if (!result || !CHAR1(graphic, "isKindOfClass:", g_lookup("OTGraphicModel")) ||
        SEND0(graphic, "document") != result) return NULL;
    read_nsstring_utf8(SEND0(result, "fileNameWithPathAndExtension"), path, RB_MAX_PATH_LEN);
    if (!rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, RB_MAX_PATH_LEN, error, sizeof(error)) ||
        _wcsnicmp(wide, g_observe_root, root_len) || wide[root_len] != L'\\' ||
        observe_document(wide) != result) return NULL;
    return result;
}

static int show_message_graphic(Id app, Id document, Id graphic, int id)
{
    Id window = SEND0(document, "docWindow");
    int was_dirty = CHAR0(document, "isDirty") != 0;
    if (!window || !SEND0(graphic, "graphicView") ||
        find_graphic_by_id(document, id) != graphic) return 0;
    if (CHAR0(window, "isMiniaturized")) VOID1(window, "deminiaturize:", NULL);
    VOID1(window, "makeKeyAndOrderFront:", NULL);
    if (SEND0(app, "currentDocument") != document) {
        ensure_appkit_active();
        VOID1(window, "makeKeyAndOrderFront:", NULL);
    }
    if (SEND0(app, "currentDocument") != document) return 0;
    VOID1(document, "scrollToVisible:", graphic);
    /* Draw the same transient oval as the original Messages -> Finder path.
     * Invoking its momentary-button wrapper twice can toggle a previous mark. */
    ((void (__cdecl *)(Id, Sel, Id, int, Id))g_objc_send)(
        document, SEL("mark:::"), document, id, NULL);
    return SEND0(app, "currentDocument") == document &&
           find_graphic_by_id(document, id) == graphic &&
           (CHAR0(document, "isDirty") != 0) == was_dirty;
}

static int show_message_course(Id instrument, Id exact_name)
{
    const Ivar *field = g_get_ivar(g_lookup("OTCourseController"), "inspectedCourseID");
    Id observed;
    if (!field) return 0;
    VOID1(instrument, "inspectCourseID:", exact_name);
    memcpy(&observed, (const BYTE *)instrument + field->offset, sizeof(observed));
    return observed && CHAR1(observed, "isEqualToString:", exact_name);
}

static void handle_native_messages(RbExecCtx *ctx)
{
    RbMessageQuery query = {0};
    RbMessageSample sample = {0};
    RbMessageRow row;
    Id app = get_controller(), filter_value, document = NULL, instrument = NULL;
    const char *level_names[] = { "normal", "warning", "error" };
    char filter_ansi[RB_MAX_NAME_LEN + 2u], path[RB_MAX_PATH_LEN];
    int graph_id = -1, is_edge = 0;
    if (!read_message_query(ctx->params, &query) ||
        !utf8_to_ansi_text(query.filter_text, filter_ansi, sizeof(filter_ansi))) goto invalid;
    if (!app || !g_gui_runfile[0] || !g_gui_started) goto unavailable;
    sample.simulation = active_simulation();
    sample.controller = SEND0(app, "messageController");
    if (!observe_exact_class(sample.simulation, g_lookup("OTSim")) ||
        !observe_exact_class(sample.controller, g_lookup("OTMessageController"))) goto unavailable;
    sample.state = observe_state(sample.simulation);
    sample.clock = FLOAT0(sample.simulation, "simulationTime");
    if ((sample.state != 2 && sample.state != 0) || !isfinite(sample.clock)) goto unavailable;
    filter_value = make_nsstring_ansi(filter_ansi);
    if (!filter_value || !set_original_message_filter(&sample, &query, filter_value)) goto mismatch;
    sample.total = INT0(sample.controller, "numberOfMessages");
    sample.shown = INT0(sample.controller, "numberOfShownMessages");
    if (sample.total < 0 || sample.shown < 0 || sample.shown > sample.total) goto mismatch;
    if (!strcmp(query.action, "search")) {
        int i = query.offset, scanned = 0, matches = 0;
        if (i > sample.shown) goto invalid;
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "minimum_level", 0);
        rb_jbuf_str(&ctx->response, level_names[query.severity - 1]);
        rb_jbuf_key(&ctx->response, "filter_kind", 1); rb_jbuf_str(&ctx->response, query.filter);
        rb_jbuf_key(&ctx->response, "native_message_count", 1); rb_jbuf_int(&ctx->response, sample.total);
        rb_jbuf_key(&ctx->response, "native_filtered_row_count", 1); rb_jbuf_int(&ctx->response, sample.shown);
        rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
        rb_jbuf_key(&ctx->response, "messages", 1); rb_jbuf_char(&ctx->response, '[');
        for (; i < sample.shown && scanned < query.scan_limit && matches < RB_MESSAGE_PAGE_LIMIT; ++i, ++scanned) {
            if (!read_native_message(&sample, &query, i, &row)) goto mismatch;
            if (query.text && !strstr(row.text, query.text)) continue;
            if (matches++) rb_jbuf_char(&ctx->response, ',');
            write_native_message(&ctx->response, &row);
        }
        if (!same_message_sample(&sample)) goto stale;
        rb_jbuf_char(&ctx->response, ']');
        rb_jbuf_key(&ctx->response, "next_offset", 1);
        if (i < sample.shown) rb_jbuf_int(&ctx->response, i); else rb_jbuf_null(&ctx->response);
        end_ok_json(&ctx->response);
        return;
    }
    if (query.row >= sample.shown || !read_native_message(&sample, &query, query.row, &row) ||
        strcmp(query.expected_receipt, row.receipt) || (query.text && !strstr(row.text, query.text)) ||
        !same_message_sample(&sample)) goto stale;
    if (!strcmp(query.target, "graphic")) {
        document = message_graphic_document(row.object, path);
        if (!document) goto target_missing;
        graph_id = INT0(row.object, "identification");
        if (graph_id < 0 || find_graphic_by_id(document, graph_id) != row.object ||
            !SEND0(row.object, "graphicView") || !SEND0(document, "docWindow")) goto target_missing;
        is_edge = CHAR0(row.object, "isEdgeModel") != 0;
    } else {
        Id course;
        instrument = SEND0(app, "courseController");
        if (!row.course_name || !valid_observe_course_id(row.course_id) ||
            !observe_exact_class(instrument, g_lookup("OTCourseController"))) goto target_missing;
        course = SEND1(instrument, "courseWithCourseID:", row.course_name);
        if (!observe_exact_class(course, g_lookup("OTCourse")) ||
            !CHAR1(SEND0(course, "courseID"), "isEqualToString:", row.course_name)) goto target_missing;
    }
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        sample.table, SEL("selectRow:byExtendingSelection:"), query.row, 0);
    VOID_INT(sample.table, "scrollRowToVisible:", query.row);
    if (INT0(sample.table, "selectedRow") != query.row ||
        SEND_UINT(sample.controller, "shownMessageAtIndex:", (unsigned)query.row) != row.message)
        goto stale;
    if (document) {
        if (!show_message_graphic(app, document, row.object, graph_id)) goto mismatch;
    } else if (!show_message_course(instrument, row.course_name)) goto mismatch;
    if (!same_message_sample(&sample)) goto stale;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "message", 0); write_native_message(&ctx->response, &row);
    rb_jbuf_key(&ctx->response, "target", 1); rb_jbuf_str(&ctx->response, query.target);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    if (document) {
        rb_jbuf_key(&ctx->response, "document_path", 1); rb_jbuf_str(&ctx->response, path);
        rb_jbuf_key(&ctx->response, "graphic_id", 1); rb_jbuf_int(&ctx->response, graph_id);
        rb_jbuf_key(&ctx->response, "is_edge", 1); rb_jbuf_bool(&ctx->response, is_edge);
    }
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use search or locate, original level and filter choices, plus a current row receipt for locate");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_MESSAGES_UNAVAILABLE",
                     "Use a paused or stopped owned original GUI simulation with Messages enabled");
    return;
mismatch:
    rb_jbuf_free(&ctx->response);
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_MESSAGES_MISMATCH",
                     "Could not confirm the stock Messages filter, display row or target");
    return;
stale:
    rb_jbuf_free(&ctx->response);
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_MESSAGE_STALE",
                     "Read a fresh row with the same filters and simulation step before locating it");
    return;
target_missing:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_MESSAGE_TARGET_MISSING",
                     "The row has no exact visible local graphic or bound Course for the requested target");
}
