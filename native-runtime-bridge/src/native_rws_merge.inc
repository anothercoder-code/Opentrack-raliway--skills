/* Create stock RWS rows from bounded decoded values and run the original
 * modal-free table merge. The companion publishes only a verified copy. */
#define RB_RWS_LIMIT 512u

typedef struct {
    int number, length, gradient, info, addition;
    Id native;
} RbRwsLink;

typedef struct {
    int number, role, release, sight, speed, dlinks[2], xlinks[2], slow_start, slow_stop;
    const char *indications;
    int signed_links[RB_RWS_LIMIT];
} RbRwsRoute;

static Id rws_ivar(Id obj, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTRWSController"), name);
    Id member = NULL;
    if (obj && ivar) memcpy(&member, (BYTE *)obj + ivar->offset, sizeof(member));
    return member;
}

static Id rws_application_controller(Id app)
{
    Class app_class = g_lookup("OTController");
    const Ivar *ivar = g_get_ivar(app_class, "rwsController");
    Id controller = NULL;
    if (ivar && observe_exact_class(app, app_class))
        memcpy(&controller, (const BYTE *)app + ivar->offset, sizeof(controller));
    return observe_exact_class(controller, g_lookup("OTRWSController")) ? controller : NULL;
}

static int rws_int_field(const RbJsonValue *record, const char *name, int *value)
{
    return rb_json_as_int(rb_json_get(record, name), value);
}

static int rws_ids(const RbJsonValue *array, unsigned expected, int *values)
{
    unsigned i;
    if (!array || array->type != RB_JSON_ARRAY || array->count != expected) return 0;
    for (i = 0; i < expected; ++i) {
        if (!rb_json_as_int(array->items[i], &values[i])) return 0;
    }
    return 1;
}

static int rws_read_route(const RbJsonValue *record, unsigned edge_count, RbRwsRoute *row)
{
    size_t length;
    if (!record || record->type != RB_JSON_OBJECT || record->count != 11u ||
        !rws_int_field(record, "route_id", &row->number) || !row->number ||
        !rws_int_field(record, "route_spec", &row->role) || row->role < 0 ||
        !rws_int_field(record, "release_time_s", &row->release) ||
        !rws_int_field(record, "sight_m", &row->sight) ||
        !rws_int_field(record, "speed_kmh", &row->speed) ||
        !rws_ids(rb_json_get(record, "dlink_ids"), 2u, row->dlinks) ||
        !rws_ids(rb_json_get(record, "xlink_ids"), 2u, row->xlinks) ||
        !rws_int_field(record, "slow_start_index", &row->slow_start) ||
        !rws_int_field(record, "slow_stop_index", &row->slow_stop) ||
        !rws_ids(rb_json_get(record, "signed_link_ids"), edge_count, row->signed_links)) return 0;
    if (!(row->slow_start == -1 && row->slow_stop == -1) &&
        (row->slow_start < 0 || row->slow_stop < row->slow_start ||
         (unsigned)row->slow_stop >= edge_count)) return 0;
    row->indications = rb_json_as_string(rb_json_get(record, "signal_indications"));
    if (!row->indications) return 0;
    length = strlen(row->indications);
    if (row->indications[0] == '-') {
        return length >= 3u && length <= 97u && (length & 1u) != 0u &&
               strspn(row->indications + 1, "0123456789") == length - 1u;
    }
    return length > 0u && length <= 10u &&
           strspn(row->indications, "0123456789") == length &&
           strspn(row->indications, "0") < length &&
           (length < 10u || strcmp(row->indications, "2147483647") <= 0);
}

static int rws_link_index(const RbRwsLink *links, unsigned length, int number)
{
    unsigned i;
    if (!number || number == (-2147483647 - 1)) return -1;
    if (number < 0) number = -number;
    for (i = 0; i < length; ++i) {
        if (links[i].number == number) return (int)i;
    }
    return -1;
}

static int rws_read_links(const RbJsonValue *rows, const RbRwsRoute *route, unsigned edges, RbRwsLink *links, int *indexes)
{
    unsigned i, j;
    unsigned long long length = 0;
    if (!rows || rows->type != RB_JSON_ARRAY || rows->count != edges) return 0;
    for (i = 0; i < (unsigned)rows->count; ++i) {
        const RbJsonValue *record = rows->items[i];
        RbRwsLink *link = &links[i];
        if (!record || record->type != RB_JSON_OBJECT || record->count != 5u ||
            !rws_int_field(record, "link_id", &link->number) || link->number <= 0 ||
            !rws_int_field(record, "length_m", &link->length) || link->length <= 0 ||
            !rws_int_field(record, "gradient", &link->gradient) ||
            !rws_int_field(record, "info", &link->info) ||
            !rws_int_field(record, "info_addition", &link->addition) ||
            rws_link_index(links, i, link->number) >= 0) return 0;
    }
    for (i = 0; i < edges; ++i) {
        indexes[i] = rws_link_index(links, (unsigned)rows->count, route->signed_links[i]);
        if (indexes[i] < 0) return 0;
        length += (unsigned)links[indexes[i]].length;
        if (length > 2147483647u) return 0;
    }
    for (i = 0; i < (unsigned)rows->count; ++i) {
        int found = 0;
        for (j = 0; j < edges; ++j) if (indexes[j] == (int)i) found = 1;
        if (!found) return 0;
    }
    return 1;
}

static Id rws_create_link(RbRwsLink *link)
{
    Class cls = g_lookup("OTRWSLink");
    Id obj = cls ? SEND0(SEND0(cls, "alloc"), "init") : NULL;
    if (!observe_exact_class(obj, cls)) return NULL;
    VOID_INT(obj, "setLinkID:", link->number);
    VOID_INT(obj, "setLinkLength:", link->length);
    VOID_INT(obj, "setLinkGradient:", link->gradient);
    VOID_INT(obj, "setLinkInfo:", link->info);
    VOID_INT(obj, "setLinkInfoAddition:", link->addition);
    VOID0(obj, "autorelease");
    return obj;
}

static Id rws_create_route(const RbRwsRoute *route, unsigned edge_count)
{
    Class cls = g_lookup("OTRWSRoute");
    Class number_cls = g_lookup("NSNumber");
    Id obj = cls ? SEND0(SEND0(cls, "alloc"), "init") : NULL;
    Id ids, native_aspects;
    unsigned i;
    if (!observe_exact_class(obj, cls) || !number_cls) return NULL;
    VOID0(obj, "autorelease");
    ids = SEND0(obj, "routeArrayOfLinkID");
    native_aspects = make_nsstring_ansi(route->indications);
    if (!ids || !native_aspects) return NULL;
    VOID_INT(obj, "setRouteID:", route->number);
    VOID1(obj, "setRouteSigIndString:", native_aspects);
    VOID_INT(obj, "setRouteSpec:", route->role);
    VOID_INT(obj, "setRouteReleaseTime:", route->release);
    VOID_INT(obj, "setRouteSight:", route->sight);
    VOID_INT(obj, "setRouteSpeed:", route->speed);
    VOID_INT(obj, "setRouteDLinkID1:", route->dlinks[0]);
    VOID_INT(obj, "setRouteDLinkID2:", route->dlinks[1]);
    VOID_INT(obj, "setRouteXLinkID1:", route->xlinks[0]);
    VOID_INT(obj, "setRouteXLinkID2:", route->xlinks[1]);
    VOID_INT(obj, "setRouteSlowStartIndex:", route->slow_start);
    VOID_INT(obj, "setRouteSlowStopIndex:", route->slow_stop);
    for (i = 0; i < edge_count; ++i) {
        Id number = ((Id (__cdecl *)(Id, Sel, int))g_objc_send)(number_cls, SEL("numberWithInt:"), route->signed_links[i]);
        if (!number) return NULL;
        VOID1(ids, "addObject:", number);
    }
    return obj;
}

static Id rws_select_route(Id doc, Id start, int id, Id expected_name)
{
    Id list = SEND0(start, "routeList");
    Id match = NULL;
    unsigned i, count = list ? UINT0(list, "count") : 0u;
    for (i = 0; i < count; ++i) {
        Id row = AT(list, i);
        Id name;
        if (!observe_exact_class(row, g_lookup("OTRoute")) || INT0(row, "arrayID") != id) continue;
        name = SEND0(row, "routeName");
        if (!name || !CHAR1(name, "isEqualToString:", expected_name)) continue;
        if (match || SEND0(row, "firstEnd") != start ||
            find_end_by_id(doc, INT0(start, "identification")) != start) return NULL;
        match = row;
    }
    return match;
}

static int rws_table_select(Id table, int row)
{
    Class table_class = g_lookup("NSTableView");
    if (!table || !table_class || !CHAR1(table, "isKindOfClass:", table_class) ||
        !g_get_method(table_class, SEL("selectRow:byExtendingSelection:"))) return 0;
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        table, SEL("selectRow:byExtendingSelection:"), row, 0);
    return INT0(table, "selectedRow") == row;
}

static void rws_write_model_id(RbJsonBuf *response, Id value)
{
    if (value) rb_jbuf_int(response, INT0(value, "identification"));
    else rb_jbuf_null(response);
}

static void rws_write_ids(RbJsonBuf *response, const int *values, unsigned count)
{
    unsigned i;
    rb_jbuf_char(response, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(response, ',');
        rb_jbuf_int(response, values[i]);
    }
    rb_jbuf_char(response, ']');
}

static int rws_write_route(RbJsonBuf *out, const char *route_name, int array_id, const int *end_ids, const int *edge_ids,
                           const Id *nodes, const Id *edges, unsigned count, Id route, Id first, Id terminal)
{
    RbSignalAspects route_indications, signal_indications;
    const Id release_group = SEND0(route, "groupStartElems");
    char gradient_text[64];
    unsigned i, release_count = release_group ? UINT0(release_group, "count") : 0u;
    if (!release_count || release_count > count + 1u ||
        !signal_display_read_aspects(route, route, &route_indications) ||
        !signal_display_read_aspects(first, nodes[0], &signal_indications)) return 0;
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "route_name", 0); rb_jbuf_str(out, route_name);
    rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, array_id);
    rb_jbuf_key(out, "end_ids", 1); rws_write_ids(out, end_ids, count + 1u);
    rb_jbuf_key(out, "edge_ids", 1); rws_write_ids(out, edge_ids, count);
    rb_jbuf_key(out, "start_signal_id", 1); rws_write_model_id(out, first);
    rb_jbuf_key(out, "end_signal_id", 1); rws_write_model_id(out, terminal);
    rb_jbuf_key(out, "signal_type", 1); rb_jbuf_int(out, INT0(first, "signalType"));
    rb_jbuf_key(out, "signal_role", 1); rb_jbuf_int(out, INT0(first, "mainSignalType"));
    rb_jbuf_key(out, "show_type", 1); rb_jbuf_int(out, INT0(first, "signalShowType"));
    rb_jbuf_key(out, "route_aspects", 1); signal_display_write_codes(out, &route_indications);
    rb_jbuf_key(out, "signal_aspects", 1); signal_display_write_codes(out, &signal_indications);
    rb_jbuf_key(out, "end_signal_sight_m", 1);
    if (terminal) rb_jbuf_int(out, INT0(terminal, "signalSight"));
    else rb_jbuf_null(out);
    rb_jbuf_key(out, "release_time_s", 1); rb_jbuf_int(out, INT0(route, "releaseTime_s"));
    rb_jbuf_key(out, "release_group_end_ids", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < release_count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rws_write_model_id(out, AT(release_group, i));
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "slow_zone_end_ids", 1); rb_jbuf_char(out, '[');
    rws_write_model_id(out, SEND0(route, "startZone")); rb_jbuf_char(out, ',');
    rws_write_model_id(out, SEND0(route, "endZone")); rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "edges", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "edge_id", 0); rb_jbuf_int(out, edge_ids[i]);
        rb_jbuf_key(out, "arrival_end_id", 1); rb_jbuf_int(out, end_ids[i + 1]);
        rb_jbuf_key(out, "arrival_at_end2", 1); rb_jbuf_bool(out, nodes[i + 1] == SEND0(edges[i], "end2"));
        rb_jbuf_key(out, "length_m", 1); rb_jbuf_int(out, INT0(edges[i], "length"));
        /* Preserve the stock binary32 value through JSON without display rounding. */
        if (_snprintf_s(gradient_text, sizeof(gradient_text), _TRUNCATE, "%.17g",
                        (double)FLOAT0(edges[i], "gradient")) <= 0) return 0;
        rb_jbuf_key(out, "gradient", 1); rb_jbuf_raw(out, gradient_text);
        rb_jbuf_key(out, "track_type", 1); rb_jbuf_int(out, INT0(edges[i], "trackType"));
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_char(out, '}');
    return 1;
}

static void handle_native_rws_open_picker(RbExecCtx *ctx);
static void handle_native_rws_export_picker(RbExecCtx *ctx);

static void handle_merge_native_rws_route(RbExecCtx *ctx)
{
    const RbJsonValue *action = rb_json_get(ctx->params, "action");
    const RbJsonValue *edge_ids = rb_json_get(ctx->params, "edge_ids");
    const RbJsonValue *link_rows = rb_json_get(ctx->params, "rws_links");
    const char *route_name = rb_json_as_string(rb_json_get(ctx->params, "route_name"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    char error_code[64], error[192], ansi[RB_MAX_NAME_LEN + 2u];
    RbDocSlot *slot;
    int end_ids[RB_RWS_LIMIT + 1u], checked_edges[RB_RWS_LIMIT], indexes[RB_RWS_LIMIT];
    int array_id, table_row = -1, merge_invoked = 0;
    Id doc, app, window, native, first, terminal, row, native_name;
    Id rws, rws_row, all_routes, rws_routes, rws_links, table, vendor_table, panel = NULL;
    Id nodes[RB_RWS_LIMIT + 1u], edges[RB_RWS_LIMIT];
    RbRwsLink links[RB_RWS_LIMIT];
    RbRwsRoute route;
    unsigned i, j, count, table_count;
    RbJsonBuf readback;

    if (action) {
        const char *name = rb_json_as_string(action);
        if (!name) goto invalid;
        if (!strcmp(name, "review_original_picker")) handle_native_rws_open_picker(ctx);
        else if (!strcmp(name, "review_original_writer")) handle_native_rws_export_picker(ctx);
        else goto invalid;
        return;
    }

    if (!ctx->params || ctx->params->count != 8u || !route_name || !*route_name ||
        !utf8_to_ansi_text(route_name, ansi, sizeof(ansi)) ||
        !source_sha || strlen(source_sha) != 64u || strspn(source_sha, "0123456789abcdef") != 64u ||
        !edge_ids || edge_ids->type != RB_JSON_ARRAY || edge_ids->count < 1u || edge_ids->count > RB_RWS_LIMIT ||
        !rws_int_field(ctx->params, "array_id", &array_id) || array_id < 0) goto invalid;
    count = (unsigned)edge_ids->count;
    if (!rws_ids(edge_ids, count, checked_edges) ||
        !rws_ids(rb_json_get(ctx->params, "end_ids"), count + 1u, end_ids) ||
        !rws_read_route(rb_json_get(ctx->params, "rws_route"), count, &route) ||
        !rws_read_links(link_rows, &route, count, links, indexes)) goto invalid;

    slot = resolve_live_doc(ctx->params, error_code, sizeof(error_code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, error_code, error);
        return;
    }
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    if (!app || g_observe_root[0] || slot->retained_worksheet || rb_policy_active_doc_count(&g_policy) != 1u ||
        !CHAR0(app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_RWS_UNAVAILABLE",
                         "Use a fresh isolated working copy with original save authorization");
        return;
    }
    for (i = 0; i <= count; ++i) {
        nodes[i] = find_end_by_id(doc, end_ids[i]);
        if (!observe_exact_class(nodes[i], g_lookup("OTEndModel"))) goto mismatch;
        for (j = 0; j < i; ++j) if (nodes[i] == nodes[j]) goto mismatch;
    }
    native_name = make_nsstring_ansi(ansi);
    native = native_name ? rws_select_route(doc, nodes[0], array_id, native_name) : NULL;
    if (!native || UINT0(native, "count") != count + 1u || SEND0(native, "lastEnd") != nodes[count]) goto mismatch;
    for (i = 0; i <= count; ++i) if (AT(native, i) != nodes[i]) goto mismatch;
    for (i = 0; i < count; ++i) {
        edges[i] = find_edge_by_id(doc, checked_edges[i]);
        if (!edges[i] || SEND_UINT(native, "edgeAtIndex:", i) != edges[i]) goto mismatch;
        for (j = 0; j < i; ++j) if (edges[i] == edges[j]) goto mismatch;
    }
    first = SEND0(nodes[0], "getSignal");
    terminal = SEND0(nodes[count], "getSignal");
    if (!observe_exact_class(first, g_lookup("OTSignalModel")) || SEND0(first, "end") != nodes[0] ||
        (terminal && (!observe_exact_class(terminal, g_lookup("OTSignalModel")) ||
                      SEND0(terminal, "end") != nodes[count] || terminal == first))) goto mismatch;

    window = SEND0(doc, "docWindow");
    if (!window) goto native_failed;
    if (CHAR0(window, "isMiniaturized")) VOID1(window, "deminiaturize:", NULL);
    VOID1(window, "makeKeyAndOrderFront:", NULL);
    if (SEND0(app, "currentDocument") != doc) {
        ensure_appkit_active();
        VOID1(window, "makeKeyAndOrderFront:", NULL);
    }
    if (SEND0(app, "currentDocument") != doc) goto native_failed;
    /* The NIB tables and panel keep this controller as a delegate/target
     * beyond the RPC. Use the same app-owned instance as Import RWS File. */
    rws = rws_application_controller(app);
    if (!rws) goto native_failed;
    VOID1(rws, "importRWSFile:", NULL);
    panel = rws_ivar(rws, "rwsPanel");
    all_routes = rws_ivar(rws, "opentrackRouteArray");
    rws_routes = rws_ivar(rws, "rwsRouteArray");
    rws_links = rws_ivar(rws, "rwsLinkArray");
    table = rws_ivar(rws, "opentrackTableView");
    vendor_table = rws_ivar(rws, "rwsTableView");
    if (!panel || !observe_exact_class(all_routes, g_lookup("OTRouteList")) ||
        !observe_exact_class(rws_routes, g_lookup("OTRWSRouteArray")) ||
        !observe_exact_class(rws_links, g_lookup("OTRWSLinkArray")) ||
        UINT0(rws_routes, "count") || UINT0(rws_links, "count")) goto native_failed;

    table_count = UINT0(all_routes, "count");
    if (table_count > 2147483647u) goto native_failed;
    for (i = 0; i < table_count; ++i) {
        if (AT(all_routes, i) != native) continue;
        if (table_row >= 0) goto native_failed;
        table_row = (int)i;
    }
    if (table_row < 0) goto native_failed;
    for (i = 0; i < (unsigned)link_rows->count; ++i) {
        links[i].native = rws_create_link(&links[i]);
        if (!links[i].native) goto native_failed;
        VOID1(rws_links, "addObject:", links[i].native);
    }
    rws_row = rws_create_route(&route, count);
    if (!rws_row) goto native_failed;
    VOID1(rws_routes, "addObject:", rws_row);
    for (i = 0; i < count; ++i) {
        row = ((Id (__cdecl *)(Id, Sel, int, Id))g_objc_send)(
            rws_row, SEL("linkAtIndex:andLinkArray:"), (int)i, rws_links);
        if (row != links[indexes[i]].native) goto native_failed;
    }
    VOID1(rws, "refreshTableView:", vendor_table);
    if (!rws_table_select(table, table_row) || !rws_table_select(vendor_table, 0) ||
        INT0(table, "selectedRow") != table_row || INT0(vendor_table, "selectedRow") != 0 ||
        !CHAR0(rws, "mergeAllowed")) goto native_failed;

    merge_invoked = 1;
    VOID1(rws, "mergePressed:", NULL);
    if (!CHAR0(rws_row, "converted") || !CHAR0(native, "convertFlag") ||
        SEND0(nodes[0], "getSignal") != first || SEND0(nodes[count], "getSignal") != terminal ||
        UINT0(native, "count") != count + 1u) goto native_failed;
    for (i = 0; i <= count; ++i) if (AT(native, i) != nodes[i]) goto native_failed;

    rb_jbuf_init(&readback);
    if (!rws_write_route(&readback, route_name, array_id, end_ids, checked_edges, nodes, edges, count,
                         native, first, terminal) || readback.failed) {
        rb_jbuf_free(&readback);
        goto native_failed;
    }
    VOID1(panel, "orderOut:", NULL);
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_sha256", 0); rb_jbuf_str(&ctx->response, source_sha);
    rb_jbuf_key(&ctx->response, "rws_route_id", 1); rb_jbuf_int(&ctx->response, route.number);
    rb_jbuf_key(&ctx->response, "native_merge_allowed", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "native_converted", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "route", 1); rb_jbuf_raw(&ctx->response, readback.data);
    rb_jbuf_free(&readback);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use one bound local Route and complete bounded RWS Link and Route inputs");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_RWS_ROUTE_MISMATCH",
                     "The worksheet's selected Route, directed Ends, Edge order or Signals differ");
    return;
native_failed:
    if (panel) VOID1(panel, "orderOut:", NULL);
    if (merge_invoked) {
        const unsigned handle = slot->handle_id;
        rb_policy_unregister_doc(&g_policy, handle);
        BOOL_CLOSE(app, "docClose:ask:", doc, 0);
    }
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_RWS_MERGE_FAILED",
                     "The original RWS table did not select or merge the reviewed pair");
}

