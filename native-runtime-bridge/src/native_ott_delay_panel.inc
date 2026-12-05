/* Inspect the original OTT panel in a fresh owned non-script OTT process
 * before Go. The diagnostic click uses the stock button in a dedicated fixture. */
#include "native_ott_delay_open_panel.inc"

typedef enum {
    RB_OTT_PANEL_CANCEL, RB_OTT_PANEL_PROBE_OK, RB_OTT_PANEL_OK,
    RB_OTT_PANEL_PROBE_BUTTON, RB_OTT_PANEL_CLICK_BUTTON
} RbOttPanelDecision;

typedef struct {
    RbOttDelay input;
    RbOttOpenReceipt cancel_picker, open_picker;
    const char *toggle, *stage;
    RbOttPanelDecision decision;
    char source_ansi[MAX_PATH];
    Id nsapp, panel, import_panel, table, filename_cell, change, use, unuse, cancel;
    Id old_source, old_directory, old_label, added_courses;
    const Ivar *directory_ivar, *analyzed_ivar, *app_running_ivar;
    HANDLE scope_locks[RB_PREF_SESSION_CATALOGS + 1u];
    unsigned row, old_analyzed;
    int loaded, picker_cancel_unchanged, read, unused, reused, cancel_called, cancelled, defaults_unchanged, restored;
    int licensed, allows_saving, ok_action_bound, ok_control_observed, ok_control_enabled;
    int ok_clicked, ok_readback, selected_row_retained, scope_verified, original_panel_visible;
} RbOttDelayPanel;

static int ott_panel_button_diagnostic(const RbOttDelayPanel *job)
{
    return job->decision == RB_OTT_PANEL_PROBE_BUTTON || job->decision == RB_OTT_PANEL_CLICK_BUTTON;
}

static int ott_panel_reviewed_action(Id object, const char *name, const char *encoding, DWORD va)
{
    Class cls = g_lookup("OTTimetableController");
    Method *method = observe_exact_class(object, cls) ? g_get_method(cls, SEL(name)) : NULL;
    BYTE *stock = (BYTE *)GetModuleHandleW(NULL);
    return stock && method && method->types && !strcmp(method->types, encoding) &&
           method->imp == stock + (va - 0x400000u);
}

static int ott_panel_button(Id button, Id target, const char *action)
{
    return button && SEND0(button, "target") == target && SEND0(button, "action") == SEL(action);
}

static int ott_panel_defaults_empty(const RbOttDelay *job)
{
    return isolated_defaults_match() && !SEND1(job->defaults, "objectForKey:", job->source_key) &&
           !SEND1(job->defaults, "objectForKey:", job->group_key);
}

static int ott_panel_acceptance_domain(void)
{
    const char *name = g_expected_defaults_domain;
    unsigned i;
    if (_strnicmp(name, "OTAI65-", 7u)) return 0;
    name += 7;
    for (i = 0; i < 24u; ++i) {
        const char ch = name[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') || (ch >= 'A' && ch <= 'F'))) return 0;
    }
    return !name[i] || !_stricmp(name + i, ".exe");
}

static int ott_panel_ok_gate(RbOttDelayPanel *job)
{
    job->licensed = CHAR0(job->input.app, "isLicensed") != 0;
    job->allows_saving = CHAR0(job->input.app, "versionAllowsSaving") != 0;
    return job->licensed && job->allows_saving;
}

static const Ivar *ott_panel_ok_ivar(Id timetable)
{
    Class cls = g_lookup("OTTimetableController");
    const Ivar *outlet = cls ? g_get_ivar(cls, "guiRailMLOKButton") : NULL;
    if (!outlet || !outlet->types || strcmp(outlet->types, "@") || outlet->offset != 1024 ||
        !ott_panel_reviewed_action(timetable, "railMLOKPressed:", "v12@0:4@8", 0x6a809cu)) return NULL;
    return outlet;
}

static int ott_panel_bound_files(const RbOttDelay *input)
{
    char source[65], timetable[65];
    return get_controller() == input->app && SEND0(input->app, "timetableController") == input->timetable &&
        SEND0(input->app, "preferencesController") == input->preferences && !CHAR0(input->timetable, "isDirty") &&
        ott_delay_key_matches(SEND0(input->preferences, "timetableFileName"), input->timetable_name) &&
        live_regular_digest(input->source, source) && !strcmp(source, input->source_sha) &&
        live_regular_digest(input->timetable_path, timetable) && !strcmp(timetable, input->timetable_sha);
}

static const WCHAR *ott_panel_fixture_directory(const WCHAR *name, const WCHAR *prefix)
{
    const WCHAR *end, *token;
    size_t length = wcslen(prefix);
    if (_wcsnicmp(name, prefix, length)) return NULL;
    token = name + length;
    end = wcschr(token, L'\\');
    if (!end || end - token != 8) return NULL;
    for (; token < end; ++token) if (!wcschr(L"abcdefghijklmnopqrstuvwxyz0123456789_", *token)) return NULL;
    return end;
}

static int ott_panel_disposable_scope(RbOttDelayPanel *job)
{
    static const WCHAR base[] =
        L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\ott-delay-groups-65\\";
    RbOttDelay *input = &job->input;
    const WCHAR *prepared, *trial;
    WCHAR home[RB_MAX_PATH_LEN], path[RB_MAX_PATH_LEN];
    char sha[65];
    unsigned i;
    DWORD attr;
    if (_wcsnicmp(g_observe_root, base, _countof(base) - 1u) ||
        !(prepared = ott_panel_fixture_directory(g_observe_root + _countof(base) - 1u, L"prepared-")) ||
        !(trial = ott_panel_fixture_directory(prepared + 1, L"native-ok-")) ||
        wcscmp(trial, L"\\simulation\\runs\\-1\\project") ||
        !isolated_defaults_match() || !ott_panel_acceptance_domain() ||
        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\OTT65-delays.txt", g_observe_root) < 0 ||
        _wcsicmp(path, input->source) ||
        _snwprintf_s(home, _countof(home), _TRUNCATE, L"%.*ls\\isolated-home",
                     (int)(trial - g_observe_root), g_observe_root) < 0 ||
        !owned_gui_run_live_path(SEND0(input->preferences, "openTrackHomeDirectory"), home) ||
        _snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\output", g_observe_root) < 0 ||
        !live_plain_path(path, 1) || !owned_gui_run_live_path(SEND0(input->preferences, "outputPath"), path)) return 0;
    attr = GetFileAttributesW(path);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return 0;
    for (i = 0; i < RB_PREF_SESSION_CATALOGS; ++i) {
        const RbPrefCatalogSpec *catalog = &g_pref_catalogs[i];
        if (_snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\OTData\\chain%ls", g_observe_root, catalog->suffix) < 0 ||
            !owned_gui_run_live_path(SEND0(input->preferences, catalog->getter), path) || !live_plain_path(path, 1) ||
            job->scope_locks[i] == INVALID_HANDLE_VALUE ||
            (!job->scope_locks[i] && !pref_session_file(path, &job->scope_locks[i], sha))) return 0;
    }
    if (_snwprintf_s(path, _countof(path), _TRUNCATE, L"%ls\\Library\\OpenTrack\\OpenTrack.pref", home) < 0 ||
        !live_plain_path(path, 1)) return 0;
    i = RB_PREF_SESSION_CATALOGS;
    return job->scope_locks[i] != INVALID_HANDLE_VALUE &&
           (job->scope_locks[i] || pref_session_file(path, &job->scope_locks[i], sha));
}

static int ott_panel_no_appkit_modal(const RbOttDelayPanel *job)
{
    short running;
    if (!job->nsapp || !job->app_running_ivar) return 0;
    memcpy(&running, (const BYTE *)job->nsapp + job->app_running_ivar->offset, sizeof(running));
    return running == 1;
}

static int ott_panel_bind_ui(RbOttDelayPanel *job)
{
    RbOttDelay *input = &job->input;
    Id timetable = input->timetable;
    Class cls = g_lookup("OTTimetableController");
    Class app_class = g_lookup("NSApplication");
    Method *stop = app_class ? g_get_method(app_class, SEL("stopModalWithCode:")) : NULL;
    BYTE *appkit = (BYTE *)GetModuleHandleW(L"AppKit.dll");
    /* This AppKit predates -modalWindow. Its sealed implementation uses
       the normal run-loop value 1 and counts nested modal sessions above 1. */
    job->app_running_ivar = app_class ? g_get_ivar(app_class, "_running") : NULL;
    job->stage = "binding_original_ott_callbacks";
    if (!stop || !stop->types || strcmp(stop->types, "v12@0:4i8") || !appkit ||
        stop->imp != appkit + 0x8c4ecu || !job->app_running_ivar || !job->app_running_ivar->types ||
        strcmp(job->app_running_ivar->types, "s") || job->app_running_ivar->offset != 0x32 ||
        !ott_panel_reviewed_action(timetable, "loadRailMLPanelDataFromDefaults", "v8@0:4", 0x69db84u) ||
        !ott_panel_reviewed_action(timetable, "railMLChangePressed:", "v12@0:4@8", 0x6a7f18u) ||
        !ott_panel_reviewed_action(timetable, "railMLUnusePressed:", "v12@0:4@8", 0x6a7fecu) ||
        !ott_panel_reviewed_action(timetable, "railMLUsePressed:", "v12@0:4@8", 0x6a7f3cu) ||
        !ott_panel_reviewed_action(timetable, "railMLCancelPressed:", "v12@0:4@8", 0x6a86dcu)) return 0;
    job->nsapp = SEND0(app_class, "sharedApplication");
    if (!observe_exact_class(job->nsapp, app_class) || !ott_panel_no_appkit_modal(job)) return 0;
    job->stage = "loading_original_ott_nib";
    VOID0(timetable, "loadRailMLPanelDataFromDefaults");
    job->stage = "checking_original_ott_outlets";
    job->panel = ott_delay_ivar(timetable, g_get_ivar(cls, "railMLPanel"));
    job->import_panel = ott_delay_ivar(timetable, g_get_ivar(cls, "importPanel"));
    job->table = ott_delay_ivar(timetable, g_get_ivar(cls, "railMLTableView"));
    job->filename_cell = ott_delay_ivar(timetable, g_get_ivar(cls, "railMLFileNameCell"));
    job->change = ott_delay_ivar(timetable, g_get_ivar(cls, "guiRailMLChangeButton"));
    job->unuse = ott_delay_ivar(timetable, g_get_ivar(cls, "guiRailMLUnuseButton"));
    job->use = ott_delay_ivar(timetable, g_get_ivar(cls, "guiRailMLUseButton"));
    job->cancel = ott_delay_ivar(timetable, g_get_ivar(cls, "guiRailMLCancelButton"));
    job->added_courses = ott_delay_ivar(timetable, g_get_ivar(cls, "xmlArrayOfAddedCourseIDs"));
    job->directory_ivar = g_get_ivar(cls, "lastImportDirectory");
    job->analyzed_ivar = g_get_ivar(cls, "xmlNumberOfAnalyzedTrains");
    if (!job->panel || !job->import_panel || !job->filename_cell || !job->added_courses ||
        !job->directory_ivar || !job->analyzed_ivar ||
        !observe_exact_class(job->table, g_lookup("NSTableView")) ||
        !ott_panel_button(job->change, timetable, "railMLChangePressed:") ||
        !ott_panel_button(job->unuse, timetable, "railMLUnusePressed:") ||
        !ott_panel_button(job->use, timetable, "railMLUsePressed:") ||
        !ott_panel_button(job->cancel, timetable, "railMLCancelPressed:") ||
        CHAR0(job->panel, "isVisible") || CHAR0(job->import_panel, "isVisible") || !ott_panel_no_appkit_modal(job))
        return 0;
    job->stage = "checking_empty_original_ott_panel";
    job->old_source = ott_delay_ivar(timetable, input->source_ivar);
    job->old_directory = ott_delay_ivar(timetable, job->directory_ivar);
    memcpy(&job->old_analyzed, (const BYTE *)timetable + job->analyzed_ivar->offset, sizeof(job->old_analyzed));
    job->old_label = SEND0(SEND0(job->filename_cell, "stringValue"), "copy");
    return job->old_label && (!job->old_source || !UINT0(job->old_source, "length")) &&
           !UINT0(input->types, "count") &&
           !UINT0(job->added_courses, "count") && INT0(job->table, "selectedRow") == -1;
}

static int ott_panel_label_matches(const RbOttDelayPanel *job)
{
    char label[RB_MAX_PATH_LEN], basename[RB_MAX_PATH_LEN], path[RB_MAX_PATH_LEN];
    Id filename = ott_delay_ivar(job->input.timetable, job->input.source_ivar);
    read_nsstring_utf8(SEND0(job->filename_cell, "stringValue"), label, sizeof(label));
    read_nsstring_utf8(SEND0(filename, "lastPathComponent"), basename, sizeof(basename));
    read_nsstring_utf8(filename, path, sizeof(path));
    return ott_open_path_equal(path, job->source_ansi) &&
           ((label[0] && !strcmp(label, basename)) || ott_open_path_equal(label, job->source_ansi));
}

static int ott_panel_groups(RbOttDelayPanel *job, int one_unused)
{
    RbOttDelay *input = &job->input;
    Id source = make_nsstring_ansi("opentimetable"), type = make_nsstring_ansi("actual");
    unsigned i;
    if (!source || !type || UINT0(input->types, "count") != input->count ||
        UINT0(job->table, "numberOfRows") != input->count || !ott_panel_label_matches(job)) return 0;
    for (i = 0; i < input->count; ++i) {
        Id item = AT(input->types, i), name = AT(input->sorted_names, i);
        const char *expected = CSTR0(name);
        const RbOttDelayGroup *group = expected ? ott_delay_find(input, expected) : NULL;
        if (!group || !ott_delay_type_matches(item, group, source, type) ||
            (CHAR0(item, "railMLUse") != 0) != !(one_unused && i == job->row)) return 0;
    }
    return 1;
}

static void ott_panel_restore(void *raw)
{
    RbOttDelayPanel *job = raw;
    RbOttDelay *input = &job->input;
    unsigned analyzed;
    if (!job->old_label) return;
    if (job->loaded && !job->ok_clicked && ott_panel_no_appkit_modal(job)) {
        if (!job->cancel_called) {
            job->cancel_called = 1;
            VOID1(input->timetable, "railMLCancelPressed:", job->cancel);
        }
        memcpy((BYTE *)input->timetable + input->source_ivar->offset, &job->old_source, sizeof(job->old_source));
        memcpy((BYTE *)input->timetable + job->directory_ivar->offset, &job->old_directory, sizeof(job->old_directory));
        memcpy((BYTE *)input->timetable + job->analyzed_ivar->offset, &job->old_analyzed, sizeof(job->old_analyzed));
        VOID1(job->filename_cell, "setStringValue:", job->old_label);
        VOID1(job->table, "deselectAll:", NULL);
        VOID0(job->table, "reloadData");
        memcpy(&analyzed, (const BYTE *)input->timetable + job->analyzed_ivar->offset, sizeof(analyzed));
        job->restored = !UINT0(input->types, "count") && !UINT0(job->added_courses, "count") &&
            !UINT0(job->table, "numberOfRows") && !CHAR0(job->panel, "isVisible") &&
            !CHAR0(job->import_panel, "isVisible") && INT0(job->table, "selectedRow") == -1 &&
            ott_delay_key_matches(SEND0(job->filename_cell, "stringValue"), job->old_label) &&
            ott_delay_ivar(input->timetable, input->source_ivar) == job->old_source &&
            ott_delay_ivar(input->timetable, job->directory_ivar) == job->old_directory && analyzed == job->old_analyzed;
    }
    VOID0(job->old_label, "release");
    job->old_label = NULL;
}

static int ott_panel_select_row(const RbOttDelayPanel *job)
{
    Id rows;
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        job->table, SEL("selectRow:byExtendingSelection:"), (int)job->row, 0);
    rows = SEND0(SEND0(job->table, "selectedRowEnumerator"), "allObjects");
    return rows && UINT0(rows, "count") == 1u && INT0(AT(rows, 0), "intValue") == (int)job->row;
}

static Id ott_panel_original_ok_button(RbOttDelayPanel *job)
{
    Id timetable = job->input.timetable;
    Class button_class = g_lookup("NSButton");
    Id button = ott_delay_ivar(timetable, ott_panel_ok_ivar(timetable));
    const Method *click = button_class ? g_get_method(button_class, SEL("performClick:")) : NULL;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    MEMORY_BASIC_INFORMATION memory;
    if (!appkit || !click || !click->types || strcmp(click->types, "v12@0:4@8") ||
        VirtualQuery(click->imp, &memory, sizeof(memory)) != sizeof(memory) || memory.AllocationBase != appkit ||
        !observe_exact_class(button, button_class) || !ott_panel_button(button, timetable, "railMLOKPressed:") ||
        SEND0(button, "window") != job->panel || !CHAR0(job->panel, "isVisible")) return NULL;
    job->ok_control_observed = 1;
    job->ok_control_enabled = CHAR0(button, "isEnabled") != 0;
    return button;
}

static void ott_panel_run_ok(RbOttDelayPanel *job)
{
    RbOttDelay *input = &job->input;
    Id timetable = input->timetable, button, selected, source, type;
    unsigned i;
    job->stage = "staging_original_ott_ok_selection";
    if (!ott_panel_select_row(job)) return;
    VOID1(timetable, "railMLUnusePressed:", job->unuse);
    if (!ott_panel_groups(job, 1) || !ott_panel_select_row(job)) return;
    job->stage = "checking_original_ott_ok_control";
    button = ott_panel_original_ok_button(job);
    if (!button || !job->ok_control_enabled || job->decision == RB_OTT_PANEL_PROBE_BUTTON) return;
    selected = AT(input->types, job->row);
    source = make_nsstring_ansi("opentimetable");
    type = make_nsstring_ansi("actual");
    if (!selected || !source || !type) return;
    for (i = 0; i < input->count; ++i) input->groups[i].enabled = strcmp(input->groups[i].text, job->toggle) != 0;
    input->enabled_count = input->count - 1u;
    job->stage = "rechecking_original_ott_ok_scope";
    if (!ott_panel_acceptance_domain() || !ott_panel_defaults_empty(input) || !ott_panel_bound_files(input) ||
        !ott_panel_no_appkit_modal(job) || g_gui_started || g_alert_triggered ||
        (ott_panel_button_diagnostic(job) ? !ott_panel_disposable_scope(job) : !ott_panel_ok_gate(job)) ||
        ott_panel_original_ok_button(job) != button || !job->ok_control_enabled) return;
    job->stage = "original_ott_panel_ok";
    job->ok_clicked = 1;
    VOID1(button, "performClick:", NULL);
    job->selected_row_retained = UINT0(input->types, "count") == 1u && AT(input->types, 0) == selected;
    job->stage = "original_ott_ok_profile_readback";
    job->ok_readback = job->selected_row_retained && !CHAR0(job->panel, "isVisible") &&
        !CHAR0(job->import_panel, "isVisible") && ott_panel_no_appkit_modal(job) &&
        isolated_defaults_match() && ott_delay_readback(input, source, type);
}

static void ott_panel_run(void *raw)
{
    RbOttDelayPanel *job = raw;
    RbOttDelay *input = &job->input;
    Id timetable = input->timetable;
    int original_entry = job->decision != RB_OTT_PANEL_CANCEL;
    job->stage = "binding_original_ott_panel";
    if (!ott_panel_bind_ui(job)) return;
    job->loaded = 1;
    job->stage = "original_change_picker_cancel";
    if (!ott_open_change(timetable, job->change, job->source_ansi, 0, &job->cancel_picker)) return;
    job->picker_cancel_unchanged = !UINT0(input->types, "count") && !UINT0(job->table, "numberOfRows") &&
        ott_panel_no_appkit_modal(job) && ott_delay_ivar(timetable, input->source_ivar) == job->old_source &&
        ott_delay_ivar(timetable, job->directory_ivar) == job->old_directory &&
        ott_delay_key_matches(SEND0(job->filename_cell, "stringValue"), job->old_label);
    if (!job->picker_cancel_unchanged) return;
    job->stage = "original_change_picker_read";
    if (original_entry) {
        const char *entry = "importRailMLTimetableMultiple:";
        if (!ott_panel_reviewed_action(timetable, entry, "v12@0:4@8", 0x69faa4u) ||
            !reviewed_native_open_picker(timetable, entry, NULL, job->source_ansi, 1, &job->open_picker)) return;
        job->original_panel_visible = CHAR0(job->panel, "isVisible") != 0;
        if (!job->original_panel_visible) return;
    } else if (!ott_open_change(timetable, job->change, job->source_ansi, 1, &job->open_picker)) return;
    if (!ott_panel_no_appkit_modal(job) || CHAR0(job->import_panel, "isVisible") || !ott_panel_groups(job, 0)) return;
    job->read = 1;
    job->stage = "original_unuse_selected_row";
    if (!ott_panel_select_row(job)) return;
    VOID1(timetable, "railMLUnusePressed:", job->unuse);
    job->unused = ott_panel_groups(job, 1);
    if (!job->unused) return;
    job->stage = "original_use_selected_row";
    if (!ott_panel_select_row(job)) return;
    VOID1(timetable, "railMLUsePressed:", job->use);
    job->reused = ott_panel_groups(job, 0);
    if (!job->reused || !ott_panel_no_appkit_modal(job)) return;
    if (original_entry) {
        ott_panel_run_ok(job);
        if (job->decision != RB_OTT_PANEL_PROBE_BUTTON) return;
    }
    job->stage = "original_ott_panel_cancel";
    job->cancel_called = 1;
    VOID1(timetable, "railMLCancelPressed:", job->cancel);
    job->cancelled = !UINT0(input->types, "count") && !CHAR0(job->panel, "isVisible") &&
                     !CHAR0(job->import_panel, "isVisible") && ott_panel_no_appkit_modal(job);
}

static void ott_panel_picker_receipt(RbJsonBuf *out, const char *key, const RbOttOpenReceipt *receipt)
{
    rb_jbuf_key(out, key, 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "stage", 0);
    if (receipt->stage) rb_jbuf_str(out, receipt->stage); else rb_jbuf_null(out);
    rb_jbuf_key(out, "observed", 1); rb_jbuf_bool(out, receipt->observed);
    rb_jbuf_key(out, "button_posted", 1); rb_jbuf_bool(out, receipt->posted);
    rb_jbuf_key(out, "accepted", 1); rb_jbuf_bool(out, receipt->accepted);
    rb_jbuf_key(out, "file_ok", 1); rb_jbuf_bool(out, receipt->file_ok);
    rb_jbuf_key(out, "verified", 1); rb_jbuf_bool(out, receipt->verified);
    rb_jbuf_key(out, "hook_restored", 1); rb_jbuf_bool(out, receipt->restored);
    rb_jbuf_key(out, "dialog_error", 1); rb_jbuf_uint(out, receipt->dialog_error);
    rb_jbuf_char(out, '}');
}

static int ott_panel_ascii_source(const RbOttDelayPanel *job)
{
    const unsigned char *ch = (const unsigned char *)job->source_ansi;
    if (strpbrk(job->source_ansi, "\"*?<>|")) return 0;
    for (; *ch; ++ch) if (*ch < 32u || *ch > 126u) return 0;
    return 1;
}

static void ott_panel_dispatch(RbOttDelayPanel *job, RbExecCtx *ctx)
{
    RbOttDelay *input = &job->input;
    RbJsonBuf *out = &ctx->response;
    Id app = get_controller(), simulation = app ? SEND0(app, "simulation") : NULL;
    const char *status = "native_ott_panel_unverified";
    unsigned i;
    int invoked = 0, files_unchanged, allowed = 0;
    char path_error[96];
    if (!g_gui_ott_run || g_gui_imported != 1 || g_gui_started || !app || !simulation ||
        CHAR0(app, "scriptInitOrScriptMode") || !CHAR0(app, "isOTTVersion") ||
        observe_state(simulation) != 0 || !isolated_defaults_match() ||
        (job->decision != RB_OTT_PANEL_CANCEL && !ott_panel_acceptance_domain())) {
        write_error_json(out, ctx->id_val, "OTT_DELAY_MODE_UNAVAILABLE",
                         "Requires a fresh attested idle isolated original OTT run imported by the read-only inspector");
        return;
    }
    if (!ott_delay_read_lock(input->source_path, input->source_sha, L".txt", input->source,
                             &input->source_lock, &input->source_name) ||
        !rb_policy_validate_open_path(input->source_path, input->source, _countof(input->source),
                                      job->source_ansi, sizeof(job->source_ansi), path_error, sizeof(path_error)) ||
        !ott_panel_ascii_source(job) ||
        !ott_delay_bind(input) || !ott_delay_parse(input) || input->count < 2u || !ott_panel_defaults_empty(input)) {
        write_error_json(out, ctx->id_val, "OTT_DELAY_SOURCE_UNBOUND",
                         "Bind a staged OTT TXT, active timetable SHA, and fresh empty isolated OTT preference state");
        return;
    }
    for (i = 0; i < input->count; ++i) {
        RbOttDelayGroup *group = ott_delay_find(input, CSTR0(AT(input->sorted_names, i)));
        if (group && group->matched && !strcmp(group->text, job->toggle)) break;
    }
    if (i == input->count) {
        write_error_json(out, ctx->id_val, "OTT_DELAY_GROUP_UNBOUND", "Bind an exact reviewed group with a timetable match");
        return;
    }
    job->row = i;
    if (ott_panel_button_diagnostic(job)) {
        job->scope_verified = ott_panel_disposable_scope(job);
        if (!job->scope_verified) {
            write_error_json(out, ctx->id_val, "OTT_DELAY_DIAGNOSTIC_SCOPE_UNBOUND",
                             "Bind the isolated fixture home, OpenTrack.pref, six copies, and output before presenting the original button");
            return;
        }
    }
    if (job->decision != RB_OTT_PANEL_CANCEL) {
        job->stage = "checking_original_ott_ok_license";
        allowed = ott_panel_ok_gate(job);
        job->ok_action_bound = ott_panel_ok_ivar(input->timetable) != NULL;
    }
    if (job->decision == RB_OTT_PANEL_CANCEL ||
        ((ott_panel_button_diagnostic(job) || (job->decision == RB_OTT_PANEL_OK && allowed)) && job->ok_action_bound)) {
        __try {
            invoked = rb_exception_invoke(ott_panel_run, job, NULL);
        } __finally {
            rb_exception_invoke(ott_panel_restore, job, NULL);
        }
    }
    files_unchanged = ott_panel_bound_files(input) &&
                      (!ott_panel_button_diagnostic(job) || ott_panel_disposable_scope(job));
    job->defaults_unchanged = ott_panel_defaults_empty(input) && files_unchanged;
    if (job->decision == RB_OTT_PANEL_CANCEL) {
        if (invoked == 1 && job->cancelled && job->restored && job->defaults_unchanged && !g_alert_triggered)
            status = "verified";
    } else if (ott_panel_button_diagnostic(job)) {
        if (invoked == 1 && job->ok_control_observed && job->original_panel_visible && !g_alert_triggered) {
            if (job->decision == RB_OTT_PANEL_PROBE_BUTTON && job->cancelled && job->restored && job->defaults_unchanged)
                status = job->ok_control_enabled ? "stock_button_enabled" : "stock_button_disabled";
            else if (job->decision == RB_OTT_PANEL_CLICK_BUTTON && job->ok_readback && files_unchanged)
                status = "stock_button_profile_verified";
            else if (job->decision == RB_OTT_PANEL_CLICK_BUTTON && !job->ok_control_enabled &&
                     !job->ok_clicked && job->restored && job->defaults_unchanged)
                status = "stock_button_disabled";
        }
    } else if ((!job->licensed || !job->allows_saving) && !job->ok_clicked && job->defaults_unchanged) {
        status = "license_blocked";
    } else if (job->decision == RB_OTT_PANEL_PROBE_OK && job->ok_action_bound && job->defaults_unchanged) {
        status = "ok_available";
    } else if (job->decision == RB_OTT_PANEL_OK && invoked == 1 && job->ok_readback &&
               files_unchanged && !g_alert_triggered) {
        status = "ok_profile_verified";
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, status);
    rb_jbuf_key(out, "native_stage", 1); rb_jbuf_str(out, job->stage ? job->stage : "before_native_invocation");
    rb_jbuf_key(out, "native_callbacks_returned", 1); rb_jbuf_bool(out, invoked == 1);
    rb_jbuf_key(out, "picker_cancel_unchanged", 1); rb_jbuf_bool(out, job->picker_cancel_unchanged);
    rb_jbuf_key(out, "native_loaded_groups_verified", 1); rb_jbuf_bool(out, job->read);
    rb_jbuf_key(out, "native_unuse_verified", 1); rb_jbuf_bool(out, job->unused);
    rb_jbuf_key(out, "native_use_verified", 1); rb_jbuf_bool(out, job->reused);
    rb_jbuf_key(out, "native_panel_cancel_verified", 1); rb_jbuf_bool(out, job->cancelled);
    rb_jbuf_key(out, "ott_panel_fields_restored", 1); rb_jbuf_bool(out, job->restored);
    rb_jbuf_key(out, "locked_files_and_defaults_unchanged", 1); rb_jbuf_bool(out, job->defaults_unchanged);
    rb_jbuf_key(out, "toggled_group", 1); rb_jbuf_str(out, job->toggle);
    rb_jbuf_key(out, "group_count", 1); rb_jbuf_uint(out, input->count);
    rb_jbuf_key(out, "groups", 1); rb_jbuf_char(out, '[');
    if (job->read) for (i = 0; i < input->count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_str(out, CSTR0(AT(input->sorted_names, i)));
    }
    rb_jbuf_char(out, ']');
    ott_panel_picker_receipt(out, "cancel_picker", &job->cancel_picker);
    ott_panel_picker_receipt(out, "open_picker", &job->open_picker);
    if (job->decision != RB_OTT_PANEL_CANCEL) {
        rb_jbuf_key(out, "native_is_licensed", 1); rb_jbuf_bool(out, job->licensed);
        rb_jbuf_key(out, "native_version_allows_saving", 1); rb_jbuf_bool(out, job->allows_saving);
        rb_jbuf_key(out, "native_ok_action_bound", 1); rb_jbuf_bool(out, job->ok_action_bound);
        rb_jbuf_key(out, "native_ok_control_observed", 1); rb_jbuf_bool(out, job->ok_control_observed);
        rb_jbuf_key(out, "native_ok_control_enabled", 1);
        if (job->ok_control_observed || !ott_panel_button_diagnostic(job)) rb_jbuf_bool(out, job->ok_control_enabled);
        else rb_jbuf_null(out);
        rb_jbuf_key(out, "native_ok_click_dispatched", 1); rb_jbuf_bool(out, job->ok_clicked);
        rb_jbuf_key(out, "native_ok_invoked", 1); rb_jbuf_bool(out, job->ok_readback);
        rb_jbuf_key(out, "native_ok_kept_selected_row", 1); rb_jbuf_bool(out, job->selected_row_retained);
        rb_jbuf_key(out, "isolated_defaults_readback_verified", 1); rb_jbuf_bool(out, job->ok_readback);
        rb_jbuf_key(out, "locked_inputs_unchanged", 1); rb_jbuf_bool(out, files_unchanged);
        if (ott_panel_button_diagnostic(job)) {
            rb_jbuf_key(out, "disposable_preferences_and_catalogs_verified", 1); rb_jbuf_bool(out, job->scope_verified && files_unchanged);
            rb_jbuf_key(out, "original_panel_visible", 1); rb_jbuf_bool(out, job->original_panel_visible);
        }
    }
    end_ok_json(out);
}

static void handle_native_ott_delay_panel(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *tt_sha = rb_json_as_string(rb_json_get(ctx->params, "timetable_sha256"));
    const char *toggle = rb_json_as_string(rb_json_get(ctx->params, "toggle_group"));
    const RbJsonValue *decision_param = rb_json_get(ctx->params, "decision");
    const char *decision = rb_json_as_string(decision_param);
    RbOttDelayPanel *job;
    RbOttPanelDecision mode = RB_OTT_PANEL_CANCEL;
    unsigned i;
    if (decision_param) {
        if (decision && !strcmp(decision, "probe_ok")) mode = RB_OTT_PANEL_PROBE_OK;
        if (decision && !strcmp(decision, "ok")) mode = RB_OTT_PANEL_OK;
        if (decision && !strcmp(decision, "probe_button")) mode = RB_OTT_PANEL_PROBE_BUTTON;
        if (decision && !strcmp(decision, "click_button")) mode = RB_OTT_PANEL_CLICK_BUTTON;
    }
    if (!ctx->params || ctx->params->count != (decision_param ? 5u : 4u) ||
        (decision_param && mode == RB_OTT_PANEL_CANCEL) ||
        !path || !sha || strlen(sha) != 64u ||
        !tt_sha || strlen(tt_sha) != 64u || !toggle || !ott_delay_ascii_key(toggle)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Bind the exact reviewed source, timetable, and group, with optional decision probe_ok, ok, probe_button, or click_button");
        return;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "OUT_OF_MEMORY", "Could not allocate scoped OTT panel receipt");
        return;
    }
    job->input.source_path = path;
    job->input.source_sha = sha;
    job->input.timetable_sha = tt_sha;
    job->input.source_lock = job->input.timetable_lock = INVALID_HANDLE_VALUE;
    job->toggle = toggle;
    job->decision = mode;
    __try {
        ott_panel_dispatch(job, ctx);
    } __finally {
        if (job->input.source_lock != INVALID_HANDLE_VALUE) CloseHandle(job->input.source_lock);
        if (job->input.timetable_lock != INVALID_HANDLE_VALUE) CloseHandle(job->input.timetable_lock);
        for (i = 0; i < _countof(job->scope_locks); ++i)
            if (job->scope_locks[i] && job->scope_locks[i] != INVALID_HANDLE_VALUE) CloseHandle(job->scope_locks[i]);
        HeapFree(GetProcessHeap(), 0, job);
    }
}
