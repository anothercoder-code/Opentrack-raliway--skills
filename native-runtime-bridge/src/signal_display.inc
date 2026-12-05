/* Original OTInspector display conversion for one current local Signal. */
#define RB_SIGNAL_ASPECT_CAPACITY 64u
#define RB_SIGNAL_ROUTE_CAPACITY 256u

typedef struct {
    Id holder;
    unsigned size;
    int codes[RB_SIGNAL_ASPECT_CAPACITY];
} RbSignalAspects;

typedef struct {
    Id route;
    int array_id;
    RbSignalAspects before, after;
} RbSignalRouteAspects;

static int signal_display_tag(int tag)
{
    return tag == 1 || tag == 2 || tag == 4 || tag == 5 || tag == 6;
}

static int signal_display_family(int type)
{
    if (type == 1 || type == 2 || type == 24 || type == 25 || type == 26) return 1;
    if (type == 3 || type == 27) return 2;
    return 0;
}

static int signal_display_read_aspects(Id entity, Id owner, RbSignalAspects *aspects)
{
    unsigned i, j;
    aspects->holder = SEND0(entity, "sigIndList");
    aspects->size = aspects->holder ? UINT0(aspects->holder, "count") : 0u;
    if (aspects->size > RB_SIGNAL_ASPECT_CAPACITY) return 0;
    for (i = 0; i < aspects->size; ++i) {
        Id row = AT(aspects->holder, i);
        if (!observe_exact_class(row, g_lookup("OTSigInd")) ||
            SEND0(row, "routeOrEnd") != owner) return 0;
        aspects->codes[i] = INT0(row, "indication");
        for (j = 0; j < i; ++j) if (aspects->codes[j] == aspects->codes[i]) return 0;
    }
    return 1;
}

static void signal_display_write_codes(RbJsonBuf *out, const RbSignalAspects *aspects)
{
    unsigned i;
    rb_jbuf_char(out, '[');
    for (i = 0; i < aspects->size; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, aspects->codes[i]);
    }
    rb_jbuf_char(out, ']');
}

#include "signal_display_cross_family.inc"

static void handle_configure_signal_display(RbExecCtx *ctx)
{
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "signal_name"));
    const RbJsonValue *new_type = rb_json_get(ctx->params, "signal_type");
    const RbJsonValue *documents = rb_json_get(ctx->params, "documents");
    char error_code[64], error[192], actual_name[RB_MAX_NAME_LEN + 2u];
    int signal_id, end_id, expected_type, expected_show, target_type, target_show;
    unsigned i, j, route_count;
    int family, target_family, cross_family;
    Id controller, doc, signal, end, routes, view;
    RbSignalAspects before, after;
    union {
        RbSignalRouteAspects routes[RB_SIGNAL_ROUTE_CAPACITY];
        RbSignalCrossState cross;
    } evidence = {0};
    RbDocSlot *slot = resolve_live_doc(ctx->params, error_code, sizeof(error_code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, error_code, error);
        return;
    }
    if (!ctx->params || ctx->params->count != 7u + (new_type ? 1u : 0u) + (documents ? 1u : 0u) ||
        !name || strlen(name) > RB_MAX_NAME_LEN ||
        !rb_json_as_int(rb_json_get(ctx->params, "signal_id"), &signal_id) || signal_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "end_id"), &end_id) || end_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "expected_signal_type"), &expected_type) ||
        !rb_json_as_int(rb_json_get(ctx->params, "expected_show_type"), &expected_show) ||
        !rb_json_as_int(rb_json_get(ctx->params, "show_type"), &target_show) ||
        !signal_display_tag(expected_show) || !signal_display_tag(target_show)) goto invalid;
    target_type = expected_type;
    if (new_type && !rb_json_as_int(new_type, &target_type)) goto invalid;
    family = signal_display_family(expected_type);
    target_family = signal_display_family(target_type);
    if (!family || !target_family || (target_type == expected_type && target_show == expected_show)) goto invalid;
    cross_family = family != target_family;
    if (documents && (!cross_family || family != 1 || target_family == 1)) goto invalid;
    controller = get_controller();
    if (!controller || !CHAR0(controller, "versionAllowsSaving") ||
        (target_show >= 4 && !CHAR0(controller, "isLicensed"))) {
        write_error_json(&ctx->response, ctx->id_val, "SIGNAL_DISPLAY_NOT_AUTHORIZED",
                         "The original OpenTrack edition does not authorize this display configuration and save");
        return;
    }

    doc = (Id)slot->doc_ptr;
    signal = find_graphic_by_id(doc, signal_id);
    end = find_end_by_id(doc, end_id);
    if (!observe_exact_class(signal, g_lookup("OTSignalModel")) || !end ||
        SEND0(signal, "end") != end || SEND0(end, "getSignal") != signal ||
        INT0(signal, "signalType") != expected_type || INT0(signal, "signalShowType") != expected_show) goto mismatch;
    read_nsstring_utf8(SEND0(signal, "signalName"), actual_name, sizeof(actual_name));
    view = SEND0(signal, "graphicView");
    if (strcmp(name, actual_name) || !observe_exact_class(view, g_lookup("OTSignalView"))) goto mismatch;

    routes = SEND0(end, "routeList");
    route_count = routes ? UINT0(routes, "count") : 0u;
    if ((routes && !observe_exact_class(routes, g_lookup("OTRouteList"))) ||
        route_count > RB_SIGNAL_ROUTE_CAPACITY ||
        (family == 2 && route_count) ||
        !signal_display_read_aspects(signal, end, &before)) goto mismatch;
    for (i = 0; i < route_count; ++i) {
        RbSignalRouteAspects *row = &evidence.routes[i];
        row->route = AT(routes, i);
        if (!observe_exact_class(row->route, g_lookup("OTRoute")) ||
            SEND0(row->route, "firstEnd") != end ||
            !signal_display_read_aspects(row->route, row->route, &row->before) ||
            (row->before.holder && row->before.holder == before.holder)) goto mismatch;
        row->array_id = INT0(row->route, "arrayID");
        for (j = 0; j < i; ++j) {
            if (evidence.routes[j].array_id == row->array_id ||
                (row->before.holder && row->before.holder == evidence.routes[j].before.holder)) goto mismatch;
        }
    }

    if (cross_family) {
        signed char (__cdecl *is_route_type)(Id, Sel, int) =
            (signed char (__cdecl *)(Id, Sel, int))g_objc_send;
        if ((is_route_type(signal, SEL("isRouteSignalType:"), expected_type) != 0) != (family == 1) ||
            (is_route_type(signal, SEL("isRouteSignalType:"), target_type) != 0) != (target_family == 1))
            goto mismatch;
        if (family == 1 && (route_count || CHAR1(doc, "routeConsequencesByDeletionOf:", signal))) {
            write_error_json(&ctx->response, ctx->id_val, "SIGNAL_RETYPING_REQUIRES_ROUTE_RETIREMENT",
                             "The original consequence check requires explicit Route or Shunting retirement");
            return;
        }
        memset(&evidence.cross, 0, sizeof(evidence.cross));
        if (!signal_cross_prepare(doc, end, signal, family == 1, before.holder, documents, &evidence.cross)) goto mismatch;
    }

    if (target_type != expected_type) VOID_INT(signal, "setSignalType:", target_type);
    if (cross_family && evidence.cross.previous_acceleration_forbidden)
        VOID_CHAR(signal, "setAccelerationForbidden:", 0);
    if (target_show != expected_show) {
        VOID_INT(signal, "setSignalShowType:", target_show);
        if (routes) VOID_INT2(routes, "signalShowTypeChangedFrom:to:", expected_show, target_show);
    }
    VOID0(view, "updateSignalImage");
    if (target_family == 1) VOID1(view, "setToolTip:", SEND0(signal, "indicationStringShort"));
    if (INT0(signal, "signalType") != target_type || INT0(signal, "signalShowType") != target_show ||
        SEND0(signal, "end") != end || SEND0(end, "getSignal") != signal || SEND0(end, "routeList") != routes ||
        (routes && UINT0(routes, "count") != route_count) ||
        !signal_display_read_aspects(signal, end, &after) || after.holder != before.holder) goto readback;
    for (i = 0; i < route_count; ++i) {
        RbSignalRouteAspects *row = &evidence.routes[i];
        if (AT(routes, i) != row->route || INT0(row->route, "arrayID") != row->array_id ||
            SEND0(row->route, "firstEnd") != end ||
            !signal_display_read_aspects(row->route, row->route, &row->after) ||
            row->after.holder != row->before.holder) goto readback;
    }
    if (cross_family && !signal_cross_readback(doc, end, signal, target_family == 1, documents, &evidence.cross)) goto readback;
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "signal_id", 0); rb_jbuf_int(&ctx->response, signal_id);
    rb_jbuf_key(&ctx->response, "end_id", 1); rb_jbuf_int(&ctx->response, end_id);
    rb_jbuf_key(&ctx->response, "signal_name", 1); rb_jbuf_str(&ctx->response, actual_name);
    rb_jbuf_key(&ctx->response, "previous_signal_type", 1); rb_jbuf_int(&ctx->response, expected_type);
    rb_jbuf_key(&ctx->response, "previous_show_type", 1); rb_jbuf_int(&ctx->response, expected_show);
    rb_jbuf_key(&ctx->response, "signal_type", 1); rb_jbuf_int(&ctx->response, target_type);
    rb_jbuf_key(&ctx->response, "show_type", 1); rb_jbuf_int(&ctx->response, target_show);
    rb_jbuf_key(&ctx->response, "signal_aspects_before", 1); signal_display_write_codes(&ctx->response, &before);
    rb_jbuf_key(&ctx->response, "signal_aspects_after", 1); signal_display_write_codes(&ctx->response, &after);
    rb_jbuf_key(&ctx->response, "routes", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < route_count; ++i) {
        RbSignalRouteAspects *row = &evidence.routes[i];
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "array_id", 0); rb_jbuf_int(&ctx->response, row->array_id);
        rb_jbuf_key(&ctx->response, "aspects_before", 1); signal_display_write_codes(&ctx->response, &row->before);
        rb_jbuf_key(&ctx->response, "aspects_after", 1); signal_display_write_codes(&ctx->response, &row->after);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    if (cross_family) signal_cross_write(&ctx->response, &evidence.cross);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Requires exact Signal and End selectors, a display tag 1/2/4/5/6 and a supported effective change");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "SIGNAL_DISPLAY_SOURCE_MISMATCH",
                     "The selected Signal, its owner or the single-workbook Route scope differs from the reviewed domain");
    return;
readback:
    write_error_json(&ctx->response, ctx->id_val, "SIGNAL_DISPLAY_READBACK_MISMATCH",
                     "The original setters did not retain the expected Signal and Route bank ownership");
}

