/* OT Timetable -> Adjust Planned Data (0x006ae8ec), after an explicit
 * caller selection in an owned completed GUI run. Keep the native setters,
 * interval notifications and save permission check. */
#define RB_TIMETABLE_LIMIT 50000u
#define TIMETABLE_AT(o, s, a, i) (((Id (__cdecl *)(Id, Sel, Id, int))g_objc_send)((o), SEL(s), (a), (i)))
#define TIMETABLE_NOTIFY(o, s, c, r, offset, station, i, before, after) \
    (((void (__cdecl *)(Id, Sel, Id, Id, float, Id, int, float, float))g_objc_send)( \
        (o), SEL(s), (c), (r), (offset), (station), (i), (before), (after)))

static int g_timetable_adjusted = 0;

static int timetable_job_path(const WCHAR *path)
{
    size_t n = wcslen(g_observe_root), len = wcslen(path);
    return n && len > n && !_wcsnicmp(path, g_observe_root, n) && path[n] == L'\\';
}

static int native_timetable_sources(Id controller, const char *sha, const char *target,
                                    WCHAR *output, char *ansi_output, char *error, size_t error_cap)
{
    WCHAR path[RB_MAX_PATH_LEN];
    char utf8[RB_MAX_PATH_LEN], ansi[RB_MAX_PATH_LEN], actual[65];
    Id preferences = SEND0(controller, "preferencesController");
    const WCHAR *suffix;
    if (!preferences || !sha || !target || strlen(sha) != 64u) return 0;
    read_nsstring_utf8(SEND0(preferences, "timetableFileName"), utf8, sizeof(utf8));
    if (!rb_policy_validate_open_path(utf8, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, error_cap) ||
        !timetable_job_path(path) || !rb_hash_file(path, actual) || strcmp(sha, actual)) return 0;
    if (!rb_policy_validate_fresh_save_path(&g_policy, target, output, RB_MAX_PATH_LEN,
                                            ansi_output, RB_MAX_PATH_LEN, error, error_cap) ||
        !timetable_job_path(output)) return 0;
    suffix = wcsrchr(output, L'.');
    return suffix && !_wcsicmp(suffix, L".timetable");
}

static int adjust_native_timetable_row(Id controller, Id row, Id center, Id notification)
{
    static const char *const read_actual[] = {"actualArrTime_s", "actualDepTime_s"};
    static const char *const read_plan[] = {"arrTime_s", "depTime_s"};
    static const char *const write_plan[] = {"setArrTime_s:", "setDepTime_s:"};
    static const char *const family_change[] = {
        "arrTimeOfCourseID:withIntervalReferenceCourseID:andTimeToIntervalReference_s:atStationSign:atIndex:changedFrom:to:",
        "depTimeOfCourseID:withIntervalReferenceCourseID:andTimeToIntervalReference_s:atStationSign:atIndex:changedFrom:to:"
    };
    Id course = SEND0(row, "courseID"), reference = SEND0(row, "intervalReferenceCourseID");
    Id station = SEND0(row, "stationSign");
    float offset = FLOAT0(row, "timeToIntervalReference_s");
    int index = INT0(row, "index");
    unsigned i;
    if (!course || !station || !isfinite(offset) || index < 0) return 0;
    for (i = 0; i < 2; ++i) {
        float actual = FLOAT0(row, read_actual[i]);
        float old = FLOAT0(row, read_plan[i]), now;
        if (!isfinite(actual) || !isfinite(old)) return 0;
        VOID_FLOAT(row, write_plan[i], actual);
        now = FLOAT0(row, read_plan[i]);
        if (!isfinite(now)) return 0;
        TIMETABLE_NOTIFY(controller, family_change[i], course, reference, offset, station, index, old, now);
        ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)(
            center, SEL("postNotificationName:object:"), notification, course);
    }
    return 1;
}

static void handle_adjust_actual_timetable(RbExecCtx *ctx)
{
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "timetable_sha256"));
    const RbJsonValue *selected = rb_json_get(ctx->params, "course_id");
    const char *course_name = rb_json_as_string(selected);
    const RbJsonValue *all_value = rb_json_get(ctx->params, "all_courses");
    int all = 0, max_index = -1, pass;
    unsigned count, processed = 0, valid = 0;
    WCHAR output[RB_MAX_PATH_LEN];
    char ansi_output[RB_MAX_PATH_LEN], digest[65], error[128];
    Id controller = get_controller(), simulation = active_simulation(), timetable, dict = NULL;
    Id enumerator, row, course = NULL, center, notification, target_name, archiver;
    const Ivar *dict_ivar;
    Class row_class;
    float clock;
    if (!ctx->params || ctx->params->count != 3u ||
        (all_value && (!rb_json_as_bool(all_value, &all) || !all)) ||
        ((selected != NULL) == all) || (!all && !valid_observe_course_id(course_name))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_ARGS", "Select one course_id or all_courses:true, with a timetable SHA and fresh target");
        return;
    }
    if (!controller || !simulation || !g_gui_started || g_timetable_adjusted ||
        observe_state(simulation) != 0 || !CHAR0(controller, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_SESSION_UNAVAILABLE", "A completed owned GUI run with original save permission is required");
        return;
    }
    clock = FLOAT0(simulation, "simulationTime");
    error[0] = 0;
    if (!isfinite(clock) || !native_timetable_sources(controller, sha, target, output, ansi_output, error, sizeof(error))) {
        write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_BINDING", "Loaded timetable SHA or isolated fresh .timetable path did not match");
        return;
    }
    timetable = SEND0(controller, "timetableController");
    dict_ivar = g_get_ivar(g_lookup("OTTimetableController"), "timetableDict");
    row_class = g_lookup("OTTimetable");
    if (timetable && dict_ivar) memcpy(&dict, (const BYTE *)timetable + dict_ivar->offset, sizeof(dict));
    count = dict ? UINT0(dict, "count") : 0u;
    if (!dict || !row_class || !count || count > RB_TIMETABLE_LIMIT) {
        write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_UNAVAILABLE", "No bounded original timetable dictionary");
        return;
    }
    if (!all) {
        course = make_nsstring_ansi(course_name);
        max_index = course ? INT1(timetable, "maxIndexForCourseID:", course) : -1;
        if (max_index < 0 || (unsigned)max_index >= count) {
            write_error_json(&ctx->response, ctx->id_val, "COURSE_NOT_FOUND", "Exact Course is missing or has invalid timetable indices");
            return;
        }
    }
    center = SEND0(g_lookup("NSNotificationCenter"), "defaultCenter");
    notification = make_nsstring_ansi("OTTimetableHasChangedNotification");
    target_name = make_nsstring_ansi(ansi_output);
    archiver = g_lookup("NSArchiver");
    if (!center || !notification || !target_name || !archiver) {
        write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_RUNTIME_UNAVAILABLE", "Missing original notification or archive service");
        return;
    }
    for (pass = 0; pass < 2; ++pass) {
        unsigned i, selection_count = all ? count : (unsigned)(max_index + 1);
        enumerator = all ? SEND0(dict, "objectEnumerator") : NULL;
        for (i = 0; i < selection_count; ++i) {
            row = all ? SEND0(enumerator, "nextObject") :
                TIMETABLE_AT(timetable, "timetableEntryForCourseID:forStationAtIndex:", course, (int)i);
            if (!observe_exact_class(row, row_class) ||
                (!all && (INT0(row, "index") != (int)i ||
                          !CHAR1(SEND0(row, "courseID"), "isEqualToString:", course)))) goto invalid_rows;
            if (!CHAR0(row, "isActualDataValid")) continue;
            if (!pass) ++valid;
            else {
                if (!adjust_native_timetable_row(timetable, row, center, notification)) goto invalid_rows;
                ++processed;
            }
        }
        if (all && SEND0(enumerator, "nextObject")) goto invalid_rows;
        if (!pass) {
            if (!valid) {
                write_error_json(&ctx->response, ctx->id_val, "NO_VALID_ACTUAL_DATA", "No selected live row has original actual-data validity");
                return;
            }
            g_timetable_adjusted = 1; /* Close the one-shot session after any attempted mutation. */
        }
    }
    if (processed != valid || UINT0(dict, "count") != count || observe_state(simulation) ||
        FLOAT0(simulation, "simulationTime") != clock) goto invalid_rows;
    if (GetFileAttributesW(output) != INVALID_FILE_ATTRIBUTES ||
        !BOOL2(archiver, "archiveRootObject:toFile:", dict, target_name) || !rb_hash_file(output, digest)) {
        write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_SAVE_FAILED", "Original archive save or readback failed");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_timetable_sha256", 0); rb_jbuf_str(&ctx->response, sha);
    rb_jbuf_key(&ctx->response, "target_sha256", 1); rb_jbuf_str(&ctx->response, digest);
    rb_jbuf_key(&ctx->response, "time_s", 1); write_observe_time(&ctx->response, clock);
    rb_jbuf_key(&ctx->response, "rows", 1); rb_jbuf_uint(&ctx->response, count);
    rb_jbuf_key(&ctx->response, "selected_rows", 1);
    rb_jbuf_uint(&ctx->response, all ? count : (unsigned)(max_index + 1));
    rb_jbuf_key(&ctx->response, "valid_actual_rows", 1); rb_jbuf_uint(&ctx->response, processed);
    rb_jbuf_key(&ctx->response, "course_id", 1);
    if (all) rb_jbuf_null(&ctx->response); else rb_jbuf_str(&ctx->response, course_name);
    end_ok_json(&ctx->response);
    return;

invalid_rows:
    write_error_json(&ctx->response, ctx->id_val, "TIMETABLE_STATE_MISMATCH", "Close the isolated session and retain the original job for diagnosis");
}

#undef TIMETABLE_AT
#undef TIMETABLE_NOTIFY
