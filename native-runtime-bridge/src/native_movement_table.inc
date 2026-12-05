/* Native multiple-movement table with a typed, owned edit session. */
#define RB_MOVEMENT_ROWS RB_MAX_BATCH_IDS
#define RB_MOVEMENT_ROUTES 1
#define RB_MOVEMENT_SHUNTING 2
#define RB_MOVEMENT_USE_RESERVATION_INDEX 2u
#define RB_MOVEMENT_RAW_RELEASE_INDEX 5u

typedef enum {
    RB_MOVEMENT_INTEGER,
    RB_MOVEMENT_FLOAT,
    RB_MOVEMENT_BOOLEAN,
    RB_MOVEMENT_STRING,
    RB_MOVEMENT_CLEAR
} RbMovementValueType;

typedef struct {
    const char *input;
    const char *key;
    const char *getter;
    const char *setter;
    RbMovementValueType type;
    int modes;
} RbMovementOption;

static const RbMovementOption g_movement_options[] = {
    {"reserve_time_s", "reserve_time_s", "reserveTime_s", "setReserveTime_s:", RB_MOVEMENT_INTEGER, RB_MOVEMENT_ROUTES},
    {"release_time_s", "release_time_s", "releaseTime_s", "setReleaseTime_s:", RB_MOVEMENT_INTEGER, 3},
    {"use_reservation_distance", "use_reservation_distance", "useDistanceToReservationPoint",
     "setUseDistanceToReservationPoint:", RB_MOVEMENT_BOOLEAN, RB_MOVEMENT_ROUTES},
    {"use_release_distance", "use_release_distance", "useDistanceToReleasePoint",
     "setUseDistanceToReleasePoint:", RB_MOVEMENT_BOOLEAN, RB_MOVEMENT_ROUTES},
    {"reservation_distance_m", "reservation_distance_m", "distanceToReservationPoint",
     "setDistanceToReservationPoint:", RB_MOVEMENT_INTEGER, RB_MOVEMENT_ROUTES},
    {"release_distance_m", "release_distance_m", "distanceToReleasePoint",
     "setDistanceToReleasePoint:", RB_MOVEMENT_INTEGER, RB_MOVEMENT_ROUTES},
    {"approach_zone_length_m", "approach_zone_length_m", "approachZoneLength_m",
     "setApproachZoneLength_m:", RB_MOVEMENT_FLOAT, RB_MOVEMENT_ROUTES},
    {"approach_zone_speed_kmh", "approach_zone_speed_kmh", "approachZoneSpeed_kmh",
     "setApproachZoneSpeed_kmh:", RB_MOVEMENT_FLOAT, RB_MOVEMENT_ROUTES},
    {"reserve_with_previous", "reserve_with_previous", "reservationWithPrevious",
     "setReservationWithPrevious:", RB_MOVEMENT_BOOLEAN, RB_MOVEMENT_ROUTES},
    {"clear_overlap", "overlap_array_name", "overlapArrayName", "setOverlapArrayName:",
     RB_MOVEMENT_CLEAR, RB_MOVEMENT_ROUTES},
    {"description", "description", "arrayDescription", "setArrayDescription:",
     RB_MOVEMENT_STRING, RB_MOVEMENT_ROUTES},
    {"shunting_speed_kmh", "shunting_speed_kmh", "shuntingSpeed_kmh",
     "setShuntingSpeed_kmh:", RB_MOVEMENT_FLOAT, RB_MOVEMENT_SHUNTING},
};

typedef struct {
    const char *kind, *klass, *filter, *fill, *panel, *table, *rows, *selected, *copies;
    const char *sort, *put, *row, *column;
    int mode;
} RbMovementSpec;

static const RbMovementSpec g_movement_specs[] = {
    {"routes", "OTRoute", "routes", "fillAllRoutesInList:selectedVerticesOnly:",
     "multipleRoutesEditPanel", "multipleRoutesTableView", "multipleRoutesArray",
     "multipleRoutesSelectedRoutesArray", "multipleRoutesCopiedArray",
     "sortMultipleRoutesArray", "multipleRoutesPutValuesOfSelectedRoutes",
     "selectedMultipleRoutesRow", "selectedMultipleRoutesColumn", RB_MOVEMENT_ROUTES},
    {"shuntings_overlaps", "OTShunting", "shuntings", "fillAllShuntingsInList:selectedVerticesOnly:",
     "multipleShuntingsAndOverlapsEditPanel", "multipleShuntingsAndOverlapsTableView",
     "multipleShuntingsAndOverlapsArray", "multipleShuntingsAndOverlapsSelectedArray",
     "multipleShuntingsAndOverlapsCopiedArray", "sortMultipleShuntingsAndOverlapsArray",
     "multipleShuntingsAndOverlapsPutValuesOfSelectedShuntingsAndOverlaps",
     "selectedMultipleShuntingsAndOverlapsRow", "selectedMultipleShuntingsAndOverlapsColumn",
     RB_MOVEMENT_SHUNTING},
};

typedef union {
    int integer;
    float number;
    Id string;
} RbMovementValue;

typedef struct {
    Id object;
    Id name;
    Id first_end;
    int start;
    int array_id;
    int overlap_start;
    RbMovementValue values[_countof(g_movement_options)];
} RbMovementRow;

typedef struct {
    Id app, doc, inspector, panel, table, rows, selected, copies;
    const RbMovementSpec *spec;
} RbMovementTable;

typedef struct {
    unsigned handle, epoch;
    Id inspector, panel;
} RbOwnedMovementTable;

static RbOwnedMovementTable g_owned_movement_table;

static const RbMovementSpec *movement_table_spec(const char *kind)
{
    unsigned i;
    for (i = 0; kind && i < _countof(g_movement_specs); ++i)
        if (!strcmp(g_movement_specs[i].kind, kind)) return &g_movement_specs[i];
    return NULL;
}

static const Ivar *movement_table_ivar(const char *name)
{
    return g_get_ivar(g_lookup("OTRouteInspector"), name);
}

static Id movement_table_outlet(Id inspector, const char *name)
{
    const Ivar *ivar = movement_table_ivar(name);
    Id object = NULL;
    if (ivar) memcpy(&object, (const BYTE *)inspector + ivar->offset, sizeof(object));
    return object;
}

static int movement_table_set_int(Id inspector, const char *name, int value)
{
    const Ivar *ivar = movement_table_ivar(name);
    if (!ivar) return 0;
    memcpy((BYTE *)inspector + ivar->offset, &value, sizeof(value));
    return 1;
}

typedef struct { Id inspector; Id name; int loaded; } RbMovementNib;

static void movement_table_load_nib(void *opaque)
{
    RbMovementNib *state = (RbMovementNib *)opaque;
    state->loaded = BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", state->name, state->inspector) != 0;
}

static int movement_table_ensure_panels(Id inspector)
{
    const Ivar *guard = movement_table_ivar("nibIsLoading");
    unsigned char value = 1, old;
    int result = -1;
    RbMovementNib state;
    if (movement_table_outlet(inspector, "routeInspectorPanel") ||
        movement_table_outlet(inspector, "dummyInspectorPanel")) return 1;
    if (!guard) return 0;
    state.inspector = inspector;
    state.name = make_nsstring_ansi("OTRouteInspector");
    state.loaded = 0;
    if (!state.name) return 0;
    memcpy(&old, (const BYTE *)inspector + guard->offset, sizeof(old));
    if (old) return 0;
    memcpy((BYTE *)inspector + guard->offset, &value, sizeof(value));
    __try {
        result = rb_exception_invoke(movement_table_load_nib, &state, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        result = -1;
    }
    memcpy((BYTE *)inspector + guard->offset, &old, sizeof(old));
    return result == 1 && state.loaded;
}

static int movement_table_controls(RbMovementTable *table)
{
    const RbMovementSpec *spec = table->spec;
    table->panel = movement_table_outlet(table->inspector, spec->panel);
    table->table = movement_table_outlet(table->inspector, spec->table);
    table->rows = movement_table_outlet(table->inspector, spec->rows);
    table->selected = movement_table_outlet(table->inspector, spec->selected);
    table->copies = movement_table_outlet(table->inspector, spec->copies);
    return table->panel && table->table && table->rows && table->selected && table->copies;
}

static int movement_table_equal_strings(Id left, Id right)
{
    return left == right || (left && right && CHAR1(left, "isEqualToString:", right));
}

static RbMovementValue movement_table_value(Id object, const RbMovementOption *option)
{
    RbMovementValue value;
    if (option->type == RB_MOVEMENT_FLOAT) value.number = FLOAT0(object, option->getter);
    else if (option->type == RB_MOVEMENT_BOOLEAN) value.integer = CHAR0(object, option->getter) != 0;
    else if (option->type == RB_MOVEMENT_INTEGER) value.integer = INT0(object, option->getter);
    else value.string = SEND0(SEND0(SEND0(object, option->getter), "retain"), "autorelease");
    return value;
}

static int movement_table_same_value(RbMovementValue a, RbMovementValue b, RbMovementValueType type)
{
    if (type == RB_MOVEMENT_FLOAT) return observe_float_bits(a.number) == observe_float_bits(b.number);
    if (type == RB_MOVEMENT_STRING || type == RB_MOVEMENT_CLEAR) return movement_table_equal_strings(a.string, b.string);
    return a.integer == b.integer;
}

static void movement_table_set_value(Id object, const RbMovementOption *option, RbMovementValue value)
{
    if (option->type == RB_MOVEMENT_FLOAT) VOID_FLOAT(object, option->setter, value.number);
    else if (option->type == RB_MOVEMENT_BOOLEAN) VOID_CHAR(object, option->setter, (signed char)value.integer);
    else if (option->type == RB_MOVEMENT_INTEGER) VOID_INT(object, option->setter, value.integer);
    else VOID1(object, option->setter, value.string);
}

static int movement_table_read_row(const RbMovementTable *table, Id object, RbMovementRow *row)
{
    unsigned i;
    if (!observe_exact_class(object, g_lookup(table->spec->klass))) return 0;
    memset(row, 0, sizeof(*row));
    row->object = object;
    row->name = SEND0(object, "arrayName");
    row->first_end = SEND0(object, "firstEnd");
    row->start = INT0(object, "identificationOfFirstEnd");
    row->array_id = INT0(object, "arrayID");
    row->overlap_start = table->spec->mode == RB_MOVEMENT_ROUTES ? INT0(object, "overlapArrayStartEndID") : -1;
    if (!row->name || !UINT0(row->name, "length") || !row->first_end || row->start < 0 ||
        !CHAR0(row->first_end, "isEndModel") || SEND0(row->first_end, "document") != table->doc ||
        INT0(row->first_end, "identification") != row->start)
        return 0;
    for (i = 0; i < _countof(g_movement_options); ++i) {
        const RbMovementOption *option = &g_movement_options[i];
        if (!(option->modes & table->spec->mode)) continue;
        if (i == RB_MOVEMENT_RAW_RELEASE_INDEX) {
            const Ivar *distance = g_get_ivar(g_lookup("OTSecurityArray"), "distanceToReleasePoint");
            if (!distance) return 0;
            memcpy(&row->values[i].integer, (const BYTE *)object + distance->offset,
                   sizeof(row->values[i].integer));
        } else {
            row->values[i] = movement_table_value(object, option);
        }
        if (option->type == RB_MOVEMENT_FLOAT && !isfinite(row->values[i].number)) return 0;
    }
    return 1;
}

static int movement_table_same_row(const RbMovementRow *a, const RbMovementRow *b, int compare_array_id)
{
    return a->start == b->start && (!compare_array_id || a->array_id == b->array_id) &&
           movement_table_equal_strings(a->name, b->name);
}

static int movement_table_same_settings(const RbMovementTable *table,
                                        const RbMovementRow *a, const RbMovementRow *b,
                                        int compare_array_id)
{
    unsigned i;
    if (!movement_table_same_row(a, b, compare_array_id) || a->first_end != b->first_end ||
        a->overlap_start != b->overlap_start) return 0;
    for (i = 0; i < _countof(g_movement_options); ++i) {
        const RbMovementOption *option = &g_movement_options[i];
        if ((option->modes & table->spec->mode) &&
            !movement_table_same_value(a->values[i], b->values[i], option->type)) return 0;
    }
    return 1;
}

static void movement_table_fill(const RbMovementTable *table, Id list, signed char selected_only)
{
    ((void (__cdecl *)(Id, Sel, Id, signed char))g_objc_send)(
        table->doc, SEL(table->spec->fill), list, selected_only);
}

static int movement_table_active(const RbMovementTable *table)
{
    return doc_is_live(table->doc) && SEND0(table->app, "currentDocument") == table->doc;
}

static int movement_table_unique_rows(const RbMovementTable *table, Id list)
{
    unsigned i, j, count = UINT0(list, "count");
    RbMovementRow row, previous = {0};
    if (!count || count > RB_MOVEMENT_ROWS) return 0;
    for (i = 0; i < count; ++i) {
        if (!movement_table_read_row(table, AT(list, i), &row)) return 0;
        for (j = 0; j < i; ++j) {
            Id object = AT(list, j);
            previous.start = INT0(object, "identificationOfFirstEnd");
            previous.name = SEND0(object, "arrayName");
            /* Native Cancel matches by name plus first End, without arrayID. */
            if (movement_table_same_row(&row, &previous, 0)) return 0;
        }
    }
    return 1;
}

static int movement_table_can_prepare(RbWorksheetSelectionPlan *plan, Id before,
                                      const RbWorksheetSelectionSpec *filter)
{
    const char *branch = "matched";
    plan->expected = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 16u);
    plan->expected_set = worksheet_selection_make_set();
    plan->expected_ids = worksheet_selection_make_set();
    return UINT0(before, "count") && plan->expected && plan->expected_set && plan->expected_ids &&
           worksheet_selection_plan_filtered(plan, before, filter, &branch) &&
           UINT0(plan->expected, "count");
}

static int movement_table_open(RbMovementTable *table, RbWorksheetSelectionPlan *plan,
                                const RbWorksheetSelectionSpec *filter)
{
    Id selection, scratch;
    unsigned i, j, count;
    RbMovementRow live, duplicate;
    if (!movement_table_ensure_panels(table->inspector) || !movement_table_controls(table) ||
        CHAR0(movement_table_outlet(table->inspector, g_movement_specs[0].panel), "isVisible") ||
        CHAR0(movement_table_outlet(table->inspector, g_movement_specs[1].panel), "isVisible")) return 0;

    worksheet_selection_call(plan->canvas, filter);
    selection = worksheet_selection_snapshot(plan);
    if (!selection || !worksheet_selection_verify(plan, selection) || !UINT0(selection, "count")) return 0;
    scratch = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 16u);
    if (!scratch) return 0;
    movement_table_fill(table, scratch, 1);
    if (!movement_table_unique_rows(table, scratch)) return 0;
    count = UINT0(scratch, "count");
    VOID0(table->rows, "removeAllObjects");
    VOID0(table->selected, "removeAllObjects");
    VOID0(table->copies, "removeAllObjects");
    for (i = 0; i < count; ++i) {
        Id object = AT(scratch, i), clone = SEND0(SEND0(object, "copy"), "autorelease");
        if (!clone || clone == object || !movement_table_read_row(table, object, &live) ||
            !movement_table_read_row(table, clone, &duplicate) ||
            !movement_table_same_row(&live, &duplicate, 0)) return 0;
        /* Route copy omits its description and creates a fresh array ID.
         * The native Cancel code matches only name + first End, so preserve
         * the copied field values explicitly without modifying the live row. */
        for (j = 0; j < _countof(g_movement_options); ++j) {
            const RbMovementOption *option = &g_movement_options[j];
            if ((option->modes & table->spec->mode) &&
                !movement_table_same_value(live.values[j], duplicate.values[j], option->type))
                movement_table_set_value(clone, option, live.values[j]);
        }
        if (!movement_table_read_row(table, clone, &duplicate) ||
            !movement_table_same_settings(table, &live, &duplicate, 0)) return 0;
        VOID1(table->rows, "addObject:", object);
        VOID1(table->copies, "addObject:", clone);
    }
    if (!movement_table_set_int(table->inspector, table->spec->row, -1) ||
        !movement_table_set_int(table->inspector, table->spec->column, -1)) return 0;
    VOID0(table->inspector, table->spec->sort);
    VOID0(table->table, "reloadData");
    VOID1(table->table, "deselectAll:", table->inspector);
    VOID0(table->inspector, table->spec->put);
    if (INT0(table->table, "numberOfRows") != (int)count ||
        !movement_table_active(table) || !movement_table_unique_rows(table, table->rows)) return 0;
    VOID1(table->panel, "orderFront:", table->inspector);
    return CHAR0(table->panel, "isVisible") != 0 && movement_table_active(table);
}

static int movement_table_document_members(const RbMovementTable *table)
{
    unsigned i, count = UINT0(table->rows, "count");
    Id full = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    if (!full || !count || count > RB_MOVEMENT_ROWS) return 0;
    movement_table_fill(table, full, 0);
    for (i = 0; i < count; ++i)
        if (!CHAR1(full, "containsObject:", AT(table->rows, i))) return 0;
    return 1;
}

static int movement_table_locate_request(const RbMovementTable *table, const RbJsonValue *rows,
                                          unsigned char requested[RB_MOVEMENT_ROWS])
{
    unsigned i, j, count = UINT0(table->rows, "count");
    if (!rows || rows->type != RB_JSON_ARRAY || !rows->count || rows->count > count) return 0;
    for (i = 0; i < rows->count; ++i) {
        const RbJsonValue *row = rows->items[i];
        const char *name = rb_json_as_string(rb_json_get(row, "name"));
        char ansi[RB_MAX_NAME_LEN + 1];
        int start, array_id;
        unsigned match = count;
        Id label;
        if (!row || row->type != RB_JSON_OBJECT || row->count != 3u ||
            !name || !utf8_to_ansi_text(name, ansi, sizeof(ansi)) || !ansi[0] ||
            !rb_json_as_int(rb_json_get(row, "start_end_id"), &start) || start < 0 ||
            !rb_json_as_int(rb_json_get(row, "array_id"), &array_id) ||
            !(label = make_nsstring_ansi(ansi))) return 0;
        for (j = 0; j < count; ++j) {
            Id object = AT(table->rows, j);
            if (INT0(object, "identificationOfFirstEnd") == start && INT0(object, "arrayID") == array_id &&
                movement_table_equal_strings(SEND0(object, "arrayName"), label)) {
                if (match != count) return 0;
                match = j;
            }
        }
        if (match == count || requested[match]) return 0;
        requested[match] = 1;
    }
    return 1;
}

static int movement_table_changes(const RbMovementTable *table, const RbJsonValue *json,
                                   RbMovementValue values[_countof(g_movement_options)], unsigned *mask)
{
    unsigned i, provided = 0;
    *mask = 0u;
    if (!json || json->type != RB_JSON_OBJECT || !json->count) return 0;
    for (i = 0; i < _countof(g_movement_options); ++i) {
        const RbMovementOption *option = &g_movement_options[i];
        const RbJsonValue *input = rb_json_get(json, option->input);
        RbMovementValue *value = &values[i];
        if (!input) continue;
        if (!(option->modes & table->spec->mode)) return 0;
        if (option->type == RB_MOVEMENT_INTEGER) {
            if (!rb_json_as_int(input, &value->integer) || value->integer < 0) return 0;
        } else if (option->type == RB_MOVEMENT_FLOAT) {
            double number;
            if (!rb_json_as_double(input, &number) || !isfinite(number) ||
                number < 0.0 || number > FLT_MAX ||
                (table->spec->mode == RB_MOVEMENT_SHUNTING && (float)number <= 0.0f)) return 0;
            value->number = (float)number;
        } else if (option->type == RB_MOVEMENT_BOOLEAN) {
            if (!rb_json_as_bool(input, &value->integer)) return 0;
        } else if (option->type == RB_MOVEMENT_CLEAR) {
            int clear;
            if (!rb_json_as_bool(input, &clear) || !clear || !(value->string = make_nsstring_ansi(""))) return 0;
        } else {
            char ansi[RB_MAX_NAME_LEN + 1];
            const char *text = rb_json_as_string(input);
            if (!text || !utf8_to_ansi_text(text, ansi, sizeof(ansi)) ||
                !(value->string = make_nsstring_ansi(ansi))) return 0;
        }
        ++provided;
        *mask |= 1u << i;
    }
    return json->count == provided;
}

static int movement_table_projection(const RbMovementTable *table, RbMovementRow *projected,
                                      unsigned mask, const RbMovementValue *values, int cancel,
                                      unsigned *skipped)
{
    unsigned i, found = 0, count = UINT0(table->copies, "count");
    if (cancel) {
        for (i = 0; i < count; ++i) {
            RbMovementRow base;
            if (!movement_table_read_row(table, AT(table->copies, i), &base)) return 0;
            if (!movement_table_same_row(projected, &base, 0)) continue;
            if (found++ || projected->overlap_start != base.overlap_start) return 0;
            memcpy(projected->values, base.values, sizeof(projected->values));
        }
        return found == 1u;
    }
    for (i = 0; i < _countof(g_movement_options); ++i) {
        const RbMovementOption *option = &g_movement_options[i];
        if (!(mask & (1u << i))) continue;
        if (!strcmp(option->input, "reservation_distance_m") && !projected->values[RB_MOVEMENT_USE_RESERVATION_INDEX].integer) {
            /* Original Take Values gates reservation distance alone on its checkbox. */
            ++*skipped;
            continue;
        }
        projected->values[i] = values[i];
    }
    return 1;
}

static int movement_table_edit(const RbMovementTable *table, const unsigned char requested[RB_MOVEMENT_ROWS],
                                unsigned mask, const RbMovementValue *values, int cancel, unsigned *skipped)
{
    unsigned i, j, count = UINT0(table->rows, "count");
    RbMovementRow expected_rows[RB_MOVEMENT_ROWS], current;
    if (count > RB_MOVEMENT_ROWS || count != UINT0(table->copies, "count")) return 0;
    for (i = 0; i < count; ++i) {
        RbMovementRow *expected = &expected_rows[i];
        if (!movement_table_read_row(table, AT(table->rows, i), expected)) return 0;
        if ((cancel || requested[i]) && !movement_table_projection(table, expected, mask, values, cancel, skipped))
            return 0;
    }
    for (i = 0; i < count; ++i) {
        if (!cancel && !requested[i]) continue;
        if (!movement_table_read_row(table, AT(table->rows, i), &current) ||
            current.object != expected_rows[i].object) return 0;
        for (j = 0; j < _countof(g_movement_options); ++j) {
            const RbMovementOption *option = &g_movement_options[j];
            if (!(option->modes & table->spec->mode)) continue;
            if (!movement_table_same_value(current.values[j], expected_rows[i].values[j], option->type))
                movement_table_set_value(current.object, option, expected_rows[i].values[j]);
        }
    }
    for (i = 0; i < count; ++i) {
        if (!movement_table_read_row(table, AT(table->rows, i), &current) ||
            current.object != expected_rows[i].object ||
            !movement_table_same_settings(table, &expected_rows[i], &current, 1)) return 0;
    }
    VOID0(table->table, "reloadData");
    VOID0(table->inspector, table->spec->put);
    return movement_table_active(table);
}

static int movement_table_write_rows(RbJsonBuf *out, const RbMovementTable *table)
{
    unsigned i, j, count = UINT0(table->rows, "count");
    char text[RB_MAX_PATH_LEN];
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        RbMovementRow row;
        if (!movement_table_read_row(table, AT(table->rows, i), &row)) return 0;
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        read_nsstring_utf8(row.name, text, sizeof(text));
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, text);
        rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, row.array_id);
        rb_jbuf_key(out, "start_end_id", 1); rb_jbuf_int(out, row.start);
        if (table->spec->mode == RB_MOVEMENT_ROUTES) {
            rb_jbuf_key(out, "overlap_start_end_id", 1); rb_jbuf_int(out, row.overlap_start);
            rb_jbuf_key(out, "effective_release_distance_m", 1);
            rb_jbuf_int(out, INT0(row.object, "distanceToReleasePoint"));
        }
        for (j = 0; j < _countof(g_movement_options); ++j) {
            const RbMovementOption *option = &g_movement_options[j];
            if (!(option->modes & table->spec->mode)) continue;
            rb_jbuf_key(out, option->key, 1);
            if (option->type == RB_MOVEMENT_FLOAT) rb_jbuf_double(out, row.values[j].number);
            else if (option->type == RB_MOVEMENT_INTEGER) rb_jbuf_int(out, row.values[j].integer);
            else if (option->type == RB_MOVEMENT_BOOLEAN) rb_jbuf_bool(out, row.values[j].integer);
            else if (!row.values[j].string) rb_jbuf_null(out);
            else {
                read_nsstring_utf8(row.values[j].string, text, sizeof(text));
                rb_jbuf_str(out, text);
            }
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    return 1;
}

static void handle_native_movement_table(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *selection_ids = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *rows = rb_json_get(ctx->params, "rows");
    const RbJsonValue *changes = rb_json_get(ctx->params, "changes");
    unsigned char requested[RB_MOVEMENT_ROWS] = {0};
    RbMovementValue values[_countof(g_movement_options)] = {0};
    RbWorksheetSelectionPlan plan = {0};
    RbMovementTable table = {0};
    const RbWorksheetSelectionSpec *filter;
    RbDocSlot *slot;
    Id before, after, simulation;
    unsigned mask = 0u, skipped = 0u;
    int opening, viewing, apply, accept, cancel, dirty;
    char code[64], message[192];

    table.spec = movement_table_spec(rb_json_as_string(rb_json_get(ctx->params, "kind")));
    if (!ctx->params || !action || !table.spec) goto invalid;
    opening = !strcmp(action, "open");
    viewing = !strcmp(action, "inspect");
    apply = !strcmp(action, "apply");
    accept = !strcmp(action, "accept");
    cancel = !strcmp(action, "cancel");
    if (!(opening || viewing || apply || accept || cancel) || apply != (rows != NULL) ||
        apply != (changes != NULL) ||
        ctx->params->count != 3u + (selection_ids != NULL) + (rows != NULL) + (changes != NULL))
        goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    table.doc = (Id)slot->doc_ptr;
    table.app = get_controller();
    table.inspector = table.app ? SEND0(table.app, "getRouteInspector") : NULL;
    plan.doc = table.doc;
    plan.canvas = SEND0(table.doc, "documentView");
    if (!table.app || !movement_table_active(&table) ||
        !observe_exact_class(table.inspector, g_lookup("OTRouteInspector")) ||
        !observe_exact_class(plan.canvas, g_lookup("OTDocView")) ||
        SEND0(table.app, "currentDocView") != plan.canvas) goto unavailable;
    simulation = active_simulation();
    if (simulation && (!observe_exact_class(simulation, g_lookup("OTSim")) || observe_state(simulation) != 0))
        goto unavailable;
    plan.views = SEND0(plan.canvas, "graphicViews");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = g_lookup("OTGraphicModel");
    if (!plan.views || !plan.view_class || !plan.model_class ||
        UINT0(plan.views, "count") > RB_SELECTION_MAX_CANVAS_VIEWS) goto unavailable;
    before = worksheet_selection_snapshot(&plan);
    if (!before || !worksheet_selection_matches_input(before, selection_ids)) goto selection_changed;
    dirty = CHAR0(table.doc, "isDirty") != 0;
    if (opening) {
        filter = worksheet_selection_spec(table.spec->filter);
        if (!filter || !CHAR0(table.app, "isLicensed")) goto unavailable;
        if (g_owned_movement_table.panel) {
            if (CHAR0(g_owned_movement_table.panel, "isVisible")) goto unavailable;
            VOID0(g_owned_movement_table.panel, "release");
            memset(&g_owned_movement_table, 0, sizeof(g_owned_movement_table));
        }
        if (!movement_table_can_prepare(&plan, before, filter)) goto selection_changed;
        if (!movement_table_open(&table, &plan, filter)) goto mismatch;
        g_owned_movement_table.handle = slot->handle_id;
        g_owned_movement_table.epoch = slot->doc_epoch;
        g_owned_movement_table.inspector = table.inspector;
        g_owned_movement_table.panel = SEND0(table.panel, "retain");
        if (!g_owned_movement_table.panel) goto mismatch;
    } else {
        if (!movement_table_controls(&table) || g_owned_movement_table.handle != slot->handle_id ||
            g_owned_movement_table.epoch != slot->doc_epoch || g_owned_movement_table.inspector != table.inspector ||
            g_owned_movement_table.panel != table.panel || !CHAR0(table.panel, "isVisible") ||
            !movement_table_unique_rows(&table, table.rows) || !movement_table_document_members(&table))
            goto unavailable;
        if (apply && (!movement_table_locate_request(&table, rows, requested) ||
                      !movement_table_changes(&table, changes, values, &mask))) goto invalid;
        if ((apply || cancel) && !movement_table_edit(&table, requested, mask, values, cancel, &skipped))
            goto mismatch;
        if (accept || cancel) {
            if (UINT0(table.selected, "count") == 1u) {
                Id highlighted = AT(table.selected, 0);
                if (!CHAR1(table.rows, "containsObject:", highlighted)) goto mismatch;
                ((void (__cdecl *)(Id, Sel, int, Id))g_objc_send)(highlighted, SEL("setShowState::"), 1, NULL);
            }
            if (accept) VOID0(table.doc, "dirty");
            VOID1(table.table, "deselectAll:", table.inspector);
            VOID0(table.selected, "removeAllObjects");
            VOID1(table.panel, "orderOut:", table.inspector);
            if (CHAR0(table.panel, "isVisible")) goto mismatch;
            VOID0(g_owned_movement_table.panel, "release");
            memset(&g_owned_movement_table, 0, sizeof(g_owned_movement_table));
        }
    }
    after = worksheet_selection_snapshot(&plan);
    if (!after || !movement_table_active(&table) ||
        (CHAR0(table.doc, "isDirty") != 0) != (accept ? 1 : dirty) ||
        (!opening && !CHAR1(before, "isEqualToArray:", after))) goto mismatch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "kind", 1); rb_jbuf_str(&ctx->response, table.spec->kind);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "panel_visible", 1); rb_jbuf_bool(&ctx->response, CHAR0(table.panel, "isVisible") != 0);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, CHAR0(table.doc, "isDirty") != 0);
    rb_jbuf_key(&ctx->response, "reservation_distance_rows_skipped", 1); rb_jbuf_uint(&ctx->response, skipped);
    rb_jbuf_key(&ctx->response, "before_selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "after_selected_graphic_ids", 1); worksheet_selection_write_ids(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "rows", 1);
    if (!movement_table_write_rows(&ctx->response, &table)) goto mismatch;
    end_ok_json(&ctx->response);
    return;

selection_changed:
    write_error_json(&ctx->response, ctx->id_val, "MOVEMENT_TABLE_SELECTION_CHANGED",
                     "The active ordered selection does not contain the requested movement endpoint scope");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Select a fixed movement table, action and typed changes for exact native row identities");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "MOVEMENT_TABLE_UNAVAILABLE",
                     "The exact active worksheet and the requested owned original panel are required");
    return;
mismatch:
    rb_jbuf_free(&ctx->response);
    write_error_json(&ctx->response, ctx->id_val, "MOVEMENT_TABLE_READBACK_MISMATCH",
                     "The original selected panel, row identity, movement values or document state differed");
}
