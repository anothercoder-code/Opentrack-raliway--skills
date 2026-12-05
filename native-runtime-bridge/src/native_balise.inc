typedef struct {
    int release_speed_kmh, release_at_balise_position, distant_signal_balise, control_all_braking_actions;
} RbBaliseParameters;

static int native_balise_parse_parameters(const RbJsonValue *value, RbBaliseParameters *parameters)
{
    return value && value->type == RB_JSON_OBJECT && value->count == 4u &&
           rb_json_as_int(rb_json_get(value, "release_speed_kmh"), &parameters->release_speed_kmh) &&
           rb_json_as_bool(rb_json_get(value, "release_at_balise_position"), &parameters->release_at_balise_position) &&
           rb_json_as_bool(rb_json_get(value, "distant_signal_balise"), &parameters->distant_signal_balise) &&
           rb_json_as_bool(rb_json_get(value, "control_all_braking_actions"), &parameters->control_all_braking_actions);
}

static RbBaliseParameters native_balise_parameters(Id signal)
{
    RbBaliseParameters result;
    result.release_speed_kmh = INT0(signal, "releaseSpeedKmh");
    result.release_at_balise_position = CHAR0(signal, "baliseReleaseAtBalisePosition") != 0;
    result.distant_signal_balise = CHAR0(signal, "baliseDistantSignalBalise") != 0;
    result.control_all_braking_actions = CHAR0(signal, "baliseControlAllBrakingActions") != 0;
    return result;
}

static int native_balise_same_parameters(const RbBaliseParameters *a, const RbBaliseParameters *b)
{
    return a->release_speed_kmh == b->release_speed_kmh &&
           a->release_at_balise_position == b->release_at_balise_position &&
           a->distant_signal_balise == b->distant_signal_balise &&
           a->control_all_braking_actions == b->control_all_braking_actions;
}

static void native_balise_write_parameters(RbJsonBuf *out, const RbBaliseParameters *parameters)
{
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "release_speed_kmh", 0); rb_jbuf_int(out, parameters->release_speed_kmh);
    rb_jbuf_key(out, "release_at_balise_position", 1); rb_jbuf_bool(out, parameters->release_at_balise_position);
    rb_jbuf_key(out, "distant_signal_balise", 1); rb_jbuf_bool(out, parameters->distant_signal_balise);
    rb_jbuf_key(out, "control_all_braking_actions", 1); rb_jbuf_bool(out, parameters->control_all_braking_actions);
    rb_jbuf_char(out, '}');
}

static int native_balise_name_matches(Id signal, Id expected)
{
    Id name = SEND0(signal, "signalName");
    return name ? CHAR1(name, "isEqualToString:", expected) : UINT0(expected, "length") == 0u;
}

/* The four type-7 fields in OTSignalModel.updateModelFromInspector:
 * (0x005d0134). Set only this Inspector branch's reviewed values. */
static void handle_edit_existing_native_balise(RbExecCtx *ctx)
{
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "signal_name"));
    const RbJsonValue *acceleration_before = rb_json_get(ctx->params, "expected_acceleration_forbidden");
    RbBaliseParameters expected = {0}, desired = {0}, actual;
    RbSignalAspects before, after;
    OtLoc location_before = {0}, location_after = {0};
    RbDocSlot *slot;
    Id app, doc, canvas, graphics, end, peer, signal, view, routes, simulation;
    Class end_class = g_lookup("OTEndModel");
    int signal_id, end_id, peer_id, show_type, state, expected_acceleration_forbidden = 0;
    unsigned count;
    char code[64], message[192], ansi[RB_MAX_NAME_LEN + 2u];
    Id native_name;

    if (ctx->params->count != (acceleration_before ? 10u : 9u) ||
        (acceleration_before && !rb_json_as_bool(acceleration_before, &expected_acceleration_forbidden)) ||
        !name || !utf8_to_ansi_text(name, ansi, sizeof(ansi)) ||
        !rb_json_as_int(rb_json_get(ctx->params, "signal_id"), &signal_id) || signal_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "end_id"), &end_id) || end_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "related_end_id"), &peer_id) || peer_id < 0 || peer_id == end_id ||
        !rb_json_as_int(rb_json_get(ctx->params, "show_type"), &show_type) ||
        !native_balise_parse_parameters(rb_json_get(ctx->params, "before"), &expected) ||
        !native_balise_parse_parameters(rb_json_get(ctx->params, "after"), &desired)) goto invalid;
    if (!desired.release_speed_kmh) desired.release_speed_kmh = 40;
    if (native_balise_same_parameters(&expected, &desired) && !expected_acceleration_forbidden) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    simulation = active_simulation();
    state = simulation ? observe_state(simulation) : 0;
    if (slot->retained_worksheet || g_observe_root[0] || !app || !CHAR0(app, "versionAllowsSaving") ||
        (state != 0 && state != 3)) {
        write_error_json(&ctx->response, ctx->id_val, "BALISE_EDIT_UNAVAILABLE",
                         "Use a save-authorized isolated editing worksheet without a running simulation");
        return;
    }
    doc = (Id)slot->doc_ptr;
    canvas = SEND0(doc, "documentView");
    graphics = SEND0(doc, "graphicArray");
    end = find_end_by_id(doc, end_id);
    peer = find_end_by_id(doc, peer_id);
    signal = find_graphic_by_id(doc, signal_id);
    view = SEND0(signal, "graphicView");
    routes = SEND0(end, "routeList");
    native_name = make_nsstring_ansi(ansi);
    if (!observe_exact_class(canvas, g_lookup("OTDocView")) || !graphics ||
        SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != canvas ||
        !observe_exact_class(end, end_class) || !observe_exact_class(peer, end_class) ||
        SEND0(end, "related") != peer || SEND0(peer, "related") != end ||
        (!SEND0(end, "getFirstEdge") && !SEND0(end, "getSecondEdge")) ||
        SEND0(end, "measuringInstrument") || UINT0(routes, "count") ||
        !observe_exact_class(signal, g_lookup("OTSignalModel")) || !CHAR0(signal, "isBalise") ||
        INT0(signal, "signalType") != 7 || INT0(signal, "signalShowType") != show_type ||
        SEND0(end, "getSignal") != signal || SEND0(signal, "end") != end ||
        SEND0(signal, "document") != doc ||
        !observe_exact_class(view, g_lookup("OTSignalView")) || SEND0(view, "graphicModel") != signal ||
        SEND0(view, "superview") != canvas ||
        (CHAR0(signal, "accelerationForbidden") != 0) != expected_acceleration_forbidden ||
        !native_name || !native_balise_name_matches(signal, native_name) ||
        !signal_display_read_aspects(signal, end, &before) ||
        !observe_exact_class(before.holder, g_lookup("OTSigIndList"))) goto mismatch;
    actual = native_balise_parameters(signal);
    if (!native_balise_same_parameters(&actual, &expected)) goto mismatch;
    VOID_LOC_OUT(signal, "loc:", &location_before);
    if (!isfinite(location_before.origin.x) || !isfinite(location_before.origin.y)) goto mismatch;
    count = UINT0(graphics, "count");

    ++g_policy.world_epoch;
    /* The stock Inspector clears this bit before dispatching to type 7. */
    if (expected_acceleration_forbidden) VOID_CHAR(signal, "setAccelerationForbidden:", 0);
    if (expected.release_speed_kmh != desired.release_speed_kmh)
        VOID_INT(signal, "setReleaseSpeedKmh:", desired.release_speed_kmh);
    if (expected.release_at_balise_position != desired.release_at_balise_position)
        VOID_CHAR(signal, "setBaliseReleaseAtBalisePosition:", (signed char)desired.release_at_balise_position);
    if (expected.distant_signal_balise != desired.distant_signal_balise)
        VOID_CHAR(signal, "setBaliseDistantSignalBalise:", (signed char)desired.distant_signal_balise);
    if (expected.control_all_braking_actions != desired.control_all_braking_actions)
        VOID_CHAR(signal, "setBaliseControlAllBrakingActions:", (signed char)desired.control_all_braking_actions);
    VOID0(view, "updateSignalImage");
    VOID_CHAR(doc, "setDirty:", 1);

    actual = native_balise_parameters(signal);
    VOID_LOC_OUT(signal, "loc:", &location_after);
    if (!native_balise_same_parameters(&actual, &desired) ||
        !doc_is_live(doc) || SEND0(app, "currentDocument") != doc || SEND0(app, "currentDocView") != canvas ||
        SEND0(doc, "graphicArray") != graphics || UINT0(graphics, "count") != count ||
        find_graphic_by_id(doc, signal_id) != signal || find_end_by_id(doc, end_id) != end ||
        find_end_by_id(doc, peer_id) != peer || SEND0(signal, "graphicView") != view ||
        SEND0(signal, "end") != end || SEND0(end, "getSignal") != signal ||
        SEND0(end, "related") != peer || SEND0(peer, "related") != end ||
        SEND0(end, "routeList") != routes || UINT0(routes, "count") ||
        !CHAR0(signal, "isBalise") || INT0(signal, "signalType") != 7 ||
        INT0(signal, "signalShowType") != show_type || CHAR0(signal, "accelerationForbidden") ||
        !native_balise_name_matches(signal, native_name) ||
        !signal_display_read_aspects(signal, end, &after) || after.holder != before.holder ||
        after.size != before.size || memcmp(after.codes, before.codes, before.size * sizeof(before.codes[0])) ||
        location_before.origin.x != location_after.origin.x || location_before.origin.y != location_after.origin.y ||
        location_before.align.x != location_after.align.x || location_before.align.y != location_after.align.y ||
        !CHAR0(doc, "isDirty")) goto readback;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "signal_id", 0); rb_jbuf_int(&ctx->response, signal_id);
    rb_jbuf_key(&ctx->response, "end_id", 1); rb_jbuf_int(&ctx->response, end_id);
    rb_jbuf_key(&ctx->response, "related_end_id", 1); rb_jbuf_int(&ctx->response, peer_id);
    rb_jbuf_key(&ctx->response, "signal_name", 1); rb_jbuf_str(&ctx->response, name);
    rb_jbuf_key(&ctx->response, "signal_type", 1); rb_jbuf_int(&ctx->response, 7);
    rb_jbuf_key(&ctx->response, "show_type", 1); rb_jbuf_int(&ctx->response, show_type);
    rb_jbuf_key(&ctx->response, "before", 1); native_balise_write_parameters(&ctx->response, &expected);
    rb_jbuf_key(&ctx->response, "after", 1); native_balise_write_parameters(&ctx->response, &actual);
    if (acceleration_before) {
        rb_jbuf_key(&ctx->response, "acceleration_forbidden_before", 1);
        rb_jbuf_bool(&ctx->response, expected_acceleration_forbidden);
        rb_jbuf_key(&ctx->response, "acceleration_forbidden_after", 1); rb_jbuf_bool(&ctx->response, 0);
    }
    rb_jbuf_key(&ctx->response, "signal_aspect_codes", 1); signal_display_write_codes(&ctx->response, &after);
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Bind the exact Balise and paired Ends with reviewed before and after Inspector parameters");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "BALISE_EDIT_SOURCE_MISMATCH",
                     "The exact existing type-7 Balise, directional End pair, profile or display bank did not match");
    return;
readback:
    write_error_json(&ctx->response, ctx->id_val, "BALISE_EDIT_READBACK_MISMATCH",
                     "Discard the isolated native worksheet after an unexpected Balise edit readback");
}

typedef struct {
    int signal_type, release, upper_speed, acceleration_forbidden;
    float delay_s;
} RbSpecialtySignal;

static int native_parse_specialty_signal(const RbJsonValue *params, RbSpecialtySignal *value)
{
    double delay;
    if (!rb_json_as_int(rb_json_get(params, "signal_type"), &value->signal_type) ||
        !rb_json_as_int(rb_json_get(params, "release_speed_kmh"), &value->release)) return 0;
    switch (value->signal_type) {
    case 13:
    case 41:
        if (!value->release) value->release = 100;
        return params->count == 7u;
    case 12:
    case 14:
    case 42:
        return params->count == 7u;
    case 43:
        return params->count == 8u &&
               rb_json_as_bool(rb_json_get(params, "acceleration_forbidden"), &value->acceleration_forbidden);
    case 47:
    case 48: {
        int limit = value->signal_type == 47 ? 200 : 300;
        if (value->release < -limit) value->release = -limit;
        if (value->release > limit) value->release = limit;
        return params->count == 7u;
    }
    case 49:
        if (params->count != 9u ||
            !rb_json_as_int(rb_json_get(params, "coasting_upper_speed_kmh"), &value->upper_speed) ||
            !rb_json_as_double(rb_json_get(params, "coasting_delay_s"), &delay) ||
            !isfinite(delay) || delay < -FLT_MAX || delay > FLT_MAX) return 0;
        if (value->release < 1) value->release = 100;
        if (value->upper_speed < 1) value->upper_speed = 160;
        value->delay_s = (float)delay;
        if (value->delay_s == 0.0f) value->delay_s = 0.0f;
        return 1;
    default:
        return 0;
    }
}

static int native_specialty_signal_matches(Id signal, const RbSpecialtySignal *value)
{
    if ((CHAR0(signal, "accelerationForbidden") != 0) != value->acceleration_forbidden) return 0;
    return value->signal_type != 49 ||
           (INT0(signal, "coastingUpperSpeed_kmh") == value->upper_speed &&
            observe_float_bits(FLOAT0(signal, "signalDelay_s")) == observe_float_bits(value->delay_s));
}

/* Invoke the stock Signal tool on an exact End view and apply a reviewed
 * configuration from OTSignalModel.updateModelFromInspector: (0x005d0134). */
static void handle_create_native_balise(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "signal_name"));
    char error_code[64], error[192], ansi_name[RB_MAX_NAME_LEN + 2u];
    char actual_name[RB_MAX_NAME_LEN + 2u];
    int end_id, related_end_id, release = 0, release_at = 0, distant = 0, all_braking = 0;
    int highest_id, signal_id, signal_type = 7, specialty = action && !strcmp(action, "create_specialty");
    RbSpecialtySignal specialty_values = {0};
    unsigned before_count, i;
    RbDocSlot *slot;
    Class end_class = g_lookup("OTEndModel"), signal_class = g_lookup("OTSignalModel");
    Id controller, inspector, defaults, doc, canvas, end, related, graphics, routes, simulation;
    Id end_view, signal_view, signal, native_name;
    OtLoc end_loc, signal_loc;
    RbSignalAspects indications;

    if (action && !strcmp(action, "edit_existing")) {
        handle_edit_existing_native_balise(ctx);
        return;
    }
    if (!ctx->params || !name || !*name || (action && !specialty) ||
        !utf8_to_ansi_text(name, ansi_name, sizeof(ansi_name)) ||
        !rb_json_as_int(rb_json_get(ctx->params, "end_id"), &end_id) || end_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "related_end_id"), &related_end_id) ||
        related_end_id < 0 || related_end_id == end_id) goto invalid;
    if (specialty) {
        if (!native_parse_specialty_signal(ctx->params, &specialty_values)) goto invalid;
        signal_type = specialty_values.signal_type;
        release = specialty_values.release;
    } else {
        if (ctx->params->count != 8u ||
            !rb_json_as_int(rb_json_get(ctx->params, "release_speed_kmh"), &release) ||
            !rb_json_as_bool(rb_json_get(ctx->params, "release_at_balise_position"), &release_at) ||
            !rb_json_as_bool(rb_json_get(ctx->params, "distant_signal_balise"), &distant) ||
            !rb_json_as_bool(rb_json_get(ctx->params, "control_all_braking_actions"), &all_braking)) goto invalid;
        if (!release) release = 40;
    }
    slot = resolve_live_doc(ctx->params, error_code, sizeof(error_code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, error_code, error);
        return;
    }
    controller = get_controller();
    simulation = active_simulation();
    if (slot->retained_worksheet || g_observe_root[0] || !controller ||
        !CHAR0(controller, "versionAllowsSaving") ||
        (simulation && observe_state(simulation) != 0 && observe_state(simulation) != 3)) {
        write_error_json(&ctx->response, ctx->id_val, "SIGNAL_CREATION_UNAVAILABLE",
                         "Use an isolated worksheet copy in a save-authorized native editing process");
        return;
    }
    inspector = SEND0(controller, "getInspector");
    if (!observe_exact_class(inspector, g_lookup("OTInspector"))) goto mismatch;
    defaults = SEND0(inspector, "lastSigIndArray");
    if (defaults && UINT0(defaults, "count")) {
        write_error_json(&ctx->response, ctx->id_val, "SIGNAL_INSPECTOR_DEFAULTS_SHARED",
                         "Start with a fresh Signal Inspector so the native constructor creates an owned indication");
        return;
    }

    doc = (Id)slot->doc_ptr;
    canvas = SEND0(doc, "documentView");
    graphics = SEND0(doc, "graphicArray");
    end = find_end_by_id(doc, end_id);
    related = find_end_by_id(doc, related_end_id);
    if (!observe_exact_class(canvas, g_lookup("OTDocView")) || !graphics ||
        SEND0(controller, "currentDocument") != doc || SEND0(controller, "currentDocView") != canvas ||
        !observe_exact_class(end, end_class) || !observe_exact_class(related, end_class) ||
        SEND0(end, "related") != related || SEND0(related, "related") != end ||
        SEND0(end, "getSignal") || SEND0(end, "measuringInstrument") ||
        (!SEND0(end, "getFirstEdge") && !SEND0(end, "getSecondEdge"))) goto mismatch;
    routes = SEND0(end, "routeList");
    end_view = SEND0(end, "graphicView");
    if ((routes && UINT0(routes, "count")) ||
        !observe_exact_class(end_view, g_lookup("OTEndView")) ||
        SEND0(end_view, "graphicModel") != end || SEND0(end_view, "superview") != canvas) goto mismatch;
    highest_id = INT0(doc, "highestGivenID");
    if (highest_id < 0 || highest_id == 2147483647 || find_graphic_by_id(doc, highest_id + 1)) goto mismatch;

    before_count = UINT0(graphics, "count");
    for (i = 0; i < before_count; ++i) {
        Id existing = AT(graphics, i);
        if (!observe_exact_class(existing, signal_class)) continue;
        read_nsstring_utf8(SEND0(existing, "signalName"), actual_name, sizeof(actual_name));
        if (_stricmp(actual_name, name) == 0) {
            write_error_json(&ctx->response, ctx->id_val, "SIGNAL_NAME_IN_USE",
                             "An existing Signal already uses that name in this worksheet");
            return;
        }
    }
    native_name = make_nsstring_ansi(ansi_name);
    if (!native_name) goto mismatch;
    memset(&end_loc, 0, sizeof(end_loc));
    VOID_LOC_OUT(end, "loc:", &end_loc);
    if (!isfinite(end_loc.origin.x) || !isfinite(end_loc.origin.y)) goto mismatch;

    /* Stock +mouseDownAt::: accepts an NSEvent, a by-value NSPoint and the
     * hit view. It obtains geometry from the checked view and model. */
    ++g_policy.world_epoch;
    ((Id (__cdecl *)(Id, Sel, Id, OtPoint, Id))g_objc_send)(
        signal_class, SEL("mouseDownAt:::"), NULL, end_loc.origin, end_view);
    signal = SEND0(end, "getSignal");
    if (!observe_exact_class(signal, signal_class) || SEND0(signal, "end") != end ||
        SEND0(doc, "graphicArray") != graphics || UINT0(graphics, "count") != before_count + 1u) goto readback;
    signal_id = INT0(signal, "identification");
    signal_view = SEND0(signal, "graphicView");
    if (signal_id != highest_id + 1 || INT0(doc, "highestGivenID") != signal_id ||
        find_graphic_by_id(doc, signal_id) != signal ||
        !observe_exact_class(signal_view, g_lookup("OTSignalView")) ||
        SEND0(signal_view, "graphicModel") != signal || SEND0(signal_view, "superview") != canvas ||
        SEND0(signal, "document") != doc ||
        !signal_display_read_aspects(signal, end, &indications) || indications.size != 1u) goto readback;

    VOID_INT(signal, "setSignalType:", signal_type);
    VOID_INT(signal, "setSignalShowType:", 2);
    VOID1(signal, "setSignalName:", native_name);
    VOID_INT(signal, "setReleaseSpeedKmh:", release);
    if (specialty) {
        VOID_CHAR(signal, "setAccelerationForbidden:", (signed char)specialty_values.acceleration_forbidden);
        if (signal_type == 49) {
            VOID_INT(signal, "setWarningSpeed_kmh:", specialty_values.upper_speed);
            VOID_FLOAT(signal, "setSignalDelay:", specialty_values.delay_s);
        }
    } else {
        VOID_CHAR(signal, "setBaliseReleaseAtBalisePosition:", (signed char)release_at);
        VOID_CHAR(signal, "setBaliseDistantSignalBalise:", (signed char)distant);
        VOID_CHAR(signal, "setBaliseControlAllBrakingActions:", (signed char)all_braking);
    }
    VOID0(signal_view, "updateSignalImage");

    read_nsstring_utf8(SEND0(signal, "signalName"), actual_name, sizeof(actual_name));
    memset(&signal_loc, 0, sizeof(signal_loc));
    VOID_LOC_OUT(signal, "loc:", &signal_loc);
    if ((CHAR0(signal, "isBalise") != 0) != !specialty || INT0(signal, "signalType") != signal_type ||
        INT0(signal, "signalShowType") != 2 || strcmp(name, actual_name) ||
        INT0(signal, "releaseSpeedKmh") != release ||
        (specialty ? !native_specialty_signal_matches(signal, &specialty_values) :
         ((CHAR0(signal, "baliseReleaseAtBalisePosition") != 0) != release_at ||
          (CHAR0(signal, "baliseDistantSignalBalise") != 0) != distant ||
          (CHAR0(signal, "baliseControlAllBrakingActions") != 0) != all_braking)) ||
        !signal_display_read_aspects(signal, end, &indications) ||
        indications.size != 1u || indications.codes[0] != 0 ||
        signal_loc.origin.x != end_loc.origin.x || signal_loc.origin.y != end_loc.origin.y ||
        SEND0(end, "getSignal") != signal || SEND0(signal, "end") != end ||
        SEND0(end, "related") != related || SEND0(end, "routeList") != routes) goto readback;

    VOID_CHAR(doc, "setDirty:", 1);
    if (!CHAR0(doc, "isDirty")) goto readback;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "signal_id", 0); rb_jbuf_int(&ctx->response, signal_id);
    rb_jbuf_key(&ctx->response, "end_id", 1); rb_jbuf_int(&ctx->response, end_id);
    rb_jbuf_key(&ctx->response, "related_end_id", 1); rb_jbuf_int(&ctx->response, related_end_id);
    rb_jbuf_key(&ctx->response, "signal_name", 1); rb_jbuf_str(&ctx->response, actual_name);
    rb_jbuf_key(&ctx->response, "signal_type", 1); rb_jbuf_int(&ctx->response, signal_type);
    rb_jbuf_key(&ctx->response, "show_type", 1); rb_jbuf_int(&ctx->response, 2);
    rb_jbuf_key(&ctx->response, "release_speed_kmh", 1); rb_jbuf_int(&ctx->response, release);
    if (specialty) {
        rb_jbuf_key(&ctx->response, "acceleration_forbidden", 1);
        rb_jbuf_bool(&ctx->response, specialty_values.acceleration_forbidden);
        if (signal_type == 49) {
            rb_jbuf_key(&ctx->response, "coasting_upper_speed_kmh", 1);
            rb_jbuf_int(&ctx->response, specialty_values.upper_speed);
            rb_jbuf_key(&ctx->response, "coasting_delay_f32_bits", 1);
            rb_jbuf_uint(&ctx->response, observe_float_bits(specialty_values.delay_s));
        }
    } else {
        rb_jbuf_key(&ctx->response, "release_at_balise_position", 1); rb_jbuf_bool(&ctx->response, release_at);
        rb_jbuf_key(&ctx->response, "distant_signal_balise", 1); rb_jbuf_bool(&ctx->response, distant);
        rb_jbuf_key(&ctx->response, "control_all_braking_actions", 1); rb_jbuf_bool(&ctx->response, all_braking);
    }
    rb_jbuf_key(&ctx->response, "location_f32_bits", 1); rb_jbuf_char(&ctx->response, '[');
    rb_jbuf_uint(&ctx->response, observe_float_bits(signal_loc.origin.x)); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_uint(&ctx->response, observe_float_bits(signal_loc.origin.y)); rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "location", 1); rb_jbuf_char(&ctx->response, '[');
    rb_jbuf_double(&ctx->response, signal_loc.origin.x); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_double(&ctx->response, signal_loc.origin.y); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_int(&ctx->response, signal_loc.align.x); rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_int(&ctx->response, signal_loc.align.y); rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "signal_aspect_codes", 1);
    signal_display_write_codes(&ctx->response, &indications);
    rb_jbuf_key(&ctx->response, "highest_graphic_id_before", 1); rb_jbuf_int(&ctx->response, highest_id);
    rb_jbuf_key(&ctx->response, "graphic_count_before", 1); rb_jbuf_uint(&ctx->response, before_count);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Specify the exact End pair, unused name and reviewed Inspector fields for the chosen Signal");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val,
                     specialty ? "SPECIALTY_SIGNAL_SOURCE_MISMATCH" : "BALISE_SOURCE_MISMATCH",
                     "The exact ordinary End pair, empty attachment, drawing view or allocator did not match");
    return;
readback:
    write_error_json(&ctx->response, ctx->id_val,
                     specialty ? "SPECIALTY_SIGNAL_READBACK_MISMATCH" : "BALISE_READBACK_MISMATCH",
                     "The stock Signal tool or Inspector setters did not read back as expected in the isolated copy");
}

