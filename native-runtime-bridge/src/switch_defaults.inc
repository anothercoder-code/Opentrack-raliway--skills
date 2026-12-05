/* Stock Set Switch Default Positions uses each visible two-branch End's
 * physical position. Observe an active simulation only at a paused step. */
#define RB_DEFAULT_TURNOUTS 2048u
typedef struct {
    Id end;
    int heel_end_id;
    int toe_end_id;
    int first_edge_id;
    int second_edge_id;
    int live_position;
    int old_default;
} RbDefaultTurnout;

static int read_default_turnouts(Id doc, Id doc_view, const Ivar *position,
                                 RbDefaultTurnout rows[RB_DEFAULT_TURNOUTS], unsigned *size)
{
    const Ivar *views_var = g_get_ivar(g_lookup("OTDocView"), "gList");
    Id views = NULL;
    unsigned a, count;
    if (!views_var || !doc_view || !position) return 0;
    memcpy(&views, (const BYTE *)doc_view + views_var->offset, sizeof(views));
    count = views ? UINT0(views, "count") : 0u;
    if (!count || count > 100000u) return 0;
    for (a = 0; a < count; ++a) {
        Id view = AT(views, a), end, toe, first, second;
        RbDefaultTurnout *row;
        unsigned old;
        end = view ? SEND0(view, "graphicModel") : NULL;
        if (!end || !CHAR0(end, "isEndModel") || !CHAR0(end, "isSwitchForRelated")) continue;
        if (*size == RB_DEFAULT_TURNOUTS) return 0;
        toe = SEND0(end, "related");
        first = SEND0(end, "getFirstEdge");
        second = SEND0(end, "getSecondEdge");
        if (!toe || toe == end || SEND0(toe, "related") != end || !first || !second || first == second)
            return 0;
        row = &rows[*size];
        row->end = end;
        row->heel_end_id = INT0(end, "identification");
        row->toe_end_id = INT0(toe, "identification");
        row->first_edge_id = INT0(first, "identification");
        row->second_edge_id = INT0(second, "identification");
        memcpy(&row->live_position, (const BYTE *)end + position->offset, sizeof(row->live_position));
        row->old_default = INT0(end, "switchDefaultPosition");
        if (row->heel_end_id < 0 || row->toe_end_id < 0 || row->first_edge_id < 0 ||
            row->second_edge_id < 0 || row->live_position < 1 || row->live_position > 2 ||
            row->old_default < 1 || row->old_default > 2 ||
            find_end_by_id(doc, row->heel_end_id) != end || find_end_by_id(doc, row->toe_end_id) != toe ||
            find_edge_by_id(doc, row->first_edge_id) != first || find_edge_by_id(doc, row->second_edge_id) != second)
            return 0;
        for (old = 0; old < *size; ++old) if (rows[old].heel_end_id == row->heel_end_id) return 0;
        ++*size;
    }
    return 1;
}

static void handle_switch_defaults_from_actual(RbExecCtx *ctx)
{
    char error[160], code[64], ansi[RB_MAX_PATH_LEN], digest[65];
    WCHAR wide[RB_MAX_PATH_LEN];
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *commit = rb_json_get(ctx->params, "apply");
    RbPausedIntervention sample = {0};
    RbDefaultTurnout rows[RB_DEFAULT_TURNOUTS];
    unsigned size = 0, a;
    int apply = 0, observing = g_observe_root[0] != 0;
    Id doc, view;
    RbDocSlot *slot;
    const Ivar *position = g_get_ivar(g_lookup("OTEndModel"), "switchPosition");
    if (!ctx->params || ctx->params->count != (commit ? 3u : 2u) || !valid_sha256_text(sha) ||
        (commit && !rb_json_as_bool(commit, &apply)) ||
        (observing && (!path || apply)) || (!observing && path)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select one worksheet and its exact SHA; simulation observations are read-only");
        return;
    }
    if (observing) {
        if (rb_json_get(ctx->params, "doc_handle") ||
            !rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error))) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an exact worksheet in the owned run");
            return;
        }
        doc = paused_intervention_document(ctx, path, &sample);
        if (!doc) return;
    } else {
        Id simulation = active_simulation();
        slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
        if (!slot) {
            write_error_json(&ctx->response, ctx->id_val, code, error);
            return;
        }
        if (simulation && observe_state(simulation) != 0) {
            write_error_json(&ctx->response, ctx->id_val, "SIMULATION_RUNNING", "Use an owned paused observation session to read operating positions");
            return;
        }
        doc = (Id)slot->doc_ptr;
        wcsncpy_s(wide, RB_MAX_PATH_LEN, slot->source_path, _TRUNCATE);
        if (observe_document(wide) != doc) {
            write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REBOUND", "The worksheet no longer matches its bound path");
            return;
        }
    }
    if (!live_regular_digest(wide, digest) || strcmp(sha, digest)) {
        write_error_json(&ctx->response, ctx->id_val, "SOURCE_CHANGED", "The original worksheet file does not match");
        return;
    }
    view = SEND0(doc, "documentView");
    if (!read_default_turnouts(doc, view, position, rows, &size)) {
        write_error_json(&ctx->response, ctx->id_val, "TURNOUT_INVENTORY_INVALID", "The active worksheet has unreviewable turnout geometry or actual positions");
        return;
    }
    if (observing && !same_intervention_step(&sample)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original simulation did not stay at the same paused step");
        return;
    }
    if (apply) {
        VOID1(view, "setAllSwitchDefaultPositions:", NULL);
        ++g_policy.world_epoch;
        for (a = 0; a < size; ++a) {
            int current;
            memcpy(&current, (const BYTE *)rows[a].end + position->offset, sizeof(current));
            if (current != rows[a].live_position || INT0(rows[a].end, "switchDefaultPosition") != current) {
                write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "Original default does not match the reviewed actual position");
                return;
            }
        }
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_sha256", 0); rb_jbuf_str(&ctx->response, digest);
    rb_jbuf_key(&ctx->response, "applied_to_live_view", 1); rb_jbuf_bool(&ctx->response, apply);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1);
    if (observing) write_observe_time(&ctx->response, sample.clock); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "turnouts", 1); rb_jbuf_char(&ctx->response, '[');
    for (a = 0; a < size; ++a) {
        const RbDefaultTurnout *row = &rows[a];
        if (a) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "heel_end_id", 0); rb_jbuf_int(&ctx->response, row->heel_end_id);
        rb_jbuf_key(&ctx->response, "toe_end_id", 1); rb_jbuf_int(&ctx->response, row->toe_end_id);
        rb_jbuf_key(&ctx->response, "first_edge_id", 1); rb_jbuf_int(&ctx->response, row->first_edge_id);
        rb_jbuf_key(&ctx->response, "second_edge_id", 1); rb_jbuf_int(&ctx->response, row->second_edge_id);
        rb_jbuf_key(&ctx->response, "actual_position", 1); rb_jbuf_int(&ctx->response, row->live_position);
        rb_jbuf_key(&ctx->response, "saved_default_before", 1); rb_jbuf_int(&ctx->response, row->old_default);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
}
