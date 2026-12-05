/* Reviewed stock infrastructure imports. Include after native_transrapid_stock_export.inc. */
#define RB_TRANSRAPID_PROFILE_SKIP_BH 29
#define RB_TRANSRAPID_MAX_ROWS 1000u
#define RB_TRANSRAPID_MAX_LINE 1022u
typedef struct {
    const char *action, *input_sha, *complete_stage;
    const WCHAR *input_name;
    unsigned action_va, row_count;
    int format;
    const char *const *positions, *const *forward, *const *reverse;
} RbStockInfrastructureImport;

static const char *const g_transrapid_positions[] = {"0", "650", "750", "905", "1355"};
static const char *const g_transrapid_forward[] = {"AW-left", "AH-left", "NW-left", "SE-left", "AE-left"};
static const char *const g_transrapid_reverse[] = {"AW-right", "AH-right", "NW-right", "SE-right", "AE-right"};
static const RbStockInfrastructureImport g_transrapid_import = {
    "importNetworkDataTransrapid:", "ad00b577ce1b3af42269303669a17b42f6a33cc63e4483f3ca9291ab0461aa9f",
    "original_transrapid_create_verified", L"Transrapid.txt", 0x430c68u, _countof(g_transrapid_positions), 7,
    g_transrapid_positions, g_transrapid_forward, g_transrapid_reverse
};

static const char *const g_transrapid_profile_forward[] = {"BW-left", "BH-left", "SW-left", "NE-left", "BE-left"};
static const char *const g_transrapid_profile_reverse[] = {"BW-right", "BH-right", "SW-right", "NE-right", "BE-right"};
static const RbStockInfrastructureImport g_transrapid_profile_import = {
    "importNetworkDataTransrapid:", "0b59fe01c819e7db9bd3538f24b341bf88d2f3235c41c8d1fe06c9c3b2aaf8cf",
    "original_transrapid_profile_create_verified", L"TransrapidProfile.txt", 0x430c68u,
    _countof(g_transrapid_positions), 7, g_transrapid_positions,
    g_transrapid_profile_forward, g_transrapid_profile_reverse
};

static const RbStockInfrastructureImport g_transrapid_reviewed_import = {
    "importNetworkDataTransrapid:", NULL, "original_transrapid_create_verified", L"Transrapid.txt", 0x430c68u,
    0, 7, NULL, NULL, NULL
};

static const char *const g_banverket_positions[] = {"0", "450", "950", "1550"};
static const char *const g_banverket_names[] = {"BV-A", "BV-B", "BV-C", "BV-D"};
static const RbStockInfrastructureImport g_banverket_import = {
    "importNetworkDataBanverket:", "db32de35364d98a580e5cf3b11f446dc899f3b4587f9fefb8dc0138f71ef00b1",
    "original_banverket_create_verified", L"Banverket.txt", 0x430c24u, _countof(g_banverket_positions), 6,
    g_banverket_positions, g_banverket_names, NULL
};

static const RbStockInfrastructureImport g_banverket_reviewed_import = {
    "importNetworkDataBanverket:", NULL, "original_banverket_create_verified", L"Banverket.txt", 0x430c24u,
    0, 6, NULL, NULL, NULL
};

static const char *const g_banverket_special_signals[][2] = {
    {"Speed Restriction Startsig.", "Balise / Beacon"},
    {"Main Signal 2 Aspect  - Exit Signal (virtual)", "Power On Signal"},
    {"", ""},
    {"", ""}
};
static const RbStockInfrastructureImport g_banverket_special_signals_import = {
    "importNetworkDataBanverket:", "78c05abd06b76d821c8f4b13eaeca6991904c024930b2d9ea1f96056e7e8f10f",
    "original_banverket_special_signals_verified", L"BanverketSpecialSignals71.txt", 0x430c24u,
    _countof(g_banverket_special_signals), 6, g_banverket_positions, g_banverket_names, NULL
};

static const char *const g_banverket_published_positions[] = {"7", "8", "186", "187"};
static const char *const g_banverket_published_names[] = {"INF 21", "BI", "BI", "UBL N2"};
static const RbStockInfrastructureImport g_banverket_published_import = {
    "importNetworkDataBanverket:", "31deb07465fe946a3e902025e2cc953d8829bb936323192085ddf1a08668f0ec",
    "original_banverket_published_preview_verified", L"PublishedPreview71.txt", 0x430c24u,
    _countof(g_banverket_published_positions), 6, g_banverket_published_positions,
    g_banverket_published_names, NULL
};

static const char *const g_banverket_published_extended_positions[] = {
    "7", "8", "186", "187", "339", "3290", "3824", "4290", "5124", "5264", "5265", "5266", "5290"
};
/* Format 6 reads each row via NSString.stringWithCString:, also used by make_nsstring_ansi. */
static const char *const g_banverket_published_extended_names[] = {
    "INF 21", "BI", "BI", "UBL N2", "Dv\xe4" "rgsi 121", "KM38", "S200 B170 A1",
    "KM39", "Lut", "BI", "INF 21 UBL N2", "BI", "KM40"
};
static const RbStockInfrastructureImport g_banverket_published_extended_import = {
    "importNetworkDataBanverket:", "6b3cc5ef5bcb18b07f4b7e5aaf08a70aea6d469c6b34ac9db037c10f125c16e3",
    "original_banverket_published_extended_preview_verified", L"PublishedPreview71Extended.txt", 0x430c24u,
    _countof(g_banverket_published_extended_positions), 6, g_banverket_published_extended_positions,
    g_banverket_published_extended_names, NULL
};

typedef struct {
    Id app, output, doc, panel, prior_directory;
    const RbStockInfrastructureImport *spec;
    const Ivar *format, *rows, *destination;
    const char *path, *stage;
    const RbJsonValue *expected_rows, *selected_rows;
    RbOttOpenReceipt picker;
    unsigned row_count, requested_mask, selected_mask;
    int native_format, preview_verified, create_invoked, create_returned, panel_closed, directory_preserved;
} RbTransrapidImport;

static int etc_check_table_file(HANDLE file, unsigned expected_rows);

static int infrastructure_printable_cp1252(unsigned char ch)
{
    return ch >= 32u && ch != 0x7fu && ch != 0x81u && ch != 0x8du &&
        ch != 0x8fu && ch != 0x90u && ch != 0x9du;
}

static int infrastructure_decimal_field(const char *begin, const char *end, int signed_value,
                                         int integer, double limit, double *value)
{
    const char *p = begin;
    double magnitude = 0.0, place = 0.1;
    int negative = 0;
    if (p == end || end - p > 24) return 0;
    if (signed_value && *p == '-') {
        negative = 1;
        ++p;
    }
    if (p == end || *p < '0' || *p > '9') return 0;
    while (p < end && *p >= '0' && *p <= '9') magnitude = magnitude * 10.0 + (*p++ - '0');
    if (!integer && p < end && *p == '.') {
        ++p;
        if (p == end) return 0;
        while (p < end && *p >= '0' && *p <= '9') {
            magnitude += (*p++ - '0') * place;
            place *= 0.1;
        }
    }
    if (p != end || magnitude > limit) return 0;
    *value = negative ? -magnitude : magnitude;
    return 1;
}

static int infrastructure_decimal_comma_field(const char *begin, const char *end, double limit, double *value)
{
    char normalized[24];
    size_t i, length = (size_t)(end - begin);
    if (length > sizeof(normalized)) return 0;
    for (i = 0; i < length; ++i) normalized[i] = begin[i] == ',' ? '.' : begin[i];
    return infrastructure_decimal_field(normalized, normalized + length, 1, 0, limit, value);
}

static int infrastructure_reviewed_selection(const RbJsonValue *selected, size_t count)
{
    size_t i;
    int previous = -1;
    if (!selected || selected->type != RB_JSON_ARRAY || selected->count < 2 || selected->count > count) return 0;
    for (i = 0; i < selected->count; ++i) {
        int row;
        if (!rb_json_as_int(selected->items[i], &row) || row <= previous || (size_t)row >= count) return 0;
        previous = row;
    }
    return 1;
}

/* Format 7 passes source lines to an old fixed-buffer reader. Validate each locked line first. */
static int transrapid_check_line(const char *line, const char *end, double *position)
{
    unsigned col;
    for (col = 0; col < 13; ++col) {
        const char *start = line;
        double value;
        while (line < end && *line != '\t') {
            if (!infrastructure_printable_cp1252((unsigned char)*line++)) return 0;
        }
        if ((col == 12) != (line == end)) return 0;
        if (col == 0 && !infrastructure_decimal_comma_field(start, line, 10000000.0, position)) return 0;
        if (start != line) {
            if ((col == 3 || col == 4 || col == 8) &&
                !infrastructure_decimal_comma_field(start, line, 10000000.0, &value)) return 0;
            if (col == 5 || col == 6) {
                const char *decimal = start;
                while (decimal != line && *decimal != '.' && *decimal != ',') ++decimal;
                if (decimal - start > 4 || line - decimal > 10 ||
                    !infrastructure_decimal_comma_field(start, line, 1000.0, &value) || value < 1.0) return 0;
            }
            if (col == 7 && !infrastructure_decimal_comma_field(start, line, 1000.0, &value)) return 0;
        }
        if (line != end) ++line;
    }
    return 1;
}

static int transrapid_check_table_file(HANDLE file, const RbTransrapidImport *job)
{
    DWORD size = GetFileSize(file, NULL), count;
    char *bytes;
    const char *cursor, *end;
    size_t rows = 0, selected = 0;
    int valid = 0, next_selected;
    double previous_selected = 0.0;

    if (size == 0 || size > RB_TRANSRAPID_MAX_ROWS * (RB_TRANSRAPID_MAX_LINE + 2u)) return 0;
    bytes = malloc(size);
    if (!bytes) return 0;
    if (!ReadFile(file, bytes, size, &count, NULL) || count != size) goto done;
    if (!rb_json_as_int(job->selected_rows->items[0], &next_selected)) goto done;
    cursor = bytes;
    end = bytes + size;
    while (cursor < end) {
        const char *line = cursor;
        double position;
        while (cursor < end && *cursor != '\r' && cursor - line <= RB_TRANSRAPID_MAX_LINE) ++cursor;
        if (end - cursor < 2 || cursor - line > RB_TRANSRAPID_MAX_LINE || cursor[1] != '\n' ||
            rows >= job->expected_rows->count || !transrapid_check_line(line, cursor, &position)) goto done;
        /* Stock keeps preview order; enforce a positive rounded span only on selected pairs. */
        if (next_selected == (int)rows) {
            float span = (float)fabs(position - previous_selected);
            if (selected && span < 0.5f) goto done;
            previous_selected = position;
            ++selected;
            if (selected == job->selected_rows->count) next_selected = -1;
            else if (!rb_json_as_int(job->selected_rows->items[selected], &next_selected)) goto done;
        }
        cursor += 2;
        ++rows;
    }
    valid = rows == job->expected_rows->count && selected == job->selected_rows->count;
done:
    free(bytes);
    return valid;
}

static int infrastructure_preview_cp1252(const char *text, char *ansi, int capacity)
{
    WCHAR wide[RB_TRANSRAPID_MAX_LINE + 1u];
    BOOL lossy = FALSE;
    if (!text || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, wide, _countof(wide))) return 0;
    return WideCharToMultiByte(1252, WC_NO_BEST_FIT_CHARS, wide, -1, ansi, capacity, NULL, &lossy) != 0 && !lossy;
}

#include "native_banverket_reviewed_input.inc"

static int transrapid_reviewed_rows(const RbTransrapidImport *job)
{
    size_t i;
    int etc = job->spec->format == 4;
    double previous_distance = 0.0, previous_selected_distance = 0.0;
    unsigned selected_count = 0;
    int next_selected = -1;
    if (!job->expected_rows || job->expected_rows->type != RB_JSON_ARRAY ||
        job->expected_rows->count < 2 || job->expected_rows->count > RB_TRANSRAPID_MAX_ROWS ||
        !infrastructure_reviewed_selection(job->selected_rows, job->expected_rows->count)) return 0;
    if (job->spec == &g_banverket_reviewed_import) {
        for (i = 0; i < job->expected_rows->count; ++i) {
            if (!banverket_reviewed_row(job->expected_rows->items[i])) return 0;
        }
        return 1;
    }
    if (etc && !rb_json_as_int(job->selected_rows->items[0], &next_selected)) return 0;
    for (i = 0; i < job->expected_rows->count; ++i) {
        const RbJsonValue *row = job->expected_rows->items[i];
        const char *position = rb_json_as_string(rb_json_get(row, "position"));
        const char *forward = rb_json_as_string(rb_json_get(row, "forward"));
        const char *reverse = rb_json_as_string(rb_json_get(row, "reverse"));
        char ansi[RB_TRANSRAPID_MAX_LINE + 1u];
        double value;
        if (!row || row->type != RB_JSON_OBJECT || row->count != (etc ? 4u : 3u) || !position ||
            !infrastructure_decimal_comma_field(position, position + strlen(position), 10000000.0, &value) ||
            !infrastructure_preview_cp1252(forward, ansi, sizeof(ansi)) || !infrastructure_preview_cp1252(reverse, ansi, sizeof(ansi))) return 0;
        if (etc) {
            const char *distance = rb_json_as_string(rb_json_get(row, "distance"));
            if (*reverse || !distance ||
                !infrastructure_decimal_comma_field(distance, distance + strlen(distance), 10000000.0, &value) ||
                (i && value <= previous_distance)) return 0;
            previous_distance = value;
            if (next_selected == (int)i) {
                float span = (float)((value - previous_selected_distance) * 1000.0);
                if (selected_count && (span < 0.5f || (double)span + 0.5 >= (double)INT_MAX + 1.0)) return 0;
                previous_selected_distance = value;
                if (++selected_count == job->selected_rows->count) next_selected = -1;
                else if (!rb_json_as_int(job->selected_rows->items[selected_count], &next_selected)) return 0;
            }
        }
    }
    return 1;
}

static Id transrapid_import_object(Id owner, const Ivar *ivar)
{
    Id value = NULL;
    memcpy(&value, (const BYTE *)owner + ivar->offset, sizeof(value));
    return value;
}

static int transrapid_import_ivar(const Ivar *ivar, int offset, const char *types)
{
    return ivar && ivar->offset == offset && ivar->types && !strcmp(ivar->types, types);
}

static int transrapid_import_rows(RbTransrapidImport *job, Id table)
{
    const RbStockInfrastructureImport *spec = job->spec;
    const Class row_class = g_lookup("OTExchangeElement");
    Id rows = transrapid_import_object(job->output, job->rows);
    unsigned i;
    job->row_count = UINT0(rows, "count");
    if (job->row_count != (job->expected_rows ? job->expected_rows->count : spec->row_count) ||
        UINT0(table, "numberOfRows") != job->row_count) return 0;
    for (i = 0; i < job->row_count; ++i) {
        Id row = AT(rows, i);
        const char *position, *forward, *reverse, *distance = NULL;
        char forward_ansi[RB_TRANSRAPID_MAX_LINE + 1u], reverse_ansi[RB_TRANSRAPID_MAX_LINE + 1u];
        if (spec == &g_banverket_reviewed_import) {
            if (!observe_exact_class(row, row_class) || !banverket_original_row(row, job->expected_rows->items[i])) return 0;
            continue;
        }
        if (job->expected_rows) {
            const RbJsonValue *expected = job->expected_rows->items[i];
            position = rb_json_as_string(rb_json_get(expected, "position"));
            if (spec->format == 4) distance = rb_json_as_string(rb_json_get(expected, "distance"));
            if (!infrastructure_preview_cp1252(rb_json_as_string(rb_json_get(expected, "forward")), forward_ansi, sizeof(forward_ansi)) ||
                !infrastructure_preview_cp1252(rb_json_as_string(rb_json_get(expected, "reverse")), reverse_ansi, sizeof(reverse_ansi))) return 0;
            forward = forward_ansi;
            reverse = reverse_ansi;
        } else {
            position = spec->positions[i];
            forward = spec->forward[i];
            reverse = spec->reverse ? spec->reverse[i] : NULL;
        }
        if (!observe_exact_class(row, row_class) ||
            !CHAR1(SEND0(row, "positionString"), "isEqualToString:", make_nsstring_ansi(position)) ||
            !CHAR1(SEND0(row, "vertexNameString"), "isEqualToString:", make_nsstring_ansi(forward)) ||
            (distance && !CHAR1(SEND0(row, "distanceString"), "isEqualToString:", make_nsstring_ansi(distance))) ||
            (reverse && !CHAR1(SEND0(row, "vertexNameReverseString"), "isEqualToString:", make_nsstring_ansi(reverse)))) return 0;
        if (spec == &g_banverket_special_signals_import &&
            (!CHAR1(SEND0(row, "signalNameString"), "isEqualToString:",
                    make_nsstring_ansi(g_banverket_special_signals[i][0])) ||
             !CHAR1(SEND0(row, "signalNameReverseString"), "isEqualToString:",
                    make_nsstring_ansi(g_banverket_special_signals[i][1])))) return 0;
    }
    return 1;
}

static void transrapid_import_stock(void *raw)
{
    RbTransrapidImport *job = raw;
    Id table, selected;
    unsigned row, count, i;
    int returned;

    job->stage = "opening_original_infrastructure_file";
    returned = reviewed_native_open_picker(job->app, job->spec->action, NULL, job->path, 1, &job->picker);
    job->panel = transrapid_export_outlet(job->output, "importPanel", 60);
    memcpy(&job->native_format, (const BYTE *)job->output + job->format->offset, sizeof(job->native_format));
    if (!returned || !job->picker.verified || !job->picker.accepted || !job->picker.file_ok || g_alert_triggered) return;

    job->stage = "reading_original_infrastructure_preview";
    table = transrapid_export_outlet(job->output, "importTableView", 64);
    if (job->native_format != job->spec->format || !job->panel || !CHAR0(job->panel, "isVisible") ||
        !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != job->panel ||
        transrapid_import_object(job->output, job->destination) != job->doc ||
        CHAR0(job->doc, "isDirty") || !transrapid_import_rows(job, table)) return;
    job->preview_verified = 1;

    job->stage = "selecting_original_infrastructure_rows";
    if (job->selected_rows ? job->selected_rows->count == job->row_count :
        job->requested_mask == (1u << job->row_count) - 1u) {
        VOID1(job->output, "importSelectAllPressed:", NULL);
    } else {
        signed char extend = 0;
        Sel select_row = SEL("selectRow:byExtendingSelection:");
        if (!CHAR1(table, "respondsToSelector:", select_row)) return;
        for (i = 0; i < (job->selected_rows ? job->selected_rows->count : job->row_count); ++i) {
            int index = (int)i;
            if (job->selected_rows) {
                if (!rb_json_as_int(job->selected_rows->items[i], &index)) return;
            } else if (!(job->requested_mask & (1u << i))) continue;
            ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(table, select_row, index, extend);
            extend = 1;
        }
    }
    selected = SEND0(SEND0(table, "selectedRowEnumerator"), "allObjects");
    count = UINT0(selected, "count");
    if (count < 2u || count > job->row_count || (job->selected_rows && count != job->selected_rows->count) || g_alert_triggered) return;
    for (i = 0; i < count; ++i) {
        row = UINT0(AT(selected, i), "intValue");
        if (row >= job->row_count || (i && row <= UINT0(AT(selected, i - 1u), "intValue"))) return;
        if (job->selected_rows) {
            int index;
            if (!rb_json_as_int(job->selected_rows->items[i], &index) || row != (unsigned)index) return;
        } else {
            job->selected_mask |= 1u << row;
        }
    }
    if (!job->selected_rows && job->selected_mask != job->requested_mask) return;

    job->stage = "creating_native_infrastructure_graph";
    job->create_invoked = 1;
    VOID1(job->output, "importCreatePressed:", NULL);
    job->create_returned = 1;
}

static void transrapid_import_cleanup(void *raw)
{
    RbTransrapidImport *job = raw;
    Id directory;
    if (!legacy_infrastructure_normal_loop()) return;
    if (job->panel && CHAR0(job->panel, "isVisible"))
        VOID1(job->output, "importCancelPressed:", NULL);
    job->panel_closed = !job->panel || !CHAR0(job->panel, "isVisible");
    directory = SEND0(job->app, "lastImportDirectory");
    if (!directory || !CHAR1(directory, "isEqualToString:", job->prior_directory))
        VOID1(job->app, "setLastImportDirectory:", job->prior_directory);
    directory = SEND0(job->app, "lastImportDirectory");
    job->directory_preserved = directory && CHAR1(directory, "isEqualToString:", job->prior_directory);
}

static void handle_reviewed_stock_infrastructure_import(RbExecCtx *ctx, const RbStockInfrastructureImport *spec,
                                                         unsigned requested_mask)
{
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *input = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    int reviewed = !spec->input_sha, reviewed_etc = reviewed && spec->format == 4;
    int reviewed_banverket = spec == &g_banverket_reviewed_import;
    const char *input_sha = reviewed ? rb_json_as_string(rb_json_get(ctx->params, "table_sha256")) : spec->input_sha;
    const Class output_class = g_lookup("OTOutputController"), app_class = g_lookup("OTController");
    const Class row_class = g_lookup("OTExchangeElement");
    RbTransrapidImport job = {0};
    RbDocSlot *slot;
    HANDLE source_lock = INVALID_HANDLE_VALUE, input_lock = INVALID_HANDLE_VALUE;
    WCHAR cwd[RB_MAX_PATH_LEN], now[RB_MAX_PATH_LEN], input_wide[RB_MAX_PATH_LEN];
    char input_ansi[RB_MAX_PATH_LEN], code[64], error[160], disk_sha[65];
    const WCHAR *separator;
    size_t dir_size;
    DWORD cwd_size;
    unsigned before_count = 0, after_count = 0;
    size_t i;
    int invocation = 0, verified = 0, cleanup = 0, cwd_preserved = 0, worksheet_disk_unchanged = 0;

    if (!ctx->params || ctx->params->count != (reviewed ? 6u : 3u + (requested_mask != 0u)) ||
        !valid_sha256_text(source_sha) || (!reviewed && strcmp(source_sha, g_transrapid_diamond_sha256)) || !input ||
        !rb_policy_utf8_to_wide_and_ansi(input, input_wide, _countof(input_wide), input_ansi, sizeof(input_ansi),
                                        error, sizeof(error)) || !protim_ascii_path(input_ansi) ||
        strlen(input_ansi) >= MAX_PATH || !live_plain_path(input_wide, 1)) goto invalid;
    job.spec = spec;
    if (reviewed) {
        job.expected_rows = rb_json_get(ctx->params, "expected_preview");
        job.selected_rows = rb_json_get(ctx->params, "selected_rows");
        if (!valid_sha256_text(input_sha) || !transrapid_reviewed_rows(&job)) goto invalid;
    } else {
        if (spec->row_count < 2u || spec->row_count >= sizeof(job.requested_mask) * CHAR_BIT ||
            (requested_mask >> spec->row_count) ||
            (requested_mask && !(requested_mask & (requested_mask - 1u)))) goto invalid;
        job.requested_mask = requested_mask ? requested_mask : (1u << spec->row_count) - 1u;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    separator = wcsrchr(slot->source_path, L'\\');
    if (!separator || (!reviewed && _wcsicmp(separator + 1, L"Diamond.opentrack"))) goto invalid;
    dir_size = (size_t)(separator + 1 - slot->source_path);
    if (wcslen(input_wide) <= dir_size || _wcsnicmp(input_wide, slot->source_path, dir_size) ||
        _wcsicmp(input_wide + dir_size, spec->input_name)) goto invalid;

    job.doc = (Id)slot->doc_ptr;
    job.app = get_controller();
    job.output = SEND0(job.app, "outputController");
    job.path = input_ansi;
    job.stage = "binding_original_infrastructure_import";
    job.native_format = -1;
    job.format = output_class ? g_get_ivar(output_class, "actualImportFormat") : NULL;
    job.rows = output_class ? g_get_ivar(output_class, "arrayOfExchangeElements") : NULL;
    job.destination = output_class ? g_get_ivar(output_class, "theDocToImportIn") : NULL;
    cwd_size = GetCurrentDirectoryW(_countof(cwd), cwd);
    __try {
        if (!g_fingerprinted || !cwd_size || cwd_size >= _countof(cwd) || !legacy_infrastructure_ordinary_editor(job.app) ||
            !legacy_infrastructure_normal_loop() || !observe_exact_class(job.output, output_class) ||
            !slot->retained_worksheet || SEND0(job.app, "currentDocument") != job.doc || CHAR0(job.doc, "isDirty") ||
            rb_policy_active_doc_count(&g_policy) != 1u ||
            !transrapid_import_ivar(job.format, 52, "i") ||
            !transrapid_import_ivar(job.rows, 48, "@\"NSMutableArray\"") ||
            !transrapid_import_ivar(job.destination, 228, "@") ||
            !protim_method(app_class, spec->action, "v12@0:4@8", spec->action_va) ||
            !protim_method(app_class, "lastImportDirectory", "@8@0:4", 0x435974u) ||
            !protim_method(app_class, "setLastImportDirectory:", "v12@0:4@8", 0x435a24u) ||
            !protim_method(output_class, "importNetworkDataInDoc:importFormat:", "v16@0:4@8i12", 0x54a1ccu) ||
            !protim_method(output_class, "importSelectAllPressed:", "v12@0:4@8", 0x549984u) ||
            !protim_method(output_class, "importCreatePressed:", "v12@0:4@8", 0x549bf8u) ||
            !protim_method(output_class, "importCancelPressed:", "v12@0:4@8", 0x549950u) ||
            !protim_method(row_class, "positionString", "@8@0:4", 0x4d92dcu) ||
            !protim_method(row_class, "vertexNameString", "@8@0:4", 0x4d9fecu) ||
            (spec == &g_banverket_special_signals_import &&
             (!protim_method(row_class, "signalNameString", "@8@0:4", 0x4d9ee0u) ||
              !protim_method(row_class, "signalNameReverseString", "@8@0:4", 0x4d9f1cu))) ||
            (reviewed_banverket && !banverket_preview_methods(row_class)) ||
            (((reviewed && !reviewed_banverket) || spec->reverse) &&
             !protim_method(row_class, "vertexNameReverseString", "@8@0:4", 0x4da028u)) ||
            (reviewed_etc && !protim_method(row_class, "distanceString", "@8@0:4", 0x4d93ccu)) ||
            !pref_session_file(slot->source_path, &source_lock, disk_sha) || strcmp(disk_sha, source_sha) ||
            !pref_session_file(input_wide, &input_lock, disk_sha)) __leave;
        if (reviewed) job.stage = reviewed_etc ? "binding_reviewed_etc_table" :
            reviewed_banverket ? "binding_reviewed_banverket_table" : "binding_reviewed_transrapid_table";
        if (strcmp(disk_sha, input_sha) ||
            (reviewed_etc && !etc_check_table_file(input_lock, (unsigned)job.expected_rows->count)) ||
            (reviewed_banverket && !banverket_check_table_file(input_lock, &job)) ||
            (reviewed && !reviewed_etc && !reviewed_banverket && !transrapid_check_table_file(input_lock, &job))) __leave;
        job.stage = "freezing_original_infrastructure_import_state";
        if (CHAR0(transrapid_export_outlet(job.output, "importPanel", 60), "isVisible")) __leave;
        job.prior_directory = SEND0(SEND0(job.app, "lastImportDirectory"), "retain");
        if (!job.prior_directory) __leave;
        before_count = UINT0(SEND0(job.doc, "graphicArray"), "count");
        invocation = rb_exception_invoke(transrapid_import_stock, &job, NULL);
        if (invocation != 1 || !job.create_returned || g_alert_triggered) __leave;
        job.stage = "verifying_native_infrastructure_graph";
        after_count = UINT0(SEND0(job.doc, "graphicArray"), "count");
        worksheet_disk_unchanged = live_regular_digest(slot->source_path, disk_sha) && !strcmp(disk_sha, source_sha);
        verified = observe_document(slot->source_path) == job.doc && CHAR0(job.doc, "isDirty") &&
            after_count > before_count && worksheet_disk_unchanged;
    } __finally {
        if (job.prior_directory) {
            cleanup = rb_exception_invoke(transrapid_import_cleanup, &job, NULL);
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
    }
    if (verified && (cleanup != 1 || !job.directory_preserved || !job.panel_closed || !cwd_preserved)) {
        job.stage = "restoring_original_infrastructure_import_state";
        verified = 0;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, verified ? "created" : "create_unverified");
    export_db_put_string(&ctx->response, "stage", verified ? spec->complete_stage : job.stage);
    export_db_put_string(&ctx->response, "open_picker_stage", job.picker.stage);
    export_db_put_string(&ctx->response, "input_sha256", verified ? input_sha : NULL);
    rb_jbuf_key(&ctx->response, "native_format", 1); rb_jbuf_int(&ctx->response, job.native_format);
    rb_jbuf_key(&ctx->response, "preview_rows", 1); rb_jbuf_uint(&ctx->response, job.row_count);
    if (reviewed) {
        RbJsonBuf *out = &ctx->response;
        rb_jbuf_key(out, "selected_rows", 1); rb_jbuf_raw(out, "[");
        for (i = 0; job.create_invoked && i < job.selected_rows->count; ++i) {
            int row = 0;
            if (i) rb_jbuf_raw(out, ",");
            rb_json_as_int(job.selected_rows->items[i], &row);
            rb_jbuf_int(out, row);
        }
        rb_jbuf_raw(out, "]");
        if (job.preview_verified) {
            rb_jbuf_key(out, "native_preview", 1); rb_jbuf_raw(out, "[");
            for (i = 0; i < job.expected_rows->count; ++i) {
                const RbJsonValue *row = job.expected_rows->items[i];
                if (i) rb_jbuf_raw(out, ",");
                rb_jbuf_raw(out, "{");
                if (reviewed_banverket) {
                    size_t j;
                    for (j = 0; j < _countof(g_banverket_preview_fields); ++j) {
                        const char *key = g_banverket_preview_fields[j].key;
                        rb_jbuf_key(out, key, j != 0);
                        rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, key)));
                    }
                    rb_jbuf_raw(out, "}");
                    continue;
                }
                rb_jbuf_key(out, "position", 0); rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, "position")));
                if (reviewed_etc) {
                    rb_jbuf_key(out, "distance", 1); rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, "distance")));
                }
                rb_jbuf_key(out, "forward", 1); rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, "forward")));
                rb_jbuf_key(out, "reverse", 1); rb_jbuf_str(out, rb_json_as_string(rb_json_get(row, "reverse")));
                rb_jbuf_raw(out, "}");
            }
            rb_jbuf_raw(out, "]");
        }
    } else {
        rb_jbuf_key(&ctx->response, "selected_row_mask", 1); rb_jbuf_uint(&ctx->response, job.selected_mask);
    }
    rb_jbuf_key(&ctx->response, "graphics_before", 1); rb_jbuf_uint(&ctx->response, before_count);
    rb_jbuf_key(&ctx->response, "graphics_after", 1); rb_jbuf_uint(&ctx->response, after_count);
    rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1); rb_jbuf_bool(&ctx->response, job.picker.verified);
    rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, job.picker.restored);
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
                     reviewed_etc ? "Use an owned worksheet, adjacent ETC.txt, and the reviewed table digest, preview and row indexes" :
                     reviewed_banverket ? "Use an owned worksheet, adjacent Banverket.txt, and the reviewed table digest, preview and row indexes" :
                     reviewed ? "Use an owned worksheet, adjacent Transrapid.txt, and the reviewed table digest, preview and row indexes" :
                     "Use the reviewed Diamond worksheet and its adjacent reviewed infrastructure input");
}

static void handle_native_transrapid_stock_import(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const RbJsonValue *selection = rb_json_get(ctx->params, "selected_row_mask");
    const char *leaf = path ? strrchr(path, '\\') : NULL;
    const char *slash = path ? strrchr(path, '/') : NULL;
    const RbStockInfrastructureImport *spec;
    int requested_mask = 0;
    if (rb_json_get(ctx->params, "table_sha256")) {
        handle_reviewed_stock_infrastructure_import(ctx, &g_transrapid_reviewed_import, 0);
        return;
    }
    if (slash && (!leaf || slash > leaf)) leaf = slash;
    spec = leaf && !_stricmp(leaf + 1, "TransrapidProfile.txt") ? &g_transrapid_profile_import : &g_transrapid_import;
    if (selection && (spec != &g_transrapid_profile_import || !rb_json_as_int(selection, &requested_mask) ||
                      requested_mask != RB_TRANSRAPID_PROFILE_SKIP_BH)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use the default selection or the reviewed IT-B profile selection");
        return;
    }
    handle_reviewed_stock_infrastructure_import(ctx, spec, (unsigned)requested_mask);
}

static void handle_native_banverket_stock_import(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const RbJsonValue *selection = rb_json_get(ctx->params, "selected_row_mask");
    const char *leaf = path ? strrchr(path, '\\') : NULL;
    const char *slash = path ? strrchr(path, '/') : NULL;
    const RbStockInfrastructureImport *spec = &g_banverket_import;
    int requested_mask = 0;
    if (rb_json_get(ctx->params, "table_sha256")) {
        handle_reviewed_stock_infrastructure_import(ctx, &g_banverket_reviewed_import, 0);
        return;
    }
    if (selection && (!rb_json_as_int(selection, &requested_mask) || requested_mask <= 0)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use a positive selection mask");
        return;
    }
    if (slash && (!leaf || slash > leaf)) leaf = slash;
    if (leaf && !_stricmp(leaf + 1, "BanverketSpecialSignals71.txt")) spec = &g_banverket_special_signals_import;
    if (leaf && !_stricmp(leaf + 1, "PublishedPreview71.txt")) spec = &g_banverket_published_import;
    if (leaf && !_stricmp(leaf + 1, "PublishedPreview71Extended.txt")) spec = &g_banverket_published_extended_import;
    handle_reviewed_stock_infrastructure_import(ctx, spec, (unsigned)requested_mask);
}
