/* Call stock MVP Create on a reviewed format 2 table in a clean owned worksheet. */
static const char g_mvp_fixture_sha256[] =
    "18c21d6495f97715d92d589d8059987faca2f977d677341916bd69bf0c21f6a8";
static const char g_mvp_terminal_fixture_sha256[] =
    "c0366c3b8eeabaef08900d2e389671b4c44ccc5507eb7f8e971ff525de59611d";

#define RB_MVP_SELECT_ALL 15
#define RB_MVP_SKIP_SECOND 13
#define RB_MVP_MAX_ROWS 256u
#define RB_MVP_TEXT_MAX 64u
#define RB_MVP_BASE_STATION_ROWS ((1u << 0) | (1u << 2))
#define RB_MVP_TERMINAL_STATION_ROWS (RB_MVP_BASE_STATION_ROWS | (1u << 3))

enum {
    RB_MVP_FIELD_SPEED = 1u,
    RB_MVP_FIELD_GRADIENT = 2u,
    RB_MVP_FIELD_STATION = 4u
};

static const struct {
    const char *position;
    const char *speed;
    const char *gradient;
} g_mvp_preview_columns[] = {
    {"100.25", "65", "0.75"},
    {"300.75", "75", "-1.25"},
    {"421.125", "55", "1.5"},
    {"700", "75", "0.0"}
};

typedef struct {
    RbTransrapidImport *job;
    unsigned expected_station_rows;
    unsigned observed_station_rows;
    const RbJsonValue *expected_rows;
    const RbJsonValue *selected_rows;
} RbMvpPreview;

static int mvp_speed_field(const char *begin, const char *end)
{
    size_t length = (size_t)(end - begin);
    const char *separator = memchr(begin, '.', length);
    const char *whole_end;
    double value;
    if (!separator) separator = memchr(begin, ',', length);
    whole_end = separator ? separator : end;
    if (whole_end - begin > 4 || (separator && end - separator - 1 > 9)) return 0;
    return infrastructure_decimal_comma_field(begin, end, 1000.0, &value) && value >= 1.0;
}

/* Check the exact file bytes while holding the same read lock used by the original picker. */
static int mvp_check_table_file(HANDLE file, unsigned preview_count)
{
    char bytes[RB_MVP_MAX_ROWS * (2u * RB_MVP_TEXT_MAX + 3u * 24u + 6u)];
    DWORD size = GetFileSize(file, NULL), count;
    const char *cursor, *end;
    unsigned rows = 0, positions = 0, prior_fields = 0;
    double previous_position = 0.0;
    int direction = 0, paired = 0;

    if (size == 0 || size > sizeof(bytes) || !ReadFile(file, bytes, size, &count, NULL) || count != size) return 0;
    cursor = bytes;
    end = bytes + size;
    while (cursor < end) {
        double position = 0.0, value;
        unsigned col, fields = 0;
        if (++rows > RB_MVP_MAX_ROWS) return 0;
        for (col = 0; col < 5; ++col) {
            const char *start = cursor;
            const char delimiter = col == 4 ? '\r' : '\t';
            while (cursor < end && *cursor != delimiter) {
                if (*cursor < ' ' || *cursor > '~') return 0;
                ++cursor;
            }
            if (cursor == end) return 0;
            switch (col) {
            case 0:
                if (!infrastructure_decimal_comma_field(start, cursor, 10000000.0, &position)) return 0;
                break;
            case 1:
            case 2:
                if (cursor - start > RB_MVP_TEXT_MAX) return 0;
                if (col == 1u && start != cursor) fields |= RB_MVP_FIELD_STATION;
                break;
            case 3:
                if (start != cursor) {
                    if (!mvp_speed_field(start, cursor)) return 0;
                    fields |= RB_MVP_FIELD_SPEED;
                }
                break;
            case 4:
                if (start != cursor) {
                    if (!infrastructure_decimal_comma_field(start, cursor, 1000.0, &value)) return 0;
                    fields |= RB_MVP_FIELD_GRADIENT;
                }
                break;
            }
            ++cursor;
        }
        if (cursor == end || *cursor++ != '\n') return 0;
        if (positions) {
            double delta = position - previous_position;
            int current;
            if (delta == 0.0) {
                /* Stock transfers complementary attributes and the station flag onto the first row. */
                if (positions == 1u || paired || !fields || !prior_fields || (fields & prior_fields)) return 0;
                paired = 1;
                continue;
            }
            current = delta > 0.0 ? 1 : -1;
            if (direction && direction != current) return 0;
            direction = current;
        }
        ++positions;
        paired = 0;
        previous_position = position;
        prior_fields = fields;
    }
    /* Stock also removes an empty final duplicate after merging its fields. */
    return positions >= preview_count;
}

static int mvp_reviewed_rows(RbMvpPreview *preview)
{
    const RbJsonValue *rows = preview->expected_rows, *selected = preview->selected_rows;
    size_t i;
    if (!rows || rows->type != RB_JSON_ARRAY || rows->count < 2 || rows->count > RB_MVP_MAX_ROWS ||
        !infrastructure_reviewed_selection(selected, rows->count)) return 0;
    for (i = 0; i < rows->count; ++i) {
        const RbJsonValue *row = rows->items[i];
        const char *position = rb_json_as_string(rb_json_get(row, "position"));
        const char *speed = rb_json_as_string(rb_json_get(row, "speed_kmh"));
        const char *gradient = rb_json_as_string(rb_json_get(row, "gradient"));
        int station;
        if (!row || row->type != RB_JSON_OBJECT || row->count != 4 ||
            !position || strlen(position) > 24 || !speed || (*speed && !mvp_speed_field(speed, speed + strlen(speed))) ||
            !gradient || strlen(gradient) > 24 || !rb_json_as_bool(rb_json_get(row, "station"), &station)) return 0;
    }
    return 1;
}

static int mvp_selected_spans_valid(const RbMvpPreview *preview)
{
    double previous_position = 0.0;
    size_t i;
    for (i = 0; i < preview->selected_rows->count; ++i) {
        int index;
        double position;
        const char *text;
        if (!rb_json_as_int(preview->selected_rows->items[i], &index)) return 0;
        text = rb_json_as_string(rb_json_get(preview->expected_rows->items[index], "position"));
        if (!infrastructure_decimal_comma_field(text, text + strlen(text), 10000000.0, &position) ||
            (i && (float)fabs(position - previous_position) < 0.5f)) return 0;
        previous_position = position;
    }
    return 1;
}

static int mvp_import_preview(RbMvpPreview *preview, Id table)
{
    RbTransrapidImport *job = preview->job;
    const Class row_class = g_lookup("OTExchangeElement");
    Id rows = transrapid_import_object(job->output, job->rows);
    unsigned i;
    job->row_count = UINT0(rows, "count");
    if (job->row_count != (preview->expected_rows ? preview->expected_rows->count : _countof(g_mvp_preview_columns)) ||
        UINT0(table, "numberOfRows") != job->row_count) return 0;
    for (i = 0; i < job->row_count; ++i) {
        Id row = AT(rows, i);
        const char *position, *speed, *gradient;
        int station;
        if (preview->expected_rows) {
            const RbJsonValue *expected = preview->expected_rows->items[i];
            position = rb_json_as_string(rb_json_get(expected, "position"));
            speed = rb_json_as_string(rb_json_get(expected, "speed_kmh"));
            gradient = rb_json_as_string(rb_json_get(expected, "gradient"));
            if (!rb_json_as_bool(rb_json_get(expected, "station"), &station)) return 0;
        } else {
            position = g_mvp_preview_columns[i].position;
            speed = g_mvp_preview_columns[i].speed;
            gradient = g_mvp_preview_columns[i].gradient;
            station = (preview->expected_station_rows & (1u << i)) != 0;
        }
        if (!observe_exact_class(row, row_class) ||
            !CHAR1(SEND0(row, "positionString"), "isEqualToString:", make_nsstring_ansi(position)) ||
            !CHAR1(SEND0(row, "speed1String"), "isEqualToString:", make_nsstring_ansi(speed)) ||
            !CHAR1(SEND0(row, "gradientString"), "isEqualToString:", make_nsstring_ansi(gradient)) ||
            !!CHAR0(row, "isStation") != station) return 0;
        if (!preview->expected_rows && station) preview->observed_station_rows |= 1u << i;
    }
    return 1;
}

static void mvp_import_original(void *raw)
{
    RbMvpPreview *preview = raw;
    RbTransrapidImport *job = preview->job;
    Id table, selected;
    unsigned count, i;
    int returned;

    job->stage = "opening_original_mvp_file";
    returned = reviewed_native_open_picker(job->app, "importNetworkDataMVP:", NULL, job->path, 1, &job->picker);
    job->panel = transrapid_export_outlet(job->output, "importPanel", 60);
    memcpy(&job->native_format, (const BYTE *)job->output + job->format->offset, sizeof(job->native_format));
    if (!returned || !job->picker.verified || !job->picker.accepted || !job->picker.file_ok || g_alert_triggered) return;

    job->stage = "reading_original_mvp_preview";
    table = transrapid_export_outlet(job->output, "importTableView", 64);
    if (job->native_format != 2 || !job->panel || !CHAR0(job->panel, "isVisible") ||
        !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != job->panel ||
        transrapid_import_object(job->output, job->destination) != job->doc ||
        CHAR0(job->doc, "isDirty") || !mvp_import_preview(preview, table)) return;
    job->preview_verified = 1;

    if (preview->selected_rows ? preview->selected_rows->count == job->row_count : job->requested_mask == RB_MVP_SELECT_ALL) {
        job->stage = "selecting_all_original_mvp_rows";
        VOID1(job->output, "importSelectAllPressed:", NULL);
    } else {
        signed char extend = 0;
        Sel select_row = SEL("selectRow:byExtendingSelection:");
        job->stage = "selecting_reviewed_original_mvp_rows";
        if (!CHAR1(table, "respondsToSelector:", select_row)) return;
        for (i = 0; i < (preview->selected_rows ? preview->selected_rows->count : job->row_count); ++i) {
            int row = (int)i;
            if (preview->selected_rows) {
                if (!rb_json_as_int(preview->selected_rows->items[i], &row)) return;
            } else if (!(job->requested_mask & (1u << i))) continue;
            ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(table, select_row, row, extend);
            extend = 1;
        }
    }
    selected = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    count = UINT0(selected, "count");
    if (count != (preview->selected_rows ? preview->selected_rows->count :
                 (job->requested_mask == RB_MVP_SELECT_ALL ? 4u : 3u)) || g_alert_triggered) return;
    for (i = 0; i < count; ++i) {
        unsigned row = UINT0(AT(selected, i), "intValue");
        if (row >= job->row_count || (i && row <= UINT0(AT(selected, i - 1u), "intValue"))) return;
        if (preview->selected_rows) {
            int expected;
            if (!rb_json_as_int(preview->selected_rows->items[i], &expected) || row != (unsigned)expected) return;
        } else {
            job->selected_mask |= 1u << row;
        }
    }
    if (!preview->selected_rows && job->selected_mask != job->requested_mask) return;

    job->stage = "creating_original_mvp_graph";
    job->create_invoked = 1;
    VOID1(job->output, "importCreatePressed:", NULL);
    job->create_returned = 1;
}

static void handle_native_mvp_stock_import(RbExecCtx *ctx)
{
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *input = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const RbJsonValue *selection = rb_json_get(ctx->params, "selected_row_mask");
    const RbJsonValue *reviewed_sha = rb_json_get(ctx->params, "table_sha256");
    const char *table_sha = rb_json_as_string(reviewed_sha);
    const Class app_class = g_lookup("OTController"), output_class = g_lookup("OTOutputController");
    const Class row_class = g_lookup("OTExchangeElement");
    RbTransrapidImport job = {0};
    RbMvpPreview preview = {&job, 0, 0, rb_json_get(ctx->params, "expected_preview"),
                           rb_json_get(ctx->params, "selected_rows")};
    RbDocSlot *slot;
    HANDLE source_lock = INVALID_HANDLE_VALUE, input_lock = INVALID_HANDLE_VALUE;
    WCHAR cwd[RB_MAX_PATH_LEN], now[RB_MAX_PATH_LEN], input_wide[RB_MAX_PATH_LEN];
    char input_ansi[RB_MAX_PATH_LEN], code[64], error[160], disk_sha[65];
    const WCHAR *separator;
    const char *input_sha = NULL;
    RbJsonBuf *out = &ctx->response;
    size_t dir_size;
    DWORD cwd_size;
    unsigned before_count = 0, after_count = 0, i;
    int verified = 0, cleanup = 0, cwd_preserved = 0, worksheet_disk_unchanged = 0;
    int requested_mask = RB_MVP_SELECT_ALL;

    if (!ctx->params || !valid_sha256_text(source_sha) || !input ||
        !rb_policy_utf8_to_wide_and_ansi(input, input_wide, _countof(input_wide), input_ansi, sizeof(input_ansi),
                                        error, sizeof(error)) || !protim_ascii_path(input_ansi) ||
        strlen(input_ansi) >= MAX_PATH || !live_plain_path(input_wide, 1)) goto invalid;
    if (reviewed_sha) {
        if (ctx->params->count != 6u || selection || !valid_sha256_text(table_sha) || !mvp_reviewed_rows(&preview)) goto invalid;
    } else if (ctx->params->count != 3u + (selection != NULL) || preview.expected_rows || preview.selected_rows ||
               (selection && (!rb_json_as_int(selection, &requested_mask) ||
                              (requested_mask != RB_MVP_SELECT_ALL && requested_mask != RB_MVP_SKIP_SECOND))) ||
               strcmp(source_sha, g_transrapid_diamond_sha256)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    separator = wcsrchr(slot->source_path, L'\\');
    if (!separator || (!reviewed_sha && _wcsicmp(separator + 1, L"Diamond.opentrack"))) goto invalid;
    dir_size = (size_t)(separator + 1 - slot->source_path);
    if (wcslen(input_wide) <= dir_size || _wcsnicmp(input_wide, slot->source_path, dir_size) ||
        _wcsicmp(input_wide + dir_size, L"MVP.txt")) goto invalid;

    job.doc = (Id)slot->doc_ptr;
    job.app = get_controller();
    job.output = SEND0(job.app, "outputController");
    job.path = input_ansi;
    job.requested_mask = (unsigned)requested_mask;
    job.stage = "binding_original_mvp_import";
    job.native_format = -1;
    job.format = output_class ? g_get_ivar(output_class, "actualImportFormat") : NULL;
    job.rows = output_class ? g_get_ivar(output_class, "arrayOfExchangeElements") : NULL;
    job.destination = output_class ? g_get_ivar(output_class, "theDocToImportIn") : NULL;
    cwd_size = GetCurrentDirectoryW(_countof(cwd), cwd);
    __try {
        if (!g_fingerprinted || !cwd_size || cwd_size >= _countof(cwd) || !live_plain_path(cwd, 1) ||
            !legacy_infrastructure_ordinary_editor(job.app) || !legacy_infrastructure_normal_loop() ||
            !observe_exact_class(job.output, output_class) || !slot->retained_worksheet ||
            SEND0(job.app, "currentDocument") != job.doc || CHAR0(job.doc, "isDirty") ||
            rb_policy_active_doc_count(&g_policy) != 1u ||
            !transrapid_import_ivar(job.format, 52, "i") ||
            !transrapid_import_ivar(job.rows, 48, "@\"NSMutableArray\"") ||
            !transrapid_import_ivar(job.destination, 228, "@") ||
            !protim_method(app_class, "importNetworkDataMVP:", "v12@0:4@8", 0x430b58u) ||
            !protim_method(app_class, "lastImportDirectory", "@8@0:4", 0x435974u) ||
            !protim_method(app_class, "setLastImportDirectory:", "v12@0:4@8", 0x435a24u) ||
            !protim_method(output_class, "importNetworkDataInDoc:importFormat:", "v16@0:4@8i12", 0x54a1ccu) ||
            !protim_method(output_class, "importSelectAllPressed:", "v12@0:4@8", 0x549984u) ||
            !protim_method(output_class, "importCreatePressed:", "v12@0:4@8", 0x549bf8u) ||
            !protim_method(output_class, "importCancelPressed:", "v12@0:4@8", 0x549950u) ||
            !protim_method(row_class, "positionString", "@8@0:4", 0x4d92dcu) ||
            !protim_method(row_class, "speed1String", "@8@0:4", 0x4d9698u) ||
            !protim_method(row_class, "gradientString", "@8@0:4", 0x4d9b40u) ||
            !protim_method(row_class, "isStation", "c8@0:4", 0x4d9f94u) ||
            !pref_session_file(slot->source_path, &source_lock, disk_sha) || strcmp(disk_sha, source_sha) ||
            !pref_session_file(input_wide, &input_lock, disk_sha)) __leave;
        if (reviewed_sha) {
            job.stage = "binding_reviewed_mvp_table";
            if (strcmp(disk_sha, table_sha) || !mvp_check_table_file(input_lock, (unsigned)preview.expected_rows->count) ||
                !mvp_selected_spans_valid(&preview)) __leave;
            input_sha = table_sha;
        } else if (strcmp(disk_sha, g_mvp_fixture_sha256) == 0) {
            input_sha = g_mvp_fixture_sha256;
            preview.expected_station_rows = RB_MVP_BASE_STATION_ROWS;
        } else if (requested_mask == RB_MVP_SELECT_ALL && strcmp(disk_sha, g_mvp_terminal_fixture_sha256) == 0) {
            input_sha = g_mvp_terminal_fixture_sha256;
            preview.expected_station_rows = RB_MVP_TERMINAL_STATION_ROWS;
        } else {
            __leave;
        }
        job.stage = "freezing_original_mvp_import_state";
        if (CHAR0(transrapid_export_outlet(job.output, "importPanel", 60), "isVisible")) __leave;
        job.prior_directory = SEND0(SEND0(job.app, "lastImportDirectory"), "retain");
        if (!job.prior_directory) __leave;
        before_count = UINT0(SEND0(job.doc, "graphicArray"), "count");
        if (rb_exception_invoke(mvp_import_original, &preview, NULL) != 1 ||
            !job.create_returned || g_alert_triggered) __leave;

        job.stage = "verifying_original_mvp_graph";
        after_count = UINT0(SEND0(job.doc, "graphicArray"), "count");
        worksheet_disk_unchanged = live_regular_digest(slot->source_path, disk_sha) && !strcmp(disk_sha, source_sha);
        verified = observe_document(slot->source_path) == job.doc && CHAR0(job.doc, "isDirty") &&
            after_count > before_count && worksheet_disk_unchanged;
    } __finally {
        if (job.prior_directory) {
            DWORD size;
            cleanup = rb_exception_invoke(transrapid_import_cleanup, &job, NULL);
            VOID0(job.prior_directory, "release");
            size = GetCurrentDirectoryW(_countof(now), now);
            if (size && size < _countof(now) && wcscmp(cwd, now) && SetCurrentDirectoryW(cwd))
                size = GetCurrentDirectoryW(_countof(now), now);
            cwd_preserved = size && size < _countof(now) && !wcscmp(cwd, now);
        }
        if (input_lock != INVALID_HANDLE_VALUE) CloseHandle(input_lock);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
    }
    if (verified && (cleanup != 1 || !job.directory_preserved || !job.panel_closed || !cwd_preserved)) {
        job.stage = "restoring_original_mvp_import_state";
        verified = 0;
    }
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, verified ? "created" : "create_unverified");
    export_db_put_string(out, "stage", verified ? "original_mvp_create_verified" : job.stage);
    export_db_put_string(out, "open_picker_stage", job.picker.stage);
    export_db_put_string(out, "input_sha256", verified ? input_sha : NULL);
    rb_jbuf_key(out, "native_format", 1); rb_jbuf_int(out, job.native_format);
    rb_jbuf_key(out, "preview_rows", 1); rb_jbuf_uint(out, job.row_count);
    if (reviewed_sha) {
        rb_jbuf_key(out, "selected_rows", 1); rb_jbuf_raw(out, "[");
        for (i = 0; job.create_invoked && i < preview.selected_rows->count; ++i) {
            int row;
            if (i) rb_jbuf_raw(out, ",");
            rb_json_as_int(preview.selected_rows->items[i], &row);
            rb_jbuf_int(out, row);
        }
        rb_jbuf_raw(out, "]");
    } else {
        rb_jbuf_key(out, "selected_row_mask", 1); rb_jbuf_uint(out, job.selected_mask);
    }
    rb_jbuf_key(out, "graphics_before", 1); rb_jbuf_uint(out, before_count);
    rb_jbuf_key(out, "graphics_after", 1); rb_jbuf_uint(out, after_count);
    rb_jbuf_key(out, "native_panel_response_verified", 1); rb_jbuf_bool(out, job.picker.verified);
    rb_jbuf_key(out, "panel_hook_restored", 1); rb_jbuf_bool(out, job.picker.restored);
    rb_jbuf_key(out, "preview_verified", 1); rb_jbuf_bool(out, job.preview_verified);
    if (job.preview_verified) {
        rb_jbuf_key(out, "native_preview", 1); rb_jbuf_raw(out, "[");
        for (i = 0; i < job.row_count; ++i) {
            const char *position = NULL, *speed = NULL, *gradient = NULL;
            int station = 0;
            if (reviewed_sha) {
                const RbJsonValue *row = preview.expected_rows->items[i];
                position = rb_json_as_string(rb_json_get(row, "position"));
                speed = rb_json_as_string(rb_json_get(row, "speed_kmh"));
                gradient = rb_json_as_string(rb_json_get(row, "gradient"));
                rb_json_as_bool(rb_json_get(row, "station"), &station);
            } else {
                position = g_mvp_preview_columns[i].position;
                speed = g_mvp_preview_columns[i].speed;
                gradient = g_mvp_preview_columns[i].gradient;
                station = (preview.observed_station_rows & (1u << i)) != 0;
            }
            if (i) rb_jbuf_raw(out, ",");
            rb_jbuf_raw(out, "{");
            rb_jbuf_key(out, "position", 0); rb_jbuf_str(out, position);
            rb_jbuf_key(out, "speed_kmh", 1); rb_jbuf_str(out, speed);
            rb_jbuf_key(out, "gradient", 1); rb_jbuf_str(out, gradient);
            rb_jbuf_key(out, "station", 1); rb_jbuf_bool(out, station);
            rb_jbuf_raw(out, "}");
        }
        rb_jbuf_raw(out, "]");
    }
    rb_jbuf_key(out, "create_invoked", 1); rb_jbuf_bool(out, job.create_invoked);
    rb_jbuf_key(out, "create_returned", 1); rb_jbuf_bool(out, job.create_returned);
    rb_jbuf_key(out, "worksheet_disk_unchanged", 1); rb_jbuf_bool(out, worksheet_disk_unchanged);
    rb_jbuf_key(out, "import_panel_closed", 1); rb_jbuf_bool(out, job.panel_closed);
    rb_jbuf_key(out, "import_directory_preserved", 1); rb_jbuf_bool(out, job.directory_preserved);
    rb_jbuf_key(out, "process_directory_preserved", 1); rb_jbuf_bool(out, cwd_preserved);
    end_ok_json(out);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use an owned worksheet, adjacent MVP.txt, and the reviewed table digest, preview and row indexes");
}
