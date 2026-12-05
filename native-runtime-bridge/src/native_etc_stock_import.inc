/* Authored format-4 fixture for the stock ETC menu action. */
static const char *const g_etc_positions[] = {"12.005", "30.125", "27.5", "31.75"};
static const char *const g_etc_names[] = {"ETC-A", "ETC-B", "ETC-C", "ETC-D"};
static const RbStockInfrastructureImport g_etc_import = {
    "importNetworkDataETC:", "c269509d6c44cbfa33315e296efe71cfa45bc65e1e731fd929c3f64719c60856",
    "original_etc_create_verified", L"ETC.txt", 0x430cfcu, _countof(g_etc_positions), 4,
    g_etc_positions, g_etc_names, NULL
};
static const RbStockInfrastructureImport g_etc_signal_sides_import = {
    "importNetworkDataETC:", "9cc6d9068f4ca3f3fefe0dfae8f139a36624f5dd5fd079f89adc112d26b7b221",
    "original_etc_signal_sides_verified", L"ETCSignalSides.txt", 0x430cfcu, _countof(g_etc_positions), 4,
    g_etc_positions, g_etc_names, NULL
};
static const RbStockInfrastructureImport g_etc_reviewed_import = {
    "importNetworkDataETC:", NULL, "original_etc_create_verified", L"ETC.txt", 0x430cfcu,
    0, 4, NULL, NULL, NULL
};

static int etc_check_line(const char *line, const char *end)
{
    unsigned col;
    for (col = 0; col < 15u; ++col) {
        const char *start = line;
        double value;
        while (line < end && *line != '\t') {
            unsigned char ch = (unsigned char)*line++;
            if (!infrastructure_printable_cp1252(ch) || (col < 11u && ch > 126u)) return 0;
        }
        if ((col == 14u) != (line == end)) return 0;
        if (col < 2u && !infrastructure_decimal_comma_field(start, line, 10000000.0, &value)) return 0;
        if (start != line) {
            if (col == 2u && !infrastructure_decimal_comma_field(start, line, 1000.0, &value)) return 0;
            if (col == 3u && !infrastructure_decimal_comma_field(start, line, 10000000.0, &value)) return 0;
            if (col == 4u && (line - start != 1 || *start < '0' || *start > '2')) return 0;
            if (col >= 5u && col <= 8u &&
                (!infrastructure_decimal_comma_field(start, line, 1000.0, &value) || value < 1.0 ||
                 value != (int)value || *start < '0' || *start > '9')) return 0;
        }
        if (line < end) ++line;
    }
    return 1;
}

/* Bound the canonical input before the original's fixed-buffer reader opens it. */
static int etc_check_table_file(HANDLE file, unsigned expected_rows)
{
    DWORD size = GetFileSize(file, NULL), count;
    char *bytes;
    const char *cursor, *end;
    unsigned rows = 0;
    int valid = 0;

    if (!size || size > RB_TRANSRAPID_MAX_ROWS * (RB_TRANSRAPID_MAX_LINE + 2u)) return 0;
    bytes = malloc(size);
    if (!bytes) return 0;
    if (!ReadFile(file, bytes, size, &count, NULL) || count != size) goto done;
    cursor = bytes;
    end = bytes + size;
    while (cursor < end) {
        const char *line = cursor;
        while (cursor < end && *cursor != '\r' && cursor - line <= RB_TRANSRAPID_MAX_LINE) ++cursor;
        if (end - cursor < 2 || cursor - line > RB_TRANSRAPID_MAX_LINE || cursor[1] != '\n' ||
            ++rows > expected_rows || !etc_check_line(line, cursor)) goto done;
        cursor += 2;
    }
    valid = rows == expected_rows;
done:
    free(bytes);
    return valid;
}

static void handle_native_etc_stock_import(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "source_path"));
    const char *leaf = path ? strrchr(path, '\\') : NULL;
    const char *slash = path ? strrchr(path, '/') : NULL;
    if (rb_json_get(ctx->params, "table_sha256")) {
        handle_reviewed_stock_infrastructure_import(ctx, &g_etc_reviewed_import, 0u);
        return;
    }
    if (slash && (!leaf || slash > leaf)) leaf = slash;
    if (leaf && !_stricmp(leaf + 1, "ETCSignalSides.txt")) {
        /* Reproduce the original selected rows A, C and D for the signal-side fixture. */
        handle_reviewed_stock_infrastructure_import(ctx, &g_etc_signal_sides_import, 0xDu);
        return;
    }
    handle_reviewed_stock_infrastructure_import(ctx, &g_etc_import, 0u);
}
