/* Bind the entire locked SIMON source before calling either original parser pass. */
#define RB_SIMON_REVIEWED_MAX_BYTES (2u * 1024u * 1024u)
#define RB_SIMON_POSITION_LIMIT 16777216

typedef enum {
    RB_SIMON_SECTION_NONE,
    RB_SIMON_SECTION_PROFILE,
    RB_SIMON_SECTION_FORWARD,
    RB_SIMON_SECTION_REVERSE,
    RB_SIMON_SECTION_VXL
} RbSimonReviewedSection;

enum {
    RB_SIMON_FIELD_GRADE = 1u,
    RB_SIMON_FIELD_FORWARD_FIRST = 2u,
    RB_SIMON_FIELD_FORWARD_SECOND = 4u,
    RB_SIMON_FIELD_REVERSE_FIRST = 8u,
    RB_SIMON_FIELD_REVERSE_SECOND = 16u,
    RB_SIMON_FIELD_STATION = 32u,
    RB_SIMON_FIELD_RADIUS = 64u
};

typedef struct {
    int position;
    unsigned fields;
    char position_text[11];
} RbSimonReviewedRow;

typedef struct {
    const RbJsonValue *gren_names;
    size_t gren_count;
    unsigned row_count;
    int active;
    int first_gradient_pending;
    int first_radius_pending;
    int stations_suppressed;
    int verify_radius;
    RbSimonReviewedSection section;
    RbSimonReviewedRow rows[RB_SIMON_MAX_ROWS];
} RbSimonReviewedInput;

static int simon_reviewed_integer(const char *begin, const char *end, int signed_value, int limit, int *out)
{
    const char *digits = begin + (signed_value && begin < end && *begin == '-');
    double value;
    if (end - digits > 9 || !infrastructure_decimal_field(begin, end, signed_value, 1, (double)limit, &value))
        return 0;
    *out = (int)value;
    return 1;
}

static int simon_reviewed_position(const char *text, int *out)
{
    return simon_reviewed_integer(text, text + strlen(text), 1, RB_SIMON_POSITION_LIMIT, out);
}

static int simon_reviewed_signed_decimal(const char *text)
{
    char normalized[21];
    const char *p = text + (*text == '-');
    const char *integer_begin = p, *separator;
    size_t length = strlen(text);
    double value;
    if (!length || length >= sizeof(normalized)) return 0;
    while (*p >= '0' && *p <= '9') ++p;
    if (p == integer_begin || p - integer_begin > 9) return 0;
    separator = p;
    if (*p == '.' || *p == ',') {
        const char *fraction_begin = ++p;
        while (*p >= '0' && *p <= '9') ++p;
        if (p == fraction_begin || p - fraction_begin > 9) return 0;
    }
    if (*p) return 0;
    memcpy(normalized, text, length);
    if (*separator == ',') normalized[separator - text] = '.';
    return infrastructure_decimal_field(normalized, normalized + length, 1, 0, 1000000000.0, &value);
}

static int simon_reviewed_speed(const char *begin, const char *end)
{
    int value;
    return simon_reviewed_integer(begin, end, 0, 1000, &value) && value > 0;
}

static unsigned simon_reviewed_speed_fields(const char *category, const char *text, int forward)
{
    const unsigned first = forward ? RB_SIMON_FIELD_FORWARD_FIRST : RB_SIMON_FIELD_REVERSE_FIRST;
    const unsigned second = forward ? RB_SIMON_FIELD_FORWARD_SECOND : RB_SIMON_FIELD_REVERSE_SECOND;
    const char *end = text + strlen(text);
    if (!strcmp(category, "A,B") || !strcmp(category, "S,N")) {
        const char *comma = strchr(text, ',');
        if (!comma || (comma != text && !simon_reviewed_speed(text, comma)) ||
            (comma + 1 != end && !simon_reviewed_speed(comma + 1, end))) return 0;
        return (comma != text ? first : 0u) | (comma + 1 != end ? second : 0u);
    }
    if (!category[0] || category[1] || !simon_reviewed_speed(text, end)) return 0;
    switch (category[0]) {
    case '0': return first | second;
    case 'A': case 'S': return first;
    case 'B': case 'N': return second;
    default: return 0;
    }
}

/* Original converts runs of spaces to one tab and preserves existing tabs.
 * The offline grammar rejects adjacent separators that leave an empty field. */
static unsigned simon_reviewed_columns(char *text, char *columns[9])
{
    unsigned count = 0;
    while (*text) {
        char separator;
        if (count == 9u || *text == ' ' || *text == '\t') return 0;
        columns[count++] = text;
        while (*text && *text != ' ' && *text != '\t') ++text;
        if (!*text) return count;
        separator = *text;
        *text++ = 0;
        if (separator == ' ') while (*text == ' ') ++text;
        if (!*text) return 0;
    }
    return 0;
}

static int __cdecl simon_reviewed_compare_positions(const void *first, const void *second)
{
    int a = ((const RbSimonReviewedRow *)first)->position;
    int b = ((const RbSimonReviewedRow *)second)->position;
    return (a > b) - (a < b);
}

static int simon_reviewed_finish_gren(RbSimonReviewedInput *input)
{
    unsigned i;
    if (!input->active || input->row_count < 2u) return 0;
    qsort(input->rows, input->row_count, sizeof(input->rows[0]), simon_reviewed_compare_positions);
    for (i = 0u; i + 1u < input->row_count; ++i) {
        const RbSimonReviewedRow *first = &input->rows[i], *second = first + 1;
        if (first->position != second->position) continue;
        /* The original preview only merges matching position strings in the interior. */
        if (!i || i + 2u == input->row_count || first->position == input->rows[i + 2u].position ||
            strcmp(first->position_text, second->position_text) ||
            !first->fields || !second->fields || (first->fields & second->fields)) return 0;
        ++i;
    }
    input->active = 0;
    input->stations_suppressed = 0;
    return 1;
}

static int simon_reviewed_begin_gren(RbSimonReviewedInput *input, const char *text)
{
    const char *name = text + 5;
    char expected[RB_SIMON_MAX_LINE + 1u];
    if (input->active || input->gren_count >= input->gren_names->count ||
        !*name || strpbrk(name, " \t")) return 0;
    if (!infrastructure_preview_cp1252(rb_json_as_string(input->gren_names->items[input->gren_count]),
                                       expected, sizeof(expected)) || strcmp(name, expected)) return 0;
    ++input->gren_count;
    input->active = 1;
    input->row_count = 0u;
    input->first_gradient_pending = 0;
    input->first_radius_pending = 0;
    input->section = RB_SIMON_SECTION_NONE;
    return 1;
}

static int simon_reviewed_record(RbSimonReviewedInput *input, char *text)
{
    char *columns[9];
    unsigned count = simon_reviewed_columns(text, columns);
    const char *position_text;
    RbSimonReviewedRow *row;
    unsigned fields;
    int position, adjusted = 0;
    if (!count) return 0;
    if (count == 1u && !strcmp(columns[0], "bpl")) {
        input->section = RB_SIMON_SECTION_PROFILE;
        input->first_gradient_pending = 1;
        input->first_radius_pending = 1;
        return 1;
    }
    if (count == 2u && !strcmp(columns[0], "spl")) {
        if (!strcmp(columns[1], "h")) input->section = RB_SIMON_SECTION_FORWARD;
        else if (!strcmp(columns[1], "v")) input->section = RB_SIMON_SECTION_REVERSE;
        else return 0;
        return 1;
    }
    if (count == 1u && !strcmp(columns[0], "vxl")) {
        /* Stock closes the active section and keeps station suppression set until slut. */
        input->section = RB_SIMON_SECTION_VXL;
        return 1;
    }
    if (count == 1u && !strcmp(columns[0], "p_tspr")) {
        /* Stock keeps the current section and suppresses station rows through slut. */
        input->stations_suppressed = 1;
        return 1;
    }
    position_text = columns[0];
    if (input->section == RB_SIMON_SECTION_VXL && count == 4u && !strcmp(columns[1], "lut")) {
        return simon_reviewed_position(position_text, &position) &&
               simon_reviewed_signed_decimal(columns[2]) && simon_reviewed_signed_decimal(columns[3]);
    }
    if ((count == 8u || count == 9u) && !strcmp(columns[0], "stn")) {
        position_text = columns[count == 9u ? 8u : 4u];
        if (!simon_reviewed_position(position_text, &position)) return 0;
        input->section = RB_SIMON_SECTION_NONE;
        if (input->stations_suppressed) return 1;
        fields = RB_SIMON_FIELD_STATION;
    } else if (input->section == RB_SIMON_SECTION_PROFILE && count == 4u &&
               (!strcmp(columns[1], "lut") || (input->verify_radius && !strcmp(columns[1], "kur")))) {
        int curve = !strcmp(columns[1], "kur");
        int *first_pending = curve ? &input->first_radius_pending : &input->first_gradient_pending;
        if (!simon_reviewed_position(position_text, &position) || !simon_reviewed_signed_decimal(columns[2]) ||
            !simon_reviewed_signed_decimal(columns[3])) return 0;
        fields = curve ? RB_SIMON_FIELD_RADIUS : RB_SIMON_FIELD_GRADE;
        if (*first_pending) {
            unsigned i;
            /* The first change of this kind after bpl fills the old value on earlier rows. */
            for (i = 0u; i < input->row_count; ++i) input->rows[i].fields |= fields;
            *first_pending = 0;
        }
    } else if ((input->section == RB_SIMON_SECTION_FORWARD || input->section == RB_SIMON_SECTION_REVERSE) &&
               (count == 4u || count == 5u) &&
               (!strcmp(columns[1], "lh_h") || !strcmp(columns[1], "lh_s"))) {
        int forward = input->section == RB_SIMON_SECTION_FORWARD;
        fields = simon_reviewed_speed_fields(columns[2], columns[3], forward);
        if (!fields || !simon_reviewed_position(position_text, &position)) return 0;
        if (count == 5u) {
            int offset;
            if (!simon_reviewed_position(columns[4], &offset)) return 0;
            position += forward ? offset : -offset;
            if (position < -RB_SIMON_POSITION_LIMIT || position > RB_SIMON_POSITION_LIMIT) return 0;
            adjusted = 1;
        }
    } else return 0;
    if (input->row_count >= RB_SIMON_MAX_ROWS) return 0;
    row = &input->rows[input->row_count++];
    row->position = position;
    row->fields = fields;
    /* An explicit offset, including zero, makes the original reformat the position. */
    if (adjusted) {
        if (sprintf_s(row->position_text, sizeof(row->position_text), "%d", position) < 0) return 0;
    } else if (strcpy_s(row->position_text, sizeof(row->position_text), position_text)) return 0;
    return 1;
}

static int simon_reviewed_line(RbSimonReviewedInput *input, char *line)
{
    char *text = line, *end;
    while (*text == ' ' || *text == '\t') ++text;
    end = text + strlen(text);
    while (end > text && end[-1] == ' ') *--end = 0;
    if (!*text) return 1;
    /* Only a first-byte exclamation mark is a comment in the Create parser. */
    if (*text == '!') return text == line;
    if (!strncmp(text, "gren ", 5u)) return simon_reviewed_begin_gren(input, text);
    if (!strcmp(text, "slut")) return simon_reviewed_finish_gren(input);
    return input->active && simon_reviewed_record(input, text);
}

static int simon_check_reviewed_file(HANDLE file, const RbJsonValue *gren_names, int verify_radius)
{
    RbSimonReviewedInput input = {0};
    LARGE_INTEGER size, beginning = {0};
    char bytes[4096], line[RB_SIMON_MAX_LINE + 1u];
    DWORD received, total = 0;
    size_t used = 0;
    int found_cr = 0;

    if (!gren_names || gren_names->type != RB_JSON_ARRAY ||
        !gren_names->count || gren_names->count > RB_SIMON_MAX_GRENS ||
        !GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > RB_SIMON_REVIEWED_MAX_BYTES || !SetFilePointerEx(file, beginning, NULL, FILE_BEGIN)) return 0;
    input.gren_names = gren_names;
    input.verify_radius = verify_radius;
    for (;;) {
        DWORD i;
        if (!ReadFile(file, bytes, (DWORD)sizeof(bytes), &received, NULL)) return 0;
        if (!received) break;
        total += received;
        if (total > (DWORD)size.QuadPart) return 0;
        for (i = 0; i < received; ++i) {
            unsigned char ch = (unsigned char)bytes[i];
            if (found_cr) {
                if (ch != '\n') return 0;
                line[used] = 0;
                if (!simon_reviewed_line(&input, line)) return 0;
                used = 0;
                found_cr = 0;
            } else if (ch == '\r') {
                found_cr = 1;
            } else {
                if (used == RB_SIMON_MAX_LINE || (ch != '\t' && !infrastructure_printable_cp1252(ch))) return 0;
                line[used++] = (char)ch;
            }
        }
    }
    return total == (DWORD)size.QuadPart && !used && !found_cr &&
        !input.active && input.gren_count == gren_names->count;
}
