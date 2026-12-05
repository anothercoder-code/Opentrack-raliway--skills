/* Included by native_treno_course_import.inc. Strictly additive Treno XML. */
static Id treno_combined_first_visit(const RbTrenoImport *job, Id course)
{
    Id key = ((Id (__cdecl *)(Id, Sel, Id, Id, int))g_objc_send)(
        g_lookup("NSString"), SEL("stringWithFormat:"), make_nsstring_ansi("%@#%i"), course, 0);
    return key ? SEND1(job->catalog.timetable_root, "objectForKey:", key) : NULL;
}

static int treno_combined_course_link(RbTrenoImportXml *read, Id course, const char *name)
{
    RbTrenoImport *job = read->job;
    Id row = treno_combined_first_visit(job, course);
    Id initial = SEND1(job->catalog.timetable, "firstDistributionNameForCourseID:", course);
    unsigned index = read->courses;

    if (row && (!observe_exact_class(row, g_lookup("OTTimetable")) || INT0(row, "index") != 0 ||
                !CHAR1(course, "isEqualToString:", SEND0(row, "courseID")))) return 0;
    if (!row && *name) return 0;
    if (row && !*name && !initial) return 0;
    if (read->verify) {
        return row == job->timetable_rows[index] &&
               treno_native_name_matches(job->course_distributions[index], name) &&
               treno_native_name_matches(initial, name);
    }
    if (!treno_native_name_matches(initial, "")) return 0;
    if (row) {
        job->timetable_rows[index] = SEND0(row, "retain");
        if (!job->timetable_rows[index]) return 0;
        if (!*name) {
            job->unlinked_distribution_names[index] = SEND0(initial, "retain");
            if (!job->unlinked_distribution_names[index]) return 0;
        }
    }
    if (!*name) return 1;
    job->course_distributions[index] = SEND0(treno_import_ns_name(name), "retain");
    if (!job->course_distributions[index]) return 0;
    ++job->linked_courses;
    return 1;
}

static int treno_combined_preserve_unlinked_names(RbTrenoImport *job)
{
    unsigned index;
    for (index = 0; index < job->input_count; ++index) {
        Id original = job->unlinked_distribution_names[index];
        Id row, native_name;
        if (!original) continue;
        row = treno_combined_first_visit(job, job->input_ids[index]);
        if (row != job->timetable_rows[index]) return 0;
        native_name = SEND0(row, "distributionName");
        if (!native_name || !treno_native_name_matches(native_name, "")) return 0;
        if (native_name == original) continue;
        /* Stock copies a new empty NSString even when the XML omits the attribute.
         * Preserve the original archive's object sharing before checking its digest. */
        VOID1(row, "setDistributionName:", original);
        if (SEND0(row, "distributionName") != original) return 0;
    }
    return 1;
}

static Id treno_combined_distribution(Id array, Id name, int *valid)
{
    Id result = NULL;
    unsigned index, count = UINT0(array, "count");
    *valid = 0;
    for (index = 0; index < count; ++index) {
        Id item = AT(array, index);
        Id current;
        if (!observe_exact_class(item, g_lookup("OTDistribution"))) return NULL;
        current = SEND0(item, "distributionName");
        if (!current || !UINT0(current, "length")) return NULL;
        if (CHAR1(name, "isEqualToString:", current)) {
            if (result) return NULL;
            result = item;
        }
    }
    *valid = 1;
    return result;
}

static int treno_combined_attributes(const char *p, const char *const *keys, unsigned count,
                                    char values[3][RB_TRENO_NAME_TEXT], const char *end)
{
    unsigned seen = 0;
    while (*p == ' ') {
        const char *key;
        size_t length;
        unsigned index;
        while (*p == ' ') ++p;
        if (!strcmp(p, end)) break;
        key = p;
        while (*p >= 'a' && *p <= 'z') ++p;
        length = (size_t)(p - key);
        if (!length || *p++ != '=') return 0;
        for (index = 0; index < count; ++index)
            if (strlen(keys[index]) == length && !memcmp(keys[index], key, length)) break;
        if (index == count || (seen & (1u << index)) ||
            !treno_attribute_value(&p, values[index], sizeof(values[index]))) return 0;
        seen |= 1u << index;
    }
    return seen == (1u << count) - 1u && !strcmp(p, end);
}

static int treno_combined_decimal(const char *p, float *result)
{
    const char *number = p;
    char *end;
    double parsed;
    if (*p == '-' || *p == '+') ++p;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') ++p;
    if (*p == '.') {
        ++p;
        if (*p < '0' || *p > '9') return 0;
        while (*p >= '0' && *p <= '9') ++p;
    }
    if (*p) return 0;
    parsed = strtod(number, &end);
    *result = (float)parsed;
    return *end == '\0' && isfinite(parsed) && isfinite(*result);
}

static int treno_combined_parse_distribution(RbTrenoImportXml *read, const char *line)
{
    static const char *const record_keys[] = {"name", "type"};
    static const char *const step_keys[] = {"from", "to", "percentage"};
    RbTrenoImport *job = read->job;
    char values[3][RB_TRENO_NAME_TEXT];
    if (!read->distribution) {
        Id name, current;
        int function, valid;
        unsigned index;
        if (strncmp(line, "<distribution ", 14u) || read->distributions >= RB_TRENO_IMPORT_MAX ||
            !treno_combined_attributes(line + 13, record_keys, 2u, values, ">")) return 0;
        name = treno_import_ns_name(values[0]);
        if (!name || !values[0][strspn(values[0], " ")]) return 0;
        if (!strcmp(values[1], "negative exponential")) function = 0;
        else if (!strcmp(values[1], "piecewise linear")) function = 1;
        else return 0;
        current = treno_combined_distribution(job->distribution_array, name, &valid);
        if (!valid) return 0;
        if (read->verify) {
            if (!current || read->distributions >= job->input_distribution_count ||
                !CHAR1(job->distribution_names[read->distributions], "isEqualToString:", name) ||
                INT0(current, "distributionFunction") != function) return 0;
            read->intervals = SEND0(current, "delayIntervalArray");
            if (!observe_exact_class(read->intervals, g_lookup("OTDelayIntervalArray"))) return 0;
        } else {
            if (current) return 0;
            for (index = 0; index < read->distributions; ++index)
                if (CHAR1(job->distribution_names[index], "isEqualToString:", name)) return 0;
            job->distribution_names[read->distributions] = SEND0(name, "retain");
            if (!job->distribution_names[read->distributions]) return 0;
            ++job->input_distribution_count;
        }
        read->distribution = 1;
        read->steps = 0;
        return 1;
    }
    if (!strcmp(line, "</distribution>")) {
        if (!read->steps || (read->verify && UINT0(read->intervals, "count") != read->steps)) return 0;
        ++read->distributions;
        read->distribution = 0;
        read->intervals = NULL;
        return 1;
    }
    if (read->steps < RB_TRENO_MAX_ITINERARIES && !strncmp(line, "<step ", 6u) &&
        treno_combined_attributes(line + 5, step_keys, 3u, values, "/>")) {
        float lower, upper, percentage;
        if (!treno_combined_decimal(values[0], &lower) || !treno_combined_decimal(values[1], &upper) ||
            !treno_combined_decimal(values[2], &percentage) || lower < 0.0f || upper < lower ||
            percentage < 0.0f || percentage > 100.0f) return 0;
        if (read->verify) {
            Id interval;
            if (read->steps >= UINT0(read->intervals, "count")) return 0;
            interval = AT(read->intervals, read->steps);
            if (!observe_exact_class(interval, g_lookup("OTDelayInterval")) ||
                FLOAT0(interval, "lowerTime_s") != lower || FLOAT0(interval, "upperTime_s") != upper ||
                FLOAT0(interval, "percentage") != percentage) return 0;
        }
        ++read->steps;
        return 1;
    }
    return 0;
}

static int treno_combined_links(const RbTrenoImport *job)
{
    unsigned course;
    for (course = 0; course < job->input_count; ++course) {
        Id name = job->course_distributions[course];
        unsigned distribution;
        if (!name) continue;
        for (distribution = 0; distribution < job->input_distribution_count; ++distribution)
            if (CHAR1(name, "isEqualToString:", job->distribution_names[distribution])) break;
        if (distribution == job->input_distribution_count) return 0;
    }
    return 1;
}
