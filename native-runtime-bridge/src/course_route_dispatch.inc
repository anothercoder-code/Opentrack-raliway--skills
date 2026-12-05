/* Original OTSimCourse context menu semantics in the stock Windows build.
 * Both menus use the same native dispatch action with different candidate lists. */
#define RB_COURSE_ROUTE_MENU_LIMIT 256u
#define RB_COURSE_ROUTE_NAME_CAP 1024u

static signed char route_dispatch_is_otd_version(Id course, const Ivar *ivar)
{
    signed char value;
    memcpy(&value, (const BYTE *)course + ivar->offset, sizeof(value));
    return value;
}

static Id route_dispatch_lookup(Id simulation, Id group, Id end, Id name, int otd_version)
{
    Class sim_route_class = g_lookup("OTSimRoute");
    Id sim_route = SEND2(group, "simRouteWithName:atEnd:", name, end);
    Id native_route, ordinary_lookup;
    if (!observe_exact_class(sim_route, sim_route_class)) return NULL;
    native_route = SEND0(sim_route, "route");
    if (!observe_exact_class(native_route, g_lookup("OTRoute"))) return NULL;
    if (otd_version) {
        ordinary_lookup = SEND1(simulation, "otd_routeWithRouteID:", name);
    } else {
        ordinary_lookup = SEND1(group, "simRouteWithName:", name);
        if (!observe_exact_class(ordinary_lookup, sim_route_class)) return NULL;
        ordinary_lookup = SEND0(ordinary_lookup, "route");
    }
    return ordinary_lookup == native_route ? native_route : NULL;
}

static int route_dispatch_menu_valid(Id menu)
{
    unsigned count = UINT0(menu, "count");
    unsigned i;
    char name[RB_COURSE_ROUTE_NAME_CAP];
    if (count > RB_COURSE_ROUTE_MENU_LIMIT) return 0;
    for (i = 0; i < count; ++i) {
        read_nsstring_utf8(AT(menu, i), name, sizeof(name));
        if (!name[0]) return 0;
    }
    return 1;
}

static Id route_dispatch_menu_entry(Id menu, const char *requested)
{
    unsigned count = UINT0(menu, "count");
    unsigned i;
    char name[RB_COURSE_ROUTE_NAME_CAP];
    Id match = NULL;
    for (i = 0; i < count; ++i) {
        Id entry = AT(menu, i);
        read_nsstring_utf8(entry, name, sizeof(name));
        if (!strcmp(name, requested)) {
            if (match) return NULL;
            match = entry;
        }
    }
    return match;
}

static void route_dispatch_write_menu(RbJsonBuf *response, Id menu)
{
    unsigned count = UINT0(menu, "count");
    unsigned i;
    char name[RB_COURSE_ROUTE_NAME_CAP];
    rb_jbuf_char(response, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(response, ',');
        read_nsstring_utf8(AT(menu, i), name, sizeof(name));
        rb_jbuf_str(response, name);
    }
    rb_jbuf_char(response, ']');
}

static int route_dispatch_read_defined(Id course, const Ivar *ivar, Id name)
{
    Id dictionary = NULL;
    memcpy(&dictionary, (const BYTE *)course + ivar->offset, sizeof(dictionary));
    if (!dictionary) return -1;
    return SEND1(dictionary, "objectForKey:", name) != NULL;
}

static void route_dispatch_write_defined(RbJsonBuf *response, int state)
{
    if (state < 0) rb_jbuf_null(response);
    else rb_jbuf_bool(response, state);
}

static void handle_course_route_dispatch(RbExecCtx *ctx)
{
    const char *document = rb_json_as_string(rb_json_get(ctx->params, "document"));
    const char *course_id = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *name_field = rb_json_get(ctx->params, "route_array_name");
    const char *requested_name = rb_json_as_string(name_field);
    const RbJsonValue *time_guard = rb_json_get(ctx->params, "expected_clock_f32_bits");
    int signal_id, start_end_id, inspect, set_action, manual, same_owner, already_reserved, original_otd;
    int before_defined = -1, after_defined = -1, after_state = -1, last_end_id = -1;
    char actual_id[RB_OBSERVE_MAX_COURSE_ID + 2u];
    char before_owner[RB_OBSERVE_MAX_COURSE_ID + 2u] = "";
    char after_owner[RB_OBSERVE_MAX_COURSE_ID + 2u] = "";
    Class course_class = g_lookup("OTSimCourse");
    Class array_class = g_lookup("NSMutableArray");
    const Ivar *defined_routes, *otd_mode;
    RbPausedIntervention sample;
    float after_clock = 0.0f;
    int after_clock_valid = 0, after_owner_readable = 0, route_invoked = 0;
    Id doc, course_name, course, group, front, end, signal, element, related, related_element;
    Id reserve_names, set_names, native_name = NULL, route, route_member, route_name_owner, after_sim;

    inspect = action && !strcmp(action, "inspect");
    set_action = action && !strcmp(action, "set_route");
    if (!ctx->params || !document || !valid_observe_course_id(course_id) || !action ||
        (!inspect && !set_action && strcmp(action, "reserve_route")) ||
        !rb_json_as_int(rb_json_get(ctx->params, "signal_id"), &signal_id) || signal_id < 0 ||
        ctx->params->count != (inspect ? 4u : 6u) ||
        (inspect && (name_field || time_guard)) ||
        (!inspect && (!requested_name || !*requested_name || strlen(requested_name) >= RB_COURSE_ROUTE_NAME_CAP ||
                      !time_guard || time_guard->type != RB_JSON_NUMBER || !time_guard->is_int ||
                      time_guard->int_val < 0 || (unsigned long long)time_guard->int_val > 0xffffffffULL))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Select a worksheet, Course, signal, and inspect or a route action with an exact menu name and clock");
        return;
    }
    if (!g_gui_runfile[0] || !g_gui_started) {
        write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE",
                         "Use the original owned GUI session after starting a simulation");
        return;
    }
    doc = paused_intervention_document(ctx, document, &sample);
    if (!doc) return;
    if (!inspect && (unsigned)time_guard->int_val != observe_float_bits(sample.clock)) {
        write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The original simulation clock changed");
        return;
    }

    course_name = make_nsstring_ansi(course_id);
    course = course_name ? SEND1(sample.simulation, "simCourseWithCourseID:", course_name) : NULL;
    if (!observe_exact_class(course, course_class) || course == SEND0(sample.simulation, "userSimCourse")) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_NOT_FOUND", "No exact native simulation Course matched");
        return;
    }
    read_nsstring_utf8(SEND0(course, "courseID"), actual_id, sizeof(actual_id));
    if (strcmp(actual_id, course_id)) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_NOT_FOUND", "The native Course ID did not match");
        return;
    }
    group = SEND0(course, "destGroup");
    front = SEND0(course, "resFrontToSimPosition");
    if (!observe_exact_class(group, g_lookup("OTDestGroup")) || !front || !SEND0(course, "headSimPosition")) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_ROUTE_POSITION_UNAVAILABLE",
                         "The original Course has no active reservation front or destination group");
        return;
    }
    end = SEND1(group, "nextEndForSimPos:", front);
    signal = end ? SEND0(end, "signal") : NULL;
    if (!signal || signal != find_graphic_by_id(doc, signal_id) ||
        !CHAR0(signal, "isSignalModel") || SEND0(signal, "end") != end) {
        write_error_json(&ctx->response, ctx->id_val, "SIGNAL_NOT_AT_RESERVATION_FRONT",
                         "The specified signal is not the original Course reservation-front signal");
        return;
    }

    start_end_id = INT0(end, "identification");
    element = SEND0(end, "element");
    related = SEND0(end, "actualRelated");
    related_element = related ? SEND0(related, "element") : NULL;
    manual = CHAR1(sample.simulation, "otd_externalDispatchingActiveForCourseID:", course_name) != 0;
    same_owner = element && SEND0(element, "reservedForSimCourse") == course &&
                 !CHAR1(element, "isReservedForSimCourse:", SEND0(sample.simulation, "userSimCourse"));
    already_reserved = related_element && CHAR1(related_element, "isReservedForSimCourse:", course) &&
                       INT0(related_element, "occState") != 3;
    defined_routes = g_get_ivar(course_class, "otd_definedRoutesDictionary");
    otd_mode = g_get_ivar(course_class, "isOTDVersion");
    reserve_names = array_class ? SEND_UINT(array_class, "arrayWithCapacity:", 16u) : NULL;
    set_names = array_class ? SEND_UINT(array_class, "arrayWithCapacity:", 16u) : NULL;
    if (!defined_routes || !otd_mode || !reserve_names || !set_names) goto unreadable;
    original_otd = route_dispatch_is_otd_version(course, otd_mode) != 0;
    if (manual && same_owner && !already_reserved) {
        ((void (__cdecl *)(Id, Sel, Id, Id, signed char))g_objc_send)(
            sample.simulation, SEL("otd_fillActualAvailableRouteNamesInArray:forSignal:onlyFreeRoutes:"),
            reserve_names, signal, 0);
        ((void (__cdecl *)(Id, Sel, Id, Id, signed char))g_objc_send)(
            sample.simulation, SEL("otd_fillActualAvailableRouteNamesInArray:forSignal:onlyFreeRoutes:"),
            set_names, signal, 1);
    }
    if (!same_intervention_step(&sample) || !route_dispatch_menu_valid(reserve_names) ||
        !route_dispatch_menu_valid(set_names)) goto unreadable;

    if (!inspect) {
        native_name = route_dispatch_menu_entry(set_action ? set_names : reserve_names, requested_name);
        if (!native_name) {
            write_error_json(&ctx->response, ctx->id_val, "COURSE_ROUTE_NOT_AVAILABLE",
                             "That route is absent or ambiguous in the selected original menu for this Course and signal");
            return;
        }
        route = route_dispatch_lookup(sample.simulation, group, end, native_name, original_otd);
        if (!route || SEND0(route, "startSignal") != signal || SEND0(route, "firstEnd") != end) {
            write_error_json(&ctx->response, ctx->id_val, "COURSE_ROUTE_IDENTITY_MISMATCH",
                             "The menu name and the original action resolve to different Route identities");
            return;
        }
        route_member = SEND0(route, "lastEnd");
        if (!route_member) goto unreadable;
        last_end_id = INT0(route_member, "identification");
        route_name_owner = SEND0(route, "reservedForSimCourse");
        if (route_name_owner) {
            read_nsstring_utf8(SEND0(route_name_owner, "courseID"), before_owner, sizeof(before_owner));
            if (!before_owner[0]) goto unreadable;
        }
        before_defined = route_dispatch_read_defined(course, defined_routes, native_name);
        if (before_defined < 0 || !same_intervention_step(&sample)) goto unreadable;

        /* This is the function called by both stock child menu items. It may
         * request a native attempt and then advance the original simulation. */
        ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(
            sample.simulation, SEL("otd_setRouteWithName:forSignal:"), native_name, signal);
        route_invoked = 1;

        after_sim = active_simulation();
        if (after_sim == sample.simulation) {
            after_state = observe_state(after_sim);
            after_clock = FLOAT0(after_sim, "simulationTime");
            after_clock_valid = isfinite(after_clock);
            if (after_state == 2 && SEND1(after_sim, "simCourseWithCourseID:", course_name) == course &&
                (route_dispatch_is_otd_version(course, otd_mode) != 0) == original_otd) {
                Id after_group = SEND0(course, "destGroup");
                after_defined = route_dispatch_read_defined(course, defined_routes, native_name);
                if (after_group == group &&
                    route_dispatch_lookup(after_sim, after_group, end, native_name, original_otd) == route) {
                    route_name_owner = SEND0(route, "reservedForSimCourse");
                    after_owner_readable = 1;
                    if (route_name_owner) {
                        read_nsstring_utf8(SEND0(route_name_owner, "courseID"), after_owner, sizeof(after_owner));
                        if (!after_owner[0]) after_owner_readable = 0;
                    }
                }
            }
        }
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, actual_id);
    rb_jbuf_key(&ctx->response, "document", 1); rb_jbuf_str(&ctx->response, document);
    rb_jbuf_key(&ctx->response, "signal_id", 1); rb_jbuf_int(&ctx->response, signal_id);
    rb_jbuf_key(&ctx->response, "start_end_id", 1); rb_jbuf_int(&ctx->response, start_end_id);
    rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "clock_f32_bits", 1); rb_jbuf_uint(&ctx->response, observe_float_bits(sample.clock));
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    rb_jbuf_key(&ctx->response, "manual_dispatch", 1); rb_jbuf_bool(&ctx->response, manual);
    rb_jbuf_key(&ctx->response, "signal_element_reserved_to_course", 1); rb_jbuf_bool(&ctx->response, same_owner);
    rb_jbuf_key(&ctx->response, "continuation_already_reserved", 1); rb_jbuf_bool(&ctx->response, already_reserved);
    rb_jbuf_key(&ctx->response, "reserve_route_names", 1); route_dispatch_write_menu(&ctx->response, reserve_names);
    rb_jbuf_key(&ctx->response, "set_route_names", 1); route_dispatch_write_menu(&ctx->response, set_names);
    rb_jbuf_key(&ctx->response, "original_action_invoked", 1); rb_jbuf_bool(&ctx->response, route_invoked);
    if (route_invoked) {
        rb_jbuf_key(&ctx->response, "route_array_name", 1); rb_jbuf_str(&ctx->response, requested_name);
        rb_jbuf_key(&ctx->response, "last_end_id", 1); rb_jbuf_int(&ctx->response, last_end_id);
        rb_jbuf_key(&ctx->response, "simulation_state_after", 1);
        if (after_state >= 0) rb_jbuf_int(&ctx->response, after_state);
        else rb_jbuf_null(&ctx->response);
        rb_jbuf_key(&ctx->response, "simulation_time_after_s", 1);
        if (after_clock_valid) write_observe_time(&ctx->response, after_clock);
        else rb_jbuf_null(&ctx->response);
        rb_jbuf_key(&ctx->response, "clock_after_f32_bits", 1);
        if (after_clock_valid) rb_jbuf_uint(&ctx->response, observe_float_bits(after_clock));
        else rb_jbuf_null(&ctx->response);
        rb_jbuf_key(&ctx->response, "defined_before", 1); route_dispatch_write_defined(&ctx->response, before_defined);
        rb_jbuf_key(&ctx->response, "defined_after", 1); route_dispatch_write_defined(&ctx->response, after_defined);
        rb_jbuf_key(&ctx->response, "reserved_to_course_id_before", 1);
        if (before_owner[0]) rb_jbuf_str(&ctx->response, before_owner);
        else rb_jbuf_null(&ctx->response);
        rb_jbuf_key(&ctx->response, "reserved_to_course_id_after", 1);
        if (after_owner[0]) rb_jbuf_str(&ctx->response, after_owner);
        else rb_jbuf_null(&ctx->response);
        rb_jbuf_key(&ctx->response, "reservation_after_readable", 1); rb_jbuf_bool(&ctx->response, after_owner_readable);
    }
    end_ok_json(&ctx->response);
    return;

unreadable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH",
                     "The original Course menu or simulation step could not be read within the bridge contract");
}

