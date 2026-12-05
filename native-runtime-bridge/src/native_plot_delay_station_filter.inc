/* Original Plot Add delay-station filter. This belongs to the Inspector
 * session, independently of the axis marks in a particular Plot archive. */
#define RB_DELAY_STATION_LIMIT 512u
#define RB_DELAY_STATION_MAX_REQUEST 128u

static Id delay_station_outlet(Id inspector, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTInspector"), name);
    Id object = NULL;
    if (inspector && ivar) memcpy(&object, (const BYTE *)inspector + ivar->offset, sizeof(object));
    return object;
}

static int delay_station_controls(Id inspector, Id *table, Id *cell)
{
    Class table_class = g_lookup("NSTableView");
    *table = delay_station_outlet(inspector, "plotAddStationSignTableView");
    *cell = delay_station_outlet(inspector, "plotAddStationSignCell");
    if (!*table && !*cell) {
        /* Stock inspector: loads this nib before showing a panel. Its
         * awakeFromNib callback also restores the saved station-sign list. */
        if (!corridor_display_load_nib_named(inspector, "OTInspector")) return 0;
        *table = delay_station_outlet(inspector, "plotAddStationSignTableView");
        *cell = delay_station_outlet(inspector, "plotAddStationSignCell");
    }
    return *table && *cell && table_class && CHAR1(*table, "isKindOfClass:", table_class) &&
           CHAR1(*cell, "respondsToSelector:", SEL("stringValue")) &&
           CHAR1(*cell, "respondsToSelector:", SEL("setStringValue:"));
}

static int delay_station_session_current(Id app, Id inspector, Id simulation, int state, float clock)
{
    return !g_alert_triggered && get_controller() == app && SEND0(app, "getInspector") == inspector &&
           active_simulation() == simulation &&
           (!simulation || (observe_state(simulation) == state &&
                            observe_float_bits(FLOAT0(simulation, "simulationTime")) == observe_float_bits(clock)));
}

static Id delay_station_symbol(const RbJsonValue *value)
{
    const char *text = rb_json_as_string(value);
    const unsigned char *byte;
    char ansi[RB_MAX_NAME_LEN + 1];
    if (!text || !utf8_to_ansi_text(text, ansi, sizeof(ansi)) || !ansi[0]) return NULL;
    for (byte = (const unsigned char *)ansi; *byte; ++byte)
        if (*byte < 0x20u || *byte == 0x7fu) return NULL;
    return make_nsstring_ansi(ansi);
}

static Id delay_station_symbols(const RbJsonValue *items)
{
    Id result;
    unsigned i;
    if (!items) return NULL;
    if (items->type != RB_JSON_ARRAY || !items->count || items->count > RB_DELAY_STATION_MAX_REQUEST)
        return NULL;
    result = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", (unsigned)items->count);
    if (!result) return NULL;
    for (i = 0; i < items->count; ++i) {
        Id symbol = delay_station_symbol(items->items[i]);
        if (!symbol) return NULL;
        if (!CHAR1(result, "containsObject:", symbol)) VOID1(result, "addObject:", symbol);
    }
    return result;
}

static int delay_station_snapshot_valid(Id list)
{
    Class string_class = g_lookup("NSString");
    unsigned i, count;
    if (!list || !string_class || (count = UINT0(list, "count")) > RB_DELAY_STATION_LIMIT) return 0;
    for (i = 0; i < count; ++i) {
        Id item = AT(list, i);
        if (!item || !CHAR1(item, "isKindOfClass:", string_class)) return 0;
    }
    return 1;
}

static int delay_station_removed_rows(const RbJsonValue *rows, Id snapshot,
                                       unsigned char removed[RB_DELAY_STATION_LIMIT])
{
    unsigned count = UINT0(snapshot, "count"), i;
    if (!rows || rows->type != RB_JSON_ARRAY || !rows->count || rows->count > RB_DELAY_STATION_MAX_REQUEST)
        return 0;
    for (i = 0; i < rows->count; ++i) {
        const RbJsonValue *entry = rows->items[i];
        int index;
        Id symbol;
        if (!entry || entry->type != RB_JSON_OBJECT || entry->count != 2u ||
            !rb_json_as_int(rb_json_get(entry, "index"), &index) || index < 0 ||
            (unsigned)index >= count || removed[index]) return 0;
        {
            const RbJsonValue *expected = rb_json_get(entry, "expected_station_sign");
            const char *text = rb_json_as_string(expected);
            symbol = text && !*text ? make_nsstring_ansi("") : delay_station_symbol(expected);
        }
        if (!symbol || !CHAR1(AT(snapshot, (unsigned)index), "isEqualToString:", symbol)) return 0;
        removed[index] = 1;
    }
    return 1;
}

static int delay_station_same_values(Id actual, Id expected)
{
    unsigned i, count = UINT0(expected, "count");
    if (count != UINT0(actual, "count")) return 0;
    for (i = 0; i < count; ++i)
        if (!CHAR1(AT(actual, i), "isEqualToString:", AT(expected, i))) return 0;
    return 1;
}

static int delay_station_probes_match(Id inspector, Id list, Id probes)
{
    unsigned i, count = probes ? UINT0(probes, "count") : 0u;
    int all = UINT0(list, "count") == 0;
    for (i = 0; i < count; ++i) {
        Id station = AT(probes, i);
        int expected = all || CHAR1(list, "containsObject:", station);
        if ((CHAR1(inspector, "createDelayOutputForStationSign:", station) != 0) != expected)
            return 0;
    }
    return 1;
}

static void delay_station_write_symbols(RbJsonBuf *out, Id list)
{
    unsigned i, count = UINT0(list, "count");
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        char name[RB_MAX_PATH_LEN];
        if (i) rb_jbuf_char(out, ',');
        read_nsstring_utf8(AT(list, i), name, sizeof(name));
        rb_jbuf_str(out, name);
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_plot_delay_station_filter(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *add_values = rb_json_get(ctx->params, "station_signs");
    const RbJsonValue *rows = rb_json_get(ctx->params, "rows");
    const RbJsonValue *probe_values = rb_json_get(ctx->params, "probe_station_signs");
    unsigned char removed[RB_DELAY_STATION_LIMIT] = {0};
    int only_read, add, sort_requested, clear, delete_rows, sim_state = 0;
    Id app, inspector, list, before, expected, simulation, probes, added, table, cell;
    unsigned i, count;
    float clock = 0.0f;
    const char *selector = NULL;
    if (!ctx->params || !action) goto invalid;
    only_read = !strcmp(action, "list");
    add = !strcmp(action, "add");
    sort_requested = !strcmp(action, "sort");
    clear = !strcmp(action, "clear");
    delete_rows = !strcmp(action, "delete");
    if (!(only_read || add || sort_requested || clear || delete_rows) ||
        add != (add_values != NULL) || delete_rows != (rows != NULL) ||
        ctx->params->count != 1u + (add_values != NULL) + (rows != NULL) + (probe_values != NULL))
        goto invalid;
    added = delay_station_symbols(add_values);
    probes = delay_station_symbols(probe_values);
    if ((add_values && !added) || (probe_values && !probes)) goto invalid;

    app = get_controller();
    inspector = app ? SEND0(app, "getInspector") : NULL;
    if (!observe_exact_class(inspector, g_lookup("OTInspector"))) goto unavailable;
    simulation = active_simulation();
    if (g_observe_root[0] && (!g_gui_runfile[0] || !g_gui_started || !simulation)) goto unavailable;
    if (simulation) {
        if (!observe_exact_class(simulation, g_lookup("OTSim"))) goto unavailable;
        sim_state = observe_state(simulation);
        clock = FLOAT0(simulation, "simulationTime");
        if ((sim_state != 0 && sim_state != 2) || !isfinite(clock)) goto unavailable;
    }
    if (!delay_station_controls(inspector, &table, &cell)) {
        write_error_json(&ctx->response, ctx->id_val, "DELAY_STATION_FILTER_UNAVAILABLE",
                         "The original OTInspector nib did not bind the Plot Add station controls");
        return;
    }
    if (!delay_station_session_current(app, inspector, simulation, sim_state, clock)) goto unavailable;
    list = SEND0(inspector, "plotAddStationSignArray");
    if (!delay_station_snapshot_valid(list)) goto unavailable;
    before = SEND0(SEND0(list, "copy"), "autorelease");
    expected = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", UINT0(list, "count"));
    if (!before || !expected) goto unavailable;
    count = UINT0(before, "count");
    if (delete_rows && !delay_station_removed_rows(rows, before, removed)) {
        write_error_json(&ctx->response, ctx->id_val, "DELAY_STATION_SELECTION_CHANGED",
                         "The expected original station sign no longer occupies that row");
        return;
    }
    if (!clear) {
        for (i = 0; i < count; ++i)
            if (!removed[i]) VOID1(expected, "addObject:", AT(before, i));
    }
    if (add) {
        for (i = 0; i < UINT0(added, "count"); ++i) {
            Id station = AT(added, i);
            if (!CHAR1(expected, "containsObject:", station)) VOID1(expected, "addObject:", station);
        }
        if (UINT0(expected, "count") > RB_DELAY_STATION_LIMIT) goto invalid;
        selector = "plotAddStationSignAddFromCell:";
    } else if (sort_requested) {
        ((void (__cdecl *)(Id, Sel, Sel))g_objc_send)(expected, SEL("sortUsingSelector:"), SEL("compare:"));
        selector = "plotAddStationSignSortPressed:";
    } else if (clear) {
        selector = "plotAddStationSignDeleteAllPressed:";
    } else if (delete_rows) {
        selector = "plotAddStationSignDeletePressed:";
    }

    if (add) {
        Id prior_text = SEND0(SEND0(SEND0(cell, "stringValue"), "copy"), "autorelease");
        if (!prior_text) goto unavailable;
        for (i = 0; i < UINT0(added, "count"); ++i) {
            VOID1(cell, "setStringValue:", AT(added, i));
            VOID1(inspector, selector, cell);
        }
        VOID1(cell, "setStringValue:", prior_text);
    } else if (delete_rows) {
        VOID0(table, "reloadData");
        if (INT0(table, "numberOfRows") != (int)count) goto unavailable;
        for (i = count; i > 0u; --i) {
            int row = (int)(i - 1u);
            if (!removed[row]) continue;
            ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
                table, SEL("selectRow:byExtendingSelection:"), row, 0);
            if (INT0(table, "selectedRow") != row) goto mismatch;
            VOID1(inspector, selector, table);
        }
    } else if (selector) {
        VOID1(inspector, selector, table);
    }

    if (SEND0(inspector, "plotAddStationSignArray") != list ||
        !delay_station_snapshot_valid(list) || !delay_station_same_values(list, expected) ||
        !delay_station_probes_match(inspector, list, probes) ||
        !delay_station_session_current(app, inspector, simulation, sim_state, clock))
        goto mismatch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "original_selector", 1);
    if (selector) rb_jbuf_str(&ctx->response, selector); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "before_station_signs", 1); delay_station_write_symbols(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "after_station_signs", 1); delay_station_write_symbols(&ctx->response, list);
    rb_jbuf_key(&ctx->response, "allows_all_stations", 1);
    rb_jbuf_bool(&ctx->response, UINT0(list, "count") == 0u);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1);
    if (simulation) write_observe_time(&ctx->response, clock); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "probes", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; probes && i < UINT0(probes, "count"); ++i) {
        Id station = AT(probes, i);
        char name[RB_MAX_PATH_LEN];
        read_nsstring_utf8(station, name, sizeof(name));
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "station_sign", 0); rb_jbuf_str(&ctx->response, name);
        rb_jbuf_key(&ctx->response, "allowed", 1);
        rb_jbuf_bool(&ctx->response, CHAR1(inspector, "createDelayOutputForStationSign:", station) != 0);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use list, add, sort, delete or clear with the appropriate station signs or selected rows");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "DELAY_STATION_FILTER_UNAVAILABLE",
                     "The original Plot Add Inspector or a stable owned editing/simulation session is unavailable");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "DELAY_STATION_FILTER_READBACK_MISMATCH",
                     "The original filter array, row order, filter predicate or simulation step differed");
}
