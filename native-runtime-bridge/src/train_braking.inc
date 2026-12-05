/* The Trains -> Calculate panel computes with goPressed:, then writes NSCell
 * values. Use an owned process with a frozen TrainList and Depot pair. */
static int g_train_braking_used = 0;

typedef struct {
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN];
    const char *sha256;
} RbBrakingArchive;

static int load_braking_archive_path(const RbJsonValue *params, const char *path_key,
                                     const char *hash_key, const WCHAR *basename,
                                     RbBrakingArchive *file)
{
    const char *path = rb_json_as_string(rb_json_get(params, path_key));
    const WCHAR *name;
    char err[120];
    WIN32_FILE_ATTRIBUTE_DATA attr;
    file->sha256 = rb_json_as_string(rb_json_get(params, hash_key));
    if (!file->sha256 || strlen(file->sha256) != 64u ||
        strspn(file->sha256, "0123456789abcdef") != 64u ||
        !rb_policy_validate_open_path(path, file->wide, RB_MAX_PATH_LEN,
                                      file->ansi, RB_MAX_PATH_LEN, err, sizeof(err))) return 0;

    name = wcsrchr(file->wide, L'\\');
    if (!name || wcscmp(name + 1, basename) != 0 ||
        !GetFileAttributesExW(file->wide, GetFileExInfoStandard, &attr) ||
        (attr.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) || attr.nFileSizeHigh ||
        attr.nFileSizeLow == 0 || attr.nFileSizeLow > 20u * 1024u * 1024u) return 0;
    return 1;
}

static int braking_archive_hash_matches(const RbBrakingArchive *file)
{
    char actual[65];
    return rb_hash_file(file->wide, actual) && strcmp(actual, file->sha256) == 0;
}

static Id *train_controller_slot(Id controller, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTrainController"), name);
    return ivar ? (Id *)((BYTE *)controller + ivar->offset) : NULL;
}

static Id train_controller_outlet(Id controller, const char *name)
{
    Id *slot = train_controller_slot(controller, name);
    return slot ? *slot : NULL;
}

typedef struct { Id controller; Id name; int loaded; } RbTrainNib;

static void train_controller_load_nib(void *opaque)
{
    RbTrainNib *state = (RbTrainNib *)opaque;
    state->loaded = BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", state->name, state->controller) != 0;
}

static int train_controller_ensure_nib(Id controller)
{
    const Ivar *guard = g_get_ivar(g_lookup("OTTrainController"), "trainNibIsLoading");
    unsigned char value = 1, old;
    int result = -1;
    RbTrainNib state;
    if (train_controller_outlet(controller, "trainPanel") ||
        train_controller_outlet(controller, "trainTableView")) return 1;
    if (!guard || !g_lookup("NSBundle")) return 0;
    state.controller = controller;
    state.name = make_nsstring_ansi("OTTrainController");
    state.loaded = 0;
    if (!state.name) return 0;
    memcpy(&old, (const BYTE *)controller + guard->offset, sizeof(old));
    if (old) return 0;
    memcpy((BYTE *)controller + guard->offset, &value, sizeof(value));
    __try {
        result = rb_exception_invoke(train_controller_load_nib, &state, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        result = -1;
    }
    memcpy((BYTE *)controller + guard->offset, &old, sizeof(old));
    return result == 1 && state.loaded;
}

static int is_braking_rate_bounded(float value)
{
    return isfinite(value) && value >= -20.0f && value <= -0.02f;
}

static int can_run_train_braking(Id train)
{
    int mode = INT0(train, "decelerationUsedFormula");
    Id array = SEND0(train, "decelerationArray");
    unsigned index, count;
    float value;
    if (mode < 0 || mode > 7 || !array ||
        !CHAR1(array, "isKindOfClass:", g_lookup("OTDecelerationArray"))) return 0;
    count = UINT0(array, "count");
    if (count > 1024u) return 0;
    /* The stock default is constant for an empty table. Formula modes 1-4
     * use one speed-independent rate here with the calculator's brake reason. */
    if (count == 0 || (mode >= 1 && mode <= 4)) {
        value = ((float (__cdecl *)(Id, Sel, float))g_objc_send)(train, SEL("decelerationForSpeedMs:"), 0.0f);
        return is_braking_rate_bounded(value);
    }
    for (index = 0; index < count; ++index) {
        Id row = AT(array, index);
        if (!row || !CHAR1(row, "isKindOfClass:", g_lookup("OTDeceleration")) ||
            !is_braking_rate_bounded(FLOAT0(row, "deceleration"))) return 0;
    }
    return 1;
}


/* Stock exports use native physics and a 1 km/h grid starting at zero. */
static void write_original_train_curves(RbExecCtx *ctx, Id controller, Id train, const char *name,
                                        float maximum, const RbBrakingArchive *train_file,
                                        const RbBrakingArchive *depot_file)
{
    float effort[2001], resistance[2001];
    unsigned i, count;
    char formula[RB_MAX_NAME_LEN * 3u + 1u];
    if (!isfinite(maximum) || maximum < 0.0f || maximum > 2000.0f) goto invalid;
    count = (unsigned)maximum + 1u;
    read_nsstring_utf8(SEND1(controller, "decelerationFormulaStringForTrain:", train), formula, sizeof(formula));
    VOID0(train, "recalculateSimData");
    for (i = 0; i < count; ++i) {
        effort[i] = ((float (__cdecl *)(Id, Sel, float))g_objc_send)(
            train, SEL("tractiveEffort_kN_forSpeed_kmh:"), (float)i);
        resistance[i] = ((float (__cdecl *)(Id, Sel, float))g_objc_send)(
            train, SEL("rollingResistanceForSpeed_N:"), (float)((double)i / 3.6));
        if (!isfinite(effort[i]) || !isfinite(resistance[i])) goto invalid;
    }
    if (!braking_archive_hash_matches(train_file) || !braking_archive_hash_matches(depot_file)) goto invalid;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "train_name", 0); rb_jbuf_str(&ctx->response, name);
    rb_jbuf_key(&ctx->response, "train_sha256", 1); rb_jbuf_str(&ctx->response, train_file->sha256);
    rb_jbuf_key(&ctx->response, "depot_sha256", 1); rb_jbuf_str(&ctx->response, depot_file->sha256);
    rb_jbuf_key(&ctx->response, "max_speed_kmh", 1); write_observe_time(&ctx->response, maximum);
    rb_jbuf_key(&ctx->response, "resistance_formula", 1); rb_jbuf_str(&ctx->response, formula);
    rb_jbuf_key(&ctx->response, "points", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < count; ++i) {
        char row[128];
        int n = _snprintf_s(row, sizeof(row), _TRUNCATE, "%.3f\t%.3f",
                             (double)effort[i], (double)resistance[i] / 1000.0);
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, n < 0 ? "" : row);
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAIN_CURVES_INVALID",
                     "Original formation force curves have an unsupported speed range or non-finite force");
}

static void handle_native_train_action(RbExecCtx *ctx, int export_curves)
{
    const char *train_name = rb_json_as_string(rb_json_get(ctx->params, "train_name"));
    RbBrakingArchive train_file, depot_file;
    const WCHAR *train_basename, *depot_basename;
    char train_ansi[RB_MAX_NAME_LEN + 2];
    char selected_name[RB_MAX_NAME_LEN * 3 + 1];
    char distance_text[128], time_text[128];
    double start_kmh = 0.0, target_kmh = 0.0;
    float max_kmh, effective_start, effective_target, distance_m, time_s;
    Id controller, train, train_list, engines, depot, unarchiver, open_documents;
    Id train_path, depot_path, name;
    Id *train_slot, *engine_slot;
    Id train_table, start_cell, target_cell, distance_cell, time_cell;
    Id app = get_controller();

    if (!train_name || !*train_name || !utf8_to_ansi_text(train_name, train_ansi, sizeof(train_ansi)) ||
        (export_curves && (!ctx->params || ctx->params->count != 5u)) ||
        (!export_curves && (
         !rb_json_as_double(rb_json_get(ctx->params, "start_speed_kmh"), &start_kmh) ||
        !rb_json_as_double(rb_json_get(ctx->params, "target_speed_kmh"), &target_kmh) ||
        !isfinite(start_kmh) || !isfinite(target_kmh) || start_kmh < 0 || start_kmh > 1000 ||
        target_kmh < 0 || target_kmh > 1000))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", export_curves
                         ? "Use an exact native train name and the bound TrainList and Depot"
                         : "Use an exact native train name and finite speeds within [0, 1000] km/h");
        return;
    }
    if (!load_braking_archive_path(ctx->params, "train_archive", "train_sha256", L"calculator.trains", &train_file) ||
        !load_braking_archive_path(ctx->params, "depot_archive", "depot_sha256", L"calculator.depot", &depot_file)) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED", "Use a frozen calculator.trains and calculator.depot with SHA-256 values");
        return;
    }
    train_basename = wcsrchr(train_file.wide, L'\\');
    depot_basename = wcsrchr(depot_file.wide, L'\\');
    if (train_basename - train_file.wide != depot_basename - depot_file.wide ||
        _wcsnicmp(train_file.wide, depot_file.wide, (size_t)(train_basename - train_file.wide)) != 0) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED", "Stage the TrainList and Depot together");
        return;
    }
    dismiss_startup_empty_untitled_docs(app);
    open_documents = SEND0(g_lookup("OTDocument"), "documentList");
    if (!app || rb_policy_active_doc_count(&g_policy) || (open_documents && UINT0(open_documents, "count"))) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_CALCULATOR_SESSION_REQUIRED", "The calculator requires a fresh owned original process without open worksheets");
        return;
    }
    if (export_curves && !CHAR0(app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_EXPORT_NOT_ALLOWED",
                         "The original application does not allow writing from this version or license state");
        return;
    }
    if (!braking_archive_hash_matches(&train_file) || !braking_archive_hash_matches(&depot_file)) {
        write_error_json(&ctx->response, ctx->id_val, "SOURCE_HASH_MISMATCH", "The staged TrainList or Depot changed");
        return;
    }

    /* This session is disposable. Any exception after replacing a catalog
     * also makes the child ineligible for further native operations. */
    g_train_braking_used = 1;
    controller = SEND0(app, "trainController");
    unarchiver = g_lookup("NSUnarchiver");
    train_path = make_nsstring_ansi(train_file.ansi);
    depot_path = make_nsstring_ansi(depot_file.ansi);
    name = make_nsstring_ansi(train_ansi);
    if (!controller || !unarchiver || !train_path || !depot_path || !name) goto unavailable;
    if (!train_controller_ensure_nib(controller)) goto unavailable;

    train_slot = train_controller_slot(controller, "trainList");
    engine_slot = train_controller_slot(controller, "engineList");
    train_table = train_controller_outlet(controller, "trainTableView");
    start_cell = train_controller_outlet(controller, "trainBrakingStartSpeedCell");
    target_cell = train_controller_outlet(controller, "trainBrakingTargetSpeedCell");
    distance_cell = train_controller_outlet(controller, "trainBrakingDistanceCell");
    time_cell = train_controller_outlet(controller, "trainBrakingTimeCell");
    if (!train_slot || !engine_slot || !train_table ||
        (!export_curves && (!start_cell || !target_cell || !distance_cell || !time_cell))) goto unavailable;

    train_list = SEND1(unarchiver, "unarchiveObjectWithFile:", train_path);
    depot = SEND1(unarchiver, "unarchiveObjectWithFile:", depot_path);
    if (!train_list || !CHAR1(train_list, "isKindOfClass:", g_lookup("OTTrainList")) ||
        !depot || !CHAR1(depot, "isKindOfClass:", g_lookup("NSArray"))) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_CALCULATOR_CATALOG_MISMATCH", "The original decoder did not load a TrainList and Depot array");
        return;
    }
    if (!braking_archive_hash_matches(&train_file) || !braking_archive_hash_matches(&depot_file)) {
        write_error_json(&ctx->response, ctx->id_val, "SOURCE_HASH_MISMATCH", "The staged TrainList or Depot changed during original decoding");
        return;
    }

    engines = SEND0(g_lookup("OTEngineList"), "alloc");
    if (engines) engines = SEND_UINT(engines, "initWithCapacity:", UINT0(depot, "count"));
    if (!engines) goto unavailable;
    *engine_slot = engines;
    ((void (__cdecl *)(Id, Sel, Id, Id))g_objc_send)
        (controller, SEL("afterReadFileWithArray:andFilename:"), depot, depot_path);
    *train_slot = SEND0(train_list, "retain");
    VOID0(train_list, "sort");
    VOID1(controller, "refreshTableView:", train_table);
    if (!CHAR1(controller, "selectTrainWithName:", name)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAIN_NOT_FOUND", "The original Trains table did not select the requested train");
        return;
    }
    train = SEND0(controller, "selectedTrainInTrainTableView");
    if (!train || !CHAR1(train, "isKindOfClass:", g_lookup("OTTrain"))) goto unavailable;
    read_nsstring_utf8(SEND0(train, "trainName"), selected_name, sizeof(selected_name));
    if (strcmp(selected_name, train_name) != 0) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAIN_ID_MISMATCH", "The original selected train differs from the requested identity");
        return;
    }

    max_kmh = FLOAT0(train, "maxSpeed_kmh");
    if (export_curves) {
        write_original_train_curves(ctx, controller, train, selected_name, max_kmh, &train_file, &depot_file);
        return;
    }
    if (!isfinite(max_kmh) || max_kmh <= 0.0f) goto unavailable;
    VOID_FLOAT(start_cell, "setFloatValue:", (float)start_kmh);
    VOID_FLOAT(target_cell, "setFloatValue:", (float)target_kmh);
    effective_start = FLOAT0(start_cell, "floatValue");
    effective_target = FLOAT0(target_cell, "floatValue");
    if (!isfinite(effective_start) || !isfinite(effective_target) ||
        effective_start < 0.0f || effective_target < 0.0f ||
        effective_start > 1000.0f || effective_target > 1000.0f) goto unavailable;
    if (effective_target < (effective_start < max_kmh ? effective_start : max_kmh) && !can_run_train_braking(train)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_BRAKING_RATE_OUT_OF_SCOPE", "The original braking table or formula must supply finite rates within [-20, -0.02] m/s^2");
        return;
    }

    VOID_FLOAT(distance_cell, "setFloatValue:", -1.0f);
    VOID_FLOAT(time_cell, "setFloatValue:", -1.0f);
    VOID1(controller, "goPressed:", NULL);
    effective_start = FLOAT0(start_cell, "floatValue");
    effective_target = FLOAT0(target_cell, "floatValue");
    distance_m = FLOAT0(distance_cell, "floatValue");
    time_s = FLOAT0(time_cell, "floatValue");
    read_nsstring_utf8(SEND0(distance_cell, "stringValue"), distance_text, sizeof(distance_text));
    read_nsstring_utf8(SEND0(time_cell, "stringValue"), time_text, sizeof(time_text));
    if (!isfinite(effective_start) || !isfinite(effective_target) ||
        !isfinite(distance_m) || !isfinite(time_s) || distance_m < 0.0f || time_s < 0.0f ||
        !*distance_text || !*time_text) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_CALCULATOR_OUTPUT_INVALID", "The original action did not populate both valid result cells");
        return;
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "native_calculator", 0); rb_jbuf_str(&ctx->response, "OTTrainController.goPressed:");
    rb_jbuf_key(&ctx->response, "train_name", 1); rb_jbuf_str(&ctx->response, selected_name);
    rb_jbuf_key(&ctx->response, "train_sha256", 1); rb_jbuf_str(&ctx->response, train_file.sha256);
    rb_jbuf_key(&ctx->response, "depot_sha256", 1); rb_jbuf_str(&ctx->response, depot_file.sha256);
    rb_jbuf_key(&ctx->response, "max_speed_kmh", 1); rb_jbuf_double(&ctx->response, max_kmh);
    rb_jbuf_key(&ctx->response, "effective_start_speed_kmh", 1); rb_jbuf_double(&ctx->response, effective_start);
    rb_jbuf_key(&ctx->response, "effective_target_speed_kmh", 1); rb_jbuf_double(&ctx->response, effective_target);
    rb_jbuf_key(&ctx->response, "distance_m", 1); rb_jbuf_double(&ctx->response, distance_m);
    rb_jbuf_key(&ctx->response, "time_s", 1); rb_jbuf_double(&ctx->response, time_s);
    rb_jbuf_key(&ctx->response, "distance_cell_text", 1); rb_jbuf_str(&ctx->response, distance_text);
    rb_jbuf_key(&ctx->response, "time_cell_text", 1); rb_jbuf_str(&ctx->response, time_text);
    end_ok_json(&ctx->response);
    return;

unavailable:
    write_error_json(&ctx->response, ctx->id_val, "NATIVE_CALCULATOR_UNAVAILABLE", "The original Trains controller or calculator cells were unavailable");
}

static void handle_calculate_train_braking(RbExecCtx *ctx)
{
    handle_native_train_action(ctx, 0);
}

static void handle_formation_curves(RbExecCtx *ctx)
{
    handle_native_train_action(ctx, 1);
}
