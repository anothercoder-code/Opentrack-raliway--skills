/* Functions > Connect Selected Vertices. Replay the original action only once
 * its ordered End pairs and consequential safety-element merges are approved. */
typedef struct {
    Id model;
    Id first_edge, second_edge;
    OtLoc location;
    int direction;
    int blocked;
    int connector;
} RbConnectVertex;

typedef struct {
    Id model;
    Id projected_members;
    unsigned parent;
    unsigned graphic_index;
    int id;
} RbConnectElement;

typedef struct {
    Id ends[2];
    Id edge;
} RbConnectEdge;

typedef struct {
    Id model;
    int id;
    int absorbed;
} RbConnectGraphic;

typedef struct {
    RbWorksheetSelectionPlan selection;
    Id graphics;
    Id before;
    RbConnectGraphic *original;
    RbConnectVertex vertices[RB_MAX_BATCH_IDS];
    RbConnectEdge edges[RB_MAX_BATCH_IDS / 2u];
    RbConnectElement elements[RB_MAX_BATCH_IDS];
    int merge_ids[RB_MAX_BATCH_IDS / 2u][2];
    unsigned graphic_count, view_count, vertex_count, edge_count, element_count, merge_count;
    int highest;
} RbConnectWorksheet;

static int connect_vertices_direction(const OtLoc *location)
{
    if (location->align.y == 0) {
        if (location->align.x == 1) return 0; /* seek left */
        if (location->align.x == 2) return 1; /* seek right */
    }
    if (location->align.x == 0) {
        if (location->align.y == 4) return 2; /* seek higher Y */
        if (location->align.y == 3) return 3; /* seek lower Y */
    }
    return -1;
}

static int connect_vertices_plan_edges(RbConnectWorksheet *job)
{
    Class end_class = g_lookup("OTEndModel");
    unsigned i, j;
    if (!end_class) return 0;
    for (i = 0; i < UINT0(job->before, "count"); ++i) {
        Id view = AT(job->before, i);
        Id end = SEND0(view, "graphicModel");
        RbConnectVertex *vertex;
        if (!CHAR0(view, "isEndView")) continue;
        if (!CHAR1(end, "isKindOfClass:", end_class)) return 0;
        vertex = &job->vertices[job->vertex_count++];
        vertex->model = end;
        vertex->first_edge = SEND0(end, "getFirstEdge");
        vertex->second_edge = SEND0(end, "getSecondEdge");
        if (!vertex->first_edge && vertex->second_edge) return 0;
        vertex->blocked = vertex->first_edge != NULL;
        vertex->connector = CHAR0(end, "isConnModel") != 0;
        VOID_LOC_OUT(end, "loc:", &vertex->location);
        if (!isfinite(vertex->location.origin.x) || !isfinite(vertex->location.origin.y)) return 0;
        vertex->direction = connect_vertices_direction(&vertex->location);
    }

    /* Stock scans the ordered selection twice per candidate. A distance of
     * exactly 10000, a tie with an earlier candidate, and the same axis
     * coordinate are excluded. The other axis is deliberately unrestricted. */
    for (i = 0; i < job->vertex_count; ++i) {
        RbConnectVertex *anchor = &job->vertices[i], *partner = NULL;
        RbConnectEdge *row;
        float best = 10000.0f;
        int direction = anchor->direction;
        if (anchor->blocked || anchor->connector || direction < 0) continue;
        for (j = 0; j < job->vertex_count; ++j) {
            RbConnectVertex *candidate = &job->vertices[j];
            volatile float distance;
            if (candidate->blocked || candidate->direction != (direction ^ 1)) continue;
            if (direction == 0) distance = anchor->location.origin.x - candidate->location.origin.x;
            else if (direction == 1) distance = candidate->location.origin.x - anchor->location.origin.x;
            else if (direction == 2) distance = candidate->location.origin.y - anchor->location.origin.y;
            else distance = anchor->location.origin.y - candidate->location.origin.y;
            if (distance > 0.0f && distance < best) {
                best = distance;
                partner = candidate;
            }
        }
        /* The native nearest helpers can return a connector. Only the
         * outer action rejects it, without trying the second-best candidate. */
        if (!partner || partner->connector) continue;
        row = &job->edges[job->edge_count++];
        row->ends[0] = direction & 1 ? anchor->model : partner->model;
        row->ends[1] = direction & 1 ? partner->model : anchor->model;
        anchor->blocked = partner->blocked = 1;
    }
    return 1;
}

static int connect_vertices_capture_graphics(RbConnectWorksheet *job)
{
    unsigned i;
    for (i = 0; i < job->graphic_count; ++i) {
        RbConnectGraphic *row = &job->original[i];
        row->model = AT(job->graphics, i);
        if (!row->model) return 0;
        row->id = -1;
        if (!CHAR1(row->model, "isKindOfClass:", job->selection.model_class)) continue;
        row->id = INT0(row->model, "identification");
        if (row->id < 0 || row->id > job->highest) return 0;
    }
    return 1;
}

static int connect_vertices_element(RbConnectWorksheet *job, Id end)
{
    Id element = SEND0(end, "element");
    RbConnectElement *row;
    unsigned i, location, count;
    Id source, unique;
    for (i = 0; i < job->element_count; ++i) {
        if (job->elements[i].model == element) {
            return CHAR1(SEND0(element, "ends"), "containsObject:", end) ? (int)i : -1;
        }
    }
    /* Only groups with ordinary model-only storage are reviewed here. The
     * stock delete path would also detach a label if one were present. */
    if (!observe_exact_class(element, g_lookup("OTElement")) ||
        SEND0(element, "document") != job->selection.doc ||
        SEND0(element, "graphicView") || SEND0(element, "label")) return -1;
    for (location = 0; location < job->graphic_count; ++location)
        if (job->original[location].model == element) break;
    if (location == job->graphic_count || job->original[location].id < 0) return -1;
    for (i = 0; i < job->element_count; ++i) {
        if (job->elements[i].id == job->original[location].id) return -1;
    }
    source = SEND0(element, "ends");
    count = source ? UINT0(source, "count") : 0u;
    if (!count || count > job->graphic_count || !CHAR1(source, "containsObject:", end)) return -1;
    row = &job->elements[job->element_count];
    row->model = element;
    row->projected_members = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    unique = worksheet_selection_make_set();
    if (!row->projected_members || !unique) return -1;
    for (i = 0; i < count; ++i) {
        Id member = AT(source, i);
        if (!member || !CHAR0(member, "isEndModel") || SEND0(member, "element") != element ||
            SEND0(member, "document") != job->selection.doc ||
            CHAR1(unique, "containsObject:", member)) return -1;
        VOID1(unique, "addObject:", member);
        VOID1(row->projected_members, "addObject:", member);
    }
    row->graphic_index = location;
    row->id = job->original[location].id;
    row->parent = job->element_count;
    return (int)job->element_count++;
}

static unsigned connect_vertices_surviving_element(const RbConnectWorksheet *job, unsigned index)
{
    while (job->elements[index].parent != index) index = job->elements[index].parent;
    return index;
}

static int connect_vertices_plan_elements(RbConnectWorksheet *job)
{
    unsigned i;
    for (i = 0; i < job->edge_count; ++i) {
        unsigned left, right, j, count;
        int left_index = connect_vertices_element(job, job->edges[i].ends[0]);
        int right_index = connect_vertices_element(job, job->edges[i].ends[1]);
        if (left_index < 0 || right_index < 0) return 0;
        left = connect_vertices_surviving_element(job, (unsigned)left_index);
        right = connect_vertices_surviving_element(job, (unsigned)right_index);
        if (left == right) continue;
        count = UINT0(job->elements[right].projected_members, "count");
        if (count > job->graphic_count - UINT0(job->elements[left].projected_members, "count")) return 0;
        for (j = 0; j < count; ++j) {
            VOID1(job->elements[left].projected_members, "addObject:", AT(job->elements[right].projected_members, j));
        }
        job->elements[right].parent = left;
        job->original[job->elements[right].graphic_index].absorbed = 1;
        job->merge_ids[job->merge_count][0] = job->elements[left].id;
        job->merge_ids[job->merge_count++][1] = job->elements[right].id;
    }
    return 1;
}

static int connect_vertices_groups_verified(const RbConnectWorksheet *job)
{
    unsigned i, j;
    for (i = 0; i < job->element_count; ++i) {
        const RbConnectElement *row = &job->elements[i];
        Id members;
        unsigned count;
        if (row->parent != i) continue;
        members = SEND0(row->model, "ends");
        count = UINT0(row->projected_members, "count");
        if (!members || count != UINT0(members, "count")) return 0;
        for (j = 0; j < count; ++j) {
            Id member = AT(members, j);
            if (member != AT(row->projected_members, j) || SEND0(member, "element") != row->model) return 0;
        }
    }
    return 1;
}

static int connect_vertices_verify(RbConnectWorksheet *job, Id after, int applied)
{
    Class edge_class = g_lookup("OTEdgeModel");
    unsigned i, index = 0, old_selected = UINT0(job->before, "count");
    unsigned added = applied ? job->edge_count : 0u, removed = applied ? job->merge_count : 0u;
    Id doc = job->selection.doc;

    if (!after || UINT0(after, "count") != old_selected + added ||
        UINT0(job->selection.views, "count") != job->view_count + added ||
        UINT0(job->graphics, "count") != job->graphic_count - removed + added ||
        INT0(doc, "highestGivenID") != job->highest + (int)added) return 0;
    for (i = 0; i < old_selected; ++i) {
        if (AT(after, i) != AT(job->before, i)) return 0;
    }
    for (i = 0; i < job->graphic_count; ++i) {
        const RbConnectGraphic *row = &job->original[i];
        if (applied && row->absorbed) continue;
        if (AT(job->graphics, index++) != row->model ||
            (row->id >= 0 && INT0(row->model, "identification") != row->id)) return 0;
    }
    for (i = 0; i < added; ++i) {
        RbConnectEdge *row = &job->edges[i];
        Id edge = AT(job->graphics, index++), selected_view = AT(after, old_selected + i);
        if (!observe_exact_class(edge, edge_class) || SEND0(edge, "document") != doc ||
            SEND0(edge, "graphicView") != selected_view || !CHAR0(selected_view, "isEdgeView") ||
            INT0(edge, "identification") != job->highest + (int)i + 1 ||
            SEND0(edge, "end1") != row->ends[0] || SEND0(edge, "end2") != row->ends[1] ||
            SEND0(row->ends[0], "getFirstEdge") != edge || SEND0(row->ends[1], "getFirstEdge") != edge ||
            SEND0(row->ends[0], "getSecondEdge") || SEND0(row->ends[1], "getSecondEdge") ||
            !SEND0(edge, "element") || SEND0(edge, "element") != SEND0(row->ends[1], "element")) return 0;
        row->edge = edge;
    }
    for (i = 0; i < job->vertex_count; ++i) {
        const RbConnectVertex *vertex = &job->vertices[i];
        OtLoc current;
        VOID_LOC_OUT(vertex->model, "loc:", &current);
        if (memcmp(&current, &vertex->location, sizeof(current)) ||
            ((!applied || !vertex->blocked || vertex->first_edge) &&
             (SEND0(vertex->model, "getFirstEdge") != vertex->first_edge ||
              SEND0(vertex->model, "getSecondEdge") != vertex->second_edge))) return 0;
    }
    return !applied || connect_vertices_groups_verified(job);
}

static int connect_vertices_json_pair(const RbJsonValue *row, int first, int second)
{
    int a, b;
    return row && row->type == RB_JSON_ARRAY && row->count == 2u &&
           rb_json_as_int(row->items[0], &a) && rb_json_as_int(row->items[1], &b) &&
           a == first && b == second;
}

static void connect_vertices_write_pair(RbJsonBuf *out, int first, int second)
{
    rb_jbuf_char(out, '['); rb_jbuf_int(out, first);
    rb_jbuf_char(out, ','); rb_jbuf_int(out, second); rb_jbuf_char(out, ']');
}

static void connect_vertices_receipt(RbExecCtx *ctx, RbDocSlot *slot, const RbConnectWorksheet *job, Id after,
                                     const char *action, int applied, int dirty_before, int topo_before)
{
    RbJsonBuf *out = &ctx->response;
    unsigned i;
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "doc_handle", 0); rb_jbuf_uint(out, slot->handle_id);
    rb_jbuf_key(out, "doc_epoch", 1); rb_jbuf_uint(out, slot->doc_epoch);
    rb_jbuf_key(out, "action", 1); rb_jbuf_str(out, action);
    rb_jbuf_key(out, "original_selector", 1); rb_jbuf_str(out, "connectSelectedVertices:");
    rb_jbuf_key(out, "original_action_called", 1); rb_jbuf_bool(out, applied);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, !applied ? "reviewed" : job->edge_count ? "connected" : "no_eligible_pairs");
    rb_jbuf_key(out, "before_selected_graphic_ids", 1); worksheet_selection_write_ids(out, job->before);
    rb_jbuf_key(out, "after_selected_graphic_ids", 1); worksheet_selection_write_ids(out, after);
    rb_jbuf_key(out, "dirty_before", 1); rb_jbuf_bool(out, dirty_before);
    rb_jbuf_key(out, "dirty_after", 1); rb_jbuf_bool(out, CHAR0(job->selection.doc, "isDirty") != 0);
    rb_jbuf_key(out, "topology_dirty_before", 1); rb_jbuf_bool(out, topo_before);
    rb_jbuf_key(out, "topology_dirty_after", 1); rb_jbuf_bool(out, CHAR0(job->selection.doc, "isDirtyTopo") != 0);
    rb_jbuf_key(out, "planned_edge_end_pairs", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job->edge_count; ++i) {
        const RbConnectEdge *row = &job->edges[i];
        if (i) rb_jbuf_char(out, ',');
        connect_vertices_write_pair(out, INT0(row->ends[0], "identification"), INT0(row->ends[1], "identification"));
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "planned_element_merges", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < job->merge_count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        connect_vertices_write_pair(out, job->merge_ids[i][0], job->merge_ids[i][1]);
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "added_edges", 1); rb_jbuf_char(out, '[');
    for (i = 0; applied && i < job->edge_count; ++i) {
        const RbConnectEdge *row = &job->edges[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "edge_id", 0); rb_jbuf_int(out, INT0(row->edge, "identification"));
        rb_jbuf_key(out, "end1_id", 1); rb_jbuf_int(out, INT0(row->ends[0], "identification"));
        rb_jbuf_key(out, "end2_id", 1); rb_jbuf_int(out, INT0(row->ends[1], "identification"));
        rb_jbuf_key(out, "element_id", 1); rb_jbuf_int(out, INT0(SEND0(row->edge, "element"), "identification"));
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static void connect_vertices_execute(RbExecCtx *ctx, RbConnectWorksheet *job, RbDocSlot *slot, Id app,
                                      const char *action, int apply, const RbJsonValue *pairs,
                                      const RbJsonValue *merges)
{
    Id after, doc = job->selection.doc;
    unsigned i;
    int dirty = CHAR0(doc, "isDirty") != 0, topo = CHAR0(doc, "isDirtyTopo") != 0;
    if (!connect_vertices_capture_graphics(job) || !connect_vertices_plan_edges(job) ||
        job->highest > 0x7fffffff - (int)job->edge_count || !connect_vertices_plan_elements(job)) {
        write_error_json(&ctx->response, ctx->id_val, "CONNECT_VERTICES_SCOPE_INVALID",
                         "The native End, safety group or next graphic ID cannot be verified");
        return;
    }
    if (apply) {
        if (pairs->count != job->edge_count || merges->count != job->merge_count) goto plan_changed;
        for (i = 0; i < job->edge_count; ++i) {
            const RbConnectEdge *row = &job->edges[i];
            if (!connect_vertices_json_pair(pairs->items[i], INT0(row->ends[0], "identification"),
                                            INT0(row->ends[1], "identification"))) goto plan_changed;
        }
        for (i = 0; i < job->merge_count; ++i) {
            if (!connect_vertices_json_pair(merges->items[i], job->merge_ids[i][0], job->merge_ids[i][1]))
                goto plan_changed;
        }
        /* Invalidate the write epoch before any native side effects so a
         * native exception cannot leave a caller's old epoch looking valid. */
        if (job->edge_count) ++g_policy.world_epoch;
        VOID1(job->selection.canvas, "connectSelectedVertices:", NULL);
    }
    if (!doc_is_live(doc) || SEND0(app, "currentDocument") != doc ||
        SEND0(app, "currentDocView") != job->selection.canvas ||
        SEND0(doc, "graphicArray") != job->graphics ||
        SEND0(job->selection.canvas, "graphicViews") != job->selection.views) goto changed;
    after = worksheet_selection_snapshot(&job->selection);
    if (!connect_vertices_verify(job, after, apply) ||
        ((apply && job->edge_count)
            ? (!CHAR0(doc, "isDirty") || !CHAR0(doc, "isDirtyTopo"))
            : ((CHAR0(doc, "isDirty") != 0) != dirty || (CHAR0(doc, "isDirtyTopo") != 0) != topo))) goto changed;
    connect_vertices_receipt(ctx, slot, job, after, action, apply, dirty, topo);
    return;
plan_changed:
    write_error_json(&ctx->response, ctx->id_val, "CONNECT_VERTICES_PLAN_CHANGED",
                     "The approved End pairs or safety-element merges differ from the current ordered selection");
    return;
changed:
    write_error_json(&ctx->response, ctx->id_val, "CONNECT_VERTICES_READBACK_MISMATCH",
                     "Native effects differed from the reviewed plan; inspect the live worksheet before any retry or save");
}

static void handle_worksheet_connect_selected_vertices(RbExecCtx *ctx)
{
    const RbJsonValue *params = ctx->params;
    const char *action = rb_json_as_string(rb_json_get(params, "action"));
    const RbJsonValue *expected = rb_json_get(params, "expected_selected_graphic_ids");
    const RbJsonValue *pairs = rb_json_get(params, "expected_edge_end_pairs");
    const RbJsonValue *merges = rb_json_get(params, "expected_element_merges");
    RbConnectWorksheet job = {0};
    RbDocSlot *slot;
    Id app, selected;
    char code[64], message[160];
    int apply;

    if (!params || !action || !expected || expected->type != RB_JSON_ARRAY ||
        expected->count > RB_MAX_BATCH_IDS) goto invalid;
    apply = strcmp(action, "apply") == 0;
    if (apply ? (params->count != 5u || !pairs || pairs->type != RB_JSON_ARRAY ||
                 pairs->count > RB_MAX_BATCH_IDS / 2u || !merges || merges->type != RB_JSON_ARRAY ||
                 merges->count > RB_MAX_BATCH_IDS / 2u)
              : (params->count != 3u || strcmp(action, "inspect"))) goto invalid;
    slot = resolve_live_doc(params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    job.selection.doc = (Id)slot->doc_ptr;
    job.selection.canvas = SEND0(job.selection.doc, "documentView");
    if (!app || !observe_exact_class(job.selection.canvas, g_lookup("OTDocView")) ||
        !observe_exact_class(job.selection.doc, g_lookup("OTDocument")) ||
        SEND0(app, "currentDocument") != job.selection.doc ||
        SEND0(app, "currentDocView") != job.selection.canvas) goto unavailable;
    if (apply && !CHAR0(app, "isLicensed")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "Original worksheet mutation requires an authorized editor session");
        return;
    }

    job.selection.views = SEND0(job.selection.canvas, "graphicViews");
    job.selection.model_class = g_lookup("OTGraphicModel");
    job.selection.view_class = g_lookup("OTGraphicView");
    job.graphics = SEND0(job.selection.doc, "graphicArray");
    selected = SEND0(job.selection.canvas, "selectedGraphicViews");
    if (!job.selection.views || !job.selection.model_class || !job.selection.view_class ||
        !job.graphics || !selected) goto unavailable;
    if (UINT0(selected, "count") > RB_MAX_BATCH_IDS) {
        write_error_json(&ctx->response, ctx->id_val, "CONNECT_VERTICES_SELECTION_LIMIT",
                         "The native action is bound to an exact selection of at most 512 graphic views");
        return;
    }
    job.graphic_count = UINT0(job.graphics, "count");
    job.view_count = UINT0(job.selection.views, "count");
    job.highest = INT0(job.selection.doc, "highestGivenID");
    if (job.graphic_count > RB_SELECTION_MAX_CANVAS_VIEWS || job.view_count > RB_SELECTION_MAX_CANVAS_VIEWS ||
        job.highest < -1 || !(job.before = worksheet_selection_snapshot(&job.selection))) goto unavailable;
    if (!worksheet_selection_matches_input(job.before, expected)) {
        write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SELECTION_CHANGED",
                         "The original ordered worksheet selection changed");
        return;
    }

    job.original = (RbConnectGraphic *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                   (job.graphic_count ? job.graphic_count : 1u) * sizeof(*job.original));
    if (!job.original) goto unavailable;
    __try {
        connect_vertices_execute(ctx, &job, slot, app, action, apply, pairs, merges);
    } __finally {
        HeapFree(GetProcessHeap(), 0, job.original);
    }
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Supply inspect with exact selected IDs; for apply include approved ordered End pairs and element merges");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "CONNECT_VERTICES_UNAVAILABLE",
                     "Use a bounded active original worksheet in the owned editing session");
}
