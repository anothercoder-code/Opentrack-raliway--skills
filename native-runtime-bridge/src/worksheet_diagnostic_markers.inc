/* Original Functions > Markers actions generate temporary OTLabelModels.
 * A readback pairs each original appended label with its triggering graphic. */
typedef enum {
    RB_DIAGNOSTIC_VERTEX_CONFLICT,
    RB_DIAGNOSTIC_VERTEX_HALVES,
    RB_DIAGNOSTIC_STATION_UNGROUPED,
    RB_DIAGNOSTIC_EDGE_CONFLICT,
    RB_DIAGNOSTIC_EDGE_UNMONITORED,
    RB_DIAGNOSTIC_EDGE_MULTIPLE_AREAS,
    RB_DIAGNOSTIC_SIGNAL_NO_ROUTE,
    RB_DIAGNOSTIC_INSTRUMENT_COVERAGE,
    RB_DIAGNOSTIC_RULE_COUNT
} RbDiagnosticRule;

typedef enum {
    RB_DIAGNOSTIC_OTHER, RB_DIAGNOSTIC_END, RB_DIAGNOSTIC_EDGE, RB_DIAGNOSTIC_SIGNAL
} RbDiagnosticGraphicType;

typedef struct {
    const char *name;
    const char *selector;
    RbDiagnosticGraphicType graphic_type;
} RbDiagnosticSpec;

static const RbDiagnosticSpec g_diagnostic_specs[RB_DIAGNOSTIC_RULE_COUNT] = {
    {"vertex_kilometre_conflict", "markVerticesWithKilometrePointConflict:", RB_DIAGNOSTIC_END},
    {"vertex_kilometre_difference", "markVerticesWithDifferentKilometration:", RB_DIAGNOSTIC_END},
    {"ungrouped_station_vertex", "markUngroupedStationVertices:", RB_DIAGNOSTIC_END},
    {"edge_kilometre_conflict", "markEdgesWithKilometrePointConflict:", RB_DIAGNOSTIC_EDGE},
    {"edge_without_instrument_area", "markEdgesWithoutInstrumentArea:", RB_DIAGNOSTIC_EDGE},
    {"edge_with_multiple_instrument_areas", "markEdgesWithMultipleInstrumentArea:", RB_DIAGNOSTIC_EDGE},
    {"main_signal_without_routes", "markMainSignalsWithoutRoutes:", RB_DIAGNOSTIC_SIGNAL},
    {"inspect_instrument_area_coverage", NULL, RB_DIAGNOSTIC_EDGE},
};

typedef struct {
    RbDiagnosticRule rule;
    unsigned count;
    int graphic_ids[RB_MAX_BATCH_IDS];
    union {
        int marker_ids[RB_MAX_BATCH_IDS];
        int instrument_area_counts[RB_MAX_BATCH_IDS];
    } result;
} RbDiagnosticPlan;

typedef struct {
    unsigned count;
    unsigned type_counts[RB_DIAGNOSTIC_SIGNAL + 1u];
    int ids[RB_MAX_BATCH_IDS];
} RbDiagnosticSelection;

static RbDiagnosticGraphicType diagnostic_graphic_type(Id graphic)
{
    if (CHAR0(graphic, "isEndModel")) return RB_DIAGNOSTIC_END;
    if (CHAR0(graphic, "isEdgeModel")) return RB_DIAGNOSTIC_EDGE;
    if (CHAR0(graphic, "isSignalModel")) return RB_DIAGNOSTIC_SIGNAL;
    return RB_DIAGNOSTIC_OTHER;
}

static int diagnostic_is_selected(Id graphic)
{
    Id view = SEND0(graphic, "graphicView");
    return view && CHAR0(view, "isSelected");
}

static int diagnostic_read_selection(Id graphics, RbDiagnosticSelection *selection)
{
    unsigned index, count = UINT0(graphics, "count");
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphics, index);
        RbDiagnosticGraphicType type = diagnostic_graphic_type(graphic);
        int id;
        if (type == RB_DIAGNOSTIC_OTHER || !diagnostic_is_selected(graphic)) continue;
        id = INT0(graphic, "identification");
        if (id < 0 || selection->count == RB_MAX_BATCH_IDS) return 0;
        ++selection->type_counts[type];
        selection->ids[selection->count++] = id;
    }
    return 1;
}

static int diagnostic_selection_matches(const RbJsonValue *expected, const RbDiagnosticSelection *selection)
{
    unsigned index;
    unsigned char seen[RB_MAX_BATCH_IDS] = {0};
    if (!expected) return 1;
    if (expected->type != RB_JSON_ARRAY || expected->count != selection->count) return 0;
    for (index = 0; index < selection->count; ++index) {
        int id;
        unsigned match = 0;
        if (!rb_json_as_int(expected->items[index], &id)) return 0;
        while (match < selection->count && selection->ids[match] != id) ++match;
        if (match == selection->count || seen[match]) return 0;
        seen[match] = 1;
    }
    return 1;
}

static int diagnostic_read_rules(const RbJsonValue *rules, RbDiagnosticPlan *plans)
{
    size_t index;
    unsigned int seen = 0;
    if (!rules || rules->type != RB_JSON_ARRAY || !rules->count ||
        rules->count > RB_DIAGNOSTIC_RULE_COUNT) return 0;
    for (index = 0; index < rules->count; ++index) {
        const char *name = rb_json_as_string(rules->items[index]);
        unsigned rule;
        if (!name) return 0;
        for (rule = 0; rule < RB_DIAGNOSTIC_RULE_COUNT; ++rule) {
            if (!strcmp(name, g_diagnostic_specs[rule].name)) break;
        }
        if (rule == RB_DIAGNOSTIC_RULE_COUNT || (seen & (1u << rule))) return 0;
        seen |= 1u << rule;
        plans[index].rule = (RbDiagnosticRule)rule;
    }
    return 1;
}

static int diagnostic_predicate(Id doc, Id graphic, RbDiagnosticRule rule)
{
    Id end;
    int count;
    switch (rule) {
    case RB_DIAGNOSTIC_VERTEX_CONFLICT:
    case RB_DIAGNOSTIC_EDGE_CONFLICT:
        return CHAR0(graphic, "hasKilometrePointConflict") != 0;
    case RB_DIAGNOSTIC_VERTEX_HALVES:
        return CHAR0(graphic, "hasDifferentKilometrePoints") != 0;
    case RB_DIAGNOSTIC_STATION_UNGROUPED:
        return CHAR0(graphic, "isStationEndModel") && !CHAR0(graphic, "belongsToStation");
    case RB_DIAGNOSTIC_EDGE_UNMONITORED:
    case RB_DIAGNOSTIC_EDGE_MULTIPLE_AREAS:
        count = INT1(doc, "numberOfInstrumentAreasForEdge:", graphic);
        return rule == RB_DIAGNOSTIC_EDGE_UNMONITORED ? count == 0 : count > 1;
    case RB_DIAGNOSTIC_SIGNAL_NO_ROUTE:
        if (!CHAR0(graphic, "isMainSignal")) return 0;
        end = SEND0(graphic, "end");
        return !end || !CHAR0(end, "hasRoutes");
    default:
        return 0;
    }
}

/* The ungrouped-station handler stops looking for the related half at the
 * next unrelated track, vertex, signal or station graphic. */
static unsigned diagnostic_station_skip(Id graphics, Id related, unsigned index, unsigned count)
{
    unsigned next;
    if (!related) return index;
    for (next = index + 1u; next < count; ++next) {
        Id graphic = AT(graphics, next);
        if (graphic == related) return next;
        if (diagnostic_graphic_type(graphic) != RB_DIAGNOSTIC_OTHER ||
            CHAR0(graphic, "isStationModel")) break;
    }
    return index;
}

static int diagnostic_plan_rule(Id doc, Id graphics, const RbDiagnosticSelection *selection,
                                RbDiagnosticPlan *plan)
{
    RbDiagnosticGraphicType type = g_diagnostic_specs[plan->rule].graphic_type;
    Id paired_ends[RB_MAX_BATCH_IDS];
    int restrict_selection = selection->type_counts[type] != 0;
    int read_instrument_coverage = plan->rule == RB_DIAGNOSTIC_INSTRUMENT_COVERAGE;
    int deduplicate_pairs = plan->rule == RB_DIAGNOSTIC_VERTEX_CONFLICT ||
                            plan->rule == RB_DIAGNOSTIC_VERTEX_HALVES;
    unsigned index, count = UINT0(graphics, "count");
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphics, index);
        Id related = NULL;
        unsigned prior;
        int id;
        if (diagnostic_graphic_type(graphic) != type ||
            (restrict_selection && !diagnostic_is_selected(graphic)) ||
            (!read_instrument_coverage && !diagnostic_predicate(doc, graphic, plan->rule))) continue;
        if (deduplicate_pairs) {
            for (prior = 0; prior < plan->count && paired_ends[prior] != graphic; ++prior) {}
            if (prior != plan->count) continue;
            related = SEND0(graphic, "related");
            if (!related) return 0;
        }
        id = INT0(graphic, "identification");
        if (id < 0 || plan->count == RB_MAX_BATCH_IDS) return 0;
        if (read_instrument_coverage) {
            int areas = INT1(doc, "numberOfInstrumentAreasForEdge:", graphic);
            if (areas < 0) return 0;
            plan->result.instrument_area_counts[plan->count] = areas;
        }
        if (deduplicate_pairs) paired_ends[plan->count] = related;
        plan->graphic_ids[plan->count++] = id;
        if (plan->rule == RB_DIAGNOSTIC_STATION_UNGROUPED) {
            index = diagnostic_station_skip(graphics, SEND0(graphic, "related"), index, count);
        }
    }
    return 1;
}

static int diagnostic_is_temporary_label(Id graphic)
{
    return CHAR0(graphic, "isLabelModel") && CHAR0(graphic, "isTemporaryLabel");
}

static int diagnostic_temporary_labels(Id graphics, int *ids, unsigned *matches)
{
    unsigned index, count = UINT0(graphics, "count");
    *matches = 0;
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphics, index);
        int id;
        if (!diagnostic_is_temporary_label(graphic)) continue;
        id = INT0(graphic, "identification");
        if (id < 0 || *matches == RB_MAX_BATCH_IDS) return 0;
        ids[(*matches)++] = id;
    }
    return 1;
}

static int diagnostic_activate_document(Id controller, Id doc, Id window)
{
    if (CHAR0(window, "isMiniaturized")) VOID1(window, "deminiaturize:", NULL);
    VOID1(window, "makeKeyAndOrderFront:", NULL);
    if (SEND0(controller, "currentDocument") != doc) {
        ensure_appkit_active();
        VOID1(window, "makeKeyAndOrderFront:", NULL);
    }
    return SEND0(controller, "currentDocument") == doc;
}

static int diagnostic_apply_rule(Id doc, Id graphics, RbDiagnosticPlan *plan)
{
    unsigned index, original_count = UINT0(graphics, "count");
    VOID1(doc, g_diagnostic_specs[plan->rule].selector, doc);
    if (SEND0(doc, "graphicArray") != graphics ||
        UINT0(graphics, "count") != original_count + plan->count) return 0;
    for (index = 0; index < plan->count; ++index) {
        Id marker = AT(graphics, original_count + index);
        int id = INT0(marker, "identification");
        if (id < 0 || !diagnostic_is_temporary_label(marker) || !SEND0(marker, "graphicView") ||
            find_graphic_by_id(doc, id) != marker) return 0;
        plan->result.marker_ids[index] = id;
    }
    return 1;
}

static void diagnostic_write_ids(RbJsonBuf *json, const int *ids, unsigned count)
{
    unsigned index;
    rb_jbuf_char(json, '[');
    for (index = 0; index < count; ++index) {
        if (index) rb_jbuf_char(json, ',');
        rb_jbuf_int(json, ids[index]);
    }
    rb_jbuf_char(json, ']');
}

static void handle_worksheet_diagnostic_markers(RbExecCtx *ctx)
{
    char code[64], message[160];
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *rules = rb_json_get(ctx->params, "rules");
    const RbJsonValue *expected = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    int inspect = action && !strcmp(action, "inspect");
    int mark = action && !strcmp(action, "mark");
    int clear = action && !strcmp(action, "clear");
    RbDiagnosticPlan plans[RB_DIAGNOSTIC_RULE_COUNT] = {0};
    RbDiagnosticSelection selection = {0};
    int temporary_ids[RB_MAX_BATCH_IDS];
    unsigned temporary_count = 0;
    RbDocSlot *slot;
    Id doc, window, graphics, controller;
    int was_dirty, was_topo_dirty;
    size_t index;

    if (!ctx->params || (!clear && !inspect && !mark) ||
        (clear && (ctx->params->count != 2u || rules || expected)) ||
        (!clear && (ctx->params->count != (expected ? 4u : 3u) ||
                    !diagnostic_read_rules(rules, plans)))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select fixed marker rules to inspect or mark, or clear temporary labels");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    doc = (Id)slot->doc_ptr;
    controller = get_controller();
    window = SEND0(doc, "docWindow");
    graphics = SEND0(doc, "graphicArray");
    if (!controller || !window || !graphics || !SEND0(doc, "documentView")) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_WINDOW_UNAVAILABLE", "No original worksheet view");
        return;
    }
    if (!clear) {
        for (index = 0; index < rules->count; ++index) {
            if (plans[index].rule == RB_DIAGNOSTIC_INSTRUMENT_COVERAGE &&
                (!inspect || rules->count != 1u)) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Instrument area coverage requires a standalone inspect request");
                return;
            }
            if ((plans[index].rule == RB_DIAGNOSTIC_EDGE_UNMONITORED ||
                 plans[index].rule == RB_DIAGNOSTIC_EDGE_MULTIPLE_AREAS) &&
                (!CHAR0(controller, "isLicensed") || !CHAR0(controller, "isOTDVersion"))) {
                write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_MENU_UNAVAILABLE", "Instrument area markers require an Original licensed OTD or RTSE editing session");
                return;
            }
        }
    }
    if (!inspect && !diagnostic_activate_document(controller, doc, window)) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_WINDOW_UNAVAILABLE", "The exact original worksheet did not become active");
        return;
    }
    if (observe_document(slot->source_path) != doc || SEND0(doc, "graphicArray") != graphics) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_REBOUND", "The exact original worksheet path or graph no longer matches the handle");
        return;
    }
    was_dirty = CHAR0(doc, "isDirty") != 0;
    was_topo_dirty = CHAR0(doc, "isDirtyTopo") != 0;
    if (!clear) {
        if (!diagnostic_read_selection(graphics, &selection)) goto input_limit;
        if (!diagnostic_selection_matches(expected, &selection)) {
            write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED", "The selected End, Edge and Signal IDs differ from the expected set");
            return;
        }
        for (index = 0; index < rules->count; ++index) {
            if (!diagnostic_plan_rule(doc, graphics, &selection, &plans[index])) goto input_limit;
        }
    } else if (!diagnostic_temporary_labels(graphics, temporary_ids, &temporary_count)) {
        goto input_limit;
    }

    if (clear) {
        unsigned original_count = UINT0(graphics, "count");
        unsigned item;
        VOID1(doc, "removeTemporaryLabels:", doc);
        if (SEND0(doc, "graphicArray") != graphics ||
            UINT0(graphics, "count") != original_count - temporary_count) goto mismatch;
        for (item = 0; item < temporary_count; ++item) {
            if (find_graphic_by_id(doc, temporary_ids[item])) goto mismatch;
        }
    } else if (mark) {
        for (index = 0; index < rules->count; ++index) {
            if (!diagnostic_apply_rule(doc, graphics, &plans[index])) goto mismatch;
        }
        if ((CHAR0(doc, "isDirty") != 0) != was_dirty ||
            (CHAR0(doc, "isDirtyTopo") != 0) != was_topo_dirty) goto mismatch;
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, was_dirty);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirty") != 0);
    rb_jbuf_key(&ctx->response, "topology_dirty_before", 1); rb_jbuf_bool(&ctx->response, was_topo_dirty);
    rb_jbuf_key(&ctx->response, "topology_dirty", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirtyTopo") != 0);
    if (clear) {
        rb_jbuf_key(&ctx->response, "removed_temporary_label_ids", 1);
        diagnostic_write_ids(&ctx->response, temporary_ids, temporary_count);
    } else {
        rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1);
        diagnostic_write_ids(&ctx->response, selection.ids, selection.count);
        rb_jbuf_key(&ctx->response, "rules", 1); rb_jbuf_char(&ctx->response, '[');
        for (index = 0; index < rules->count; ++index) {
            RbDiagnosticPlan *plan = &plans[index];
            if (index) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "rule", 0);
            rb_jbuf_str(&ctx->response, g_diagnostic_specs[plan->rule].name);
            rb_jbuf_key(&ctx->response, "selection_restricted", 1);
            rb_jbuf_bool(&ctx->response, selection.type_counts[g_diagnostic_specs[plan->rule].graphic_type] != 0);
            rb_jbuf_key(&ctx->response, "graphic_ids", 1);
            diagnostic_write_ids(&ctx->response, plan->graphic_ids, plan->count);
            if (mark) {
                rb_jbuf_key(&ctx->response, "marker_ids", 1);
                diagnostic_write_ids(&ctx->response, plan->result.marker_ids, plan->count);
            } else if (plan->rule == RB_DIAGNOSTIC_INSTRUMENT_COVERAGE) {
                unsigned edge;
                rb_jbuf_key(&ctx->response, "instrument_area_counts", 1); rb_jbuf_char(&ctx->response, '[');
                for (edge = 0; edge < plan->count; ++edge) {
                    if (edge) rb_jbuf_char(&ctx->response, ',');
                    rb_jbuf_char(&ctx->response, '{');
                    rb_jbuf_key(&ctx->response, "model_id", 0); rb_jbuf_int(&ctx->response, plan->graphic_ids[edge]);
                    rb_jbuf_key(&ctx->response, "count", 1); rb_jbuf_int(&ctx->response, plan->result.instrument_area_counts[edge]);
                    rb_jbuf_char(&ctx->response, '}');
                }
                rb_jbuf_char(&ctx->response, ']');
            }
            rb_jbuf_char(&ctx->response, '}');
        }
        rb_jbuf_char(&ctx->response, ']');
    }
    end_ok_json(&ctx->response);
    return;

input_limit:
    write_error_json(&ctx->response, ctx->id_val, "DIAGNOSTIC_SCOPE_UNAVAILABLE", "The original graphic scope exceeds the batch limit or contains an invalid identity");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "DIAGNOSTIC_MARKER_MISMATCH", "The original temporary label or dirty-state readback differed; inspect the current worksheet");
}
