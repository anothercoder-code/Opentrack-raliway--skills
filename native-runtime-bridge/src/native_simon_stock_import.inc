/* Review SIMON input, bind the original Gren selection and append to an owned worksheet. */
#define RB_SIMON_MAX_GRENS 1000u
#define RB_SIMON_MAX_ROWS 1000u
#define RB_SIMON_MAX_LINE 1022u

#include "native_simon_reviewed_input.inc"

static const char g_simon_fixture_sha256[] =
    "b0aa6a941ac780dd7a4b7e4ec7a0fd133b5dd228b4379c84626cac719f1a971f";
static const char g_simon_directional_sha256[] =
    "837210dbf4c8edb6389616ee700818aba27057bb1c2c4b6665bed712f75f3af0";

typedef struct {
    const char *name;
    unsigned row_count;
    const char *rows[3][2];
} RbSimonGren;

static const RbSimonGren g_simon_grens[] = {
    {"REVIEW108A", 2u, {{"20", "2"}, {"190", "4"}}},
    {"REVIEW108B", 3u, {{"10", "6"}, {"341", "-3"}, {"863", "8"}}},
};

static const struct {
    const char *getter, *key;
    unsigned imp;
} g_simon_preview_fields[] = {
    {"positionString", "position", 0x4d92dcu},
    {"gradientString", "gradient", 0x4d9b40u},
    {"speed1String", "speed1", 0x4d9698u},
    {"speed2String", "speed2", 0x4d971cu},
    {"speedReverse1String", "reverse_speed1", 0x4d98a8u},
    {"speedReverse2String", "reverse_speed2", 0x4d992cu},
    {"stationNameString", "station_sign", 0x4d9f58u},
};

static const char *const g_simon_directional_rows[][_countof(g_simon_preview_fields)] = {
    {"10",  "", "100", "80", "",   "",   ""},
    {"341", "", "75",  "65", "",   "",   ""},
    {"361", "", "",    "",   "55", "45", ""},
    {"500", "", "",    "",   "",   "",   "AW"},
    {"610", "", "",    "",   "",   "",   "SIM108MISS"},
    {"863", "", "",    "",   "95", "85", ""},
};

typedef struct {
    char values[_countof(g_simon_preview_fields)][32];
    int station;
} RbSimonPreviewRow;

typedef Id (__cdecl *RbSimonNextEvent)(Id, Sel, unsigned, Id, Id, signed char);

typedef struct {
    Id app, output, doc, preview, prior_directory, panel, menu, ns_app, modal_mode;
    const Ivar *format, *rows, *destination, *gren_panel, *gren_menu, *gren_value, *running;
    const char *path, *stage, *fixture_sha256;
    const RbJsonValue *gren_names, *expected_rows, *selected_rows;
    RbOttOpenReceipt picker;
    BYTE *appkit, *next_event_call;
    RbSimonNextEvent original_next_event;
    HANDLE trace;
    DWORD thread;
    ULONG original_displacement, hook_displacement;
    int proceed, gren_index, native_format, modal_seen, menu_verified, modal_callback, modal_closed, dispatch_seen;
    int gren_verified, preview_verified, create_invoked, create_returned, panel_closed, directory_preserved, hook_restored, hook_installed;
    unsigned row_count, selected_mask, selected_count;
    RbSimonPreviewRow directional_preview[12];
    unsigned captured_rows;
    int directional;
    int verify_radius;
} RbSimonImport;

static RbSimonImport *g_simon_active;

static void simon_trace(RbSimonImport *job, const char *event)
{
    DWORD written, length;
    char line[128];
    if (job->trace == INVALID_HANDLE_VALUE || !event ||
        _snprintf_s(line, sizeof(line), _TRUNCATE, "%s\n", event) < 0) return;
    length = (DWORD)strlen(line);
    if (WriteFile(job->trace, line, length, &written, NULL) && written == length)
        (void)FlushFileBuffers(job->trace);
}

static int simon_string_equals(Id value, const char *text)
{
    WCHAR expected[RB_SIMON_MAX_LINE + 1u], actual[RB_SIMON_MAX_LINE];
    int count;
    unsigned length;
    if (!value || !text || !(count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text,
                                                         -1, expected, _countof(expected)))) return 0;
    length = (unsigned)count - 1u;
    if (UINT0(value, "length") != length) return 0;
    if (!length) return 1;
    ((void (__cdecl *)(Id, Sel, WCHAR *))g_objc_send)(value, SEL("getCharacters:"), actual);
    return !memcmp(actual, expected, length * sizeof(expected[0]));
}

static const char *simon_gren_name(const RbSimonImport *job, unsigned index)
{
    return job->gren_names ? rb_json_as_string(job->gren_names->items[index]) : g_simon_grens[index].name;
}

static int simon_reviewed_text(const char *text, int token, int allow_windows_1252)
{
    char bytes[RB_SIMON_MAX_LINE + 1u];
    const unsigned char *ch = (const unsigned char *)bytes;
    if (!infrastructure_preview_cp1252(text, bytes, sizeof(bytes)) || (token && !*ch)) return 0;
    for (; *ch; ++ch) {
        if (!infrastructure_printable_cp1252(*ch) || (token && *ch == ' ') ||
            (!allow_windows_1252 && *ch > 126u)) return 0;
    }
    return 1;
}

static int simon_reviewed_request(RbSimonImport *job, const char *selected)
{
    size_t i, field, earlier;
    int index = -1;
    const RbJsonValue *names = job->gren_names, *rows = job->expected_rows;
    if (!names || names->type != RB_JSON_ARRAY || !names->count || names->count > RB_SIMON_MAX_GRENS ||
        !rows || rows->type != RB_JSON_ARRAY || rows->count < 2 || rows->count > RB_SIMON_MAX_ROWS ||
        (job->selected_rows && !infrastructure_reviewed_selection(job->selected_rows, rows->count)) ||
        !simon_reviewed_text(selected, 1, 1)) return 0;
    for (i = 0; i < names->count; ++i) {
        const char *name = simon_gren_name(job, (unsigned)i);
        if (!simon_reviewed_text(name, 1, 1)) return 0;
        for (earlier = 0; earlier < i; ++earlier) {
            if (!strcmp(name, simon_gren_name(job, (unsigned)earlier))) return 0;
        }
        if (!strcmp(name, selected)) index = (int)i;
    }
    if (index < 0) return 0;
    job->gren_index = index;
    job->verify_radius = rb_json_get(rows->items[0], "radius") != NULL;
    for (i = 0; i < rows->count; ++i) {
        const RbJsonValue *row = rows->items[i];
        const char *position = rb_json_as_string(rb_json_get(row, "position"));
        const char *station_sign = rb_json_as_string(rb_json_get(row, "station_sign"));
        double numeric;
        int is_station;
        if (!row || row->type != RB_JSON_OBJECT || row->count != _countof(g_simon_preview_fields) + 1u + job->verify_radius ||
            !position || !infrastructure_decimal_field(position, position + strlen(position), 1, 1, 16777216.0, &numeric) ||
            !station_sign || !rb_json_as_bool(rb_json_get(row, "is_station"), &is_station) || !!*station_sign != is_station) return 0;
        if (job->verify_radius) {
            const char *radius = rb_json_as_string(rb_json_get(row, "radius"));
            if (!radius || (*radius && !simon_reviewed_signed_decimal(radius))) return 0;
        }
        for (field = 1; field < _countof(g_simon_preview_fields); ++field) {
            if (!simon_reviewed_text(rb_json_as_string(rb_json_get(row, g_simon_preview_fields[field].key)),
                                     0, field == _countof(g_simon_preview_fields) - 1u)) return 0;
        }
    }
    return 1;
}

static int simon_swap_event_dispatch(RbSimonImport *job, ULONG expected, ULONG replacement)
{
    DWORD protection, old;
    ULONG actual;
    if (*job->next_event_call != 0xe8) return 0;
    memcpy(&actual, job->next_event_call + 1, sizeof(actual));
    if (actual != expected || !VirtualProtect(job->next_event_call, 5u, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy(job->next_event_call + 1, &replacement, sizeof(replacement));
    (void)FlushInstructionCache(GetCurrentProcess(), job->next_event_call, 5u);
    (void)VirtualProtect(job->next_event_call, 5u, old, &protection);
    return 1;
}

static void simon_choose_gren(void *raw)
{
    RbSimonImport *job = raw;
    unsigned i, count = job->gren_names ? (unsigned)job->gren_names->count : _countof(g_simon_grens);
    job->menu = transrapid_import_object(job->output, job->gren_menu);
    if (count > 1u && observe_exact_class(job->menu, g_lookup("NSPopUpButton")) && SEND0(job->menu, "window") == job->panel &&
        UINT0(job->menu, "numberOfItems") == count) {
        for (i = 0; i < count; ++i) {
            Id title = SEND0(SEND_UINT(job->menu, "itemAtIndex:", i), "title");
            if (!simon_string_equals(title, simon_gren_name(job, i))) break;
        }
        job->menu_verified = i == count;
    }
    if (job->menu_verified) {
        simon_trace(job, "gren_menu_verified");
        if (job->proceed) VOID_INT(job->menu, "selectItemAtIndex:", job->gren_index);
    } else {
        simon_trace(job, "gren_menu_rejected");
    }
    if (job->proceed && job->menu_verified &&
        simon_string_equals(SEND0(job->menu, "titleOfSelectedItem"), simon_gren_name(job, job->gren_index))) {
        simon_trace(job, "calling_original_gren_ok");
        VOID1(job->output, "simonOKPressed:", NULL);
        job->modal_callback = 2;
    } else {
        simon_trace(job, "calling_original_gren_cancel");
        VOID1(job->output, "simonCancelPressed:", NULL);
        job->modal_callback = 1;
    }
    simon_trace(job, "original_gren_action_returned");
    job->modal_closed = !CHAR0(job->panel, "isVisible");
}

static Id __cdecl simon_next_modal_event(Id app, Sel selector, unsigned mask, Id deadline, Id mode, signed char dequeue)
{
    RbSimonImport *job = g_simon_active;
    /* Forward the call normally before a reviewed job has reached its Gren pane. */
    RbSimonNextEvent forward = job ? job->original_next_event : (RbSimonNextEvent)g_objc_send;
    if (job && app == job->ns_app && GetCurrentThreadId() == job->thread &&
        selector == SEL("nextEventMatchingMask:untilDate:inMode:dequeue:") && mode == job->modal_mode &&
        mask == (unsigned)-1 && dequeue == 1 && job->picker.verified && !job->modal_seen) {
        const BYTE *session = NULL;
        Id pane, owner, modal_window;
        short level = 0;
        int previous_level = 0;
        memcpy(&session, job->appkit + 0x2b962cu, sizeof(session));
        pane = transrapid_import_object(job->output, job->gren_panel);
        if (!job->dispatch_seen) simon_trace(job, "appkit_modal_event_dispatch");
        if (session && pane) {
            memcpy(&owner, session, sizeof(owner));
            memcpy(&modal_window, session + 4, sizeof(modal_window));
            memcpy(&previous_level, session + 12, sizeof(previous_level));
            memcpy(&level, (const BYTE *)app + job->running->offset, sizeof(level));
            if (owner == app && modal_window == pane && previous_level == 1 && level == 2) {
                job->panel = pane;
                job->modal_seen = 1;
                job->stage = "reading_original_simon_gren_menu";
                simon_trace(job, "original_gren_modal_bound");
                (void)rb_exception_invoke(simon_choose_gren, job, NULL);
                memcpy(&level, (const BYTE *)app + job->running->offset, sizeof(level));
                if (level != 1) {
                    simon_trace(job, "owned_gren_modal_stop_after_failed_action");
                    VOID_INT(app, "stopModalWithCode:", -1000);
                    VOID0(pane, "close");
                }
                /* The stock event loop accepts a nil event and rechecks its modal level. */
                return NULL;
            }
        }
        if (!job->dispatch_seen) simon_trace(job, "appkit_modal_identity_rejected");
        job->dispatch_seen = 1;
    }
    return forward(app, selector, mask, deadline, mode, dequeue);
}

static int simon_bind_modal_dispatch(RbSimonImport *job)
{
    static const BYTE original[] = {0xe8, 0x55, 0xe0, 0x11, 0x00};
    Class cls = g_lookup("NSApplication");
    const Id *mode;
    Method *stop, *modal;
    if (!job->appkit || g_simon_active || !cls || !legacy_infrastructure_normal_loop()) return 0;
    mode = (const Id *)(const void *)GetProcAddress((HMODULE)job->appkit, "NSModalPanelRunLoopMode");
    stop = g_get_method(cls, SEL("stopModalWithCode:"));
    modal = g_get_method(cls, SEL("runModalForWindow:"));
    if ((const BYTE *)mode != job->appkit + 0x2b963cu || !*mode || !stop || !modal ||
        !stop->types || strcmp(stop->types, "v12@0:4i8") || stop->imp != job->appkit + 0x8c4ecu ||
        !modal->types || strcmp(modal->types, "i12@0:4@8") || modal->imp != job->appkit + 0x8c3e0u) return 0;
    job->running = g_get_ivar(cls, "_running");
    job->ns_app = SEND0(cls, "sharedApplication");
    job->next_event_call = job->appkit + 0x8c1b0u;
    if (!transrapid_import_ivar(job->running, 0x32, "s") || !job->ns_app ||
        memcmp(job->next_event_call, original, sizeof(original))) return 0;
    job->modal_mode = *mode;
    job->original_next_event = (RbSimonNextEvent)(job->appkit + 0x1aa20au);
    memcpy(&job->original_displacement, original + 1, sizeof(job->original_displacement));
    job->hook_displacement = (ULONG)((ULONG_PTR)simon_next_modal_event - ((ULONG_PTR)job->next_event_call + 5u));
    job->thread = GetCurrentThreadId();
    g_simon_active = job;
    job->hook_installed = simon_swap_event_dispatch(job, job->original_displacement, job->hook_displacement);
    return job->hook_installed;
}

static int simon_directional_preview(RbSimonImport *job, Id rows, Class cls)
{
    unsigned i, field;
    int exact = job->row_count == _countof(g_simon_directional_rows);
    for (i = 0; i < job->row_count && i < _countof(job->directional_preview); ++i) {
        Id row = AT(rows, i);
        RbSimonPreviewRow *actual = &job->directional_preview[i];
        if (!observe_exact_class(row, cls)) break;
        for (field = 0; field < _countof(g_simon_preview_fields); ++field) {
            Id value = SEND0(row, g_simon_preview_fields[field].getter);
            read_nsstring_utf8(value, actual->values[field], sizeof(actual->values[field]));
            if (i < _countof(g_simon_directional_rows) &&
                !simon_string_equals(value, g_simon_directional_rows[i][field])) exact = 0;
        }
        actual->station = CHAR0(row, "isStation") != 0;
        if (actual->station != (i == 3u || i == 4u)) exact = 0;
        ++job->captured_rows;
    }
    return exact && job->captured_rows == job->row_count;
}

static int simon_import_preview(RbSimonImport *job, Id table)
{
    const RbSimonGren *gren;
    Id rows = transrapid_import_object(job->output, job->rows);
    Class cls = g_lookup("OTExchangeElement");
    unsigned i, field;
    job->row_count = UINT0(rows, "count");
    if (UINT0(table, "numberOfRows") != job->row_count) return 0;
    if (job->expected_rows) {
        if (job->row_count != job->expected_rows->count) return 0;
        for (i = 0; i < job->row_count; ++i) {
            Id row = AT(rows, i);
            const RbJsonValue *expected = job->expected_rows->items[i];
            int station;
            if (!observe_exact_class(row, cls) || !rb_json_as_bool(rb_json_get(expected, "is_station"), &station) ||
                (CHAR0(row, "isStation") != 0) != station) return 0;
            for (field = 0; field < _countof(g_simon_preview_fields); ++field) {
                const char *key = g_simon_preview_fields[field].key;
                if (!simon_string_equals(SEND0(row, g_simon_preview_fields[field].getter),
                                         rb_json_as_string(rb_json_get(expected, key)))) return 0;
            }
            if (job->verify_radius && !simon_string_equals(SEND0(row, "radiusString"),
                    rb_json_as_string(rb_json_get(expected, "radius")))) return 0;
        }
        return 1;
    }
    gren = &g_simon_grens[job->gren_index];
    if (job->directional) return simon_directional_preview(job, rows, cls);
    if (job->row_count != gren->row_count) return 0;
    for (i = 0; i < job->row_count; ++i) {
        Id row = AT(rows, i);
        if (!observe_exact_class(row, cls) ||
            !simon_string_equals(SEND0(row, "positionString"), gren->rows[i][0]) ||
            !simon_string_equals(SEND0(row, "gradientString"), gren->rows[i][1])) return 0;
    }
    return 1;
}

static int simon_preview_methods(Class row_class)
{
    unsigned field;
    if (!protim_method(row_class, "isStation", "c8@0:4", 0x4d9f94u)) return 0;
    for (field = 0; field < _countof(g_simon_preview_fields); ++field) {
        if (!protim_method(row_class, g_simon_preview_fields[field].getter, "@8@0:4",
                           g_simon_preview_fields[field].imp)) return 0;
    }
    return 1;
}

static int simon_bind_fixture(RbSimonImport *job, const char *sha256, Class row_class)
{
    if (!strcmp(sha256, g_simon_fixture_sha256)) {
        job->fixture_sha256 = g_simon_fixture_sha256;
        return 1;
    }
    if (strcmp(sha256, g_simon_directional_sha256) || !job->proceed || job->gren_index != 1 ||
        !simon_preview_methods(row_class)) return 0;
    job->fixture_sha256 = g_simon_directional_sha256;
    job->directional = 1;
    return 1;
}

static void simon_import_stock(void *raw)
{
    RbSimonImport *job = raw;
    Id table, selected, gren;
    unsigned i, count;
    int returned = 0;
    int single = job->gren_names && job->gren_names->count == 1u;
    job->stage = "binding_original_simon_gren_dispatch";
    simon_trace(job, job->stage);
    if (!simon_bind_modal_dispatch(job)) return;
    job->stage = "opening_original_simon_file";
    simon_trace(job, job->stage);
    __try {
        returned = reviewed_native_open_picker(job->app, "importNetworkDataSIMON:", NULL, job->path, 1, &job->picker);
    } __finally {
        job->hook_restored = simon_swap_event_dispatch(job, job->hook_displacement, job->original_displacement);
        if (job->hook_restored) {
            job->hook_installed = 0;
            g_simon_active = NULL;
        }
    }
    simon_trace(job, job->picker.stage);
    simon_trace(job, "original_simon_import_action_returned");
    memcpy(&job->native_format, (const BYTE *)job->output + job->format->offset, sizeof(job->native_format));
    job->preview = transrapid_export_outlet(job->output, "importPanel", 60);
    job->stage = "verifying_original_simon_gren_modal";
    simon_trace(job, job->stage);
    if (!returned || !job->hook_restored || !job->picker.verified || !job->picker.accepted || !job->picker.file_ok || g_alert_triggered ||
        job->native_format != 3 || !legacy_infrastructure_normal_loop()) return;
    if (single) {
        if (job->modal_seen || CHAR0(transrapid_import_object(job->output, job->gren_panel), "isVisible")) return;
        job->modal_closed = 1;
    } else if (!job->modal_seen || !job->menu_verified || !job->modal_closed) return;
    gren = transrapid_import_object(job->output, job->gren_value);
    if (!job->proceed) {
        job->gren_verified = job->modal_callback == 1 && simon_string_equals(gren, "") &&
            !CHAR0(job->preview, "isVisible") && !CHAR0(job->doc, "isDirty");
        return;
    }
    job->gren_verified = (single || job->modal_callback == 2) &&
        simon_string_equals(gren, simon_gren_name(job, job->gren_index));
    job->stage = "reading_selected_original_simon_rows";
    simon_trace(job, job->stage);
    table = transrapid_export_outlet(job->output, "importTableView", 64);
    if (!job->gren_verified || !job->preview || !CHAR0(job->preview, "isVisible") ||
        !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != job->preview ||
        transrapid_import_object(job->output, job->destination) != job->doc || CHAR0(job->doc, "isDirty") ||
        !simon_import_preview(job, table)) return;
    job->preview_verified = 1;
    job->stage = "selecting_original_simon_rows";
    if (!job->selected_rows || job->selected_rows->count == job->row_count) {
        VOID1(job->output, "importSelectAllPressed:", NULL);
    } else {
        signed char extend = 0;
        Sel select_row = SEL("selectRow:byExtendingSelection:");
        if (!CHAR1(table, "respondsToSelector:", select_row)) return;
        for (i = 0; i < job->selected_rows->count; ++i) {
            int row;
            if (!rb_json_as_int(job->selected_rows->items[i], &row)) return;
            ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(table, select_row, row, extend);
            extend = 1;
        }
    }
    selected = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    count = UINT0(selected, "count");
    if (count != (job->selected_rows ? job->selected_rows->count : job->row_count) || g_alert_triggered) return;
    for (i = 0; i < count; ++i) {
        unsigned row = UINT0(AT(selected, i), "intValue");
        if (row >= job->row_count) return;
        if (job->expected_rows) {
            int expected = (int)i;
            if (job->selected_rows && !rb_json_as_int(job->selected_rows->items[i], &expected)) return;
            if (row != (unsigned)expected) return;
        } else {
            job->selected_mask |= 1u << row;
        }
    }
    if (!job->expected_rows && job->selected_mask != (1u << job->row_count) - 1u) return;
    job->selected_count = count;
    job->stage = "creating_original_simon_graph";
    simon_trace(job, job->stage);
    job->create_invoked = 1;
    VOID1(job->output, "importCreatePressed:", NULL);
    job->create_returned = 1;
}

static void simon_import_cleanup(void *raw)
{
    RbSimonImport *job = raw;
    Id directory;
    if (!legacy_infrastructure_normal_loop()) return;
    if (job->preview && CHAR0(job->preview, "isVisible"))
        VOID1(job->output, "importCancelPressed:", NULL);
    job->panel_closed = !job->preview || !CHAR0(job->preview, "isVisible");
    directory = SEND0(job->app, "lastImportDirectory");
    if (!directory || !CHAR1(directory, "isEqualToString:", job->prior_directory))
        VOID1(job->app, "setLastImportDirectory:", job->prior_directory);
    directory = SEND0(job->app, "lastImportDirectory");
    job->directory_preserved = directory && CHAR1(directory, "isEqualToString:", job->prior_directory);
}

static void handle_native_simon_stock_import(RbExecCtx *ctx)
{
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *input = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *decision = rb_json_as_string(rb_json_get(ctx->params, "decision"));
    const RbJsonValue *requested_gren = rb_json_get(ctx->params, "gren_index");
    const RbJsonValue *table_sha_arg = rb_json_get(ctx->params, "table_sha256");
    const char *table_sha = rb_json_as_string(table_sha_arg);
    Class output_class = g_lookup("OTOutputController"), app_class = g_lookup("OTController");
    Class row_class = g_lookup("OTExchangeElement");
    RbSimonImport job = {0};
    RbDocSlot *slot;
    RbExportDbRun encoder = {0};
    HANDLE source_lock = INVALID_HANDLE_VALUE, input_lock = INVALID_HANDLE_VALUE;
    WCHAR cwd[RB_MAX_PATH_LEN], now[RB_MAX_PATH_LEN], input_wide[RB_MAX_PATH_LEN], trace_wide[RB_MAX_PATH_LEN];
    char input_ansi[RB_MAX_PATH_LEN], code[64], error[160], disk_sha[65], before[65], after[65];
    const WCHAR *separator;
    size_t dir_size;
    DWORD cwd_size;
    unsigned before_count = 0, after_count = 0;
    int gren_index = 1;
    int invoked = 0, verified = 0, cleanup = 0, cwd_preserved = 0, worksheet_disk_unchanged = 0;

    if (!ctx->params || !valid_sha256_text(source_sha) || !input ||
        !rb_policy_utf8_to_wide_and_ansi(input, input_wide, _countof(input_wide), input_ansi, sizeof(input_ansi),
                                        error, sizeof(error)) || !protim_ascii_path(input_ansi) ||
        strlen(input_ansi) >= MAX_PATH || !live_plain_path(input_wide, 1)) goto invalid;
    if (table_sha_arg) {
        job.selected_rows = rb_json_get(ctx->params, "selected_rows");
        if (ctx->params->count != 7u + (job.selected_rows != NULL) || !valid_sha256_text(table_sha)) goto invalid;
        job.gren_names = rb_json_get(ctx->params, "gren_names");
        job.expected_rows = rb_json_get(ctx->params, "expected_preview");
        if (!simon_reviewed_request(&job, rb_json_as_string(rb_json_get(ctx->params, "gren")))) goto invalid;
        job.proceed = 1;
    } else {
        if (ctx->params->count != 4u + (requested_gren != NULL) || strcmp(source_sha, g_transrapid_diamond_sha256) ||
            !decision || (strcmp(decision, "cancel_gren") && strcmp(decision, "create")) ||
            (requested_gren && (strcmp(decision, "create") || !rb_json_as_int(requested_gren, &gren_index) ||
                                gren_index < 0 || gren_index >= (int)_countof(g_simon_grens)))) goto invalid;
        job.proceed = !strcmp(decision, "create");
        job.gren_index = gren_index;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    separator = wcsrchr(slot->source_path, L'\\');
    if (!separator || (!table_sha_arg && _wcsicmp(separator + 1, L"Diamond.opentrack"))) goto invalid;
    dir_size = (size_t)(separator + 1 - slot->source_path);
    if (wcslen(input_wide) <= dir_size || _wcsnicmp(input_wide, slot->source_path, dir_size) ||
        _wcsicmp(input_wide + dir_size, table_sha_arg ? L"SIMON.txt" : L"SimonFixture.txt")) goto invalid;
    if (!table_sha_arg && (wcsncpy_s(trace_wide, _countof(trace_wide), slot->source_path, dir_size) ||
        wcscat_s(trace_wide, _countof(trace_wide), job.proceed ? L"SimonCreate.trace" : L"SimonCancel.trace") ||
        !live_plain_path(trace_wide, 0))) goto invalid;

    job.doc = (Id)slot->doc_ptr;
    job.app = get_controller();
    job.output = SEND0(job.app, "outputController");
    job.path = input_ansi;
    job.appkit = (BYTE *)GetModuleHandleW(L"AppKit.dll");
    job.trace = INVALID_HANDLE_VALUE;
    job.stage = "binding_original_simon_import";
    job.native_format = -1;
    job.format = output_class ? g_get_ivar(output_class, "actualImportFormat") : NULL;
    job.rows = output_class ? g_get_ivar(output_class, "arrayOfExchangeElements") : NULL;
    job.destination = output_class ? g_get_ivar(output_class, "theDocToImportIn") : NULL;
    job.gren_panel = output_class ? g_get_ivar(output_class, "simonImportPanel") : NULL;
    job.gren_menu = output_class ? g_get_ivar(output_class, "simonImportMenu") : NULL;
    job.gren_value = output_class ? g_get_ivar(output_class, "simonSelectedGrenName") : NULL;
    encoder.archiver = g_lookup("NSArchiver");
    cwd_size = GetCurrentDirectoryW(_countof(cwd), cwd);
    __try {
        if (!g_fingerprinted || !cwd_size || cwd_size >= _countof(cwd) ||
            !live_plain_path(cwd, 1) || !legacy_infrastructure_ordinary_editor(job.app) ||
            !legacy_infrastructure_normal_loop() || !observe_exact_class(job.output, output_class) ||
            !slot->retained_worksheet || SEND0(job.app, "currentDocument") != job.doc ||
            CHAR0(job.doc, "isDirty") || rb_policy_active_doc_count(&g_policy) != 1u ||
            !transrapid_import_ivar(job.format, 52, "i") ||
            !transrapid_import_ivar(job.rows, 48, "@\"NSMutableArray\"") ||
            !transrapid_import_ivar(job.destination, 228, "@") ||
            !job.gren_panel || job.gren_panel->offset != 204 || !job.gren_panel->types || job.gren_panel->types[0] != '@' ||
            !job.gren_menu || job.gren_menu->offset != 208 || !job.gren_menu->types || job.gren_menu->types[0] != '@' ||
            !job.gren_value || job.gren_value->offset != 212 || !job.gren_value->types || job.gren_value->types[0] != '@' ||
            !protim_method(app_class, "importNetworkDataSIMON:", "v12@0:4@8", 0x430b9cu) ||
            !protim_method(app_class, "lastImportDirectory", "@8@0:4", 0x435974u) ||
            !protim_method(app_class, "setLastImportDirectory:", "v12@0:4@8", 0x435a24u) ||
            !protim_method(output_class, "importNetworkDataInDoc:importFormat:", "v16@0:4@8i12", 0x54a1ccu) ||
            !protim_method(output_class, "simonOKPressed:", "v12@0:4@8", 0x54a098u) ||
            !protim_method(output_class, "simonCancelPressed:", "v12@0:4@8", 0x54a0f8u) ||
            !protim_method(output_class, "importSelectAllPressed:", "v12@0:4@8", 0x549984u) ||
            !protim_method(output_class, "importCreatePressed:", "v12@0:4@8", 0x549bf8u) ||
            !protim_method(output_class, "importCancelPressed:", "v12@0:4@8", 0x549950u) ||
            !protim_method(row_class, "positionString", "@8@0:4", 0x4d92dcu) ||
            !protim_method(row_class, "gradientString", "@8@0:4", 0x4d9b40u) ||
            !pref_session_file(slot->source_path, &source_lock, disk_sha) || strcmp(disk_sha, source_sha) ||
            !pref_session_file(input_wide, &input_lock, disk_sha)) __leave;
        if (table_sha_arg) {
            job.stage = "binding_reviewed_simon_table";
            if (strcmp(disk_sha, table_sha) || !simon_preview_methods(row_class) ||
                (job.verify_radius && !protim_method(row_class, "radiusString", "@8@0:4", 0x4d9be8u)) ||
                !simon_check_reviewed_file(input_lock, job.gren_names, job.verify_radius)) __leave;
            job.fixture_sha256 = table_sha;
        } else {
            if (!simon_bind_fixture(&job, disk_sha, row_class)) __leave;
            job.trace = CreateFileW(trace_wide, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_NEW,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
            if (job.trace == INVALID_HANDLE_VALUE) __leave;
        }
        job.stage = "freezing_original_simon_import_state";
        simon_trace(&job, job.stage);
        if (CHAR0(transrapid_export_outlet(job.output, "importPanel", 60), "isVisible") ||
            CHAR0(transrapid_import_object(job.output, job.gren_panel), "isVisible") ||
            !export_db_live_digest(&encoder, job.doc, before)) __leave;
        job.prior_directory = SEND0(SEND0(job.app, "lastImportDirectory"), "retain");
        if (!job.prior_directory) __leave;
        before_count = UINT0(SEND0(job.doc, "graphicArray"), "count");
        invoked = rb_exception_invoke(simon_import_stock, &job, NULL);
        if (invoked != 1 || !job.gren_verified || g_alert_triggered) __leave;
        job.stage = "verifying_original_simon_graph";
        after_count = UINT0(SEND0(job.doc, "graphicArray"), "count");
        worksheet_disk_unchanged = live_regular_digest(slot->source_path, disk_sha) && !strcmp(disk_sha, source_sha);
        if (observe_document(slot->source_path) != job.doc || !worksheet_disk_unchanged) __leave;
        if (job.proceed) {
            verified = job.preview_verified && job.create_returned && after_count > before_count && CHAR0(job.doc, "isDirty");
        } else {
            verified = after_count == before_count && !CHAR0(job.doc, "isDirty") &&
                export_db_live_digest(&encoder, job.doc, after) && !strcmp(before, after);
        }
    } __finally {
        if (job.hook_installed) {
            job.hook_restored = simon_swap_event_dispatch(&job, job.hook_displacement, job.original_displacement);
            if (!job.hook_restored) simon_trace(&job, "appkit_modal_dispatch_restore_failed");
        }
        if (g_simon_active == &job) g_simon_active = NULL;
        if (job.prior_directory) {
            cleanup = rb_exception_invoke(simon_import_cleanup, &job, NULL);
            VOID0(job.prior_directory, "release");
        }
        if (input_lock != INVALID_HANDLE_VALUE) CloseHandle(input_lock);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
        if (cwd_size && cwd_size < _countof(cwd)) {
            DWORD size = GetCurrentDirectoryW(_countof(now), now);
            if (size && size < _countof(now) && wcscmp(cwd, now) && SetCurrentDirectoryW(cwd))
                size = GetCurrentDirectoryW(_countof(now), now);
            cwd_preserved = size && size < _countof(now) && !wcscmp(cwd, now);
        }
        if (job.trace != INVALID_HANDLE_VALUE) CloseHandle(job.trace);
    }
    if (verified && (cleanup != 1 || !job.directory_preserved || !job.panel_closed || !cwd_preserved)) {
        job.stage = "restoring_original_simon_state";
        verified = 0;
    }

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0);
    rb_jbuf_str(&ctx->response, verified ? (job.proceed ? "created" : "gren_cancelled") : "unverified");
    export_db_put_string(&ctx->response, "stage", verified ? "original_simon_verified" : job.stage);
    export_db_put_string(&ctx->response, "open_picker_stage", job.picker.stage);
    export_db_put_string(&ctx->response, "input_sha256", verified ? job.fixture_sha256 : NULL);
    rb_jbuf_key(&ctx->response, "native_format", 1); rb_jbuf_int(&ctx->response, job.native_format);
    rb_jbuf_key(&ctx->response, "preview_rows", 1); rb_jbuf_uint(&ctx->response, job.row_count);
    if (table_sha_arg) {
        unsigned i;
        rb_jbuf_key(&ctx->response, "selected_count", 1); rb_jbuf_uint(&ctx->response, job.selected_count);
        rb_jbuf_key(&ctx->response, "selected_rows", 1); rb_jbuf_char(&ctx->response, '[');
        for (i = 0; i < job.selected_count; ++i) {
            int row = (int)i;
            if (job.selected_rows) rb_json_as_int(job.selected_rows->items[i], &row);
            if (i) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_int(&ctx->response, row);
        }
        rb_jbuf_char(&ctx->response, ']');
    } else {
        rb_jbuf_key(&ctx->response, "selected_row_mask", 1); rb_jbuf_uint(&ctx->response, job.selected_mask);
    }
    rb_jbuf_key(&ctx->response, "graphics_before", 1); rb_jbuf_uint(&ctx->response, before_count);
    rb_jbuf_key(&ctx->response, "graphics_after", 1); rb_jbuf_uint(&ctx->response, after_count);
    rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1); rb_jbuf_bool(&ctx->response, job.picker.verified);
    rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, job.picker.restored);
    rb_jbuf_key(&ctx->response, "modal_dispatch_restored", 1); rb_jbuf_bool(&ctx->response, job.hook_restored);
    rb_jbuf_key(&ctx->response, "gren_modal_seen", 1); rb_jbuf_bool(&ctx->response, job.modal_seen);
    rb_jbuf_key(&ctx->response, "gren_menu_verified", 1); rb_jbuf_bool(&ctx->response, job.menu_verified);
    rb_jbuf_key(&ctx->response, "gren_modal_callback", 1); rb_jbuf_int(&ctx->response, job.modal_callback);
    rb_jbuf_key(&ctx->response, "gren_modal_closed", 1); rb_jbuf_bool(&ctx->response, job.modal_closed);
    rb_jbuf_key(&ctx->response, "gren_verified", 1); rb_jbuf_bool(&ctx->response, job.gren_verified);
    if (job.proceed) {
        rb_jbuf_key(&ctx->response, "gren_index", 1); rb_jbuf_int(&ctx->response, job.gren_index);
        export_db_put_string(&ctx->response, "gren_name", job.gren_verified ? simon_gren_name(&job, job.gren_index) : NULL);
        if (table_sha_arg && job.preview_verified) {
            RbJsonBuf *out = &ctx->response;
            size_t i, field;
            rb_jbuf_key(out, "native_preview", 1); rb_jbuf_char(out, '[');
            for (i = 0; i < job.expected_rows->count; ++i) {
                const RbJsonValue *row = job.expected_rows->items[i];
                int station = 0;
                if (i) rb_jbuf_char(out, ',');
                rb_jbuf_char(out, '{');
                for (field = 0; field < _countof(g_simon_preview_fields); ++field) {
                    const char *key = g_simon_preview_fields[field].key;
                    rb_jbuf_key(out, key, field != 0u);
                    rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, key)));
                }
                if (job.verify_radius) {
                    rb_jbuf_key(out, "radius", 1);
                    rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, "radius")));
                }
                rb_json_as_bool(rb_json_get(row, "is_station"), &station);
                rb_jbuf_key(out, "is_station", 1); rb_jbuf_bool(out, station);
                rb_jbuf_char(out, '}');
            }
            rb_jbuf_char(out, ']');
        } else if (job.directional) {
            unsigned i, field;
            rb_jbuf_key(&ctx->response, "preview_directional_rows", 1); rb_jbuf_char(&ctx->response, '[');
            for (i = 0; i < job.captured_rows; ++i) {
                const RbSimonPreviewRow *row = &job.directional_preview[i];
                if (i) rb_jbuf_char(&ctx->response, ',');
                rb_jbuf_char(&ctx->response, '{');
                for (field = 0; field < _countof(g_simon_preview_fields); ++field) {
                    rb_jbuf_key(&ctx->response, g_simon_preview_fields[field].key, field != 0u);
                    rb_jbuf_str(&ctx->response, row->values[field]);
                }
                rb_jbuf_key(&ctx->response, "is_station", 1); rb_jbuf_bool(&ctx->response, row->station);
                rb_jbuf_char(&ctx->response, '}');
            }
            rb_jbuf_char(&ctx->response, ']');
        } else if (job.preview_verified) {
            const RbSimonGren *gren = &g_simon_grens[job.gren_index];
            unsigned i;
            rb_jbuf_key(&ctx->response, "preview_position_gradient_rows", 1); rb_jbuf_char(&ctx->response, '[');
            for (i = 0; i < gren->row_count; ++i) {
                if (i) rb_jbuf_char(&ctx->response, ',');
                rb_jbuf_char(&ctx->response, '['); rb_jbuf_str(&ctx->response, gren->rows[i][0]);
                rb_jbuf_char(&ctx->response, ','); rb_jbuf_str(&ctx->response, gren->rows[i][1]);
                rb_jbuf_char(&ctx->response, ']');
            }
            rb_jbuf_char(&ctx->response, ']');
        }
    }
    rb_jbuf_key(&ctx->response, "preview_verified", 1); rb_jbuf_bool(&ctx->response, job.preview_verified);
    rb_jbuf_key(&ctx->response, "create_invoked", 1); rb_jbuf_bool(&ctx->response, job.create_invoked);
    rb_jbuf_key(&ctx->response, "create_returned", 1); rb_jbuf_bool(&ctx->response, job.create_returned);
    rb_jbuf_key(&ctx->response, "worksheet_disk_unchanged", 1); rb_jbuf_bool(&ctx->response, worksheet_disk_unchanged);
    rb_jbuf_key(&ctx->response, "import_panel_closed", 1); rb_jbuf_bool(&ctx->response, job.panel_closed);
    rb_jbuf_key(&ctx->response, "import_directory_preserved", 1); rb_jbuf_bool(&ctx->response, job.directory_preserved);
    rb_jbuf_key(&ctx->response, "process_directory_preserved", 1); rb_jbuf_bool(&ctx->response, cwd_preserved);
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use an owned worksheet, adjacent SIMON.txt, and the reviewed digest, Gren list and preview");
}
