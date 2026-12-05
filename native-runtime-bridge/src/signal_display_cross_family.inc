/* Endpoint closure for ordinary cross-family Signal11 retyping.
 * Included after the shared signal aspect reader and serializer. */
#define RB_SIGNAL_CROSS_GRAPHICS_MAX 100000u
#define RB_SIGNAL_CROSS_ALL_ROUTES_MAX 200000u

typedef struct {
    Id route, owner, list, first_end, last_end, name;
    Id start_signal_before, end_signal_before;
    Id start_signal_after, end_signal_after;
    int array_id, first_id, last_id;
    unsigned list_index;
    RbSignalAspects before, after;
} RbCrossSignalRoute;

typedef struct {
    Id graphics;
    unsigned graphic_count, route_count, endpoint_count, ending_count, bound_worksheets;
    int previous_acceleration_forbidden, current_acceleration_forbidden;
    RbCrossSignalRoute endpoints[RB_SIGNAL_ROUTE_CAPACITY];
} RbSignalCrossState;

static int signal_cross_single_document(Id doc)
{
    Id list;
    dismiss_startup_empty_untitled_docs(get_controller());
    list = SEND0(g_lookup("OTDocument"), "documentList");
    return list && UINT0(list, "count") == 1u && AT(list, 0) == doc;
}

static unsigned signal_cross_bound_network(Id doc, Id end, const RbJsonValue *documents, int after)
{
    Id list;
    dismiss_startup_empty_untitled_docs(get_controller());
    list = SEND0(g_lookup("OTDocument"), "documentList");
    Id reviewed[RB_MAX_DOCS];
    unsigned i, j, total_routes = 0, target_count = 0;
    if (!documents) return signal_cross_single_document(doc) ? 1u : 0u;
    if (documents->type != RB_JSON_ARRAY || documents->count < 2u || documents->count > RB_MAX_DOCS ||
        !list || UINT0(list, "count") != documents->count) return 0u;
    for (i = 0; i < documents->count; ++i) {
        const RbJsonValue *row = documents->items[i];
        const char *sha = rb_json_as_string(rb_json_get(row, "source_sha256"));
        RbDocSlot *slot;
        int handle;
        char actual_sha[65];
        Id peer, graphics;
        unsigned count, index;
        if (!row || row->type != RB_JSON_OBJECT || row->count != 2u ||
            !rb_json_as_int(rb_json_get(row, "doc_handle"), &handle) || handle <= 0 ||
            !valid_sha256_text(sha)) return 0u;
        slot = rb_policy_find_doc(&g_policy, (unsigned)handle);
        if (!slot || !slot->retained_worksheet || !slot->doc_ptr ||
            !worksheet_file_suffix(slot->source_path, L".opentrack") ||
            !live_regular_digest(slot->source_path, actual_sha) || strcmp(actual_sha, sha)) return 0u;
        peer = (Id)slot->doc_ptr;
        if (observe_document(slot->source_path) != peer || !observe_exact_class(peer, g_lookup("OTDocument")) ||
            ((!after || peer != doc) && CHAR0(peer, "isDirty"))) return 0u;
        for (j = 0; j < i; ++j) if (reviewed[j] == peer) return 0u;
        reviewed[i] = peer;
        for (j = 0; j < documents->count; ++j) if (AT(list, j) == peer) break;
        if (j == documents->count) return 0u;
        if (peer == doc) ++target_count;
        graphics = SEND0(peer, "graphicArray");
        if (!graphics || (count = UINT0(graphics, "count")) > RB_SIGNAL_CROSS_GRAPHICS_MAX) return 0u;
        for (index = 0; index < count; ++index) {
            Id owner = AT(graphics, index), routes;
            unsigned n, k;
            if (!owner || (!CHAR0(owner, "isEndModel") && !CHAR0(owner, "isConnModel"))) continue;
            routes = SEND0(owner, "routeList");
            if (!routes) continue;
            if (!observe_exact_class(routes, g_lookup("OTRouteList"))) return 0u;
            n = UINT0(routes, "count");
            if (n > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - total_routes) return 0u;
            total_routes += n;
            for (k = 0; k < n; ++k) {
                Id route = AT(routes, k);
                if (!observe_exact_class(route, g_lookup("OTRoute")) ||
                    SEND0(route, "firstEnd") == end || SEND0(route, "lastEnd") == end) return 0u;
            }
        }
    }
    return target_count == 1u ? documents->count : 0u;
}

static int signal_cross_attachment(Id doc, Id end, Id signal)
{
    return !signal ||
           (observe_exact_class(signal, g_lookup("OTSignalModel")) &&
            SEND0(signal, "end") == end && SEND0(signal, "document") == doc &&
            INT0(signal, "identification") >= 0);
}

static int signal_cross_unique(const RbSignalCrossState *state, const RbCrossSignalRoute *row)
{
    unsigned index;
    for (index = 0; index < state->endpoint_count; ++index) {
        const RbCrossSignalRoute *other = &state->endpoints[index];
        if (other->route == row->route ||
            (other->array_id == row->array_id && other->first_end == row->first_end) ||
            (row->before.holder && other->before.holder == row->before.holder)) return 0;
    }
    return 1;
}

static int signal_cross_route_identity(Id doc, Id end, Id signal, int is_route, Id route,
                                       Id owner, Id list, unsigned route_index, RbCrossSignalRoute *record)
{
    Id first = SEND0(route, "firstEnd"), last = SEND0(route, "lastEnd");
    Id name = SEND0(route, "arrayName");
    if (!first || !last || first != owner || !name ||
        !CHAR0(first, "isEndModel") || !CHAR0(last, "isEndModel") ||
        SEND0(first, "document") != doc || SEND0(last, "document") != doc) return 0;
    record->route = route;
    record->owner = owner;
    record->list = list;
    record->first_end = first;
    record->last_end = last;
    record->list_index = route_index;
    record->array_id = INT0(route, "arrayID");
    record->first_id = INT0(first, "identification");
    record->last_id = INT0(last, "identification");
    if (record->first_id < 0 || record->last_id < 0) return 0;
    record->name = SEND0(SEND0(name, "copy"), "autorelease");
    if (!record->name) return 0;
    record->start_signal_before = SEND0(route, "startSignal");
    record->end_signal_before = SEND0(route, "endSignal");
    if ((first == end && record->start_signal_before != (is_route ? signal : NULL)) ||
        (last == end && record->end_signal_before != (is_route ? signal : NULL)) ||
        !signal_cross_attachment(doc, first, record->start_signal_before) ||
        !signal_cross_attachment(doc, last, record->end_signal_before)) return 0;
    return signal_display_read_aspects(route, route, &record->before);
}

static int signal_cross_prepare(Id doc, Id end, Id signal, int source_is_route, Id signal_bank,
                                const RbJsonValue *documents, RbSignalCrossState *state)
{
    Class list_class = g_lookup("OTRouteList"), route_class = g_lookup("OTRoute");
    unsigned index, route_index;
    state->bound_worksheets = signal_cross_bound_network(doc, end, documents, 0);
    if (!state->bound_worksheets || !list_class || !route_class ||
        SEND0(end, "document") != doc || SEND0(signal, "document") != doc) return 0;
    state->graphics = SEND0(doc, "graphicArray");
    if (!state->graphics || (state->graphic_count = UINT0(state->graphics, "count")) > RB_SIGNAL_CROSS_GRAPHICS_MAX)
        return 0;
    state->previous_acceleration_forbidden = CHAR0(signal, "accelerationForbidden") != 0;
    for (index = 0; index < state->graphic_count; ++index) {
        Id owner = AT(state->graphics, index), list;
        unsigned count;
        if (!owner || !CHAR0(owner, "isEndModel")) continue;
        list = SEND0(owner, "routeList");
        if (!list) continue;
        if (!observe_exact_class(list, list_class)) return 0;
        count = UINT0(list, "count");
        if (count > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - state->route_count) return 0;
        state->route_count += count;
        for (route_index = 0; route_index < count; ++route_index) {
            Id route = AT(list, route_index);
            RbCrossSignalRoute *record;
            if (!observe_exact_class(route, route_class)) return 0;
            if (SEND0(route, "firstEnd") != end && SEND0(route, "lastEnd") != end) continue;
            if (state->endpoint_count == RB_SIGNAL_ROUTE_CAPACITY) return 0;
            record = &state->endpoints[state->endpoint_count];
            if (!signal_cross_route_identity(doc, end, signal, source_is_route, route, owner, list, route_index, record) ||
                (signal_bank && record->before.holder == signal_bank) || !signal_cross_unique(state, record))
                return 0;
            if (record->last_end == end) ++state->ending_count;
            ++state->endpoint_count;
        }
    }
    return INT1(doc, "numberOfRoutesEndingAtEnd:", end) == (int)state->ending_count;
}

static int signal_cross_readback(Id doc, Id end, Id signal, int target_is_route,
                                 const RbJsonValue *documents, RbSignalCrossState *state)
{
    unsigned index, count = 0;
    state->current_acceleration_forbidden = CHAR0(signal, "accelerationForbidden") != 0;
    if (signal_cross_bound_network(doc, end, documents, 1) != state->bound_worksheets ||
        state->current_acceleration_forbidden ||
        SEND0(doc, "graphicArray") != state->graphics || UINT0(state->graphics, "count") != state->graphic_count ||
        INT1(doc, "numberOfRoutesEndingAtEnd:", end) != (int)state->ending_count)
        return 0;
    for (index = 0; index < state->graphic_count; ++index) {
        Id owner = AT(state->graphics, index);
        if (owner && CHAR0(owner, "isEndModel")) {
            Id list = SEND0(owner, "routeList");
            unsigned size = list ? UINT0(list, "count") : 0u;
            if (size > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - count) return 0;
            count += size;
        }
    }
    if (count != state->route_count) return 0;
    for (index = 0; index < state->endpoint_count; ++index) {
        RbCrossSignalRoute *row = &state->endpoints[index];
        Id route = row->route;
        Id expected_start = row->first_end == end ? (target_is_route ? signal : NULL) : row->start_signal_before;
        Id expected_end = row->last_end == end ? (target_is_route ? signal : NULL) : row->end_signal_before;
        if (SEND0(row->owner, "routeList") != row->list || UINT0(row->list, "count") <= row->list_index ||
            AT(row->list, row->list_index) != route || INT0(route, "arrayID") != row->array_id ||
            !CHAR1(SEND0(route, "arrayName"), "isEqualToString:", row->name) ||
            SEND0(route, "firstEnd") != row->first_end || SEND0(route, "lastEnd") != row->last_end ||
            INT0(row->first_end, "identification") != row->first_id || INT0(row->last_end, "identification") != row->last_id ||
            !signal_display_read_aspects(route, route, &row->after) || row->after.holder != row->before.holder ||
            row->after.size != row->before.size ||
            memcmp(row->before.codes, row->after.codes, row->before.size * sizeof(row->before.codes[0]))) return 0;
        row->start_signal_after = SEND0(route, "startSignal");
        row->end_signal_after = SEND0(route, "endSignal");
        if (row->start_signal_after != expected_start || row->end_signal_after != expected_end) return 0;
    }
    return 1;
}

static void signal_cross_write_signal_id(RbJsonBuf *out, const char *key, Id signal)
{
    rb_jbuf_key(out, key, 1);
    if (signal) rb_jbuf_int(out, INT0(signal, "identification")); else rb_jbuf_null(out);
}

static void signal_cross_write(RbJsonBuf *out, const RbSignalCrossState *state)
{
    unsigned index;
    rb_jbuf_key(out, "cross_family", 1); rb_jbuf_bool(out, 1);
    if (state->bound_worksheets > 1u) {
        rb_jbuf_key(out, "bound_worksheet_count", 1); rb_jbuf_uint(out, state->bound_worksheets);
    }
    rb_jbuf_key(out, "acceleration_forbidden_before", 1);
    rb_jbuf_bool(out, state->previous_acceleration_forbidden);
    rb_jbuf_key(out, "acceleration_forbidden_after", 1);
    rb_jbuf_bool(out, state->current_acceleration_forbidden);
    rb_jbuf_key(out, "endpoint_routes", 1); rb_jbuf_char(out, '[');
    for (index = 0; index < state->endpoint_count; ++index) {
        const RbCrossSignalRoute *row = &state->endpoints[index];
        char name[RB_MAX_PATH_LEN];
        read_nsstring_utf8(row->name, name, sizeof(name));
        if (index) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, name);
        rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, row->array_id);
        rb_jbuf_key(out, "first_end_id", 1); rb_jbuf_int(out, row->first_id);
        rb_jbuf_key(out, "last_end_id", 1); rb_jbuf_int(out, row->last_id);
        signal_cross_write_signal_id(out, "start_signal_id_before", row->start_signal_before);
        signal_cross_write_signal_id(out, "end_signal_id_before", row->end_signal_before);
        signal_cross_write_signal_id(out, "start_signal_id_after", row->start_signal_after);
        signal_cross_write_signal_id(out, "end_signal_id_after", row->end_signal_after);
        rb_jbuf_key(out, "aspects_before", 1); signal_display_write_codes(out, &row->before);
        rb_jbuf_key(out, "aspects_after", 1); signal_display_write_codes(out, &row->after);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}
