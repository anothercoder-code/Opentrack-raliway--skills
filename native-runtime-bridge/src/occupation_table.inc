/* The stock output table owns a separate copy of each worksheet occupation group.
 * The controller locks changes throughout a run, including pauses. */
#define RB_OCC_MAX_ROWS 128u
#define RB_OCC_MAX_TABLE 4096u
#define RB_OCC_MAX_EDGES 128u
#define RB_OCC_MAX_SELECTION 32u

typedef struct {
    char name[RB_MAX_NAME_LEN + 1u];
    unsigned row_index, count;
    int edges[RB_OCC_MAX_EDGES];
    int selected, active, label_id;
} RbOccupationRow;

typedef enum {
    RB_OCC_LIST, RB_OCC_ADD, RB_OCC_DELETE, RB_OCC_INVERT, RB_OCC_SHOW, RB_OCC_INVALID
} RbOccupationCommand;

static RbOccupationCommand occupation_command(const char *value)
{
    static const char *const names[] = {"list", "add", "delete", "invert", "show"};
    unsigned i;
    for (i = 0; value && i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!strcmp(value, names[i])) return (RbOccupationCommand)i;
    }
    return RB_OCC_INVALID;
}

static int occupation_read_rows(Id list, Id native_document_name, RbOccupationRow *rows,
                                unsigned *count)
{
    Class occ_class = g_lookup("OTOccInfo");
    unsigned total = list ? UINT0(list, "count") : RB_OCC_MAX_TABLE + 1u;
    unsigned i;
    *count = 0;
    if (!occ_class || total > RB_OCC_MAX_TABLE) return 0;
    for (i = 0; i < total; ++i) {
        Id group = AT(list, i), file, ids;
        RbOccupationRow *row;
        unsigned j;
        if (!observe_exact_class(group, occ_class)) return 0;
        file = SEND0(group, "fileName");
        if (!file || !CHAR1(file, "isEqualToString:", native_document_name)) continue;
        if (*count == RB_OCC_MAX_ROWS) return 0;
        row = &rows[(*count)++];
        read_nsstring_utf8(SEND0(group, "occName"), row->name, sizeof(row->name));
        ids = SEND0(group, "arrayOfIdentificationNumbers");
        row->count = ids ? UINT0(ids, "count") : 0;
        if (!row->name[0] || !row->count || row->count > RB_OCC_MAX_EDGES) return 0;
        row->row_index = i;
        row->label_id = INT0(group, "labelIdentification");
        row->active = CHAR0(group, "active") != 0;
        row->selected = CHAR0(group, "selected") != 0;
        for (j = 0; j < row->count; ++j) {
            Id number = AT(ids, j);
            if (!number) return 0;
            row->edges[j] = INT0(number, "intValue");
            if (row->edges[j] < 0) return 0;
        }
    }
    return 1;
}

static const RbOccupationRow *occupation_named_row(const RbOccupationRow *rows, unsigned count,
                                                    const char *name)
{
    const RbOccupationRow *match = NULL;
    unsigned i;
    for (i = 0; i < count; ++i) {
        if (!strcmp(rows[i].name, name)) {
            if (match) return NULL;
            match = &rows[i];
        }
    }
    return match;
}

static int occupation_row_matches(const RbOccupationRow *a, const RbOccupationRow *b, int invert)
{
    return b && a->label_id == b->label_id && a->active == b->active &&
        b->selected == (invert ? !a->selected : a->selected) && a->count == b->count &&
        memcmp(a->edges, b->edges, a->count * sizeof(a->edges[0])) == 0;
}

static int occupation_document_matches(Id doc, Id doc_name, const RbOccupationRow *rows, unsigned count)
{
    static RbOccupationRow archive[RB_OCC_MAX_ROWS];
    unsigned archive_count, i;
    Id list = SEND0(doc, "arrayOfOccupationInfos");
    if (!occupation_read_rows(list, doc_name, archive, &archive_count) || archive_count != count ||
        UINT0(list, "count") != archive_count) return 0;
    for (i = 0; i < count; ++i) {
        const RbOccupationRow *stored = occupation_named_row(archive, archive_count, rows[i].name);
        if (!stored || stored->label_id != rows[i].label_id || stored->count != rows[i].count ||
            stored->selected != rows[i].selected ||
            memcmp(stored->edges, rows[i].edges, stored->count * sizeof(stored->edges[0]))) return 0;
    }
    return 1;
}

static int occupation_open_document(const char *path, Id *selected, Id *doc_name)
{
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[80];
    Id list = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned count = list ? UINT0(list, "count") : 0;
    unsigned i, matches = 0;
    size_t root_len = wcslen(g_observe_root);
    if (!path || !root_len || !count || count > 100u ||
        !rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, RB_MAX_PATH_LEN,
                                      error, sizeof(error)) ||
        _wcsnicmp(wide, g_observe_root, root_len) != 0 || wide[root_len] != L'\\') return 0;
    *selected = observe_document(wide);
    if (!*selected) return 0;
    *doc_name = SEND0(*selected, "fileNameWithoutPathAndExtension");
    if (!*doc_name) return 0;
    for (i = 0; i < count; ++i) {
        Id candidate = SEND0(AT(list, i), "fileNameWithoutPathAndExtension");
        if (candidate && CHAR1(candidate, "isEqualToString:", *doc_name)) ++matches;
    }
    return matches == 1u;
}

static int occupation_activate(Id app, Id doc)
{
    Id window = SEND0(doc, "docWindow");
    if (!window) return 0;
    if (CHAR0(window, "isMiniaturized")) VOID1(window, "deminiaturize:", NULL);
    VOID1(window, "makeKeyAndOrderFront:", NULL);
    if (SEND0(app, "currentDocument") != doc) {
        ensure_appkit_active();
        VOID1(window, "makeKeyAndOrderFront:", NULL);
    }
    return SEND0(app, "currentDocument") == doc;
}

static int occupation_select_rows(Id table, const RbOccupationRow *const *picked, unsigned count)
{
    Class table_class = g_lookup("NSTableView");
    unsigned i, j;
    Id selected, enumerator;
    if (!table || !table_class || !CHAR1(table, "isKindOfClass:", table_class) ||
        !g_get_method(table_class, SEL("selectRow:byExtendingSelection:"))) return 0;
    for (i = 0; i < count; ++i) {
        ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
            table, SEL("selectRow:byExtendingSelection:"), (int)picked[i]->row_index, (signed char)(i != 0));
    }
    enumerator = SEND0(table, "selectedRowEnumerator");
    selected = enumerator ? SEND0(enumerator, "allObjects") : NULL;
    if (!selected || UINT0(selected, "count") != count) return 0;
    for (i = 0; i < count; ++i) {
        Id number = AT(selected, i);
        int row;
        if (!number) return 0;
        row = INT0(number, "intValue");
        for (j = 0; j < count && (int)picked[j]->row_index != row; ++j) {}
        if (j == count) return 0;
    }
    return 1;
}

static int occupation_names_unique(Id global, const RbOccupationRow *const *picked, unsigned count)
{
    unsigned i, j, total = UINT0(global, "count");
    for (i = 0; i < count; ++i) {
        Id native_name = SEND0(AT(global, picked[i]->row_index), "occName");
        unsigned matches = 0;
        for (j = 0; native_name && j < total; ++j) {
            Id name = SEND0(AT(global, j), "occName");
            if (name && CHAR1(name, "isEqualToString:", native_name)) ++matches;
        }
        if (matches != 1u) return 0;
    }
    return 1;
}

static int occupation_add_edges(const RbJsonValue *list, Id doc, const RbOccupationRow *rows,
                                unsigned group_count, int *ids, Id *views, unsigned *count,
                                int *skipped, unsigned *skipped_count)
{
    unsigned i, j, k;
    if (!list || list->type != RB_JSON_ARRAY || !list->count || list->count > RB_OCC_MAX_EDGES) return 0;
    for (i = 0; i < list->count; ++i) {
        int id, assigned = 0;
        Id model, view;
        if (!rb_json_as_int(list->items[i], &id) || id < 0) return 0;
        model = find_edge_by_id(doc, id);
        view = model ? SEND0(model, "graphicView") : NULL;
        if (!view || !observe_exact_class(view, g_lookup("OTEdgeView"))) return 0;
        for (j = 0; j < *count; ++j) if (ids[j] == id) return 0;
        for (j = 0; j < *skipped_count; ++j) if (skipped[j] == id) return 0;
        for (j = 0; j < group_count && !assigned; ++j) {
            for (k = 0; k < rows[j].count; ++k) {
                if (rows[j].edges[k] == id) { assigned = 1; break; }
            }
        }
        if (assigned) {
            skipped[(*skipped_count)++] = id;
        } else {
            views[*count] = view;
            ids[(*count)++] = id;
        }
    }
    return 1;
}

static int occupation_set_worksheet_selection(Id app, Id doc, const Id *edges, unsigned count, Id label)
{
    Id canvas = SEND0(doc, "documentView"), selection;
    unsigned i;
    if (!observe_exact_class(canvas, g_lookup("OTDocView")) || SEND0(app, "currentDocView") != canvas) return 0;
    VOID0(canvas, "deselectAll");
    if (label) VOID0(label, "select");
    for (i = 0; i < count; ++i) VOID0(edges[i], "select");
    selection = SEND0(canvas, "selectedGraphicViews");
    if (!selection || UINT0(selection, "count") != count + (label ? 1u : 0u) ||
        (label && AT(selection, 0) != label)) return 0;
    for (i = 0; i < count; ++i) {
        if (AT(selection, i + (label ? 1u : 0u)) != edges[i]) return 0;
    }
    return 1;
}

static int occupation_collect_markers(Id doc, const RbOccupationRow *const *picked, unsigned count,
                                      Id *marker_ids, Id *anchor)
{
    Id markers = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    Id first = NULL;
    unsigned i, j;
    if (!markers) return 0;
    for (i = 0; i < count; ++i) {
        const RbOccupationRow *row = picked[i];
        for (j = 0; j < row->count + (row->label_id >= 0 ? 1u : 0u); ++j) {
            int id = j < row->count ? row->edges[j] : row->label_id;
            Id model = j < row->count ? find_edge_by_id(doc, id) : find_graphic_by_id(doc, id);
            Id view = model ? SEND0(model, "graphicView") : NULL;
            Id number;
            if (!view || (j == row->count && !CHAR0(view, "isLabelView"))) return 0;
            number = SEND_UINT(g_lookup("NSNumber"), "numberWithInt:", (unsigned)id);
            if (!number) return 0;
            if (!CHAR1(markers, "containsObject:", number)) VOID1(markers, "addObject:", number);
            if (!first) first = model;
        }
    }
    if (!first) return 0;
    *marker_ids = markers;
    *anchor = first;
    return 1;
}

static void occupation_write_numbers(RbJsonBuf *out, const int *ids, unsigned count)
{
    unsigned i;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, ids[i]);
    }
    rb_jbuf_char(out, ']');
}

static void occupation_write_rows(RbJsonBuf *out, const RbOccupationRow *rows, unsigned count)
{
    unsigned i;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        const RbOccupationRow *row = &rows[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "row_index", 1); rb_jbuf_uint(out, row->row_index);
        rb_jbuf_key(out, "edge_ids", 1); occupation_write_numbers(out, row->edges, row->count);
        rb_jbuf_key(out, "label_id", 1);
        if (row->label_id >= 0) rb_jbuf_int(out, row->label_id);
        else rb_jbuf_null(out);
        rb_jbuf_key(out, "selected_for_output", 1); rb_jbuf_bool(out, row->selected);
        rb_jbuf_key(out, "active", 1); rb_jbuf_bool(out, row->active);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_occupation_table(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document"));
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *names = rb_json_get(ctx->params, "group_names");
    const RbJsonValue *edge_list = rb_json_get(ctx->params, "edge_ids");
    const RbJsonValue *label_value = rb_json_get(ctx->params, "label_id");
    const RbJsonValue *skip_value = rb_json_get(ctx->params, "skip_existing_edges");
    RbOccupationCommand command = occupation_command(action);
    Id app = get_controller(), control = app ? SEND0(app, "simController") : NULL, sim = active_simulation();
    Id doc, doc_name, global, table, label = NULL, markers = NULL, anchor = NULL;
    static RbOccupationRow before[RB_OCC_MAX_ROWS], after[RB_OCC_MAX_ROWS];
    const RbOccupationRow *picked[RB_OCC_MAX_SELECTION], *created = NULL;
    Id views[RB_OCC_MAX_EDGES];
    int edge_ids[RB_OCC_MAX_EDGES], skipped[RB_OCC_MAX_EDGES];
    unsigned before_count, after_count, global_before, picked_count = 0, added_count = 0, skipped_count = 0, i, j;
    int state, locked, dirty_before, dirty_after, label_id = -1, skip_existing = 0;
    float clock;
    const Ivar *lock_ivar;
    int changes_table = command == RB_OCC_ADD || command == RB_OCC_DELETE || command == RB_OCC_INVERT;
    if (!ctx->params || !path || command == RB_OCC_INVALID ||
        ctx->params->count != 2u + (names ? 1u : 0u) + (edge_list ? 1u : 0u) +
                             (label_value ? 1u : 0u) + (skip_value ? 1u : 0u) ||
        (command == RB_OCC_ADD) != (edge_list != NULL) ||
        (command == RB_OCC_ADD && names) ||
        ((label_value || skip_value) && command != RB_OCC_ADD) ||
        ((command == RB_OCC_DELETE || command == RB_OCC_INVERT || command == RB_OCC_SHOW) != (names != NULL)) ||
        (label_value && (!rb_json_as_int(label_value, &label_id) || label_id < 0)) ||
        (skip_value && !rb_json_as_bool(skip_value, &skip_existing))) goto invalid;
    if (!g_gui_runfile[0] || !app || !observe_exact_class(control, g_lookup("OTSimController")) ||
        !sim || CHAR0(app, "scriptInitOrScriptMode")) goto unavailable;
    state = observe_state(sim);
    if (state != 0 && state != 2) goto unavailable;
    if (!ensure_owned_gui_run_imported(app, control)) goto unavailable;
    sim = active_simulation();
    if (!sim || observe_state(sim) != state) goto unavailable;
    clock = FLOAT0(sim, "simulationTime");
    if (!isfinite(clock)) goto unavailable;
    if (!occupation_open_document(path, &doc, &doc_name)) {
        write_error_json(&ctx->response, ctx->id_val, "OCCUPATION_WORKSHEET_UNAVAILABLE",
                         "Select a uniquely named worksheet already loaded under the owned run directory");
        return;
    }
    lock_ivar = g_get_ivar(g_lookup("OTSimController"), "lockedWhileSimulation");
    if (!lock_ivar) goto unavailable;
    locked = *((const BYTE *)control + lock_ivar->offset) != 0;
    if (changes_table && locked) {
        write_error_json(&ctx->response, ctx->id_val, "OCCUPATION_TABLE_LOCKED",
                         "OpenTrack locks Add, Delete and Invert until the current simulation has ended");
        return;
    }
    table = read_sim_controller_outlet(control, "occupationTableView");
    global = SEND0(control, "arrayOfOccupationInfos");
    if (!table || !occupation_read_rows(global, doc_name, before, &before_count)) goto unavailable;
    global_before = UINT0(global, "count");
    dirty_before = CHAR0(doc, "isDirty") != 0;
    if (changes_table && !occupation_document_matches(doc, doc_name, before, before_count)) goto mismatch;
    if (names) {
        if (names->type != RB_JSON_ARRAY || !names->count || names->count > RB_OCC_MAX_SELECTION) goto invalid;
        for (i = 0; i < names->count; ++i) {
            const char *name = rb_json_as_string(names->items[i]);
            if (!name || !name[0] || strlen(name) > RB_MAX_NAME_LEN) goto invalid;
            picked[i] = occupation_named_row(before, before_count, name);
            if (!picked[i]) goto invalid;
            for (j = 0; j < i; ++j) if (picked[j] == picked[i]) goto invalid;
        }
        picked_count = (unsigned)names->count;
        /* Invert broadcasts names to every original open worksheet. */
        if (command == RB_OCC_INVERT && !occupation_names_unique(global, picked, picked_count)) {
            write_error_json(&ctx->response, ctx->id_val, "OCCUPATION_NAME_AMBIGUOUS",
                             "The stock Invert action addresses this occupation name in multiple worksheets");
            return;
        }
    }
    if (command == RB_OCC_ADD) {
        if (!CHAR0(app, "isLicensed")) goto unavailable;
        if (!occupation_add_edges(edge_list, doc, before, before_count, edge_ids, views,
                                  &added_count, skipped, &skipped_count)) goto invalid;
        if ((skipped_count && !skip_existing) || !added_count) {
            write_error_json(&ctx->response, ctx->id_val, "OCCUPATION_EDGE_ALREADY_ASSIGNED",
                             "The original occupation group already owns at least one requested Edge");
            return;
        }
        if (before_count == RB_OCC_MAX_ROWS || global_before == RB_OCC_MAX_TABLE) goto unavailable;
        if (label_value) {
            Id model = find_graphic_by_id(doc, label_id);
            label = model ? SEND0(model, "graphicView") : NULL;
            if (!label || !CHAR0(label, "isLabelView")) goto invalid;
        }
        if (!occupation_activate(app, doc) ||
            !occupation_set_worksheet_selection(app, doc, views, added_count, label)) goto unavailable;
        VOID1(control, "occupationAddPressed:", NULL);
    } else if (command != RB_OCC_LIST) {
        if (command == RB_OCC_SHOW && !occupation_collect_markers(doc, picked, picked_count, &markers, &anchor)) goto invalid;
        if (!occupation_activate(app, doc) || !occupation_select_rows(table, picked, picked_count)) goto unavailable;
        if (command == RB_OCC_SHOW) {
            VOID1(doc, "scrollToVisible:", anchor);
            ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(
                doc, SEL("markMultiple:andIdentificationNumberArray:"), doc, markers);
        } else {
            VOID1(control, command == RB_OCC_DELETE ? "occupationDeletePressed:" : "occupationInvertPressed:", NULL);
        }
    }
    if (active_simulation() != sim || observe_state(sim) != state ||
        observe_float_bits(FLOAT0(sim, "simulationTime")) != observe_float_bits(clock) ||
        SEND0(control, "arrayOfOccupationInfos") != global ||
        !occupation_read_rows(global, doc_name, after, &after_count)) goto mismatch;
    dirty_after = CHAR0(doc, "isDirty") != 0;
    if (changes_table) {
        unsigned want = command == RB_OCC_ADD ? before_count + 1u :
                        command == RB_OCC_DELETE ? before_count - picked_count : before_count;
        if (after_count != want || UINT0(global, "count") != global_before - before_count + want ||
            !dirty_after || !occupation_document_matches(doc, doc_name, after, after_count)) goto mismatch;
    } else if (after_count != before_count || UINT0(global, "count") != global_before ||
               dirty_before != dirty_after) goto mismatch;
    for (i = 0; i < before_count; ++i) {
        const RbOccupationRow *updated = occupation_named_row(after, after_count, before[i].name);
        for (j = 0; j < picked_count && picked[j] != &before[i]; ++j) {}
        if (command == RB_OCC_DELETE && j < picked_count) {
            if (updated) goto mismatch;
        } else if (!occupation_row_matches(&before[i], updated, command == RB_OCC_INVERT && j < picked_count)) {
            goto mismatch;
        }
    }
    if (command == RB_OCC_ADD) {
        for (i = 0; i < after_count; ++i) {
            if (!occupation_named_row(before, before_count, after[i].name)) {
                if (created) goto mismatch;
                created = &after[i];
            }
        }
        if (!created || created->count != added_count || !created->active || !created->selected ||
            created->label_id != label_id || memcmp(created->edges, edge_ids, added_count * sizeof(edge_ids[0]))) goto mismatch;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "document", 1); rb_jbuf_str(&ctx->response, path);
    rb_jbuf_key(&ctx->response, "simulation_state", 1);
    rb_jbuf_str(&ctx->response, state == 2 ? "paused" : g_gui_started ? "stopped" : "ready");
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, clock);
    rb_jbuf_key(&ctx->response, "simulation_time_bits", 1); rb_jbuf_uint(&ctx->response, observe_float_bits(clock));
    rb_jbuf_key(&ctx->response, "changes_locked", 1); rb_jbuf_bool(&ctx->response, locked);
    rb_jbuf_key(&ctx->response, "worksheet_dirty", 1); rb_jbuf_bool(&ctx->response, dirty_after);
    rb_jbuf_key(&ctx->response, "created_group", 1);
    if (created) rb_jbuf_str(&ctx->response, created->name);
    else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "skipped_edge_ids", 1); occupation_write_numbers(&ctx->response, skipped, skipped_count);
    rb_jbuf_key(&ctx->response, "matched_group_names", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < picked_count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, picked[i]->name);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "marked_graphic_ids", 1); rb_jbuf_char(&ctx->response, '[');
    if (markers) {
        unsigned count = UINT0(markers, "count");
        for (i = 0; i < count; ++i) {
            if (i) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_int(&ctx->response, INT0(AT(markers, i), "intValue"));
        }
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "before_groups", 1); occupation_write_rows(&ctx->response, before, before_count);
    rb_jbuf_key(&ctx->response, "after_groups", 1); occupation_write_rows(&ctx->response, after, after_count);
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Select exact local occupation group names, or Add with distinct local physical Edge IDs");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "OCCUPATION_TABLE_UNAVAILABLE",
                     "The owned original GUI session could not bind the occupation table and its selection");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH",
                     "The native occupation table, worksheet groups, or simulation state differed from the expected result");
}

