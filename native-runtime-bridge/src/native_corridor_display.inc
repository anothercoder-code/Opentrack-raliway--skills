/* Original OTTInspector display layers on the exact loaded train diagram. */
#define RB_CORRIDOR_DIRECTION_COUNT 3

typedef struct {
    const char *name;
    const char *outlet;
    const char *selector;
    unsigned bit;
    int requires_license;
} RbCorridorDisplayOption;

static const RbCorridorDisplayOption g_corridor_display_options[] = {
    {"route_occupations", "showRouteOccupation", "showRouteOccupationPressed:", 0x4000u, 1},
    {"single_track_sections", "showSingleTrack", "showSingleTrackPressed:", 0x1000u, 0},
    {"schematic", "showSchematic", "showSchematicPressed:", 0x0200u, 0},
    {"conflicts", "showConflicts", "showConflicts:", 0x0004u, 0},
    {"legend", "showLegend", "showLegend:", 0x0100u, 0},
    {"train_numbers", "showTrainNumbers", "showTrainNumbers:", 0x0008u, 0},
    {"train_descriptions", "showTrainDescription", "showTrainDescriptionPressed:", 0x2000u, 0},
    {"actual_timetable", "showActual", "showActualPressed:", 0x0400u, 0},
    {"planned_timetable", "showPlanned", "showPlannedPressed:", 0x0800u, 0},
    {"settings_overlay", "showSettings", "showSettings:", 0x0040u, 0},
    {"kilometer_markers", "showKilometrationSwitch", "showKilometrationPressed:", 0x8000u, 0},
    {"full_station_name", "fullStationName", "fullStationName:", 0x0002u, 0},
};

static const char *const g_corridor_directions[RB_CORRIDOR_DIRECTION_COUNT] = {
    "direction_1", "direction_2", "both"
};

typedef struct {
    unsigned flags;
    unsigned single_track_count;
    int direction;
    int unit_type;
    int dirty;
    int single_track_allowed;
} RbCorridorDisplayState;

static Id corridor_display_outlet(Id inspector, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTInspector"), name);
    Id object = NULL;
    if (inspector && ivar) memcpy(&object, (const BYTE *)inspector + ivar->offset, sizeof(object));
    return object;
}

typedef struct { Id owner; Id name; int loaded; } RbCorridorNib;

static void corridor_display_load_nib(void *opaque)
{
    RbCorridorNib *state = (RbCorridorNib *)opaque;
    state->loaded = BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", state->name, state->owner) != 0;
}

static int corridor_display_load_nib_named(Id owner, const char *nib_name)
{
    RbCorridorNib state;
    int result = -1;
    if (!owner || !g_lookup("NSBundle")) return 0;
    state.owner = owner;
    state.name = make_nsstring_ansi(nib_name);
    state.loaded = 0;
    if (!state.name) return 0;
    __try {
        result = rb_exception_invoke(corridor_display_load_nib, &state, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        result = -1;
    }
    return result == 1 && state.loaded;
}

static Id corridor_display_ensure_inspector(Id controller)
{
    Id inspector = SEND0(controller, "inspector");
    if (!inspector) {
        if (!corridor_display_load_nib_named(controller, "OTTController")) return NULL;
        inspector = SEND0(controller, "inspector");
    }
    if (!observe_exact_class(inspector, g_lookup("OTTInspector"))) return NULL;
    if (!corridor_display_outlet(inspector, "inspectorPanel") &&
        !corridor_display_outlet(inspector, "dummyInspectorPanel")) {
        if (!corridor_display_load_nib_named(inspector, "OTTInspector")) return NULL;
        if (!corridor_display_outlet(inspector, "inspectorPanel") &&
            !corridor_display_outlet(inspector, "dummyInspectorPanel")) return NULL;
    }
    return inspector;
}

static Id corridor_display_document(Id controller, const WCHAR *path)
{
    Id docs = SEND0(controller, "documents"), doc = NULL;
    unsigned i, count = docs ? UINT0(docs, "count") : 0u;
    Class corridor = g_lookup("OTCorridorDocument");
    if (!corridor || count > RB_MAX_DOCS) return NULL;
    for (i = 0; i < count; ++i) {
        Id candidate = AT(docs, i);
        char utf8[RB_MAX_PATH_LEN], ansi[RB_MAX_PATH_LEN], error[160];
        WCHAR wide[RB_MAX_PATH_LEN];
        if (!observe_exact_class(candidate, corridor)) continue;
        read_nsstring_utf8(SEND0(candidate, "docFileName"), utf8, sizeof(utf8));
        if (!rb_policy_utf8_to_wide_and_ansi(utf8, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi),
                                             error, sizeof(error)) || _wcsicmp(path, wide)) continue;
        if (doc) return NULL;
        doc = candidate;
    }
    return doc;
}

static int corridor_display_state(Id document, RbCorridorDisplayState *state)
{
    Id tracks = SEND0(document, "corridorSingleTrackArray");
    state->flags = (unsigned)INT0(document, "encodeAnInfo2");
    state->direction = INT0(document, "showRouteOccupationDirection");
    state->unit_type = INT0(document, "unitType");
    state->dirty = CHAR0(document, "isDirty") != 0;
    state->single_track_allowed = CHAR0(document, "allowsShowSingleTrackSections") != 0;
    state->single_track_count = tracks ? UINT0(tracks, "count") : 0u;
    return state->flags <= 0xffffu &&
           state->direction >= 0 && state->direction <= RB_CORRIDOR_DIRECTION_COUNT &&
           state->single_track_allowed == (tracks != NULL);
}

static int corridor_display_menu_index(Id inspector, Id menu, int tag)
{
    return ((int (__cdecl *)(Id, Sel, Id, int))g_objc_send)(
        inspector, SEL("indexOfItemForPopUp:withTag:"), menu, tag);
}

static int corridor_display_request(const RbJsonValue *settings,
                                   int desired[_countof(g_corridor_display_options)], int *tag)
{
    const RbJsonValue *value;
    unsigned i, provided = 0;
    *tag = 0;
    if (settings && (settings->type != RB_JSON_OBJECT || !settings->count)) return 0;
    for (i = 0; i < _countof(g_corridor_display_options); ++i) {
        desired[i] = -1;
        value = rb_json_get(settings, g_corridor_display_options[i].name);
        if (!value) continue;
        ++provided;
        if (!rb_json_as_bool(value, &desired[i])) return 0;
    }
    value = rb_json_get(settings, "occupation_direction");
    if (value) {
        const char *direction = rb_json_as_string(value);
        for (i = 0; direction && i < _countof(g_corridor_directions); ++i)
            if (!strcmp(direction, g_corridor_directions[i])) *tag = (int)i + 1;
        if (!*tag) return 0;
        ++provided;
    }
    return !settings || settings->count == provided;
}

static void corridor_display_write_state(RbJsonBuf *out, const RbCorridorDisplayState *state)
{
    unsigned i;
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "archive_flags", 0); rb_jbuf_uint(out, state->flags);
    rb_jbuf_key(out, "occupation_direction", 1);
    rb_jbuf_str(out, g_corridor_directions[state->direction > 0 ? state->direction - 1 : RB_CORRIDOR_DIRECTION_COUNT - 1]);
    rb_jbuf_key(out, "occupation_direction_tag", 1); rb_jbuf_int(out, state->direction);
    rb_jbuf_key(out, "unit_type", 1); rb_jbuf_int(out, state->unit_type);
    rb_jbuf_key(out, "dirty", 1); rb_jbuf_bool(out, state->dirty);
    rb_jbuf_key(out, "single_track_allowed", 1); rb_jbuf_bool(out, state->single_track_allowed);
    rb_jbuf_key(out, "single_track_section_count", 1); rb_jbuf_uint(out, state->single_track_count);
    for (i = 0; i < _countof(g_corridor_display_options); ++i) {
        rb_jbuf_key(out, g_corridor_display_options[i].name, 1);
        rb_jbuf_bool(out, (state->flags & g_corridor_display_options[i].bit) != 0);
    }
    rb_jbuf_char(out, '}');
}

static void corridor_display_write_controls(RbJsonBuf *out, Id inspector, Id document)
{
    unsigned i;
    int tag;
    Id menu, selected;
    if (SEND0(inspector, "currentOTTDoc") != document) {
        rb_jbuf_null(out);
        return;
    }
    rb_jbuf_char(out, '{');
    menu = corridor_display_outlet(inspector, "routeOccupationMenu");
    selected = menu ? SEND0(menu, "selectedCell") : NULL;
    rb_jbuf_key(out, "occupation_direction", 0);
    if (selected) {
        char title[RB_MAX_NAME_LEN + 1];
        read_nsstring_utf8(SEND0(selected, "title"), title, sizeof(title));
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "enabled", 0); rb_jbuf_bool(out, CHAR0(menu, "isEnabled") != 0);
        rb_jbuf_key(out, "tag", 1); rb_jbuf_int(out, INT0(selected, "tag"));
        rb_jbuf_key(out, "title", 1); rb_jbuf_str(out, title);
        rb_jbuf_key(out, "choices", 1); rb_jbuf_char(out, '[');
        for (tag = 1; tag <= RB_CORRIDOR_DIRECTION_COUNT; ++tag) {
            int index = corridor_display_menu_index(inspector, menu, tag);
            Id item = index < 0 ? NULL : SEND_UINT(menu, "itemAtIndex:", (unsigned)index);
            if (tag != 1) rb_jbuf_char(out, ',');
            if (!item || INT0(item, "tag") != tag) {
                rb_jbuf_null(out);
                continue;
            }
            read_nsstring_utf8(SEND0(item, "title"), title, sizeof(title));
            rb_jbuf_char(out, '{');
            rb_jbuf_key(out, "tag", 0); rb_jbuf_int(out, tag);
            rb_jbuf_key(out, "title", 1); rb_jbuf_str(out, title);
            rb_jbuf_char(out, '}');
        }
        rb_jbuf_char(out, ']'); rb_jbuf_char(out, '}');
    } else {
        rb_jbuf_null(out);
    }
    for (i = 0; i < _countof(g_corridor_display_options); ++i) {
        Id control = corridor_display_outlet(inspector, g_corridor_display_options[i].outlet);
        rb_jbuf_key(out, g_corridor_display_options[i].name, 1);
        if (!control) {
            rb_jbuf_null(out);
            continue;
        }
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "enabled", 0); rb_jbuf_bool(out, CHAR0(control, "isEnabled") != 0);
        rb_jbuf_key(out, "state", 1); rb_jbuf_int(out, INT0(control, "state"));
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, '}');
}

/* Save Picture walks the content view's direct subviews to locate OTCorridorDocView. */
static Id corridor_display_picture_view(Id document)
{
    Id content = SEND0(document, "documentView"), subviews = SEND0(content, "subviews"), result = NULL;
    Class view_class = g_lookup("OTCorridorDocView");
    unsigned index, count = UINT0(subviews, "count");
    if (!view_class || !subviews || count > 1024u) return NULL;
    for (index = 0; index < count; ++index) {
        Id view = AT(subviews, index);
        if (!observe_exact_class(view, view_class)) continue;
        if (result || SEND0(view, "superview") != content) return NULL;
        result = view;
    }
    return result;
}

#include "native_corridor_plot_gesture.inc"

static void handle_native_corridor_display(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *settings = rb_json_get(ctx->params, "settings");
    Id controls[_countof(g_corridor_display_options)] = {0};
    int desired[_countof(g_corridor_display_options)], tag, menu_index = -1;
    int apply, export_image, eps, gesture, requires_license, original_run, sim_state = 0, target_unit;
    unsigned i, changed_flags, target_flags;
    float clock = 0.0f;
    Id app, controller, document, inspector, window, simulation, menu = NULL;
    RbCorridorDisplayState before, after;
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[160], digest[65];
    const char *unavailable_control = NULL;

    if (!ctx->params || !action || !path || !valid_sha256_text(sha)) goto invalid;
    apply = !strcmp(action, "apply");
    eps = !strcmp(action, "export_eps");
    export_image = eps || !strcmp(action, "export_tiff");
    gesture = !strcmp(action, "plot_gesture");
    if ((!apply && !export_image && !gesture && strcmp(action, "inspect")) || apply != (settings != NULL) ||
        export_image != (target != NULL) || (!gesture && ctx->params->count != 3u + (settings != NULL) + (target != NULL)) ||
        !corridor_display_request(settings, desired, &tag))
        goto invalid;
    if (!rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(wide, L".otsimcor")) goto wrong_path;
    original_run = g_observe_root[0] != 0;
    if (original_run) {
        size_t length = wcslen(g_observe_root);
        if (_wcsnicmp(wide, g_observe_root, length) || wide[length] != L'\\') goto wrong_path;
    }
    if (!live_regular_digest(wide, digest) || strcmp(digest, sha)) goto wrong_source;

    app = get_controller();
    controller = app ? SEND0(app, "oTTTimeTableController") : NULL;
    if (!observe_exact_class(controller, g_lookup("OTTController"))) goto unavailable;
    document = corridor_display_document(controller, wide);
    window = document ? SEND0(document, "docWindow") : NULL;
    if (!document || !window || !corridor_display_state(document, &before)) goto unavailable;
    simulation = active_simulation();
    if (original_run && (!g_gui_runfile[0] || !g_gui_started || !simulation)) goto unavailable;
    if (simulation) {
        if (!observe_exact_class(simulation, g_lookup("OTSim"))) goto unavailable;
        sim_state = observe_state(simulation);
        clock = FLOAT0(simulation, "simulationTime");
        if ((sim_state != 0 && sim_state != 2) || !isfinite(clock)) goto unavailable;
    }
    if (gesture) {
        if (original_run || sim_state != 0) goto unavailable;
        corridor_plot_gesture(ctx, document, window, wide, sha);
        return;
    }
    if (export_image) {
        WCHAR output[RB_MAX_PATH_LEN];
        Id view = corridor_display_picture_view(document), data;
        const BYTE *bytes;
        unsigned size;
        if (!view) goto unavailable;
        if (!CHAR0(app, "versionAllowsSaving")) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                             "The original session does not allow saving");
            return;
        }
        if (!rb_policy_validate_fresh_save_path(&g_policy, target, output, _countof(output),
                                                ansi, sizeof(ansi), error, sizeof(error)) ||
            !worksheet_file_suffix(output, eps ? L".eps" : L".tiff") || !live_plain_path(output, 0)) {
            write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                             "Supply a fresh local target whose .eps or .tiff suffix matches the requested format");
            return;
        }
        data = SEND0(view, eps ? "dataForEPS" : "dataForTIFF");
        size = data ? UINT0(data, "length") : 0u;
        bytes = data ? ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(data, SEL("bytes")) : NULL;
        if (g_alert_triggered || corridor_display_document(controller, wide) != document ||
            SEND0(document, "docWindow") != window || corridor_display_picture_view(document) != view ||
            !corridor_display_state(document, &after) || memcmp(&before, &after, sizeof(after)) ||
            active_simulation() != simulation || (simulation && (observe_state(simulation) != sim_state ||
                observe_float_bits(FLOAT0(simulation, "simulationTime")) != observe_float_bits(clock))) ||
            !live_regular_digest(wide, digest) || strcmp(digest, sha)) goto mismatch;
        if (size > RB_LIVE_ARCHIVE_MAX || !depot_diagram_header(bytes, size, eps) ||
            !depot_diagram_publish(output, bytes, size, digest)) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_CORRIDOR_EXPORT_FAILED",
                             "The original diagram did not produce a verified picture file");
            return;
        }
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "source_sha256", 0); rb_jbuf_str(&ctx->response, sha);
        rb_jbuf_key(&ctx->response, "output_path", 1); rb_jbuf_str(&ctx->response, target);
        rb_jbuf_key(&ctx->response, "output_sha256", 1); rb_jbuf_str(&ctx->response, digest);
        rb_jbuf_key(&ctx->response, "bytes", 1); rb_jbuf_uint(&ctx->response, size);
        rb_jbuf_key(&ctx->response, "state", 1); corridor_display_write_state(&ctx->response, &after);
        end_ok_json(&ctx->response);
        return;
    }
    inspector = corridor_display_ensure_inspector(controller);
    if (!inspector) goto unavailable;

    target_flags = before.flags;
    target_unit = before.unit_type;
    for (i = 0; i < _countof(g_corridor_display_options); ++i) {
        const RbCorridorDisplayOption *option = &g_corridor_display_options[i];
        if (desired[i] < 0) continue;
        if (desired[i]) target_flags |= option->bit;
        else target_flags &= ~option->bit;
    }
    changed_flags = before.flags ^ target_flags;
    if (tag == before.direction) tag = 0;
    requires_license = tag != 0;
    for (i = 0; i < _countof(g_corridor_display_options); ++i) {
        const RbCorridorDisplayOption *option = &g_corridor_display_options[i];
        if ((changed_flags & option->bit) && option->requires_license) requires_license = 1;
    }
    if (requires_license && !CHAR0(app, "isLicensed")) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                         "The original route-occupation controls require a licensed application mode");
        return;
    }
    if ((changed_flags & 0x1000u) && !before.single_track_allowed) {
        unavailable_control = "single_track_sections";
        goto control_disabled;
    }
    if (changed_flags || tag) {
        if (SEND0(inspector, "currentOTTDoc") != document) VOID1(inspector, "updateInspector:", document);
        if (SEND0(inspector, "currentOTTDoc") != document ||
            corridor_display_document(controller, wide) != document) goto mismatch;
        for (i = 0; i < _countof(g_corridor_display_options); ++i) {
            const RbCorridorDisplayOption *option = &g_corridor_display_options[i];
            if (!(changed_flags & option->bit)) continue;
            controls[i] = corridor_display_outlet(inspector, option->outlet);
            if (!controls[i] || !CHAR0(controls[i], "isEnabled")) {
                unavailable_control = option->name;
                goto control_disabled;
            }
        }
        if (tag) {
            menu = corridor_display_outlet(inspector, "routeOccupationMenu");
            if (!menu || !CHAR0(menu, "isEnabled") ||
                (menu_index = corridor_display_menu_index(inspector, menu, tag)) < 0) {
                unavailable_control = "occupation_direction";
                goto control_disabled;
            }
        }
        /* This particular native checkbox also copies the existing unit
         * from its popup. The request does not replace that popup value. */
        if (changed_flags & 0x8000u) target_unit = INT0(inspector, "unitType");
        for (i = 0; i < _countof(g_corridor_display_options); ++i) {
            const RbCorridorDisplayOption *option = &g_corridor_display_options[i];
            if (!controls[i]) continue;
            VOID_INT(controls[i], "setState:", desired[i]);
            VOID1(inspector, option->selector, controls[i]);
            if (INT0(controls[i], "state") != desired[i] ||
                SEND0(inspector, "currentOTTDoc") != document) goto mismatch;
        }
        if (tag) {
            Id selected;
            VOID_INT(menu, "selectItemAtIndex:", menu_index);
            selected = SEND0(menu, "selectedCell");
            if (!selected || INT0(selected, "tag") != tag) goto mismatch;
            VOID1(inspector, "showRouteOccupationMenuChanged:", menu);
            if (SEND0(inspector, "currentOTTDoc") != document ||
                INT0(SEND0(menu, "selectedCell"), "tag") != tag) goto mismatch;
        }
    }

    if (corridor_display_document(controller, wide) != document || SEND0(document, "docWindow") != window ||
        !corridor_display_state(document, &after) || after.flags != target_flags ||
        after.direction != (tag ? tag : before.direction) || after.unit_type != target_unit ||
        after.single_track_allowed != before.single_track_allowed ||
        after.single_track_count != before.single_track_count ||
        after.dirty != ((changed_flags || tag) ? 1 : before.dirty) ||
        active_simulation() != simulation ||
        (simulation && (observe_state(simulation) != sim_state ||
                        observe_float_bits(FLOAT0(simulation, "simulationTime")) != observe_float_bits(clock))) ||
        !live_regular_digest(wide, digest) || strcmp(digest, sha)) goto mismatch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "source_path", 1); rb_jbuf_str(&ctx->response, path);
    rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, sha);
    rb_jbuf_key(&ctx->response, "inspector_bound", 1);
    rb_jbuf_bool(&ctx->response, SEND0(inspector, "currentOTTDoc") == document);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1);
    if (simulation) write_observe_time(&ctx->response, clock); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "license_present", 1); rb_jbuf_bool(&ctx->response, CHAR0(app, "isLicensed") != 0);
    rb_jbuf_key(&ctx->response, "before", 1); corridor_display_write_state(&ctx->response, &before);
    rb_jbuf_key(&ctx->response, "after", 1); corridor_display_write_state(&ctx->response, &after);
    rb_jbuf_key(&ctx->response, "controls", 1); corridor_display_write_controls(&ctx->response, inspector, document);
    rb_jbuf_key(&ctx->response, "original_actions", 1); rb_jbuf_char(&ctx->response, '[');
    {
        int first = 1;
        for (i = 0; i < _countof(g_corridor_display_options); ++i) {
            if (!controls[i]) continue;
            if (!first) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_str(&ctx->response, g_corridor_display_options[i].selector);
            first = 0;
        }
        if (tag) {
            if (!first) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_str(&ctx->response, "showRouteOccupationMenuChanged:");
        }
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use inspect, apply with fixed display settings, or export_eps/export_tiff with a fresh target and exact source SHA-256");
    return;
wrong_path:
    write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED",
                     "Select an exact .otsimcor path within the owned original session");
    return;
wrong_source:
    write_error_json(&ctx->response, ctx->id_val, "SOURCE_CHANGED",
                     "The on-disk train diagram differs from the reviewed source");
    return;
unavailable:
    write_error_json(&ctx->response, ctx->id_val, "CORRIDOR_DISPLAY_UNAVAILABLE",
                     "Open the exact original train diagram and pause or stop an active owned simulation");
    return;
control_disabled:
    _snprintf_s(error, sizeof(error), _TRUNCATE, "The original control is absent or disabled: %s", unavailable_control);
    write_error_json(&ctx->response, ctx->id_val, "CORRIDOR_DISPLAY_CONTROL_DISABLED", error);
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "CORRIDOR_DISPLAY_READBACK_MISMATCH",
                     "The original diagram, controls, settings, simulation step or source changed unexpectedly");
}
