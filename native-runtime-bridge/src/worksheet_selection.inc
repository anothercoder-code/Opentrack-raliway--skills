/* Edit > Select Same and Subselect. Use the original canvas callbacks and
 * verify their transient selection against the native view/model rules. */
#define RB_SELECTION_MAX_CANVAS_VIEWS 100000u
#define RB_SELECTION_MAX_IDS 16384u
#define RB_SELECTION_MAX_SPEED_ROWS 1023u
#define RB_SELECTION_SPEED_COUNT_BASE (RB_SELECTION_MAX_SPEED_ROWS + 1u)

typedef enum {
    RB_SELECTION_GRADIENT, RB_SELECTION_RADIUS, RB_SELECTION_SPEED, RB_SELECTION_NAME,
    RB_SELECTION_TYPE, RB_SELECTION_END_PAIR, RB_SELECTION_MAIN_TYPE, RB_SELECTION_MAIN_DISTANT,
    RB_SELECTION_WHOLE_CANVAS
} RbSelectionMode;

typedef struct {
    const char *kind;
    const char *action;
    const char *view_predicate;
    const char *model_predicate;
    RbSelectionMode mode;
    int argument;
} RbWorksheetSelectionSpec;

static const RbWorksheetSelectionSpec g_worksheet_selection_specs[] = {
    {"same_gradient", "selectSameGradient:", NULL, "gradient", RB_SELECTION_GRADIENT, 0},
    {"same_radius", "selectSameRadius:", NULL, "radius", RB_SELECTION_RADIUS, 0},
    {"same_speed", "selectSameSpeed:", NULL, NULL, RB_SELECTION_SPEED, 0},
    {"same_line_name", "selectSameLineNamesSelectVertices:", NULL, "sameLineName:", RB_SELECTION_NAME, 0},
    {"same_line_name_with_vertices", "selectSameLineNamesSelectVertices:", NULL, "sameLineName:", RB_SELECTION_NAME, 1},
    {"same_track_name", "selectSameTrackNamesSelectVertices:", NULL, "sameTrackName:", RB_SELECTION_NAME, 0},
    {"same_track_name_with_vertices", "selectSameTrackNamesSelectVertices:", NULL, "sameTrackName:", RB_SELECTION_NAME, 1},
    {"same_line_track_name", "selectSameLineAndTrackNamesSelectVertices:", NULL, "sameLineNameAndTrackName:", RB_SELECTION_NAME, 0},
    {"same_line_track_name_with_vertices", "selectSameLineAndTrackNamesSelectVertices:", NULL, "sameLineNameAndTrackName:", RB_SELECTION_NAME, 1},
    {"edge_kilometre_conflict", "selectEdgesWithKilometrePointConflict:", "isEdgeView",
     "hasKilometrePointConflict", RB_SELECTION_WHOLE_CANVAS, 0},
    {"edges", "subselectEdges:", "isEdgeView", NULL, RB_SELECTION_TYPE, 0},
    {"vertices", "subselectVertices:", "isEndView", NULL, RB_SELECTION_TYPE, 0},
    {"routes", "subselectVerticesWithRoutes:", "isEndView", "hasRoutes", RB_SELECTION_END_PAIR, 1},
    {"shuntings", "subselectVerticesWithShuntings:", "isEndView", "hasShuntings", RB_SELECTION_END_PAIR, 1},
    {"switches", "subselectSwitches:", "isEndView", "isSwitch", RB_SELECTION_END_PAIR, 0},
    {"signals", "subselectSignals:", "isSignalView", NULL, RB_SELECTION_TYPE, 0},
    {"main_signals", "subselectMainSignals:", "isSignalView", "isMainSignal", RB_SELECTION_TYPE, 0},
    {"home_signals", "subselectMainSignalsOfMainSignalType:", "isSignalView", "isMainSignal", RB_SELECTION_MAIN_TYPE, 2},
    {"block_signals", "subselectMainSignalsOfMainSignalType:", "isSignalView", "isMainSignal", RB_SELECTION_MAIN_TYPE, 3},
    {"exit_signals", "subselectMainSignalsOfMainSignalType:", "isSignalView", "isMainSignal", RB_SELECTION_MAIN_TYPE, 4},
    {"main_distant_signals", "subselectMainDistantSignals:", "isSignalView", NULL, RB_SELECTION_MAIN_DISTANT, 0},
    {"distant_signals", "subselectDistantSignals:", "isSignalView", "isDistantSignal", RB_SELECTION_TYPE, 0},
    {"shunting_signals", "subselectShuntingSignals:", "isSignalView", "isShuntingSignal", RB_SELECTION_TYPE, 0},
    {"virtual_signals", "subselectVirtualSignals:", "isSignalView", "isVirtual", RB_SELECTION_TYPE, 0},
    {"balises", "subselectBalises:", "isSignalView", "isBalise", RB_SELECTION_TYPE, 0},
    {"stations", "subselectStations:", "isStationView", NULL, RB_SELECTION_TYPE, 0},
    {"instruments", "subselectInstruments:", "isInstrumentView", NULL, RB_SELECTION_TYPE, 0},
    {"graphics", "subselectGraphics:", "isResizeView", NULL, RB_SELECTION_TYPE, 0},
    {"images", "subselectImages:", "isPictureView", NULL, RB_SELECTION_TYPE, 0},
    {"labels", "subselectLabels:", "isLabelView", NULL, RB_SELECTION_TYPE, 0},
    {"temporary_labels", "subselectTempLabels:", "isLabelView", "isTemporaryLabel", RB_SELECTION_TYPE, 0},
};

typedef struct {
    Id doc;
    Id canvas;
    Id views;
    Id view_class;
    Id model_class;
    Id expected;
    Id expected_set;
    Id expected_ids;
} RbWorksheetSelectionPlan;

typedef struct {
    Id anchor;
    Id keys;
    Id dictionary;
    Id packed_counts;
    unsigned initial_keys;
    unsigned initial_rows;
    unsigned added;
} RbWorksheetSelectionSpeed;

static const RbWorksheetSelectionSpec *worksheet_selection_spec(const char *kind)
{
    unsigned index;
    if (!kind) return NULL;
    for (index = 0; index < _countof(g_worksheet_selection_specs); ++index) {
        if (!strcmp(kind, g_worksheet_selection_specs[index].kind))
            return &g_worksheet_selection_specs[index];
    }
    return NULL;
}

static Id worksheet_selection_make_set(void)
{
    Class set_class = g_lookup("NSMutableSet");
    Id set = set_class ? SEND0(SEND0(set_class, "alloc"), "init") : NULL;
    return set ? SEND0(set, "autorelease") : NULL;
}

static int worksheet_selection_view_id(const RbWorksheetSelectionPlan *plan, Id view, int *id)
{
    Id model;
    if (!view || !CHAR1(view, "isKindOfClass:", plan->view_class) ||
        SEND0(view, "superview") != plan->canvas) return 0;
    model = SEND0(view, "graphicModel");
    if (!model || !CHAR1(model, "isKindOfClass:", plan->model_class) ||
        SEND0(model, "document") != plan->doc || SEND0(model, "graphicView") != view) return 0;
    *id = INT0(model, "identification");
    return *id >= 0;
}

static Id worksheet_selection_snapshot(const RbWorksheetSelectionPlan *plan)
{
    Id list = SEND0(plan->canvas, "selectedGraphicViews");
    Id ids, snapshot;
    unsigned index, count;
    if (!list || (count = UINT0(list, "count")) > RB_SELECTION_MAX_IDS) return NULL;
    ids = worksheet_selection_make_set();
    snapshot = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    if (!ids || !snapshot) return NULL;
    for (index = 0; index < count; ++index) {
        Id view = AT(list, index), key;
        int id;
        if (!worksheet_selection_view_id(plan, view, &id) || !CHAR0(view, "isSelected"))
            return NULL;
        key = SEND_UINT(g_lookup("NSNumber"), "numberWithInt:", (unsigned)id);
        if (!key || CHAR1(ids, "containsObject:", key)) return NULL;
        VOID1(ids, "addObject:", key);
        VOID1(snapshot, "addObject:", view);
    }
    return snapshot;
}

static int worksheet_selection_matches_input(Id before, const RbJsonValue *expected)
{
    unsigned index, count = UINT0(before, "count");
    if (!expected) return 1;
    if (expected->type != RB_JSON_ARRAY || expected->count != count) return 0;
    for (index = 0; index < count; ++index) {
        int id;
        Id model = SEND0(AT(before, index), "graphicModel");
        if (!rb_json_as_int(expected->items[index], &id) || id != INT0(model, "identification"))
            return 0;
    }
    return 1;
}

static int worksheet_selection_add(RbWorksheetSelectionPlan *plan, Id view)
{
    Id key;
    int id;
    if (view && CHAR1(plan->expected_set, "containsObject:", view)) return 1;
    if (!worksheet_selection_view_id(plan, view, &id) ||
        UINT0(plan->expected, "count") >= RB_SELECTION_MAX_IDS) return 0;
    key = SEND_UINT(g_lookup("NSNumber"), "numberWithInt:", (unsigned)id);
    if (!key || CHAR1(plan->expected_ids, "containsObject:", key)) return 0;
    VOID1(plan->expected_ids, "addObject:", key);
    VOID1(plan->expected_set, "addObject:", view);
    VOID1(plan->expected, "addObject:", view);
    return 1;
}

static int worksheet_selection_add_model(RbWorksheetSelectionPlan *plan, Id model)
{
    Id view = model ? SEND0(model, "graphicView") : NULL;
    /* Original select sends to nil for a missing model or view. */
    return !view || worksheet_selection_add(plan, view);
}

static int worksheet_selection_add_attached(RbWorksheetSelectionPlan *plan)
{
    unsigned index;
    /* Selecting an End selects its paired End and attached items via OTEndView.
     * Edge selection only invalidates endpoints, so it never expands further. */
    for (index = 0; index < UINT0(plan->expected, "count"); ++index) {
        Id view = AT(plan->expected, index);
        Id model;
        if (!CHAR0(view, "isEndView")) continue;
        model = SEND0(view, "graphicModel");
        if (!worksheet_selection_add_model(plan, SEND0(model, "related")) ||
            !worksheet_selection_add_model(plan, SEND0(model, "getSignal")) ||
            !worksheet_selection_add_model(plan, SEND0(model, "getFirstEdge")) ||
            !worksheet_selection_add_model(plan, SEND0(model, "getSecondEdge")) ||
            !worksheet_selection_add_model(plan, SEND0(model, "measuringInstrument"))) return 0;
    }
    return 1;
}

static int worksheet_selection_speed_counts(Id edge, unsigned *keys, unsigned *rows)
{
    Id key_list = SEND0(edge, "speedKeys");
    Id dictionary = SEND0(edge, "speedDict");
    *keys = key_list ? UINT0(key_list, "count") : 0u;
    *rows = dictionary ? UINT0(dictionary, "count") : 0u;
    return *keys <= *rows && *rows <= RB_SELECTION_MAX_SPEED_ROWS;
}

static int worksheet_selection_capture_speed_counts(Id views, RbWorksheetSelectionSpeed *speed)
{
    unsigned index, count = UINT0(views, "count");
    speed->packed_counts = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    if (!speed->packed_counts) return 0;
    for (index = 0; index < count; ++index) {
        Id view = AT(views, index), entry;
        unsigned keys = 0, rows = 0;
        if (CHAR0(view, "isEdgeView") &&
            !worksheet_selection_speed_counts(SEND0(view, "graphicModel"), &keys, &rows)) return 0;
        entry = SEND_UINT(g_lookup("NSNumber"), "numberWithInt:", keys * RB_SELECTION_SPEED_COUNT_BASE + rows);
        if (!entry) return 0;
        VOID1(speed->packed_counts, "addObject:", entry);
    }
    return 1;
}

static int worksheet_selection_read_anchor_speed(RbWorksheetSelectionSpeed *speed, unsigned index,
                                                 int reverse, int *value)
{
    if (index < speed->initial_rows) {
        *value = INT_INT(speed->anchor, reverse ? "speed21AtIndex:" : "speed12AtIndex:", (int)index);
        return 1;
    }
    if (index == speed->initial_rows + speed->added) {
        Class dictionary_class, array_class;
        Id key;
        char ordinal[16];
        /* The forward getter is evaluated first. At exactly count, stock adds
         * a 200/200 row and its decimal index key, without setting dirty. */
        if (reverse || index >= RB_SELECTION_MAX_SPEED_ROWS || !speed->dictionary || !speed->keys)
            return 0;
        dictionary_class = g_lookup("NSMutableDictionary");
        array_class = g_lookup("NSMutableArray");
        if (!dictionary_class || !array_class ||
            !CHAR1(speed->dictionary, "isKindOfClass:", dictionary_class) ||
            !CHAR1(speed->keys, "isKindOfClass:", array_class)) return 0;
        _snprintf_s(ordinal, sizeof(ordinal), _TRUNCATE, "%u", index);
        key = make_nsstring_ansi(ordinal);
        if (!key || SEND1(speed->dictionary, "objectForKey:", key)) return 0;
        ++speed->added;
    } else if (index > speed->initial_rows + speed->added) {
        return 0;
    }
    *value = 200;
    return 1;
}

static int worksheet_selection_same_speed(Id edge, RbWorksheetSelectionSpeed *speed, int *matches)
{
    unsigned count, rows, index;
    if (edge == speed->anchor) {
        /* Valid initial tables have keys <= rows. Predicted rows append to
         * both collections, so the anchor cannot mutate on self-comparison. */
        *matches = 1;
        return 1;
    }
    if (!worksheet_selection_speed_counts(edge, &count, &rows)) return 0;
    *matches = 0;
    for (index = 0; index < count; ++index) {
        int value;
        if (!worksheet_selection_read_anchor_speed(speed, index, 0, &value)) return 0;
        if (INT_INT(edge, "speed12AtIndex:", (int)index) != value) return 1;
        if (!worksheet_selection_read_anchor_speed(speed, index, 1, &value)) return 0;
        if (INT_INT(edge, "speed21AtIndex:", (int)index) != value) return 1;
    }
    *matches = 1;
    return 1;
}

static int worksheet_selection_speed_can_append(Id views, const RbWorksheetSelectionSpeed *speed)
{
    unsigned index, count = UINT0(views, "count");
    if (!speed->added) return 1;
    for (index = 0; index < count; ++index) {
        Id view = AT(views, index), edge;
        if (!CHAR0(view, "isEdgeView")) continue;
        edge = SEND0(view, "graphicModel");
        if (edge != speed->anchor &&
            (SEND0(edge, "speedKeys") == speed->keys || SEND0(edge, "speedDict") == speed->dictionary))
            return 0;
    }
    return 1;
}

static int worksheet_selection_verify_speed(Id views, const RbWorksheetSelectionSpeed *speed)
{
    unsigned index, count = UINT0(views, "count");
    if (UINT0(speed->packed_counts, "count") != count ||
        SEND0(speed->anchor, "speedKeys") != speed->keys ||
        SEND0(speed->anchor, "speedDict") != speed->dictionary) return 0;
    for (index = 0; index < count; ++index) {
        Id view = AT(views, index), edge;
        unsigned keys, rows, packed, added;
        if (!CHAR0(view, "isEdgeView")) continue;
        edge = SEND0(view, "graphicModel");
        packed = UINT0(AT(speed->packed_counts, index), "unsignedIntValue");
        added = edge == speed->anchor ? speed->added : 0u;
        if (!worksheet_selection_speed_counts(edge, &keys, &rows) ||
            keys != packed / RB_SELECTION_SPEED_COUNT_BASE + added ||
            rows != packed % RB_SELECTION_SPEED_COUNT_BASE + added) return 0;
    }
    for (index = speed->initial_rows; index < speed->initial_rows + speed->added; ++index) {
        if (INT_INT(speed->anchor, "speed12AtIndex:", (int)index) != 200 ||
            INT_INT(speed->anchor, "speed21AtIndex:", (int)index) != 200) return 0;
    }
    return 1;
}

static int worksheet_selection_same_edge(Id edge, Id anchor, const RbWorksheetSelectionSpec *spec,
                                         RbWorksheetSelectionSpeed *speed, int *matches)
{
    if (spec->mode == RB_SELECTION_SPEED) return worksheet_selection_same_speed(edge, speed, matches);
    if (spec->mode == RB_SELECTION_NAME) {
        *matches = CHAR1(edge, spec->model_predicate, anchor) != 0;
    } else {
        float value = FLOAT0(edge, spec->model_predicate);
        float reference = FLOAT0(anchor, spec->model_predicate);
        *matches = value == reference;
    }
    return 1;
}

static int worksheet_selection_plan_expanded(RbWorksheetSelectionPlan *plan, Id before,
                                             const RbWorksheetSelectionSpec *spec,
                                             RbWorksheetSelectionSpeed *speed, const char **branch)
{
    unsigned index = UINT0(before, "count");
    Id anchor = NULL;
    int seed_values_match = 1;
    while (index) {
        Id view = AT(before, --index), edge;
        int matches;
        if (!CHAR0(view, "isEdgeView")) continue;
        edge = SEND0(view, "graphicModel");
        if (!anchor) {
            anchor = edge;
            if (spec->mode == RB_SELECTION_SPEED) {
                speed->anchor = anchor;
                speed->keys = SEND0(anchor, "speedKeys");
                speed->dictionary = SEND0(anchor, "speedDict");
                if (!worksheet_selection_speed_counts(anchor, &speed->initial_keys, &speed->initial_rows) ||
                    !worksheet_selection_capture_speed_counts(plan->views, speed)) return 0;
            }
        }
        if (!worksheet_selection_same_edge(edge, anchor, spec, speed, &matches)) return 0;
        if (!matches) seed_values_match = 0;
    }
    if (!anchor || !seed_values_match) {
        *branch = anchor ? "mixed_seed_edges" : "no_seed_edge";
        for (index = 0; index < UINT0(before, "count"); ++index) {
            if (!worksheet_selection_add(plan, AT(before, index))) return 0;
        }
        return 1;
    }
    index = UINT0(plan->views, "count");
    while (index) {
        Id view = AT(plan->views, --index), edge;
        int matches;
        if (!CHAR0(view, "isEdgeView")) continue;
        edge = SEND0(view, "graphicModel");
        if (!worksheet_selection_same_edge(edge, anchor, spec, speed, &matches)) return 0;
        if (!matches) continue;
        if (!worksheet_selection_add(plan, view)) return 0;
        if (spec->mode == RB_SELECTION_NAME && spec->argument &&
            (!worksheet_selection_add_model(plan, SEND0(edge, "end1")) ||
             !worksheet_selection_add_model(plan, SEND0(edge, "end2")))) return 0;
    }
    return worksheet_selection_add_attached(plan);
}

static int worksheet_selection_type_matches(Id view, const RbWorksheetSelectionSpec *spec)
{
    Id model;
    if (!CHAR0(view, spec->view_predicate)) return 0;
    model = SEND0(view, "graphicModel");
    switch (spec->mode) {
    case RB_SELECTION_MAIN_TYPE:
        return CHAR0(model, "isMainSignal") && INT0(model, "mainSignalType") == spec->argument;
    case RB_SELECTION_MAIN_DISTANT:
        return CHAR0(model, "isDistantSignal") && CHAR0(model, "isMainSignal");
    case RB_SELECTION_END_PAIR: {
        Id related = SEND0(model, "related");
        if (spec->argument && (CHAR0(model, "isConnModel") || (related && CHAR0(related, "isConnModel"))))
            return 0;
        return CHAR0(model, spec->model_predicate) || (related && CHAR0(related, spec->model_predicate));
    }
    default:
        return !spec->model_predicate || CHAR0(model, spec->model_predicate);
    }
}

static int worksheet_selection_plan_filtered(RbWorksheetSelectionPlan *plan, Id before,
                                             const RbWorksheetSelectionSpec *spec, const char **branch)
{
    Id source = before;
    unsigned index;
    if (spec->mode == RB_SELECTION_WHOLE_CANVAS) {
        source = plan->views;
        *branch = "filtered_whole_canvas";
    } else if (spec->mode == RB_SELECTION_END_PAIR && spec->argument && !UINT0(before, "count")) {
        /* The original Routes and Shuntings actions select all when sList is
         * empty. Include that initial selection's End attachments before
         * applying the filter, exactly as in the original view. */
        RbWorksheetSelectionPlan all = *plan;
        all.expected = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 16u);
        all.expected_set = worksheet_selection_make_set();
        all.expected_ids = worksheet_selection_make_set();
        if (!all.expected || !all.expected_set || !all.expected_ids) return 0;
        for (index = 0; index < UINT0(plan->views, "count"); ++index) {
            if (!worksheet_selection_add(&all, AT(plan->views, index))) return 0;
        }
        if (!worksheet_selection_add_attached(&all)) return 0;
        source = all.expected;
        *branch = "filtered_whole_canvas";
    }
    index = UINT0(source, "count");
    while (index) {
        Id view = AT(source, --index);
        if (worksheet_selection_type_matches(view, spec) && !worksheet_selection_add(plan, view))
            return 0;
    }
    return worksheet_selection_add_attached(plan);
}

static void worksheet_selection_call(Id canvas, const RbWorksheetSelectionSpec *spec)
{
    if (spec->mode == RB_SELECTION_NAME) {
        VOID_CHAR(canvas, spec->action, (signed char)spec->argument);
    } else if (spec->mode == RB_SELECTION_MAIN_TYPE) {
        VOID_INT(canvas, spec->action, spec->argument);
    } else {
        VOID1(canvas, spec->action, NULL);
    }
}

static int worksheet_selection_verify(const RbWorksheetSelectionPlan *plan, Id selected)
{
    unsigned index, count = UINT0(selected, "count");
    if (count != UINT0(plan->expected, "count")) return 0;
    for (index = 0; index < count; ++index) {
        if (!CHAR1(plan->expected_set, "containsObject:", AT(selected, index))) return 0;
    }
    count = UINT0(plan->views, "count");
    for (index = 0; index < count; ++index) {
        Id view = AT(plan->views, index);
        if ((CHAR0(view, "isSelected") != 0) !=
            (CHAR1(plan->expected_set, "containsObject:", view) != 0)) return 0;
    }
    return 1;
}

static void worksheet_selection_write_ids(RbJsonBuf *out, Id list)
{
    unsigned index, count = UINT0(list, "count");
    rb_jbuf_char(out, '[');
    for (index = 0; index < count; ++index) {
        if (index) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, INT0(SEND0(AT(list, index), "graphicModel"), "identification"));
    }
    rb_jbuf_char(out, ']');
}

static void handle_worksheet_selection(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *kind = rb_json_as_string(rb_json_get(ctx->params, "kind"));
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbWorksheetSelectionSpec *spec = worksheet_selection_spec(kind);
    const char *branch = "matched";
    RbWorksheetSelectionPlan plan = {0};
    RbWorksheetSelectionSpeed speed = {0};
    char code[64], message[160];
    RbDocSlot *slot;
    Id app, before, after, graphics;
    unsigned view_count, graphic_count;
    int apply, dirty, topology_dirty;
    if (!ctx->params || !action || !spec || (strcmp(action, "inspect") && strcmp(action, "apply")) ||
        ctx->params->count != 3u + (expected != NULL)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use inspect or apply with a fixed worksheet selection kind");
        return;
    }
    apply = !strcmp(action, "apply");
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    graphics = SEND0(plan.doc, "graphicArray");
    if (!app || !graphics || !observe_exact_class(plan.canvas, g_lookup("OTDocView")) ||
        SEND0(app, "currentDocument") != plan.doc || SEND0(app, "currentDocView") != plan.canvas) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_SELECTION_UNAVAILABLE",
                         "Select the exact active worksheet in the owned editing session");
        return;
    }
    if (spec->mode == RB_SELECTION_END_PAIR && spec->argument && !CHAR0(app, "isLicensed")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "The original Routes and Shuntings selection requires an authorized application mode");
        return;
    }
    plan.views = SEND0(plan.canvas, "graphicViews");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = g_lookup("OTGraphicModel");
    if (!plan.views || !plan.view_class || !plan.model_class ||
        (view_count = UINT0(plan.views, "count")) > RB_SELECTION_MAX_CANVAS_VIEWS) goto scope_invalid;
    graphic_count = UINT0(graphics, "count");
    before = worksheet_selection_snapshot(&plan);
    plan.expected = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 16u);
    plan.expected_set = worksheet_selection_make_set();
    plan.expected_ids = worksheet_selection_make_set();
    if (!before || !plan.expected || !plan.expected_set || !plan.expected_ids) goto scope_invalid;
    if (!worksheet_selection_matches_input(before, expected)) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED",
                         "The original ordered worksheet selection changed");
        return;
    }
    dirty = CHAR0(plan.doc, "isDirty") != 0;
    topology_dirty = CHAR0(plan.doc, "isDirtyTopo") != 0;
    if (spec->mode <= RB_SELECTION_NAME) {
        if (!worksheet_selection_plan_expanded(&plan, before, spec, &speed, &branch)) goto scope_invalid;
    } else if (!worksheet_selection_plan_filtered(&plan, before, spec, &branch)) {
        goto scope_invalid;
    }
    if (!worksheet_selection_speed_can_append(plan.views, &speed)) goto scope_invalid;
    if (apply) worksheet_selection_call(plan.canvas, spec);
    after = worksheet_selection_snapshot(&plan);
    if (!after || !doc_is_live(plan.doc) || SEND0(app, "currentDocument") != plan.doc ||
        SEND0(app, "currentDocView") != plan.canvas || SEND0(plan.canvas, "graphicViews") != plan.views ||
        UINT0(plan.views, "count") != view_count || SEND0(plan.doc, "graphicArray") != graphics ||
        UINT0(graphics, "count") != graphic_count || (CHAR0(plan.doc, "isDirty") != 0) != dirty ||
        (CHAR0(plan.doc, "isDirtyTopo") != 0) != topology_dirty ||
        (apply && (!worksheet_selection_verify(&plan, after) ||
         (spec->mode == RB_SELECTION_WHOLE_CANVAS && !CHAR1(plan.expected, "isEqualToArray:", after)))) ||
        ((!apply || !strcmp(branch, "no_seed_edge") || !strcmp(branch, "mixed_seed_edges")) &&
         !CHAR1(before, "isEqualToArray:", after))) goto changed;
    if (speed.anchor) {
        unsigned predicted = speed.added;
        if (!apply) speed.added = 0;
        if (!worksheet_selection_verify_speed(plan.views, &speed)) goto changed;
        speed.added = predicted;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "kind", 1); rb_jbuf_str(&ctx->response, kind);
    rb_jbuf_key(&ctx->response, "original_selector", 1); rb_jbuf_str(&ctx->response, spec->action);
    rb_jbuf_key(&ctx->response, "original_action_called", 1); rb_jbuf_bool(&ctx->response, apply);
    rb_jbuf_key(&ctx->response, "branch", 1); rb_jbuf_str(&ctx->response, branch);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, dirty);
    rb_jbuf_key(&ctx->response, "topology_dirty", 1); rb_jbuf_bool(&ctx->response, topology_dirty);
    rb_jbuf_key(&ctx->response, "before_selected_graphic_ids", 1);
    worksheet_selection_write_ids(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "after_selected_graphic_ids", 1);
    worksheet_selection_write_ids(&ctx->response, after);
    if (!apply) {
        rb_jbuf_key(&ctx->response, "predicted_selected_graphic_ids", 1);
        worksheet_selection_write_ids(&ctx->response, plan.expected);
    }
    if (speed.anchor) {
        rb_jbuf_key(&ctx->response, "speed_reference_edge_id", 1);
        rb_jbuf_int(&ctx->response, INT0(speed.anchor, "identification"));
        rb_jbuf_key(&ctx->response, "speed_reference_rows_before", 1);
        rb_jbuf_uint(&ctx->response, speed.initial_rows);
        rb_jbuf_key(&ctx->response, "speed_reference_rows_after", 1);
        rb_jbuf_uint(&ctx->response, speed.initial_rows + (apply ? speed.added : 0u));
        rb_jbuf_key(&ctx->response, "original_speed_rows_to_initialize", 1);
        rb_jbuf_uint(&ctx->response, speed.added);
        rb_jbuf_key(&ctx->response, "original_speed_rows_initialized", 1);
        rb_jbuf_uint(&ctx->response, apply ? speed.added : 0u);
    }
    end_ok_json(&ctx->response);
    return;
scope_invalid:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_SELECTION_SCOPE_INVALID",
                     "The original view identities, selection size or speed table could not be verified");
    return;
changed:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_SELECTION_READBACK_MISMATCH",
                     "The original resulting selection, speed rows, document or dirty state differed");
}

