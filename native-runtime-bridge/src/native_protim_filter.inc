/* Original ProTim actions on a sealed, authored acceptance fixture. */
static const char g_protim_fixture_sha[] =
    "9968e290cd2ffc57bc1f1a21c2a735f9c57ad500d60f5714cc932c6c575a8acd";
static const char g_protim_expected_sha[] =
    "6306cb49b8600ac2aebc4b4957f598ccddafc80a05906767017e2381411fa7b4";
static const WCHAR *g_protim_save_target;

typedef struct {
    const char *name, *end_clock;
    int end_comparator, save_selection;
} RbProtimFilterCase;

static const RbProtimFilterCase g_protim_filter_cases[] = {
    {"arrival_after_day_end", "23:59:59", 2, 1},
    {"arrival_by_extended_clock", "24:12:00", 5, 0},
};

typedef struct {
    const char *id, *week;
    float start, end;
} RbProtimFilterCourse;

static const RbProtimFilterCourse g_protim_filter_courses[] = {
    {"PIF804", "YNYNYNN", 85080.f, 85860.f}, {"PIF804", "NYNYNYY", 85080.f, 85860.f},
    {"PIF805", "YNYNYNN", 85080.f, 85860.f}, {"PIF806", "YNYNYNN", 84000.f, 85860.f},
    {"PIF807", "YNYNYNN", 85080.f, 85860.f}, {"PIF808", "YNYNYNN", 85080.f, 87600.f},
};

typedef struct {
    char week[16], start[24], end[24];
    int start_tag, end_tag;
} RbProtimFilterControls;

typedef struct {
    Id app, timetable, panel, progress, courses, stations, course_table, station_table;
    Id timetable_keys, original_key_order;
    RbOttOpenReceipt open, save;
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN], timetable_file[RB_MAX_PATH_LEN];
    char source_ansi[MAX_PATH], target_ansi[MAX_PATH], output_sha[65];
    const char *stage, *timetable_sha;
    const RbProtimFilterCase *midnight_case;
    RbProtimFilterControls entered, applied;
    unsigned masks[4], table_rows[_countof(g_protim_filter_courses)];
    int licensed, allows_saving, input_unchanged, retired, ordinary, timetable_restored;
    int controls_entered, controls_applied, selection_observed, produce_enabled, cancelled;
} RbProtimFilter;

static int protim_target_fresh(void)
{
    return g_protim_save_target && live_plain_path(g_protim_save_target, 0) && native_otml_absent(g_protim_save_target);
}

static BOOL WINAPI protim_native_save(LPOPENFILENAMEA frame)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    RbOttOpenReceipt *receipt = binding->receipt;
    OPENFILENAMEA request = {0};
    char filename[MAX_PATH], directory[MAX_PATH], type[24], *separator;
    Class cls = g_lookup("NSSavePanel");
    Method *required_type;
    if (!receipt || GetCurrentThreadId() != binding->thread ||
        _ReturnAddress() != binding->appkit + RB_OTML_SAVE_RETURN_RVA) return binding->original(frame);
    receipt->stage = "validating_original_protim_save_call";
    if (binding->attempted++ || !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(binding->appkit + RB_OTML_SAVE_EXPLORER_HOOK_RVA) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !observe_exact_class((Id)frame->lCustData, cls) || !protim_target_fresh()) return FALSE;
    required_type = g_get_method(cls, SEL("requiredFileType"));
    if (!required_type || !required_type->types || strcmp(required_type->types, "@8@0:4") ||
        required_type->imp != binding->appkit + RB_OTML_SAVE_REQUIRED_TYPE_RVA) return FALSE;
    read_nsstring_utf8(SEND0((Id)frame->lCustData, "requiredFileType"), type, sizeof(type));
    if (*type || strcpy_s(directory, _countof(directory), binding->path) ||
        strcpy_s(filename, _countof(filename), binding->path)) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = ott_open_callback;
    binding->previous = frame->lpfnHook;
    binding->frame = &request;
    receipt->stage = "original_protim_save_panel";
    receipt->accepted = binding->original(&request) != FALSE;
    if (!receipt->accepted) receipt->dialog_error = binding->extended_error();
    binding->frame = NULL;
    binding->window = NULL;
    receipt->stage = "checking_original_protim_save_result";
    if (!receipt->accepted || !receipt->file_ok || receipt->timed_out ||
        !ott_open_path_equal(filename, binding->path) || !protim_target_fresh() ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    receipt->verified = 1;
    receipt->stage = "original_protim_output_path_verified";
    return TRUE;
}

static int protim_picker(RbProtimFilter *job, Id receiver, const char *action, Id sender, int save)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    RbOttOpenReceipt *receipt = save ? &job->save : &job->open;
    RbOtMlNativeSave hook = save ? protim_native_save : ott_open_native;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    receipt->stage = "binding_original_protim_picker";
    if (!g_fingerprinted || binding->receipt || !appkit || !dialogs) return 0;
    if (binding->slot && *binding->slot == (PVOID)hook) return 0;
    ZeroMemory(binding, sizeof(*binding));
    binding->appkit = (BYTE *)appkit;
    binding->slot = (PVOID volatile *)(binding->appkit + (save ? RB_OTML_SAVE_IAT_RVA : RB_OTT_OPEN_IAT_RVA));
    binding->original = (RbOtMlNativeSave)GetProcAddress(dialogs, save ? "GetSaveFileNameA" : "GetOpenFileNameA");
    binding->extended_error = (RbOtMlExtendedError)GetProcAddress(dialogs, "CommDlgExtendedError");
    binding->thread = GetCurrentThreadId();
    if (!binding->original || !binding->extended_error ||
        !course_corridor_panel_swap(binding->slot, (PVOID)binding->original, (PVOID)hook)) return 0;
    binding->receipt = receipt;
    binding->path = save ? job->target_ansi : job->source_ansi;
    binding->proceed = 1;
    if (save) g_protim_save_target = job->target;
    __try {
        VOID1(receiver, action, sender);
    } __finally {
        g_protim_save_target = NULL;
        binding->receipt = NULL;
        binding->frame = NULL;
        receipt->restored = course_corridor_panel_swap(binding->slot, (PVOID)hook, (PVOID)binding->original);
        if (receipt->restored) ZeroMemory(binding, sizeof(*binding));
    }
    return receipt->restored && receipt->verified;
}

static Id protim_outlet(Id timetable, const char *name, int offset)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTimetableController"), name);
    return ivar && ivar->types && !strcmp(ivar->types, "@") && ivar->offset == offset
        ? ott_delay_ivar(timetable, ivar) : NULL;
}

static Id protim_state(Id timetable, const char *name, int offset, const char *type)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTimetableController"), name);
    return ivar && ivar->types && !strcmp(ivar->types, type) && ivar->offset == offset
        ? ott_delay_ivar(timetable, ivar) : NULL;
}

static int protim_method(Class cls, const char *selector, const char *types, DWORD va)
{
    Method *method = cls ? g_get_method(cls, SEL(selector)) : NULL;
    BYTE *stock = (BYTE *)GetModuleHandleW(NULL);
    return stock && method && method->types && !strcmp(method->types, types) &&
           method->imp == stock + (va - 0x400000u);
}

static int protim_course_masks(RbProtimFilter *job, unsigned *out, unsigned *discard_row)
{
    const RbProtimFilterCourse *fixture = g_protim_filter_courses;
    Class cls = g_lookup("OTProtimCourse");
    unsigned row, seen = 0;
    *out = 0;
    if (!protim_method(cls, "courseID_char", "*8@0:4", 0x67c1a8u) ||
        !protim_method(cls, "courseDate_char", "*8@0:4", 0x67c1f0u) ||
        !protim_method(cls, "use", "c8@0:4", 0x67c174u) ||
        !protim_method(cls, "startTime_s", "f8@0:4", 0x67c234u) ||
        !protim_method(cls, "endTime_s", "f8@0:4", 0x67c250u) ||
        UINT0(job->courses, "count") != _countof(g_protim_filter_courses) ||
        UINT0(job->course_table, "numberOfRows") != _countof(g_protim_filter_courses)) return 0;
    for (row = 0; row < _countof(g_protim_filter_courses); ++row) {
        Id element = AT(job->courses, row);
        const char *id, *week;
        unsigned i;
        if (!observe_exact_class(element, cls)) return 0;
        id = ((const char *(__cdecl *)(Id, Sel))g_objc_send)(element, SEL("courseID_char"));
        week = ((const char *(__cdecl *)(Id, Sel))g_objc_send)(element, SEL("courseDate_char"));
        if (!id || !week) return 0;
        for (i = 0; i < _countof(g_protim_filter_courses); ++i)
            if (!strcmp(id, fixture[i].id) && !memcmp(week, fixture[i].week, 7u)) break;
        if (i == _countof(g_protim_filter_courses) || (seen & (1u << i)) ||
            FLOAT0(element, "startTime_s") != fixture[i].start || FLOAT0(element, "endTime_s") != fixture[i].end) return 0;
        seen |= 1u << i;
        job->table_rows[i] = row;
        if (CHAR0(element, "use")) *out |= 1u << i;
        if (i == 2u) *discard_row = row;
    }
    return seen == 63u;
}

static int protim_menu_select(Id menu, int tag)
{
    unsigned i, count = UINT0(menu, "numberOfItems"), match = count;
    if (!observe_exact_class(menu, g_lookup("NSPopUpButton")) || !count || count > 16u) return 0;
    for (i = 0; i < count; ++i) {
        Id item = SEND_UINT(menu, "itemAtIndex:", i);
        if (!item || INT0(item, "tag") != tag) continue;
        if (match != count) return 0;
        match = i;
    }
    if (match == count) return 0;
    VOID_INT(menu, "selectItemAtIndex:", (int)match);
    return INT0(SEND0(menu, "selectedCell"), "tag") == tag;
}

static int protim_select_row(Id table, unsigned row)
{
    Id selection;
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        table, SEL("selectRow:byExtendingSelection:"), (int)row, 0);
    selection = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    return selection && UINT0(selection, "count") == 1u && INT0(AT(selection, 0), "intValue") == (int)row;
}

static int protim_set_cell(Id timetable, const char *outlet, int offset, const char *value)
{
    Id cell = protim_outlet(timetable, outlet, offset), string = make_nsstring_ansi(value);
    if (!string || !observe_exact_class(cell, g_lookup("NSTextField"))) return 0;
    VOID1(cell, "setStringValue:", string);
    return ott_delay_key_matches(SEND0(cell, "stringValue"), string);
}

static int protim_read_controls(Id timetable, RbProtimFilterControls *controls)
{
    Id date = protim_outlet(timetable, "protimFilterDateCell", 308);
    Id start = protim_outlet(timetable, "protimFilterStartTimeCell", 316);
    Id end = protim_outlet(timetable, "protimFilterEndTimeCell", 300);
    Id start_item = SEND0(protim_outlet(timetable, "protimFilterStartTimeMenu", 320), "selectedCell");
    Id end_item = SEND0(protim_outlet(timetable, "protimFilterEndTimeMenu", 304), "selectedCell");
    if (!date || !start || !end || !start_item || !end_item) return 0;
    read_nsstring_utf8(SEND0(date, "stringValue"), controls->week, sizeof(controls->week));
    read_nsstring_utf8(SEND0(start, "stringValue"), controls->start, sizeof(controls->start));
    read_nsstring_utf8(SEND0(end, "stringValue"), controls->end, sizeof(controls->end));
    controls->start_tag = INT0(start_item, "tag");
    controls->end_tag = INT0(end_item, "tag");
    return 1;
}

static Id protim_timetable_ivar(const RbProtimFilter *job, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTTimetableController"), name);
    return ivar ? ott_delay_ivar(job->timetable, ivar) : NULL;
}

static int protim_profile_guard(const RbProtimFilter *job)
{
    char bound[RB_MAX_PATH_LEN], observed[65];
    WCHAR wide[RB_MAX_PATH_LEN];
    Id preferences, panel;
    if (!job->ordinary) return isolated_defaults_match() && ott_panel_acceptance_domain();
    preferences = SEND0(job->app, "preferencesController");
    panel = protim_timetable_ivar(job, "timetablePanel");
    read_nsstring_utf8(SEND0(preferences, "timetableFileName"), bound, sizeof(bound));
    return !CHAR0(panel, "isVisible") && pref_session_path(bound, wide, NULL) &&
           !_wcsicmp(wide, job->timetable_file) && live_regular_digest(wide, observed) &&
           !strcmp(observed, job->timetable_sha);
}

static int protim_restore_timetable(RbProtimFilter *job)
{
    if (!job->ordinary || !job->original_key_order) return 1;
    if (!protim_profile_guard(job) || protim_timetable_ivar(job, "timetableKeys") != job->timetable_keys) return 0;
    VOID1(job->timetable_keys, "setArray:", job->original_key_order);
    ((void (__cdecl *)(Id, Sel, signed char))g_objc_send)(job->timetable, SEL("setDirty:"), 0);
    job->timetable_restored = !CHAR0(job->timetable, "isDirty") &&
        CHAR1(job->timetable_keys, "isEqualToArray:", job->original_key_order);
    return job->timetable_restored;
}

static int protim_inventory_retired(const RbProtimFilter *job)
{
    return !protim_state(job->timetable, "protimCourseArray", 340, "@\"NSMutableArray\"") &&
        !protim_state(job->timetable, "protimStationArray", 344, "@\"NSMutableArray\"") &&
        !CHAR0(job->progress, "isVisible");
}

static int protim_cancel_filter(RbProtimFilter *job)
{
    if (!protim_state(job->timetable, "protimCourseArray", 340, "@\"NSMutableArray\"") ||
        !protim_method(g_lookup("OTTimetableController"), "protimFilterCancelPressed:", "v12@0:4@8", 0x6a924cu)) return 0;
    VOID1(job->timetable, "protimFilterCancelPressed:", NULL);
    return protim_inventory_retired(job) && !CHAR0(job->panel, "isVisible");
}

static void protim_run(void *raw)
{
    RbProtimFilter *job = raw;
    const RbProtimFilterCase *midnight = job->midnight_case;
    Id app = job->app, timetable = job->timetable, produce, filename;
    Class cls = g_lookup("OTTimetableController");
    char path[RB_MAX_PATH_LEN];
    unsigned i, station_row = 0, discard_row = 0;
    job->stage = "binding_original_protim_actions";
    if (!protim_method(g_lookup("OTController"), "filterProtimTimetable:", "v12@0:4@8", 0x430524u) ||
        !protim_method(cls, "filterProtimTimetable:", "v12@0:4@8", 0x697a6cu) ||
        !protim_method(cls, "protimFilterAddTimePressed:", "v12@0:4@8", 0x6a8f94u) ||
        !protim_method(cls, "protimFilterRemoveStationPressed:", "v12@0:4@8", 0x6a88e0u) ||
        !protim_method(cls, "protimFilterDeselectCoursePressed:", "v12@0:4@8", 0x6a9488u) ||
        !protim_method(cls, "protimFilterProduceFilePressed:", "v12@0:4@8", 0x6a95f0u)) return;
    job->stage = "original_protim_input_picker";
    if (!protim_picker(job, app, "filterProtimTimetable:", NULL, 0) || !protim_restore_timetable(job)) return;
    job->stage = "checking_original_protim_inventory";
    job->panel = protim_outlet(timetable, "protimFilterPanel", 276);
    job->progress = protim_outlet(timetable, "importPanel", 184);
    job->courses = protim_state(timetable, "protimCourseArray", 340, "@\"NSMutableArray\"");
    job->stations = protim_state(timetable, "protimStationArray", 344, "@\"NSMutableArray\"");
    filename = protim_state(timetable, "protimImportFileName", 352, "@\"NSString\"");
    read_nsstring_utf8(filename, path, sizeof(path));
    job->course_table = protim_outlet(timetable, "protimFilterCourseTableView", 296);
    job->station_table = protim_outlet(timetable, "protimFilterStationTableView", 332);
    produce = protim_outlet(timetable, "protimFilterProduceButton", 280);
    if (!job->panel || !job->progress || !job->courses || !job->stations || !ott_open_path_equal(path, job->source_ansi) ||
        !observe_exact_class(job->course_table, g_lookup("NSTableView")) ||
        !observe_exact_class(job->station_table, g_lookup("NSTableView")) ||
        !ott_panel_button(produce, timetable, "protimFilterProduceFilePressed:") || !CHAR0(produce, "isEnabled") ||
        UINT0(job->stations, "count") != 3u || UINT0(job->station_table, "numberOfRows") != 3u ||
        !protim_course_masks(job, &job->masks[0], &discard_row) || job->masks[0] != 0u) return;
    for (i = 0; i < 3u; ++i) {
        char sign[32];
        read_nsstring_utf8(AT(job->stations, i), sign, sizeof(sign));
        if (!strcmp(sign, "OTHER")) break;
    }
    if (i == 3u) return;
    station_row = i;
    job->stage = "binding_original_protim_date";
    if (!protim_set_cell(timetable, "protimFilterDateCell", 308, "Y******")) return;
    job->stage = "binding_original_protim_start_time";
    if (!protim_set_cell(timetable, "protimFilterStartTimeCell", 316, "23:35:00")) return;
    job->stage = "binding_original_protim_end_time";
    if (!protim_set_cell(timetable, "protimFilterEndTimeCell", 300, midnight ? midnight->end_clock : "23:52:00")) return;
    job->stage = "binding_original_protim_start_comparator";
    if (!protim_menu_select(protim_outlet(timetable, "protimFilterStartTimeMenu", 320), 4)) return;
    job->stage = "binding_original_protim_end_comparator";
    if (!protim_menu_select(protim_outlet(timetable, "protimFilterEndTimeMenu", 304), midnight ? midnight->end_comparator : 5)) return;
    if (midnight) job->controls_entered = protim_read_controls(timetable, &job->entered);
    job->stage = "original_protim_date_and_time_selection";
    VOID1(timetable, "protimFilterAddTimePressed:", NULL);
    if (midnight) job->controls_applied = protim_read_controls(timetable, &job->applied);
    if (!protim_course_masks(job, &job->masks[1], &discard_row)) return;
    if (midnight) {
        job->selection_observed = 1;
        job->produce_enabled = CHAR0(produce, "isEnabled") != 0;
        if (!midnight->save_selection || !job->masks[1] || !job->produce_enabled) {
            job->stage = "cancelling_original_protim_filter_after_readback";
            job->cancelled = job->retired = protim_cancel_filter(job);
            return;
        }
    } else {
        if (job->masks[1] != 21u) return;
        job->stage = "original_protim_station_removal";
        if (!protim_select_row(job->station_table, station_row)) return;
        VOID1(timetable, "protimFilterRemoveStationPressed:", NULL);
        if (!protim_course_masks(job, &job->masks[2], &discard_row) || job->masks[2] != 5u) return;
        job->stage = "original_protim_course_removal";
        if (!protim_select_row(job->course_table, discard_row)) return;
        VOID1(timetable, "protimFilterDeselectCoursePressed:", NULL);
        if (!protim_course_masks(job, &job->masks[3], &discard_row) || job->masks[3] != 1u) return;
    }
    job->stage = "original_protim_output_picker";
    if (!protim_profile_guard(job) || !CHAR0(app, "isLicensed") || !CHAR0(app, "versionAllowsSaving") ||
        !protim_picker(job, timetable, "protimFilterProduceFilePressed:", produce, 1)) return;
    job->retired = protim_inventory_retired(job);
    job->stage = "validating_original_protim_output";
    if (live_plain_path(job->target, 1)) live_regular_digest(job->target, job->output_sha);
}

static void protim_cleanup(void *raw)
{
    RbProtimFilter *job = raw;
    if (protim_cancel_filter(job)) job->retired = job->cancelled = 1;
    protim_restore_timetable(job);
}

static int protim_ascii_path(const char *path)
{
    const unsigned char *ch = (const unsigned char *)path;
    if (strpbrk(path, "\"*?<>|")) return 0;
    for (; *ch; ++ch) if (*ch < 32u || *ch > 126u) return 0;
    return 1;
}

static void protim_controls_receipt(RbJsonBuf *out, const char *key, const RbProtimFilterControls *controls, int observed)
{
    rb_jbuf_key(out, key, 1);
    if (!observed) { rb_jbuf_null(out); return; }
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "week", 0); rb_jbuf_str(out, controls->week);
    rb_jbuf_key(out, "start_clock", 1); rb_jbuf_str(out, controls->start);
    rb_jbuf_key(out, "end_clock", 1); rb_jbuf_str(out, controls->end);
    rb_jbuf_key(out, "start_tag", 1); rb_jbuf_int(out, controls->start_tag);
    rb_jbuf_key(out, "end_tag", 1); rb_jbuf_int(out, controls->end_tag);
    rb_jbuf_char(out, '}');
}

static void protim_midnight_receipt(RbJsonBuf *out, const RbProtimFilter *job)
{
    unsigned i, written = 0;
    rb_jbuf_key(out, "midnight_case", 1); rb_jbuf_str(out, job->midnight_case->name);
    protim_controls_receipt(out, "entered_controls", &job->entered, job->controls_entered);
    protim_controls_receipt(out, "applied_controls", &job->applied, job->controls_applied);
    rb_jbuf_key(out, "selection_observed", 1); rb_jbuf_bool(out, job->selection_observed);
    rb_jbuf_key(out, "produce_enabled_after_selection", 1); rb_jbuf_bool(out, job->produce_enabled);
    rb_jbuf_key(out, "filter_cancelled", 1); rb_jbuf_bool(out, job->cancelled);
    rb_jbuf_key(out, "selected_rows", 1); rb_jbuf_char(out, '[');
    for (i = 0; job->selection_observed && i < _countof(g_protim_filter_courses); ++i) {
        const RbProtimFilterCourse *course = &g_protim_filter_courses[i];
        if (!(job->masks[1] & (1u << i))) continue;
        if (written++) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "table_row", 0); rb_jbuf_uint(out, job->table_rows[i]);
        rb_jbuf_key(out, "fixture_index", 1); rb_jbuf_uint(out, i);
        rb_jbuf_key(out, "course_id", 1); rb_jbuf_str(out, course->id);
        rb_jbuf_key(out, "week", 1); rb_jbuf_str(out, course->week);
        rb_jbuf_key(out, "start_s", 1); rb_jbuf_double(out, course->start);
        rb_jbuf_key(out, "end_s", 1); rb_jbuf_double(out, course->end);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void handle_native_protim_filter(RbExecCtx *ctx)
{
    const char *source = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *timetable_arg = rb_json_get(ctx->params, "reviewed_timetable_sha256");
    const RbJsonValue *midnight_arg = rb_json_get(ctx->params, "midnight_case");
    const char *stages[] = {"loaded", "date_and_times", "station_removed", "course_removed"};
    const char *status = "native_protim_filter_unverified";
    RbProtimFilter job = {0};
    HANDLE source_lock = INVALID_HANDLE_VALUE, timetable_lock = INVALID_HANDLE_VALUE;
    RbJsonBuf *out = &ctx->response;
    char error[128], actual[65];
    WCHAR *source_name;
    size_t dir_length;
    unsigned i;
    int invoked = 0;
    job.ordinary = timetable_arg != NULL;
    job.timetable_sha = rb_json_as_string(timetable_arg);
    if (midnight_arg) {
        const char *name = rb_json_as_string(midnight_arg);
        if (!job.ordinary || !name) goto invalid;
        for (i = 0; i < _countof(g_protim_filter_cases); ++i) {
            if (strcmp(name, g_protim_filter_cases[i].name)) continue;
            job.midnight_case = &g_protim_filter_cases[i];
            break;
        }
        if (!job.midnight_case) goto invalid;
    }
    if (!ctx->params || ctx->params->count != 3u + (unsigned)job.ordinary + (midnight_arg != NULL) ||
        (job.ordinary && !valid_sha256_text(job.timetable_sha)) || !source || !sha || strcmp(sha, g_protim_fixture_sha) || !target ||
        !rb_policy_validate_open_path(source, job.source, _countof(job.source), job.source_ansi,
                                      sizeof(job.source_ansi), error, sizeof(error)) ||
        !rb_policy_utf8_to_wide_and_ansi(target, job.target, _countof(job.target), job.target_ansi,
                                        sizeof(job.target_ansi), error, sizeof(error)) ||
        !protim_ascii_path(job.source_ansi) || !protim_ascii_path(job.target_ansi) ||
        !live_plain_path(job.target, 0) || !native_otml_absent(job.target)) goto invalid;
    source_name = wcsrchr(job.source, L'\\');
    if (!source_name || _wcsicmp(source_name + 1, L"AuthoredProTim.pif")) goto invalid;
    dir_length = (size_t)(source_name - job.source + 1);
    if (wcslen(job.target) <= dir_length || _wcsnicmp(job.source, job.target, dir_length) ||
        _wcsicmp(job.target + dir_length, L"OriginalFiltered.pif")) goto invalid;
    if (job.ordinary && _snwprintf_s(job.timetable_file, _countof(job.timetable_file), _TRUNCATE,
                                    L"%.*lsCatalogs\\chain\\chain.timetable", (int)dir_length, job.source) < 0) goto invalid;
    job.app = get_controller();
    job.timetable = SEND0(job.app, "timetableController");
    if (!observe_exact_class(job.app, g_lookup("OTController")) ||
        !observe_exact_class(job.timetable, g_lookup("OTTimetableController")) ||
        CHAR0(job.app, "scriptInitOrScriptMode") || CHAR0(job.timetable, "isDirty") ||
        (active_simulation() && observe_state(active_simulation()) != 0) || !protim_profile_guard(&job)) {
        write_error_json(out, ctx->id_val, "PROTIM_FILTER_MODE_UNAVAILABLE",
                         "Requires an idle original editor with attested defaults or the reviewed staged timetable");
        return;
    }
    job.stage = "checking_original_protim_license";
    job.licensed = CHAR0(job.app, "isLicensed") != 0;
    job.allows_saving = CHAR0(job.app, "versionAllowsSaving") != 0;
    if (job.ordinary) {
        if (!pref_session_file(job.timetable_file, &timetable_lock, actual) || strcmp(actual, job.timetable_sha)) {
            if (timetable_lock != INVALID_HANDLE_VALUE) CloseHandle(timetable_lock);
            goto invalid;
        }
        job.timetable_keys = protim_timetable_ivar(&job, "timetableKeys");
        if (job.timetable_keys && CHAR1(job.timetable_keys, "respondsToSelector:", SEL("setArray:")))
            job.original_key_order = SEND0(SEND0(job.timetable_keys, "copy"), "autorelease");
        if (!job.original_key_order) { CloseHandle(timetable_lock); goto invalid; }
    }
    if (!ott_delay_read_lock(source, sha, L".pif", job.source, &source_lock, NULL)) {
        if (timetable_lock != INVALID_HANDLE_VALUE) CloseHandle(timetable_lock);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
        goto invalid;
    }
    __try {
        if (job.licensed && job.allows_saving) invoked = rb_exception_invoke(protim_run, &job, NULL);
        else status = "license_blocked";
        job.input_unchanged = live_regular_digest(job.source, actual) && !strcmp(actual, sha);
        if (invoked == 1 && job.retired && job.input_unchanged && protim_profile_guard(&job) &&
            (!job.ordinary || job.timetable_restored) && !g_alert_triggered) {
            if (job.midnight_case) {
                if (job.controls_entered && job.controls_applied && job.selection_observed) {
                    if (job.save.verified && *job.output_sha) status = "saved";
                    else if (job.cancelled && native_otml_absent(job.target)) status = "midnight_observed";
                }
            } else if (job.save.verified && !strcmp(job.output_sha, g_protim_expected_sha)) {
                status = "saved";
            }
        }
    } __finally {
        if ((job.open.verified || job.timetable_restored) && !job.retired) rb_exception_invoke(protim_cleanup, &job, NULL);
        if (timetable_lock != INVALID_HANDLE_VALUE) CloseHandle(timetable_lock);
        CloseHandle(source_lock);
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, status);
    rb_jbuf_key(out, "stage", 1); rb_jbuf_str(out, job.stage);
    rb_jbuf_key(out, "is_licensed", 1); rb_jbuf_bool(out, job.licensed);
    rb_jbuf_key(out, "version_allows_saving", 1); rb_jbuf_bool(out, job.allows_saving);
    rb_jbuf_key(out, "timetable_restored", 1); rb_jbuf_bool(out, job.timetable_restored);
    rb_jbuf_key(out, "native_callback_returned", 1); rb_jbuf_bool(out, invoked == 1);
    rb_jbuf_key(out, "native_inventory_retired", 1); rb_jbuf_bool(out, job.retired);
    rb_jbuf_key(out, "masks", 1); rb_jbuf_char(out, '{');
    for (i = 0; i < _countof(stages); ++i) {
        rb_jbuf_key(out, stages[i], i != 0u); rb_jbuf_uint(out, job.masks[i]);
    }
    rb_jbuf_char(out, '}');
    rb_jbuf_key(out, "source_sha256", 1);
    if (job.input_unchanged) rb_jbuf_str(out, sha); else rb_jbuf_null(out);
    rb_jbuf_key(out, "output_sha256", 1);
    if (*job.output_sha) rb_jbuf_str(out, job.output_sha); else rb_jbuf_null(out);
    ott_panel_picker_receipt(out, "open_picker", &job.open);
    ott_panel_picker_receipt(out, "save_picker", &job.save);
    if (job.midnight_case) protim_midnight_receipt(out, &job);
    end_ok_json(out);
    return;
invalid:
    write_error_json(out, ctx->id_val, "INVALID_PARAMS",
                     "Use the reviewed AuthoredProTim.pif and a vacant OriginalFiltered.pif in the same local workspace folder");
}
