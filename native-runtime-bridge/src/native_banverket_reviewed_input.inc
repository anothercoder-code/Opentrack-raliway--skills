/* Reviewed format 6 input. Include after the shared infrastructure validators. */
#define RB_BANVERKET_MAX_LABEL 128u
#define RB_BANVERKET_MAX_TUNNEL 32u
#define RB_BANVERKET_POSITION_LIMIT 10000000.0

typedef struct {
    const char *key, *selector;
    unsigned va;
    int ascii;
} RbBanverketPreviewField;

static const RbBanverketPreviewField g_banverket_preview_fields[] = {
    {"position", "positionString", 0x4d92dcu, 1},
    {"forward", "vertexNameString", 0x4d9fecu, 0},
    {"signal_forward", "signalNameString", 0x4d9ee0u, 1},
    {"signal_reverse", "signalNameReverseString", 0x4d9f1cu, 1},
    {"station", "stationNameString", 0x4d9f58u, 0},
};

static int banverket_text(const char *begin, const char *end, size_t limit, int ascii)
{
    if ((size_t)(end - begin) > limit) return 0;
    while (begin < end) {
        unsigned char code = (unsigned char)*begin++;
        if (code < 32u || code == 0x7fu || (ascii && code >= 0x80u) ||
            code == 0x81u || code == 0x8du || code == 0x8fu || code == 0x90u || code == 0x9du) return 0;
    }
    return 1;
}

static int banverket_named_tunnel(const char *begin, const char *end)
{
    static const char *const names[] = {
        "no tunnel", "tunnel single smooth", "tunnel double smooth", "tunnel single rough", "tunnel double rough",
        "tunnel single, smooth", "tunnel double, smooth", "tunnel single, rough", "tunnel double, rough",
    };
    size_t i, length = (size_t)(end - begin);
    for (i = 0u; i < _countof(names); ++i) {
        if (length == strlen(names[i]) && !_strnicmp(begin, names[i], length)) return 1;
    }
    return 0;
}

static int banverket_check_line(const char *cursor, const char *end, double *position)
{
    unsigned column;
    for (column = 0u; column < 17u; ++column) {
        const char *start = cursor;
        double value;
        while (cursor < end && *cursor != '\t') ++cursor;
        if ((column == 16u) != (cursor == end)) return 0;
        if (column == 0u) {
            if (!infrastructure_decimal_comma_field(start, cursor, RB_BANVERKET_POSITION_LIMIT, position)) return 0;
        } else if (start != cursor) {
            if (column == 1u || column >= 14u) {
                if (!banverket_text(start, cursor, RB_BANVERKET_MAX_LABEL, column == 14u || column == 15u)) return 0;
            } else if (column == 13u) {
                if (!banverket_text(start, cursor, RB_BANVERKET_MAX_TUNNEL, 1) ||
                    (!banverket_named_tunnel(start, cursor) &&
                     (!infrastructure_decimal_comma_field(start, cursor, 1000.0, &value) || value < 0.0))) return 0;
            } else {
                double limit = (column == 3u || column == 4u) ? 16777216.0 : RB_BANVERKET_POSITION_LIMIT;
                if (column >= 5u && column <= 11u) limit = 1000.0;
                if (!infrastructure_decimal_comma_field(start, cursor, limit, &value) ||
                    (column >= 5u && column <= 10u && value < 0.0)) return 0;
            }
        }
        if (cursor != end) ++cursor;
    }
    return 1;
}

static int banverket_check_table_file(HANDLE file, const RbTransrapidImport *job)
{
    DWORD size = GetFileSize(file, NULL), count;
    char *bytes;
    const char *cursor, *end;
    size_t rows = 0u, selected = 0u;
    int valid = 0, has_track = 0, next_selected;
    double previous_position = 0.0;
    if (size == 0u || size > RB_TRANSRAPID_MAX_ROWS * (RB_TRANSRAPID_MAX_LINE + 2u)) return 0;
    bytes = malloc(size);
    if (!bytes) return 0;
    if (!ReadFile(file, bytes, size, &count, NULL) || count != size ||
        !rb_json_as_int(job->selected_rows->items[0], &next_selected)) goto done;
    cursor = bytes;
    end = bytes + size;
    while (cursor < end) {
        const char *line = cursor;
        double position;
        while (cursor < end && *cursor != '\r' && cursor - line <= RB_TRANSRAPID_MAX_LINE) ++cursor;
        if (end - cursor < 2 || cursor - line > RB_TRANSRAPID_MAX_LINE || cursor[1] != '\n' ||
            rows >= job->expected_rows->count || !banverket_check_line(line, cursor, &position)) goto done;
        if (next_selected == (int)rows) {
            /* Stock uses absolute differences and rounds the binary32 span to metres. */
            if (selected && (float)fabs(position - previous_position) >= 0.5f) has_track = 1;
            previous_position = position;
            ++selected;
            if (selected == job->selected_rows->count) next_selected = -1;
            else if (!rb_json_as_int(job->selected_rows->items[selected], &next_selected)) goto done;
        }
        cursor += 2;
        ++rows;
    }
    valid = has_track && rows == job->expected_rows->count && selected == job->selected_rows->count;
done:
    free(bytes);
    return valid;
}

static int banverket_reviewed_row(const RbJsonValue *row)
{
    char ansi[RB_BANVERKET_MAX_LABEL + 1u];
    size_t i;
    double position;
    if (!row || row->type != RB_JSON_OBJECT || row->count != _countof(g_banverket_preview_fields)) return 0;
    for (i = 0; i < _countof(g_banverket_preview_fields); ++i) {
        const RbBanverketPreviewField *field = &g_banverket_preview_fields[i];
        if (!infrastructure_preview_cp1252(rb_json_as_string(rb_json_get(row, field->key)), ansi, sizeof(ansi)) ||
            !banverket_text(ansi, ansi + strlen(ansi), RB_BANVERKET_MAX_LABEL, field->ascii)) return 0;
        if (i == 0 && !infrastructure_decimal_comma_field(ansi, ansi + strlen(ansi), RB_BANVERKET_POSITION_LIMIT,
                                                         &position)) return 0;
    }
    return 1;
}

static int banverket_original_row(Id row, const RbJsonValue *expected)
{
    char ansi[RB_BANVERKET_MAX_LABEL + 1u];
    size_t i;
    for (i = 0; i < _countof(g_banverket_preview_fields); ++i) {
        const RbBanverketPreviewField *field = &g_banverket_preview_fields[i];
        if (!infrastructure_preview_cp1252(rb_json_as_string(rb_json_get(expected, field->key)), ansi, sizeof(ansi)) ||
            !CHAR1(SEND0(row, field->selector), "isEqualToString:", make_nsstring_ansi(ansi))) return 0;
    }
    return 1;
}

static int banverket_preview_methods(Class row_class)
{
    size_t i;
    for (i = 0; i < _countof(g_banverket_preview_fields); ++i) {
        const RbBanverketPreviewField *field = &g_banverket_preview_fields[i];
        if (!protim_method(row_class, field->selector, "@8@0:4", field->va)) return 0;
    }
    return 1;
}
