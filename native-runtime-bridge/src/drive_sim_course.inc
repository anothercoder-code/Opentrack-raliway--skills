/* Match OTCourseController's original driving instrument buttons. The
 * deliberate paused boundary lets callers observe the exact request and step
 * the original engine without interleaving two assignments. */
typedef enum {
    RB_DRIVE_READ, RB_DRIVE_ACCELERATE, RB_DRIVE_HOLD, RB_DRIVE_BRAKE,
    RB_DRIVE_STOP, RB_DRIVE_FULL, RB_DRIVE_SET, RB_DRIVE_INVALID
} RbDriveCommand;

static RbDriveCommand drive_command(const char *s)
{
    static const char *const names[] = {
        "read", "accelerate", "hold", "brake", "stop", "full", "set"
    };
    unsigned i;
    if (s) {
        for (i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
            if (!strcmp(s, names[i])) return (RbDriveCommand)i;
    }
    return RB_DRIVE_INVALID;
}

static int drive_through_original_instrument(Id controller, Id native_name, RbDriveCommand command)
{
    static const char *const button[] = {
        NULL, "instrumentAccPressed:", "instrumentHoldPressed:", "instrumentBrakePressed:",
        "instrumentStopPressed:", "instrumentFullPressed:"
    };
    Class course_class = g_lookup("OTCourseController");
    Id instrument = SEND0(controller, "courseController");
    const Ivar *iv = g_get_ivar(course_class, "inspectedCourseID");
    Id selected;
    if (!observe_exact_class(instrument, course_class) || !iv) return 0;
    VOID1(instrument, "inspectCourseID:", native_name);
    memcpy(&selected, (const BYTE *)instrument + iv->offset, sizeof(selected));
    if (!selected || !CHAR1(selected, "isEqualToString:", native_name)) return 0;
    VOID1(instrument, button[(unsigned)command], instrument);
    return 1;
}

static void handle_drive_sim_course(RbExecCtx *ctx)
{
    const char *course_id = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "command"));
    const RbJsonValue *speed = rb_json_get(ctx->params, "target_speed_kmh");
    const RbJsonValue *guard = rb_json_get(ctx->params, "expected_request_bits");
    RbDriveCommand command = drive_command(action);
    RbPausedIntervention sample;
    int expected_bits = 0, previous_engine, current_engine, previous_dispatch, current_dispatch, process_state;
    double target = 0.0;
    float before, after, actual_before, actual_after;
    char actual_id[RB_OBSERVE_MAX_COURSE_ID + 2u];
    Id controller, course, name;
    if (!valid_observe_course_id(course_id) || !ctx->params || command == RB_DRIVE_INVALID ||
        (speed != NULL) != (command == RB_DRIVE_SET) ||
        ctx->params->count != 2u + (speed ? 1u : 0u) + (guard ? 1u : 0u) ||
        (speed && (!rb_json_as_double(speed, &target) || !isfinite(target) || target < 0.0 ||
                   target >= 3600.0 || (float)target >= 3600.0f)) ||
        (guard && (!rb_json_as_int(guard, &expected_bits) || expected_bits < 0))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Select an exact Course and a supported driving command with a valid target");
        return;
    }
    if (!g_gui_runfile[0] || !g_gui_started) {
        write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE",
                         "Use the original owned GUI driving instrument during a simulation");
        return;
    }
    if (!get_paused_intervention(ctx, &sample)) return;
    controller = get_controller();
    name = make_nsstring_ansi(course_id);
    course = name ? SEND1(sample.simulation, "simCourseWithCourseID:", name) : NULL;
    if (!controller || !observe_exact_class(course, g_lookup("OTSimCourse")) ||
        course == SEND0(sample.simulation, "userSimCourse")) goto not_found;
    read_nsstring_utf8(SEND0(course, "courseID"), actual_id, sizeof(actual_id));
    if (strcmp(course_id, actual_id)) goto not_found;
    process_state = INT0(course, "processState");
    if ((process_state != 0 && process_state != 1) || !SEND0(course, "headSimPosition")) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_NOT_ACTIVE", "The stock train does not have an active head position");
        return;
    }
    before = FLOAT0(course, "requestedSpeed_kmh");
    actual_before = FLOAT0(course, "speed_kmh");
    if (!isfinite(before) || !isfinite(actual_before) || before < 0.0f || actual_before < 0.0f) goto mismatch;
    if (guard && (unsigned)expected_bits != observe_float_bits(before)) {
        write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The original requested speed changed");
        return;
    }
    previous_engine = CHAR0(course, "useEngine") != 0;
    previous_dispatch = CHAR1(sample.simulation, "otd_externalDispatchingActiveForCourseID:", name) != 0;
    if (command == RB_DRIVE_SET) {
        signed char accepted = ((signed char (__cdecl *)(Id, Sel, Id, float))g_objc_send)(
            sample.simulation, SEL("setRequestedSpeedOfCourseID:toSpeed_kmh:"), name, (float)target);
        if (!accepted) goto rejected;
    } else if (command != RB_DRIVE_READ && !drive_through_original_instrument(controller, name, command)) {
        goto rejected;
    }
    after = FLOAT0(course, "requestedSpeed_kmh");
    actual_after = FLOAT0(course, "speed_kmh");
    current_engine = CHAR0(course, "useEngine") != 0;
    current_dispatch = CHAR1(sample.simulation, "otd_externalDispatchingActiveForCourseID:", name) != 0;
    if (!same_intervention_step(&sample) || current_dispatch != previous_dispatch ||
        !isfinite(after) || after < 0.0f || !isfinite(actual_after) ||
        (command == RB_DRIVE_READ && (before != after || previous_engine != current_engine)) ||
        (command != RB_DRIVE_READ && !current_engine) ||
        (command == RB_DRIVE_SET && fabsf(after - (float)target) > 0.001f) ||
        (command == RB_DRIVE_STOP && after != 0.0f) ||
        (command == RB_DRIVE_FULL && fabsf(after - 3600.0f) > 0.001f)) goto mismatch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, actual_id);
    rb_jbuf_key(&ctx->response, "command", 1); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    rb_jbuf_key(&ctx->response, "native_process_state", 1); rb_jbuf_int(&ctx->response, process_state);
    rb_jbuf_key(&ctx->response, "requested_before_kmh", 1); write_observe_time(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "requested_after_kmh", 1); write_observe_time(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "request_bits", 1); rb_jbuf_uint(&ctx->response, observe_float_bits(after));
    rb_jbuf_key(&ctx->response, "actual_before_kmh", 1); write_observe_time(&ctx->response, actual_before);
    rb_jbuf_key(&ctx->response, "actual_after_kmh", 1); write_observe_time(&ctx->response, actual_after);
    rb_jbuf_key(&ctx->response, "engine_before", 1); rb_jbuf_bool(&ctx->response, previous_engine);
    rb_jbuf_key(&ctx->response, "engine_after", 1); rb_jbuf_bool(&ctx->response, current_engine);
    rb_jbuf_key(&ctx->response, "external_dispatch", 1); rb_jbuf_bool(&ctx->response, current_dispatch);
    end_ok_json(&ctx->response);
    return;

not_found:
    write_error_json(&ctx->response, ctx->id_val, "COURSE_NOT_FOUND", "No exact original simulation Course matched");
    return;
rejected:
    write_error_json(&ctx->response, ctx->id_val, "DRIVE_COMMAND_REJECTED", "The original driving instrument rejected the command");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original drive readback did not match the paused command");
}
