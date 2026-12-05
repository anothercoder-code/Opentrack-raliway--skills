/* Original Functions > Labels, using the same owned window and graphic IDs
 * as the original diagnostic marker operations. */
typedef enum {
    RB_LABEL_ALL_IDS,
    RB_LABEL_VERTEX_ID,
    RB_LABEL_VERTEX_NAME,
    RB_LABEL_VERTEX_AT_SIGNAL,
    RB_LABEL_VERTEX_AT_SWITCH,
    RB_LABEL_VERTEX_KILOMETRE,
    RB_LABEL_SIGNAL_NAME,
    RB_LABEL_EDGE_ID,
    RB_LABEL_EDGE_ELEMENT,
    RB_LABEL_EDGE_LENGTH,
    RB_LABEL_EDGE_GRADIENT,
    RB_LABEL_EDGE_RADIUS,
    RB_LABEL_EDGE_SPEED,
    RB_LABEL_EDGE_OVERLAP,
    RB_LABEL_EDGE_LINE,
    RB_LABEL_EDGE_TRACK,
    RB_LABEL_EDGE_LINE_TRACK,
    RB_LABEL_STATION,
    RB_LABEL_STATION_COLORED,
    RB_LABEL_KIND_COUNT
} RbPropertyLabelKind;

#define RB_LABEL_STATION_GRAPHIC ((unsigned)RB_DIAGNOSTIC_SIGNAL + 1u)
#define RB_LABEL_ALL_GRAPHICS ((unsigned)RB_DIAGNOSTIC_OTHER)

typedef struct {
    const char *name;
    const char *selector;
    unsigned graphic_type;
} RbPropertyLabelSpec;

static const RbPropertyLabelSpec g_property_label_specs[RB_LABEL_KIND_COUNT] = {
    {"all_ids", "createTemporaryIDLabels:", RB_LABEL_ALL_GRAPHICS},
    {"vertex_id", "createTemporaryVertexIDLabels:", RB_DIAGNOSTIC_END},
    {"vertex_name", "createTemporaryVertexAdditionLabels:aType:", RB_DIAGNOSTIC_END},
    {"vertex_name_at_signals", "createTemporaryVertexAdditionLabels:aType:", RB_DIAGNOSTIC_END},
    {"vertex_name_at_switches", "createTemporaryVertexAdditionLabels:aType:", RB_DIAGNOSTIC_END},
    {"vertex_kilometre", "createTemporaryVertexKilometrePointLabels:", RB_DIAGNOSTIC_END},
    {"signal_name", "createTemporarySignalNameLabels:", RB_DIAGNOSTIC_SIGNAL},
    {"edge_id", "createTemporaryEdgeIDLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_element_id", "createTemporaryEdgeElementLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_length", "createTemporaryLengthLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_gradient", "createTemporaryGradientLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_radius", "createTemporaryRadiusLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_speed", "createTemporarySpeedLabelsForSpeedAtIndex:", RB_DIAGNOSTIC_EDGE},
    {"edge_overlap", "createTemporaryOverlapLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_line_name", "createTemporaryLineNameLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_track_name", "createTemporaryTrackNameLabels:", RB_DIAGNOSTIC_EDGE},
    {"edge_line_track_name", "createTemporaryLineNameAndTrackNameLabels:", RB_DIAGNOSTIC_EDGE},
    {"station_name", "createStationLabelsWithColor:", RB_LABEL_STATION_GRAPHIC},
    {"station_name_colored", "createStationLabelsWithColor:", RB_LABEL_STATION_GRAPHIC},
};

typedef struct {
    Id graphic;
    Id old_label;
    Id new_label;
    Id paired_end;
    unsigned speed_count_before;
    unsigned speed_key_count_before;
} RbPropertyLabelTarget;

typedef struct {
    RbPropertyLabelKind kind;
    int persistent;
    unsigned count;
    unsigned replaced_count;
    int speed_index;
    char speed_name[RB_MAX_NAME_LEN];
    RbPropertyLabelTarget targets[RB_MAX_BATCH_IDS];
} RbPropertyLabelPlan;

static unsigned property_label_graphic_type(Id graphic)
{
    RbDiagnosticGraphicType type = diagnostic_graphic_type(graphic);
    if (type == RB_DIAGNOSTIC_OTHER && CHAR0(graphic, "isStationModel")) return RB_LABEL_STATION_GRAPHIC;
    return (unsigned)type;
}

static int property_label_read_selection(Id graphics, RbDiagnosticSelection *selection,
                                         unsigned *selected_stations)
{
    unsigned index, count = UINT0(graphics, "count");
    *selected_stations = 0;
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphics, index);
        unsigned type = property_label_graphic_type(graphic);
        int id;
        if (type == RB_LABEL_ALL_GRAPHICS || !diagnostic_is_selected(graphic)) continue;
        id = INT0(graphic, "identification");
        if (id < 0 || selection->count == RB_MAX_BATCH_IDS) return 0;
        selection->ids[selection->count++] = id;
        if (type == RB_LABEL_STATION_GRAPHIC) ++*selected_stations;
        else ++selection->type_counts[type];
    }
    return 1;
}

static int property_label_restrict_selection(RbPropertyLabelKind kind,
                                             const RbDiagnosticSelection *selection,
                                             unsigned selected_stations)
{
    unsigned type = g_property_label_specs[kind].graphic_type;
    if (kind == RB_LABEL_SIGNAL_NAME) type = RB_DIAGNOSTIC_EDGE;
    if (type == RB_LABEL_ALL_GRAPHICS) return selection->count != 0;
    if (type == RB_LABEL_STATION_GRAPHIC) return selected_stations != 0;
    return selection->type_counts[type] != 0;
}

static int property_label_nonempty(Id text)
{
    return text && UINT0(text, "length") != 0;
}

static int property_label_has_kilometre(Id doc, Id end)
{
    Id formatted = ((Id (__cdecl *)(Id, Sel, float))g_objc_send)(
        doc, SEL("stringForLocality:"), FLOAT0(end, "locality"));
    return property_label_nonempty(formatted);
}

static int property_label_has_value(Id doc, Id graphic, Id paired_end, RbPropertyLabelKind kind)
{
    switch (kind) {
    case RB_LABEL_VERTEX_NAME:
    case RB_LABEL_VERTEX_AT_SIGNAL:
    case RB_LABEL_VERTEX_AT_SWITCH:
        return !CHAR0(graphic, "isStationEndModel") &&
               (kind != RB_LABEL_VERTEX_AT_SIGNAL || CHAR0(graphic, "hasSignal")) &&
               (kind != RB_LABEL_VERTEX_AT_SWITCH || CHAR0(graphic, "isSwitch")) &&
               property_label_nonempty(SEND0(graphic, "addition"));
    case RB_LABEL_VERTEX_KILOMETRE:
        return property_label_has_kilometre(doc, graphic) ||
               (paired_end && property_label_has_kilometre(doc, paired_end));
    case RB_LABEL_SIGNAL_NAME:
        return property_label_nonempty(SEND0(graphic, "signalName"));
    case RB_LABEL_EDGE_RADIUS:
        return CHAR0(graphic, "hasRadius") != 0;
    case RB_LABEL_EDGE_OVERLAP:
        return CHAR0(graphic, "isSlip") != 0;
    case RB_LABEL_EDGE_LINE:
        return property_label_nonempty(SEND0(graphic, "lineNameString"));
    case RB_LABEL_EDGE_TRACK:
        return property_label_nonempty(SEND0(graphic, "trackNameString"));
    case RB_LABEL_EDGE_LINE_TRACK:
        return property_label_nonempty(SEND0(graphic, "lineNameString")) ||
               property_label_nonempty(SEND0(graphic, "trackNameString"));
    default:
        return 1;
    }
}

static int property_label_plan_add(Id doc, RbPropertyLabelPlan *plan, Id graphic, Id paired_end)
{
    RbPropertyLabelTarget *target;
    Id old_label = NULL;
    int id = INT0(graphic, "identification");
    if (plan->count == RB_MAX_BATCH_IDS || id < 0 ||
        find_graphic_by_id(doc, id) != graphic || !SEND0(graphic, "graphicView")) return 0;
    if (paired_end && find_end_by_id(doc, INT0(paired_end, "identification")) != paired_end) return 0;
    if (plan->persistent) {
        old_label = SEND0(graphic, "label");
        if (old_label && (!CHAR0(old_label, "isLabelModel") ||
                         SEND0(old_label, "owner") != graphic ||
                         !SEND0(old_label, "graphicView") ||
                         find_graphic_by_id(doc, INT0(old_label, "identification")) != old_label)) return 0;
    }
    target = &plan->targets[plan->count];
    if (plan->kind == RB_LABEL_EDGE_SPEED) {
        Id speed_dict = SEND0(graphic, "speedDict");
        Id speed_keys = SEND0(graphic, "speedKeys");
        if (!speed_dict || !speed_keys) return 0;
        target->speed_count_before = UINT0(speed_dict, "count");
        target->speed_key_count_before = UINT0(speed_keys, "count");
    }
    ++plan->count;
    target->graphic = graphic;
    target->paired_end = paired_end;
    target->old_label = old_label;
    if (old_label) ++plan->replaced_count;
    return 1;
}

static int property_label_plan_overlaps(Id doc, RbPropertyLabelPlan *plan, int restrict_selection)
{
    Id routes = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 64u);
    Id edges = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 64u);
    unsigned index, count;
    if (!routes || !edges) return 0;
    VOID1(doc, "fillAllRoutesInList:", routes);
    count = UINT0(routes, "count");
    for (index = 0; index < count; ++index) {
        Id route = AT(routes, index);
        if (CHAR0(route, "hasOverlap")) VOID1(SEND0(route, "getOverlap"), "addSlipsToList:", edges);
    }
    count = UINT0(edges, "count");
    for (index = 0; index < count; ++index) {
        Id edge = AT(edges, index);
        if (CHAR0(edge, "isEdgeModel") && (!restrict_selection || diagnostic_is_selected(edge)) &&
            !property_label_plan_add(doc, plan, edge, NULL)) return 0;
    }
    return 1;
}

static int property_label_plan(Id doc, Id graphics, int restrict_selection, RbPropertyLabelPlan *plan)
{
    unsigned type = g_property_label_specs[plan->kind].graphic_type;
    unsigned index, count = UINT0(graphics, "count");
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphics, index);
        Id paired_end = NULL;
        unsigned graphic_type = property_label_graphic_type(graphic);
        if (graphic_type == RB_LABEL_ALL_GRAPHICS ||
            (type != RB_LABEL_ALL_GRAPHICS && graphic_type != type) ||
            (restrict_selection && !diagnostic_is_selected(graphic))) continue;
        if (graphic_type == RB_DIAGNOSTIC_END &&
            (plan->kind == RB_LABEL_ALL_IDS || plan->kind == RB_LABEL_VERTEX_ID ||
             plan->kind == RB_LABEL_VERTEX_KILOMETRE)) {
            unsigned paired_index = diagnostic_station_skip(graphics, SEND0(graphic, "related"), index, count);
            if (paired_index != index) {
                paired_end = AT(graphics, paired_index);
                index = paired_index;
            }
        }
        if (property_label_has_value(doc, graphic, paired_end, plan->kind) &&
            !property_label_plan_add(doc, plan, graphic, paired_end)) return 0;
    }
    return plan->kind != RB_LABEL_EDGE_OVERLAP ||
           property_label_plan_overlaps(doc, plan, restrict_selection);
}

static int property_label_bind_speed(Id controller, const RbJsonValue *speed_type,
                                     RbPropertyLabelPlan *plan)
{
    const char *name;
    Id preferences, native_name;
    if (!speed_type || speed_type->type != RB_JSON_OBJECT || speed_type->count != 2u ||
        !rb_json_as_int(rb_json_get(speed_type, "index"), &plan->speed_index) ||
        plan->speed_index < 0) return 0;
    name = rb_json_as_string(rb_json_get(speed_type, "name"));
    preferences = SEND0(controller, "preferencesController");
    if (!name || !*name || !preferences ||
        plan->speed_index >= INT0(preferences, "noOfTrainTypes")) return 0;
    native_name = SEND_UINT(preferences, "trainTypeAtIndex:", (unsigned)plan->speed_index);
    read_nsstring_utf8(native_name, plan->speed_name, sizeof(plan->speed_name));
    return !strcmp(name, plan->speed_name);
}

static int property_label_confirm_replacements(const RbJsonValue *expected, const RbPropertyLabelPlan *plan)
{
    size_t index;
    unsigned char seen[RB_MAX_BATCH_IDS] = {0};
    if (!expected) return plan->replaced_count == 0;
    if (expected->type != RB_JSON_ARRAY || expected->count != plan->replaced_count) return 0;
    for (index = 0; index < expected->count; ++index) {
        const RbJsonValue *row = expected->items[index];
        int station_id, label_id;
        unsigned match;
        if (!row || row->type != RB_JSON_OBJECT || row->count != 2u ||
            !rb_json_as_int(rb_json_get(row, "station_id"), &station_id) ||
            !rb_json_as_int(rb_json_get(row, "label_id"), &label_id)) return 0;
        for (match = 0; match < plan->count; ++match) {
            const RbPropertyLabelTarget *target = &plan->targets[match];
            if (target->old_label && INT0(target->graphic, "identification") == station_id &&
                INT0(target->old_label, "identification") == label_id) break;
        }
        if (match == plan->count || seen[match]) return 0;
        seen[match] = 1;
    }
    return 1;
}

static Id property_label_capture_graphics(Id graphics)
{
    unsigned index, count = UINT0(graphics, "count");
    Id before = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    if (!before) return NULL;
    for (index = 0; index < count; ++index) VOID1(before, "addObject:", AT(graphics, index));
    return before;
}

static void property_label_apply(Id doc, const RbPropertyLabelPlan *plan)
{
    const char *selector = g_property_label_specs[plan->kind].selector;
    if (plan->persistent) {
        VOID_CHAR(doc, selector, plan->kind == RB_LABEL_STATION_COLORED ? 1 : 0);
    } else if (plan->kind == RB_LABEL_EDGE_SPEED) {
        VOID_INT(doc, selector, plan->speed_index);
    } else if (plan->kind >= RB_LABEL_VERTEX_NAME && plan->kind <= RB_LABEL_VERTEX_AT_SWITCH) {
        ((void (__cdecl *)(Id, Sel, Id, int))g_objc_send)(
            doc, SEL(selector), doc, (int)plan->kind - (int)RB_LABEL_VERTEX_NAME);
    } else {
        VOID1(doc, selector, doc);
    }
}

/* The stock speed getter appends a two-way default when its index is the
 * current dictionary size.  The label action invokes that original getter. */
static int property_label_verify_speed(const RbPropertyLabelTarget *target, int speed_index)
{
    unsigned creates_row = (unsigned)speed_index == target->speed_count_before;
    Id edge = target->graphic;
    Id speed_dict = SEND0(edge, "speedDict");
    Id speed_keys = SEND0(edge, "speedKeys");
    if (!speed_dict || !speed_keys ||
        UINT0(speed_dict, "count") != target->speed_count_before + creates_row ||
        UINT0(speed_keys, "count") != target->speed_key_count_before + creates_row) return 0;
    return !creates_row || (INT_INT(edge, "speed12AtIndex:", speed_index) == 200 &&
                            INT_INT(edge, "speed21AtIndex:", speed_index) == 200);
}

static int property_label_verify(Id doc, Id graphics, Id before, RbPropertyLabelPlan *plan)
{
    unsigned index, live_index = 0, original_count = UINT0(before, "count");
    if (SEND0(doc, "graphicArray") != graphics ||
        UINT0(graphics, "count") != original_count - plan->replaced_count + plan->count) return 0;
    for (index = 0; index < original_count; ++index) {
        Id original = AT(before, index);
        unsigned target = 0;
        if (plan->replaced_count && CHAR0(original, "isLabelModel")) {
            while (target < plan->count && plan->targets[target].old_label != original) ++target;
            if (target < plan->count) continue;
        }
        if (AT(graphics, live_index++) != original) return 0;
    }
    for (index = 0; index < plan->count; ++index) {
        RbPropertyLabelTarget *target = &plan->targets[index];
        Id model = AT(graphics, live_index++);
        Id expected_owner = plan->persistent ? target->graphic : NULL;
        int id = INT0(model, "identification");
        if (id < 0 || find_graphic_by_id(doc, id) != model || !SEND0(model, "graphicView") ||
            !CHAR0(model, "isLabelModel") ||
            (CHAR0(model, "isTemporaryLabel") != 0) == plan->persistent ||
            SEND0(model, "owner") != expected_owner ||
            (expected_owner && SEND0(expected_owner, "label") != model) ||
            (target->old_label && find_graphic_by_id(doc, INT0(target->old_label, "identification"))) ||
            (plan->kind == RB_LABEL_EDGE_SPEED &&
             !property_label_verify_speed(target, plan->speed_index))) return 0;
        target->new_label = model;
    }
    return 1;
}

static void property_label_write_targets(RbJsonBuf *json, const RbPropertyLabelPlan *plan)
{
    unsigned index;
    rb_jbuf_char(json, '[');
    for (index = 0; index < plan->count; ++index) {
        const RbPropertyLabelTarget *target = &plan->targets[index];
        if (index) rb_jbuf_char(json, ',');
        rb_jbuf_char(json, '{');
        rb_jbuf_key(json, "graphic_id", 0); rb_jbuf_int(json, INT0(target->graphic, "identification"));
        if (target->paired_end) {
            rb_jbuf_key(json, "paired_end_id", 1); rb_jbuf_int(json, INT0(target->paired_end, "identification"));
        }
        if (target->old_label) {
            rb_jbuf_key(json, "old_label_id", 1); rb_jbuf_int(json, INT0(target->old_label, "identification"));
        }
        if (plan->kind == RB_LABEL_EDGE_SPEED) {
            rb_jbuf_key(json, "original_initializes_speed_row", 1);
            rb_jbuf_bool(json, (unsigned)plan->speed_index == target->speed_count_before);
        }
        if (target->new_label) {
            char native_text[1024];
            read_nsstring_utf8(SEND0(target->new_label, "string"), native_text, sizeof(native_text));
            rb_jbuf_key(json, "label_id", 1); rb_jbuf_int(json, INT0(target->new_label, "identification"));
            rb_jbuf_key(json, "native_text", 1);
            if (*native_text) rb_jbuf_str(json, native_text);
            else rb_jbuf_null(json);
        }
        rb_jbuf_char(json, '}');
    }
    rb_jbuf_char(json, ']');
}

static void handle_worksheet_property_labels(RbExecCtx *ctx)
{
    char code[64], message[160];
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "kind"));
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *expected_selection = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const RbJsonValue *expected_replacements = rb_json_get(ctx->params, "expected_station_labels");
    const RbJsonValue *speed_type = rb_json_get(ctx->params, "speed_type");
    RbPropertyLabelPlan plan = {0};
    RbDiagnosticSelection selection = {0};
    unsigned kind, selected_stations;
    RbDocSlot *slot;
    Id doc, controller, window, graphics;
    int apply = action && !strcmp(action, "apply");
    int inspect = action && !strcmp(action, "inspect");
    int restrict_selection, was_dirty;

    if (!ctx->params || !name || (!apply && !inspect) ||
        ctx->params->count != 3u + (expected_selection != NULL) +
                             (expected_replacements != NULL) + (speed_type != NULL)) goto invalid;
    for (kind = 0; kind < RB_LABEL_KIND_COUNT; ++kind) {
        if (!strcmp(name, g_property_label_specs[kind].name)) break;
    }
    if (kind == RB_LABEL_KIND_COUNT) goto invalid;
    plan.kind = (RbPropertyLabelKind)kind;
    plan.persistent = g_property_label_specs[kind].graphic_type == RB_LABEL_STATION_GRAPHIC;
    if ((expected_replacements && !plan.persistent) ||
        ((plan.kind == RB_LABEL_EDGE_SPEED) != (speed_type != NULL))) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    doc = (Id)slot->doc_ptr;
    controller = get_controller();
    window = SEND0(doc, "docWindow");
    graphics = SEND0(doc, "graphicArray");
    if (!controller || !window || !graphics || !SEND0(doc, "documentView") ||
        (apply && !diagnostic_activate_document(controller, doc, window))) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_WINDOW_UNAVAILABLE", "The exact original worksheet window is unavailable");
        return;
    }
    if (observe_document(slot->source_path) != doc || SEND0(doc, "graphicArray") != graphics) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_REBOUND", "The exact original worksheet path or graph no longer matches the handle");
        return;
    }
    if (speed_type && !property_label_bind_speed(controller, speed_type, &plan)) {
        write_error_json(&ctx->response, ctx->id_val, "SPEED_TYPE_CHANGED", "Provide the original preferences train-type index and exact current name");
        return;
    }
    if (!property_label_read_selection(graphics, &selection, &selected_stations)) goto scope_invalid;
    if (!diagnostic_selection_matches(expected_selection, &selection)) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED", "The worksheet property label selection changed");
        return;
    }
    restrict_selection = property_label_restrict_selection(plan.kind, &selection, selected_stations);
    if (!property_label_plan(doc, graphics, restrict_selection, &plan)) goto scope_invalid;
    if ((apply || expected_replacements) &&
        !property_label_confirm_replacements(expected_replacements, &plan)) {
        write_error_json(&ctx->response, ctx->id_val, "STATION_LABEL_REVIEW_REQUIRED", "Inspect the old station labels and bind the exact replacement pairs");
        return;
    }
    was_dirty = CHAR0(doc, "isDirty") != 0;
    if (apply) {
        Id before = property_label_capture_graphics(graphics);
        RbDiagnosticSelection after_selection = {0};
        unsigned after_stations;
        if (!before) goto scope_invalid;
        property_label_apply(doc, &plan);
        if (!property_label_verify(doc, graphics, before, &plan) ||
            !property_label_read_selection(graphics, &after_selection, &after_stations) ||
            after_selection.count != selection.count || after_stations != selected_stations ||
            memcmp(selection.ids, after_selection.ids, selection.count * sizeof(selection.ids[0]))) {
            write_error_json(&ctx->response, ctx->id_val, "PROPERTY_LABEL_READBACK_MISMATCH", "The original labels or retained worksheet graphics differ from the verified scope");
            return;
        }
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "kind", 1); rb_jbuf_str(&ctx->response, name);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "persistent_station_labels", 1); rb_jbuf_bool(&ctx->response, plan.persistent);
    rb_jbuf_key(&ctx->response, "selection_restricted", 1); rb_jbuf_bool(&ctx->response, restrict_selection);
    rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1);
    diagnostic_write_ids(&ctx->response, selection.ids, selection.count);
    if (speed_type) {
        rb_jbuf_key(&ctx->response, "speed_type", 1); rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "index", 0); rb_jbuf_int(&ctx->response, plan.speed_index);
        rb_jbuf_key(&ctx->response, "name", 1); rb_jbuf_str(&ctx->response, plan.speed_name);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_key(&ctx->response, "labels", 1);
    property_label_write_targets(&ctx->response, &plan);
    rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, was_dirty);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirty") != 0);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select a fixed original worksheet label command and any applicable identity options");
    return;
scope_invalid:
    write_error_json(&ctx->response, ctx->id_val, "PROPERTY_LABEL_SCOPE_UNAVAILABLE", "The label scope exceeds the batch limit or an original graphic identity could not be verified");
}
