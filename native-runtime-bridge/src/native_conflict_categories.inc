/* Preferences > Conflict Categories on the stock table, with explicit archive binding for background use. */
#define RB_CONFLICT_CATEGORY_CAP 64
#define RB_CONFLICT_NAME_CAP (RB_MAX_NAME_LEN + 1u)

typedef struct {
    Id object;
    int type, enabled, reserved;
    char name[RB_CONFLICT_NAME_CAP], color_sha[65];
} RbConflictCategoryRow;

typedef struct {
    Id prefs, window, table, controller, train_list, categories;
    int count, selected, dirty, window_number;
    char categories_sha[65];
    char read_detail[160];
    RbConflictCategoryRow rows[RB_CONFLICT_CATEGORY_CAP];
} RbConflictCategoryState;

typedef struct {
    RbExecCtx *ctx;
    const char *action, *name, *sha, *source_path, *source_sha;
    int index, type, rgb[3], color, move, bind, select, attempted;
    RbConflictCategoryState before, after;
} RbConflictCategoryJob;

static const void *conflict_categories_field(Id object, const char *class_name,
                                              const char *field, const char *encoding)
{
    Class cls = g_lookup(class_name);
    const Ivar *ivar;
    if (!observe_exact_class(object, cls)) return NULL;
    ivar = g_get_ivar(cls, field);
    if (!ivar || !ivar->types || strcmp(ivar->types, encoding) || ivar->offset <= 0) return NULL;
    return (const BYTE *)object + ivar->offset;
}

static Id conflict_categories_object_field(Id object, const char *class_name, const char *field, const char *encoding)
{
    const void *address = conflict_categories_field(object, class_name, field, encoding);
    Id result = NULL;
    if (address) memcpy(&result, address, sizeof(result));
    return result;
}

static int conflict_categories_is_kind(Id object, const char *class_name)
{
    Class cls = g_lookup(class_name);
    return object && cls && CHAR1(object, "isKindOfClass:", cls);
}

static int conflict_categories_visible_view(Id view, Id window)
{
    Id content = SEND0(window, "contentView");
    unsigned depth;
    if (!view || !content || SEND0(view, "window") != window) return 0;
    for (depth = 0; view && depth < 24u; ++depth) {
        if (CHAR1(view, "respondsToSelector:", SEL("isHidden")) && CHAR0(view, "isHidden")) return 0;
        if (view == content) return 1;
        view = SEND0(view, "superview");
    }
    return 0;
}

static int conflict_categories_digest(Id object, char digest[65])
{
    RbExportDbEncoding encoding;
    encoding.archiver = g_lookup("NSArchiver");
    encoding.root = object;
    encoding.digest = digest;
    encoding.succeeded = 0;
    if (!object || !encoding.archiver) return 0;
    export_db_digest_archive(&encoding);
    return encoding.succeeded;
}

static int conflict_categories_color_digest(Id color, char digest[65])
{
    digest[0] = '\0';
    return !color || (conflict_categories_is_kind(color, "NSColor") &&
                      conflict_categories_digest(color, digest));
}

static int conflict_categories_name(Id name, char result[RB_CONFLICT_NAME_CAP])
{
    const char *native;
    WCHAR wide[RB_CONFLICT_NAME_CAP];
    int length;
    Id roundtrip;
    if (!conflict_categories_is_kind(name, "NSString")) return 0;
    native = CSTR0(name);
    if (!native || strlen(native) > RB_MAX_NAME_LEN) return 0;
    length = MultiByteToWideChar(CP_ACP, MB_ERR_INVALID_CHARS, native, -1, wide, (int)RB_CONFLICT_NAME_CAP);
    if (!length || !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, wide, length,
                                        result, (int)RB_CONFLICT_NAME_CAP, NULL, NULL)) return 0;
    roundtrip = make_nsstring_ansi(native);
    return roundtrip && CHAR1(name, "isEqualToString:", roundtrip);
}

static const char *conflict_categories_read(RbConflictCategoryState *state, int background)
{
    Id controller = get_controller(), app = SEND0(g_lookup("NSApplication"), "sharedApplication");
    int i, j, table_count;
    state->prefs = controller ? SEND0(controller, "preferencesController") : NULL;
    state->window = conflict_categories_object_field(state->prefs, "OTPreferencesController", "preferencesWindow", "@");
    state->table = conflict_categories_object_field(state->prefs, "OTPreferencesController", "conflictCategoryTableView", "@");
    if (!app || !state->window) return "The original Preferences window outlet is unavailable";
    if (!background && (SEND0(app, "keyWindow") != state->window || !CHAR0(state->window, "isVisible")))
        return "Make the original Preferences Conflict Categories table visible in its key window";
    if (!conflict_categories_is_kind(state->table, "NSTableView"))
        return "The original Conflict Categories outlet is not an NSTableView";
    if (!conflict_categories_visible_view(state->table, state->window))
        return "The original Conflict Categories table is hidden within or detached from its Preferences view";
    if (SEND0(state->table, "delegate") != state->prefs || SEND0(state->table, "dataSource") != state->prefs)
        return "The original Conflict Categories table delegate or data source is not its Preferences controller";
    state->window_number = INT0(state->window, "windowNumber");
    state->controller = SEND0(controller, "trainController");
    state->train_list = conflict_categories_object_field(state->controller, "OTTrainController", "trainList", "@\"OTTrainList\"");
    if (!observe_exact_class(state->train_list, g_lookup("OTTrainList")))
        return "The active Train Controller does not hold a native OTTrainList";
    if (state->train_list != SEND0(state->prefs, "trainArray"))
        return "The original Preferences table refers to a different Train List from the active Train Controller";
    state->categories = SEND0(state->prefs, "conflictCategoryArray");
    if (!conflict_categories_is_kind(state->categories, "NSMutableArray"))
        return "The original Train List conflict categories are not a mutable native array";
    state->count = INT0(state->categories, "count");
    state->selected = INT0(state->table, "selectedRow");
    state->dirty = CHAR0(state->controller, "isDirty") != 0;
    if (state->count < 0 || state->count > RB_CONFLICT_CATEGORY_CAP)
        return "The original Train List conflict category count is outside the supported range";
    if (!background && state->window_number <= 0) return "The original Preferences window has no native window number";
    table_count = INT0(state->table, "numberOfRows");
    if (table_count != state->count || state->selected < -1 || state->selected >= state->count) {
        _snprintf_s(state->read_detail, sizeof(state->read_detail), _TRUNCATE,
                   "Original conflict table has %d columns and %d rows, Train List has %d categories, selected row is %d",
                   INT0(state->table, "numberOfColumns"), table_count, state->count, state->selected);
        return state->read_detail;
    }
    for (i = 0; i < state->count; ++i) {
        RbConflictCategoryRow *row = &state->rows[i];
        const void *reserved;
        const char *unreadable = NULL;
        row->object = AT(state->categories, (unsigned)i);
        reserved = conflict_categories_field(row->object, "OTConflictCategory", "reserved", "i");
        if (!reserved) unreadable = "OTConflictCategory reserved field";
        else if (!conflict_categories_name(SEND0(row->object, "categoryName"), row->name)) unreadable = "category name";
        else if (!conflict_categories_color_digest(SEND0(row->object, "categoryColor"), row->color_sha))
            unreadable = "category color archive";
        if (unreadable) {
            _snprintf_s(state->read_detail, sizeof(state->read_detail), _TRUNCATE,
                       "The original conflict category at row %d has an unreadable %s", i, unreadable);
            return state->read_detail;
        }
        memcpy(&row->reserved, reserved, sizeof(row->reserved));
        row->type = INT0(row->object, "categoryType");
        row->enabled = CHAR0(row->object, "use");
        for (j = 0; j < i; ++j) {
            const RbConflictCategoryRow *prior = &state->rows[j];
            if (prior->object == row->object || (prior->type == row->type && !strcmp(prior->name, row->name)))
                return "The original conflict category rows contain duplicate identities";
        }
    }
    return conflict_categories_digest(state->categories, state->categories_sha) ? NULL :
           "The original conflict category array could not be archived for review";
}

static int conflict_categories_source_bound(const RbConflictCategoryJob *job)
{
    Id app = get_controller(), prefs = app ? SEND0(app, "preferencesController") : NULL;
    WCHAR expected[RB_MAX_PATH_LEN], active[RB_MAX_PATH_LEN];
    char name[RB_SAVE_ALL_TEXT], ansi[RB_MAX_PATH_LEN], error[96], sha[65];
    if (!observe_exact_class(prefs, g_lookup("OTPreferencesController")) || !CHAR0(app, "versionAllowsSaving") ||
        !rb_policy_validate_open_path(job->source_path, expected, _countof(expected), ansi, sizeof(ansi),
                                      error, sizeof(error)) || !worksheet_file_suffix(expected, L".trains") ||
        !live_regular_digest(expected, sha) || strcmp(sha, job->source_sha)) return 0;
    read_nsstring_utf8(SEND0(prefs, "trainFileName"), name, sizeof(name));
    return rb_policy_utf8_to_wide_and_ansi(name, active, _countof(active), ansi, sizeof(ansi), error, sizeof(error)) &&
           !_wcsicmp(active, expected);
}

static int conflict_categories_bind_table(void)
{
    Id app = get_controller(), prefs = app ? SEND0(app, "preferencesController") : NULL;
    Id window = conflict_categories_object_field(prefs, "OTPreferencesController", "preferencesWindow", "@"), table;
    if (!window) {
        Id name = make_nsstring_ansi("OTPreferences");
        /* The native preferences: action reloads disk preferences on first open.
           Load its own NIB only to retain the current owned TrainFile binding. */
        if (!name || !BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", name, prefs)) return 0;
        window = conflict_categories_object_field(prefs, "OTPreferencesController", "preferencesWindow", "@");
    }
    table = conflict_categories_object_field(prefs, "OTPreferencesController", "conflictCategoryTableView", "@");
    if (!window || !conflict_categories_is_kind(table, "NSTableView") ||
        !conflict_categories_visible_view(table, window) || SEND0(table, "delegate") != prefs ||
        SEND0(table, "dataSource") != prefs) return 0;
    VOID1(prefs, "refreshTableView:", table);
    return 1;
}

static int conflict_categories_match(const RbConflictCategoryState *before, const RbConflictCategoryState *after,
                                    int index, int target, const char *color_sha)
{
    int i;
    if (before->prefs != after->prefs || before->window != after->window ||
        before->table != after->table || before->window_number != after->window_number ||
        before->controller != after->controller || before->train_list != after->train_list ||
        before->categories != after->categories || before->count != after->count) return 0;
    for (i = 0; i < after->count; ++i) {
        const RbConflictCategoryRow *old = &before->rows[i == index ? target : (i == target ? index : i)];
        const RbConflictCategoryRow *current = &after->rows[i];
        const char *expected_color = color_sha && i == index ? color_sha : old->color_sha;
        if (current->object != old->object || current->type != old->type || current->enabled != old->enabled ||
            current->reserved != old->reserved || strcmp(current->name, old->name) ||
            strcmp(current->color_sha, expected_color)) return 0;
    }
    return 1;
}

static void conflict_categories_receipt(RbConflictCategoryJob *job, const RbConflictCategoryState *current,
                                        int changed)
{
    RbJsonBuf *out = &job->ctx->response;
    int i;
    begin_ok_json(out, job->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, job->action);
    rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, current->window_number);
    rb_jbuf_key(out, "selected_index_before", 1); rb_jbuf_int(out, job->before.selected);
    rb_jbuf_key(out, "selected_index", 1); rb_jbuf_int(out, current->selected);
    rb_jbuf_key(out, "categories_sha256_before", 1); rb_jbuf_str(out, job->before.categories_sha);
    rb_jbuf_key(out, "categories_sha256", 1); rb_jbuf_str(out, current->categories_sha);
    rb_jbuf_key(out, "train_catalog_dirty_before", 1); rb_jbuf_bool(out, job->before.dirty);
    rb_jbuf_key(out, "train_catalog_dirty", 1); rb_jbuf_bool(out, current->dirty);
    rb_jbuf_key(out, "changed", 1); rb_jbuf_bool(out, changed);
    rb_jbuf_key(out, "saved", 1); rb_jbuf_bool(out, 0);
    if (job->source_path) {
        rb_jbuf_key(out, "bound_source_path", 1); rb_jbuf_str(out, job->source_path);
        rb_jbuf_key(out, "bound_source_sha256", 1); rb_jbuf_str(out, job->source_sha);
    }
    rb_jbuf_key(out, "original_reopen_resorts_by_category_rank", 1); rb_jbuf_bool(out, 1);
    if (job->color) {
        rb_jbuf_key(out, "rgb", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < 3; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_int(out, job->rgb[i]);
        }
        rb_jbuf_char(out, ']');
    }
    rb_jbuf_key(out, "categories", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < current->count; ++i) {
        const RbConflictCategoryRow *row = &current->rows[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "index", 0); rb_jbuf_int(out, i);
        rb_jbuf_key(out, "name", 1); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "category_type", 1); rb_jbuf_int(out, row->type);
        rb_jbuf_key(out, "enabled", 1); rb_jbuf_bool(out, row->enabled != 0);
        rb_jbuf_key(out, "reserved", 1); rb_jbuf_int(out, row->reserved);
        rb_jbuf_key(out, "color_sha256", 1);
        if (row->color_sha[0]) rb_jbuf_str(out, row->color_sha); else rb_jbuf_null(out);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static void conflict_categories_dispatch(void *raw)
{
    RbConflictCategoryJob *job = (RbConflictCategoryJob *)raw;
    RbConflictCategoryState *before = &job->before, *after = &job->after;
    RbExecCtx *ctx = job->ctx;
    unsigned alert_count = g_policy.alert_block_count;
    Id simulation, well = NULL, color = NULL;
    const char *read_error;
    char color_sha[65];
    int busy = 0, sim_state, target, background = job->source_path != NULL;
    if (background || job->move || job->color) {
        simulation = active_simulation();
        sim_state = simulation ? observe_state(simulation) : 0;
        busy = (sim_state != 0 && sim_state != 3) || g_pref_export.state == 1 || g_pref_export.state == 2;
    }
    if (background) {
        if (busy) {
            write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_REVIEW_MISMATCH",
                             "Stop the simulation and finish the active Preferences export before binding this table");
            return;
        }
        if (!conflict_categories_source_bound(job)) {
            write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_SOURCE_UNBOUND",
                             "Bind the exact active original TrainFile before using the background Preferences table");
            return;
        }
        if (job->bind && (!conflict_categories_bind_table() || g_policy.alert_block_count != alert_count ||
                         !conflict_categories_source_bound(job))) {
            write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_UNBOUND",
                             "The original Preferences table could not be loaded with the reviewed TrainFile");
            return;
        }
    }
    read_error = conflict_categories_read(before, background);
    if (read_error) {
        write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_UNBOUND", read_error);
        return;
    }
    if (!job->move && !job->color && !job->select) {
        conflict_categories_receipt(job, before, 0);
        return;
    }
    if (busy || !CHAR0(get_controller(), "versionAllowsSaving") ||
        (!job->select && CHAR1(before->table, "respondsToSelector:", SEL("numberOfSelectedRows")) &&
         INT0(before->table, "numberOfSelectedRows") != 1) ||
        (CHAR1(before->table, "respondsToSelector:", SEL("editedRow")) && INT0(before->table, "editedRow") >= 0) ||
        (!job->select && before->selected != job->index) || job->index >= before->count ||
        strcmp(before->categories_sha, job->sha) || strcmp(before->rows[job->index].name, job->name) ||
        before->rows[job->index].type != job->type) {
        write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_REVIEW_MISMATCH",
                         "Finish editing, stop the simulation and inspect the active table with the reviewed single row selected");
        return;
    }
    if (job->select) {
        if (!CHAR1(before->table, "respondsToSelector:", SEL("selectRow:byExtendingSelection:"))) {
            write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_UNBOUND",
                             "The original Preferences table could not programmatically select a row");
            return;
        }
        job->attempted = 1;
        ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
            before->table, SEL("selectRow:byExtendingSelection:"), job->index, 0);
        if (INT0(before->table, "selectedRow") != job->index) goto unverified;
        VOID1(before->prefs, "newConflictCategorySelected:", before->table);
        read_error = conflict_categories_read(after, 1);
        if (read_error || !conflict_categories_source_bound(job) ||
            g_policy.alert_block_count != alert_count || after->dirty != before->dirty || after->selected != job->index ||
            (CHAR1(after->table, "respondsToSelector:", SEL("numberOfSelectedRows")) &&
             INT0(after->table, "numberOfSelectedRows") != 1) ||
            !conflict_categories_match(before, after, job->index, job->index, NULL) ||
            strcmp(before->categories_sha, after->categories_sha)) goto unverified;
        conflict_categories_receipt(job, after, before->selected != job->index);
        return;
    }
    target = job->index + job->move;
    if (target < 0 || target >= before->count) {
        conflict_categories_receipt(job, before, 0);
        return;
    }
    if (job->color) {
        Class cls = g_lookup("NSColor");
        Id old_color = SEND0(before->rows[job->index].object, "categoryColor");
        well = conflict_categories_object_field(before->prefs, "OTPreferencesController", "conflictCategoryColorWell", "@");
        if (!cls || !CHAR1(cls, "respondsToSelector:", SEL("colorWithCalibratedRed:green:blue:alpha:")) ||
            !conflict_categories_is_kind(well, "NSColorWell") ||
            !conflict_categories_visible_view(well, before->window) ||
            !CHAR1(well, "respondsToSelector:", SEL("setColor:"))) {
            write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORY_COLOR_UNBOUND",
                             "The original color well for the selected category is unavailable");
            return;
        }
        color = ((Id (__cdecl *)(Id, Sel, float, float, float, float))g_objc_send)(
            cls, SEL("colorWithCalibratedRed:green:blue:alpha:"),
            (float)job->rgb[0] / 255.0f, (float)job->rgb[1] / 255.0f, (float)job->rgb[2] / 255.0f, 1.0f);
        if (!color || !conflict_categories_color_digest(color, color_sha)) {
            write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORY_COLOR_UNBOUND",
                             "The original calibrated RGB color could not be encoded");
            return;
        }
        if (!strcmp(color_sha, before->rows[job->index].color_sha)) {
            conflict_categories_receipt(job, before, 0);
            return;
        }
        job->attempted = 1;
        ++g_policy.world_epoch;
        VOID1(well, "setColor:", color);
        if (SEND0(before->rows[job->index].object, "categoryColor") == old_color) {
            if (g_policy.alert_block_count != alert_count ||
                INT0(before->table, "selectedRow") != job->index ||
                AT(before->categories, (unsigned)job->index) != before->rows[job->index].object) goto unverified;
            VOID1(before->prefs, "conflictCategoryColorChanged:", well);
        }
    } else {
        job->attempted = 1;
        ++g_policy.world_epoch;
        VOID1(before->prefs, job->move < 0 ? "upConflictCategoryPressed:" : "downConflictCategoryPressed:", NULL);
    }
    read_error = conflict_categories_read(after, background);
    if (read_error || (background && !conflict_categories_source_bound(job)) ||
        g_policy.alert_block_count != alert_count || !after->dirty ||
        (job->move && after->selected != target) ||
        !conflict_categories_match(before, after, job->index, target, job->color ? color_sha : NULL) ||
        !strcmp(before->categories_sha, after->categories_sha)) goto unverified;
    conflict_categories_receipt(job, after, 1);
    return;
unverified:
    write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_RESULT_UNVERIFIED",
                     read_error ? read_error : "Inspect the original Preferences table before retrying an attempted action");
}

static void handle_native_conflict_categories(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *name = rb_json_as_string(rb_json_get(ctx->params, "expected_name"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "expected_categories_sha256"));
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *rgb_value = rb_json_get(ctx->params, "rgb");
    RbConflictCategoryJob *job;
    int rgb[3] = {0, 0, 0}, color = 0, move = 0, bind = 0, select = 0, index = -1, type = 0, invoked = -1, attempted;
    unsigned i, binding_fields = 0;
    if (!ctx->params || ctx->params->type != RB_JSON_OBJECT || !action) goto invalid;
    if (!strcmp(action, "move_up")) move = -1;
    else if (!strcmp(action, "move_down")) move = 1;
    else if (!strcmp(action, "set_color")) color = 1;
    else if (!strcmp(action, "bind")) bind = 1;
    else if (!strcmp(action, "select")) select = 1;
    else if (strcmp(action, "inspect")) goto invalid;
    if (source || source_sha || bind || select) {
        if (!source || !valid_sha256_text(source_sha)) goto invalid;
        binding_fields = 2;
    }
    if (color || move || select) {
        if (ctx->params->count != binding_fields + (color ? 6u : 5u) || !name || strlen(name) > RB_MAX_NAME_LEN ||
            !valid_sha256_text(sha) || !rb_json_as_int(rb_json_get(ctx->params, "selected_index"), &index) ||
            index < 0 || index >= RB_CONFLICT_CATEGORY_CAP ||
            !rb_json_as_int(rb_json_get(ctx->params, "expected_category_type"), &type)) goto invalid;
        if (color) {
            if (!rgb_value || rgb_value->type != RB_JSON_ARRAY || rgb_value->count != 3u) goto invalid;
            for (i = 0; i < 3u; ++i) {
                if (!rb_json_as_int(rgb_value->items[i], &rgb[i]) || rgb[i] < 0 || rgb[i] > 255) goto invalid;
            }
        }
    } else if (ctx->params->count != binding_fields + 1u) goto invalid;
    job = (RbConflictCategoryJob *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "CONFLICT_CATEGORIES_UNAVAILABLE", "Job allocation failed");
        return;
    }
    job->ctx = ctx;
    job->action = action;
    job->name = name;
    job->sha = sha;
    job->source_path = source;
    job->source_sha = source_sha;
    job->index = index;
    job->type = type;
    job->color = color;
    job->move = move;
    job->bind = bind;
    job->select = select;
    memcpy(job->rgb, rgb, sizeof(rgb));
    __try {
        invoked = rb_exception_invoke(conflict_categories_dispatch, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invoked = -1;
    }
    attempted = job->attempted;
    HeapFree(GetProcessHeap(), 0, job);
    if (invoked != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val,
                         attempted ? "CONFLICT_CATEGORIES_RESULT_UNVERIFIED" : "CONFLICT_CATEGORIES_UNAVAILABLE",
                         attempted ? "Inspect the original Preferences table before retrying an attempted action" :
                                     "The original Preferences table could not be inspected");
    }
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use inspect, an exact TrainFile bind/select, or a reviewed move_up, move_down or set_color");
}
