/* Stock trafIT two-pass parse in an isolated worksheet and Dest pair. */
#define RB_TFNI_MAX_XML_BYTES (16u * 1024u * 1024u)
#define RB_TFNI_PATH_MASK 2u
#define RB_TFNI_MOVEMENT_MASK 3u
#define RB_TFNI_EXPORT_MASK 63u

typedef struct {
    Id name, description, document, owner, last, materialized, shunting_body;
    unsigned first, count, owner_count_before, shunting_count_before;
    int start, original_highwater, expected_array_id, retained, shunting_array_id, shunting_start_id;
    char shunting_chain_sha[65];
} RbTrafitImportPath;

typedef struct {
    Id name, document;
    int start;
    unsigned span_index;
    RbTrafitImportPath *pending;
    Id existing;
} RbTrafitImportRef;

typedef struct {
    Id name, description, definition, document, index;
    unsigned first, count;
} RbTrafitKeptItinerary;

typedef struct {
    Id path, shunting_body;
    unsigned span_index;
} RbTrafitKeptRef;

typedef enum {
    RB_TFNI_CONFLICT_UNREVIEWED, RB_TFNI_CONFLICT_KEEP, RB_TFNI_CONFLICT_REPLACE, RB_TFNI_CONFLICT_REPLACE_ALL
} RbTrafitConflictPolicy;

static const char *const g_trafit_conflict_policy_names[] = {"", "keep", "replace", "replace_all"};

typedef struct {
    RbTni base;
    RbTrafitImportPath reviewed[RB_TNI_MAX_ITEMS];
    RbTrafitImportRef itinerary_refs[RB_TNI_MAX_REFS];
    RbTrafitKeptItinerary retained[RB_TNI_MAX_ITEMS];
    RbTrafitKeptItinerary conflicts[RB_TNI_MAX_ITEMS];
    Id routes[RB_TNI_MAX_REFS];
    RbTrafitKeptRef retained_members[RB_TNI_MAX_REFS];
    unsigned path_count, added_count, route_count, retained_count, retained_ref_count, span_count;
    unsigned collection_mask, collection_count, ignored_bank, ignored_state, ignored_rows[4];
    unsigned shunting_declarations, shunting_bank_verified, shunting_vertex;
    RbTrafitImportPath *active_stock_shunting;
    RbJsonBuf stock_shunting_chain;
    int stock_order, keeping_itinerary, paths_parsed, itineraries_parsed;
    int owner_unchanged;
    unsigned path_additions[RB_MAX_DOCS];
    RbTrafitConflictPolicy conflict_policy;
    const RbJsonValue *conflict_names;
    unsigned conflict_count, conflict_prompts;
    HANDLE owner_copy_lock;
    const RbJsonValue *path_writes;
    char parser_input_sha[65];
} RbTrafitNetworkImport;

static RbTrafitNetworkImport *g_trafit_itinerary_prompt;

static int native_trafit_itinerary_alert(const void *caller, Id title, Id message,
                                         Id default_button, Id alternate_button, Id other_button, int *answer)
{
    const BYTE *base = (const BYTE *)GetModuleHandleW(NULL);
    RbTrafitNetworkImport *job = g_trafit_itinerary_prompt;
    char name[RB_TRENO_NAME_TEXT], expected[RB_TRENO_NAME_TEXT + 65], text[sizeof(expected)];
    char title_text[96], keep[16], replace[16], replace_all[16];
    if (!base || caller != base + 0x23e3fu) return 0;
    /* At this stock call site NSAlertAlternateReturn (0) replaces the old itinerary. */
    *answer = 1;
    read_nsstring_utf8(title, title_text, sizeof(title_text));
    read_nsstring_utf8(message, text, sizeof(text));
    if (job && job->conflict_prompts < job->conflict_count && !g_alert_triggered && g_in_rpc_call &&
        rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) &&
        (job->conflict_policy != RB_TFNI_CONFLICT_REPLACE_ALL || !job->conflict_prompts)) {
        read_nsstring_utf8(job->conflicts[job->conflict_prompts].name, name, sizeof(name));
        _snprintf_s(expected, sizeof(expected), _TRUNCATE, "An Itinerary with the following Name exists: %s", name);
        read_nsstring_utf8(default_button, keep, sizeof(keep));
        read_nsstring_utf8(alternate_button, replace, sizeof(replace));
        read_nsstring_utf8(other_button, replace_all, sizeof(replace_all));
        if (!strcmp(title_text, "OpenTrack") && !strcmp(text, expected) && !strcmp(keep, "Skip") &&
            !strcmp(replace, "Replace") && !strcmp(replace_all, "Replace All")) {
            ++job->conflict_prompts;
            if (job->conflict_policy != RB_TFNI_CONFLICT_KEEP)
                *answer = job->conflict_policy == RB_TFNI_CONFLICT_REPLACE_ALL ? -1 : 0;
            return 1;
        }
    }
    g_alert_triggered = 1;
    ++g_policy.alert_block_count;
    _snprintf_s(g_alert_summary, sizeof(g_alert_summary), _TRUNCATE, "%s: %s", title_text, text);
    return 1;
}

static Id tfni_find(Id doc, const char *selector, Id name, int first)
{
    return ((Id (__cdecl *)(Id, Sel, Id, int))g_objc_send)(doc, SEL(selector), name, first);
}

static Id tfni_exact_member(Id collection, Id name)
{
    unsigned i, count = UINT0(collection, "count");
    Id found = NULL;
    if (count > 16000u) return NULL;
    for (i = 0; i < count; ++i) {
        Id entry = AT(collection, i);
        Id actual = SEND0(entry, "arrayName");
        if (!tni_match_name(actual, name)) continue;
        if (found || !CHAR1(actual, "isEqualToString:", name)) return NULL;
        found = entry;
    }
    return found;
}

static int tfni_integer(const char *text, int *out)
{
    char *end;
    unsigned long number;
    size_t size = strlen(text);
    if (!size || size > 10u || (text[0] == '0' && size != 1u) || strspn(text, "0123456789") != size) return 0;
    number = strtoul(text, &end, 10);
    if (*end || number > 0x7fffffffUL) return 0;
    *out = (int)number;
    return 1;
}

static int tfni_xml_ref(RbTni *job, const char *line, const char *prefix, int definition,
                        Id *name, Id *description, Id *document, int *start, int *has_description)
{
    static const char *const keys[] = {"name", "documentname", "id", "description"};
    char values[4][RB_TRENO_NAME_TEXT] = {{0}};
    size_t size = strlen(prefix);
    const char *p;
    unsigned seen = 0;
    Id document_name;
    if (strncmp(line, prefix, size)) return 0;
    p = line + size - 1u;
    while (*p == ' ') {
        const char *key;
        size_t length;
        unsigned index;
        while (*p == ' ') ++p;
        key = p;
        while (*p >= 'a' && *p <= 'z') ++p;
        length = (size_t)(p - key);
        if (!length || *p++ != '=') return 0;
        for (index = 0; index < (definition ? 4u : 3u); ++index)
            if (strlen(keys[index]) == length && !memcmp(keys[index], key, length)) break;
        if (index >= (definition ? 4u : 3u) || (seen & (1u << index)) ||
            !treno_attribute_value(&p, values[index], sizeof(values[index]))) return 0;
        seen |= 1u << index;
    }
    if ((seen & 7u) != 7u || strcmp(p, definition ? ">" : "/>") ||
        !values[0][strspn(values[0], " ")] || (!job->dependency_count && strcmp(values[1], job->stem)) ||
        !tfni_integer(values[2], start) || !(*name = treno_import_ns_name(values[0])) ||
        !(document_name = treno_import_ns_name(values[1]))) return 0;
    *document = SEND1(g_lookup("OTDocument"), "docWithName:", document_name);
    if (tni_document_index(job, *document) < 0) return 0;
    if (definition) {
        *has_description = (seen & 8u) != 0;
        *description = *values[3] ? treno_import_ns_name(values[3]) : make_nsstring_ansi("");
        if (!*description) return 0;
    }
    return 1;
}

static int tfni_description_same(Id actual, Id expected)
{
    return UINT0(expected, "length") ? CHAR1(actual, "isEqualToString:", expected) != 0 : UINT0(actual, "length") == 0u;
}

static int tfni_path_header(RbTrafitNetworkImport *job, const char *line, int *has_description)
{
    RbTni *base = &job->base;
    RbTrafitImportPath *row;
    unsigned i;
    if (job->path_count >= RB_TNI_MAX_ITEMS) return 0;
    row = &job->reviewed[job->path_count];
    if (!tfni_xml_ref(base, line, "<path ", 1, &row->name, &row->description, &row->document,
                      &row->start, has_description)) return 0;
    row->materialized = tfni_find(row->document, "findPathWithName:startingAtEndWithID:", row->name, row->start);
    if (base->dependency_count && !job->path_writes && !row->materialized) return 0;
    if (row->materialized) {
        Id actual = SEND0(row->materialized, "arrayDescription");
        if (!observe_exact_class(row->materialized, g_lookup("OTPath"))) return 0;
        if (CHAR0(row->materialized, "isShuntingPath")) {
            /* The complete stock export omits the automatic wrapper's description. */
            if (*has_description) return 0;
            row->description = actual;
            *has_description = 1;
        } else if (!tfni_description_same(actual, row->description)) return 0;
        row->retained = 1;
    }
    for (i = 0; i < job->path_count; ++i) {
        if (job->reviewed[i].document == row->document && job->reviewed[i].start == row->start &&
            tni_match_name(job->reviewed[i].name, row->name)) return 0;
    }
    row->first = job->route_count;
    ++job->path_count;
    if (!row->retained) ++job->added_count;
    return 1;
}

static int tfni_route_member(RbTrafitNetworkImport *job, const char *line)
{
    RbTni *base = &job->base;
    RbTrafitImportPath *row = &job->reviewed[job->path_count - 1u];
    Id name, route, first, last, route_document;
    int start;
    unsigned i, earlier = 0;
    if (CHAR0(row->materialized, "isShuntingPath") || row->count >= 1000u || job->route_count >= RB_TNI_MAX_REFS ||
        !tfni_xml_ref(base, line, "<route ", 0, &name, NULL, &route_document, &start, NULL)) return 0;
    route = tfni_find(route_document, "findRouteWithName:startingAtEndWithID:", name, start);
    if (!observe_exact_class(route, g_lookup("OTRoute")) || UINT0(route, "count") < 2u) return 0;
    first = SEND0(route, "firstEnd");
    last = SEND0(route, "lastEnd");
    if (!first || !last || SEND0(first, "document") != route_document ||
        tni_document_index(base, SEND0(last, "document")) < 0 ||
        INT0(first, "identification") != start ||
        tfni_exact_member(SEND0(first, "routeList"), name) != route) return 0;
    if (!row->count) {
        Id shuntings = SEND0(first, "shuntingList");
        if (route_document != row->document || start != row->start ||
            !observe_exact_class(first, g_lookup("OTEndModel")) ||
            UINT0(shuntings, "count") > 16000u || tni_find(shuntings, "arrayName", row->name)) return 0;
        row->owner = first;
        row->owner_count_before = UINT0(SEND0(first, "pathList"), "count");
        row->original_highwater = INT0(first, "highestGivenRspID");
        if (row->retained) {
            if (tfni_exact_member(SEND0(first, "pathList"), row->name) != row->materialized) return 0;
            row->expected_array_id = INT0(row->materialized, "arrayID");
            if (row->expected_array_id < 0 || row->expected_array_id > row->original_highwater) return 0;
        } else {
            unsigned count = UINT0(SEND0(first, "pathList"), "count");
            Id list = SEND0(first, "pathList");
            if (count > 16000u) return 0;
            for (i = 0; i < count; ++i) {
                if (tni_match_name(SEND0(AT(list, i), "arrayName"), row->name)) return 0;
            }
            for (i = 0; i + 1u < job->path_count; ++i) {
                if (job->reviewed[i].owner == first && !job->reviewed[i].retained) ++earlier;
            }
            if (row->original_highwater < -1 || row->original_highwater >= 0x7fffffff - (int)earlier) return 0;
            row->expected_array_id = row->original_highwater + (int)earlier + 1;
        }
    } else if (row->last != first) return 0;
    if (row->retained && (row->count >= UINT0(row->materialized, "count") || AT(row->materialized, row->count) != route))
        return 0;
    row->last = last;
    job->routes[job->route_count++] = route;
    ++row->count;
    return 1;
}

static int tfni_itinerary_header(RbTrafitNetworkImport *job, const char *line, int *has_description)
{
    RbTni *base = &job->base;
    RbTrafitKeptItinerary *retained;
    char name[RB_TRENO_NAME_TEXT], description[RB_TRENO_NAME_TEXT] = {0};
    Id native_name, native_description, definition, index, document;
    const char *p;
    unsigned i;
    int reviewed_conflict;
    if (base->item_count + job->retained_count >= RB_TNI_MAX_ITEMS ||
        strncmp(line, "<itinerary name=", 16u)) return 0;
    p = line + 16u;
    if (!treno_attribute_value(&p, name, sizeof(name)) || !name[strspn(name, " ")] ||
        !(native_name = treno_import_ns_name(name))) return 0;
    for (i = 0; i < job->retained_count; ++i)
        if (tni_match_name(job->retained[i].name, native_name)) return 0;
    for (i = 0; i < base->item_count; ++i)
        if (tni_match_name(base->items[i].name, native_name)) return 0;
    definition = tni_find(base->dependency_count ? base->global_dests : base->definitions, "arrayName", native_name);
    job->keeping_itinerary = definition != NULL;
    if (!definition) {
        if (!tni_itinerary(base, line, 0)) return 0;
        *has_description = base->items[base->item_count - 1u].has_description;
        return 1;
    }
    *has_description = !strncmp(p, " description=", 13u);
    if (*has_description) {
        p += 13u;
        if (!treno_attribute_value(&p, description, sizeof(description))) return 0;
    }
    index = tni_find(base->index, "itemName", native_name);
    native_description = *description ? treno_import_ns_name(description) : make_nsstring_ansi("");
    document = SEND0(SEND0(definition, "firstEnd"), "document");
    reviewed_conflict = job->conflict_names && job->conflict_count < job->conflict_names->count &&
        !strcmp(name, rb_json_as_string(job->conflict_names->items[job->conflict_count]));
    if (strcmp(p, ">") || !native_description ||
        !observe_exact_class(definition, g_lookup("OTDest")) || tni_document_index(base, document) < 0 ||
        tfni_exact_member(SEND0(document, "destList"), native_name) != definition ||
        tni_find(base->global_dests, "arrayName", native_name) != definition ||
        (!reviewed_conflict && !tfni_description_same(SEND0(definition, "arrayDescription"), native_description)) ||
        !observe_exact_class(index, g_lookup("OTDestInfo")) ||
        !CHAR1(SEND0(index, "itemName"), "isEqualToString:", native_name)) return 0;
    if (reviewed_conflict) {
        unsigned count = UINT0(definition, "count");
        int old_owner = tni_document_index(base, document);
        if (!count || count > 1000u || base->references + job->retained_ref_count + count > RB_TNI_MAX_REFS ||
            !tni_itinerary(base, line, 1)) return 0;
        retained = &job->conflicts[job->conflict_count++];
        retained->name = native_name;
        retained->description = SEND0(definition, "arrayDescription");
        retained->definition = SEND0(definition, "retain");
        retained->document = document;
        retained->index = SEND0(index, "retain");
        retained->first = job->retained_ref_count;
        retained->count = count;
        for (i = 0; i < count; ++i) {
            RbTrafitKeptRef *member = &job->retained_members[job->retained_ref_count++];
            member->path = AT(definition, i);
            /* A predecessor is not matched against the replacement's XML span. */
            member->span_index = UINT_MAX;
            if (CHAR0(member->path, "isShuntingPath")) {
                if (UINT0(member->path, "count") != 1u) return 0;
                member->shunting_body = AT(member->path, 0);
            }
        }
        job->keeping_itinerary = 0;
        if (job->conflict_policy == RB_TFNI_CONFLICT_KEEP) {
            base->items[base->item_count - 1u].skip = 1;
            ++base->itinerary_skips;
        } else {
            ++base->itinerary_removals[old_owner];
            ++base->itinerary_replaced;
        }
        return retained->definition && retained->index;
    }
    retained = &job->retained[job->retained_count++];
    retained->name = native_name;
    retained->description = native_description;
    retained->definition = definition;
    retained->document = document;
    retained->index = index;
    retained->first = job->retained_ref_count;
    return 1;
}

static int tfni_read_span(const RbTni *base, unsigned ordinal, int path_id, Id last,
                          const RbJsonValue **shunting)
{
    const RbJsonValue *span;
    int array_id, last_id, last_index;
    *shunting = NULL;
    if (!base->expected_spans) return 1;
    if (!last || ordinal >= base->expected_spans->count) return 0;
    span = base->expected_spans->items[ordinal];
    if (!span || span->type != RB_JSON_ARRAY || (span->count != 3u && span->count != 4u) ||
        !rb_json_as_int(span->items[0], &array_id) || array_id < 0 ||
        !rb_json_as_int(span->items[1], &last_id) || last_id < 0 ||
        !rb_json_as_int(span->items[2], &last_index) || last_index < 0 ||
        last_index != tni_document_index(base, SEND0(last, "document")) ||
        INT0(last, "identification") != last_id || path_id != array_id) return 0;
    if (span->count == 4u) {
        *shunting = span->items[3];
        if (!*shunting || (*shunting)->type != RB_JSON_ARRAY || (*shunting)->count != 3u) return 0;
    }
    return 1;
}

static int tfni_path_owner(Id path, Id name, Id document, int start, int shunting)
{
    Id first = SEND0(path, "firstEnd");
    Id paths = SEND0(first, "pathList"), shuntings = SEND0(first, "shuntingList");
    if (!observe_exact_class(path, g_lookup("OTPath")) || !first ||
        SEND0(first, "document") != document || INT0(first, "identification") != start ||
        INT0(path, "arrayStartID") != start || !CHAR1(SEND0(path, "arrayName"), "isEqualToString:", name) ||
        (CHAR0(path, "isShuntingPath") != 0) != shunting ||
        UINT0(paths, "count") > 16000u || UINT0(shuntings, "count") > 16000u) return 0;
    if (!shunting) return !tni_find(shuntings, "arrayName", name) && tfni_exact_member(paths, name) == path;
    return !tni_find(paths, "arrayName", name) && tfni_exact_member(shuntings, name) == path &&
           itinerary_documents_open_shunting_owner(first, path);
}

static int tfni_shunting_member(RbTrafitNetworkImport *job, const char *line)
{
    RbTrafitImportPath *row = &job->reviewed[job->path_count - 1u];
    Id name, document, first, body;
    int start;
    if (!row->retained || row->count ||
        !tfni_xml_ref(&job->base, line, "<shunting ", 0, &name, NULL, &document, &start, NULL) ||
        document != row->document || start != row->start || !CHAR1(name, "isEqualToString:", row->name) ||
        !tfni_path_owner(row->materialized, name, document, start, 1) ||
        UINT0(row->materialized, "count") != 1u) return 0;
    first = SEND0(row->materialized, "firstEnd");
    body = AT(row->materialized, 0);
    if (!observe_exact_class(body, g_lookup("OTShunting")) || CHAR0(body, "isDummyShunting") ||
        INT0(body, "indexOfFirstEndInOtherDoc") != -1 || SEND0(body, "firstEnd") != first ||
        !CHAR1(SEND0(body, "arrayName"), "isEqualToString:", name) ||
        UINT0(body, "count") < 2u || UINT0(body, "count") > 10000u) return 0;
    row->expected_array_id = INT0(row->materialized, "arrayID");
    row->original_highwater = INT0(first, "highestGivenRspID");
    if (row->expected_array_id < 0 || row->expected_array_id > row->original_highwater) return 0;
    row->owner = first;
    row->last = SEND0(row->materialized, "lastEnd");
    row->owner_count_before = UINT0(SEND0(first, "pathList"), "count");
    row->shunting_count_before = UINT0(SEND0(first, "shuntingList"), "count");
    row->shunting_body = body;
    row->shunting_array_id = INT0(body, "arrayID");
    row->shunting_start_id = INT0(body, "arrayStartID");
    row->count = 1u;
    ++job->shunting_declarations;
    return 1;
}

static int tfni_verify_stock_shunting(const RbTrafitImportPath *row)
{
    RbJsonValue review = {0}, values[3] = {{0}};
    RbJsonValue *items[] = {&values[0], &values[1], &values[2]};
    Id path = row->materialized;
    if (!observe_exact_class(path, g_lookup("OTPath")) || UINT0(path, "count") != 1u ||
        AT(path, 0) != row->shunting_body ||
        UINT0(SEND0(row->owner, "shuntingList"), "count") != row->shunting_count_before ||
        !tfni_path_owner(path, row->name, row->document, row->start, 1)) return 0;
    values[0].type = values[1].type = RB_JSON_NUMBER;
    values[0].is_int = values[1].is_int = 1;
    values[0].int_val = row->shunting_array_id;
    values[1].int_val = row->shunting_start_id;
    values[2].type = RB_JSON_STRING;
    values[2].str_val = (char *)row->shunting_chain_sha;
    review.type = RB_JSON_ARRAY;
    review.count = _countof(items);
    review.items = items;
    return tni_verify_shunting_body(path, &review);
}

static int tfni_review_path(const RbTni *base, unsigned span_index, Id path, Id name, Id document, int start,
                            const RbJsonValue **shunting)
{
    return tfni_read_span(base, span_index, INT0(path, "arrayID"), SEND0(path, "lastEnd"), shunting) &&
           tfni_path_owner(path, name, document, start, *shunting != NULL) &&
           (!*shunting || tni_verify_shunting_body(path, *shunting));
}

static int tfni_retained_member(RbTrafitNetworkImport *job, const char *line)
{
    RbTni *base = &job->base;
    RbTrafitKeptItinerary *row = &job->retained[job->retained_count - 1u];
    RbTrafitKeptRef *member;
    const RbJsonValue *shunting;
    Id name, path, first, last, document, previous;
    int start;
    if (row->count >= 1000u || row->count >= UINT0(row->definition, "count") ||
        base->references + job->retained_ref_count >= RB_TNI_MAX_REFS ||
        !tfni_xml_ref(base, line, "<path ", 0, &name, NULL, &document, &start, NULL)) return 0;
    path = tfni_find(document, "findPathWithName:startingAtEndWithID:", name, start);
    if (!observe_exact_class(path, g_lookup("OTPath")) || AT(row->definition, row->count) != path) return 0;
    first = SEND0(path, "firstEnd");
    last = SEND0(path, "lastEnd");
    previous = row->count ? job->retained_members[job->retained_ref_count - 1u].path : NULL;
    if (!first || !last || SEND0(first, "document") != document ||
        tni_document_index(base, SEND0(last, "document")) < 0 || INT0(first, "identification") != start ||
        (previous ? SEND0(previous, "lastEnd") != first : document != row->document) ||
        !tfni_review_path(base, job->span_count, path, name, document, start, &shunting)) return 0;
    if (previous && SEND0(SEND0(previous, "firstEnd"), "document") != document) ++base->handoffs;
    member = &job->retained_members[job->retained_ref_count++];
    member->path = path;
    member->span_index = job->span_count++;
    if (shunting) ++base->shunting_references;
    ++row->count;
    return 1;
}

static int tfni_itinerary_member(RbTrafitNetworkImport *job, const char *line)
{
    RbTni *base = &job->base;
    RbTniItinerary *item = &base->items[base->item_count - 1u];
    RbTrafitImportRef *ref = &job->itinerary_refs[base->references];
    if (item->count >= 1000u || base->references + job->retained_ref_count >= RB_TNI_MAX_REFS ||
        !tfni_xml_ref(base, line, "<path ", 0, &ref->name, NULL, &ref->document, &ref->start, NULL)) return 0;
    if (!item->count) {
        if (ref->document != tni_itinerary_document(base, item)) return 0;
        item->first_end = ref->start;
    }
    ref->span_index = job->span_count++;
    ++item->count;
    ++base->references;
    return 1;
}

static Id tfni_path_last(Id path)
{
    unsigned count = UINT0(path, "count");
    return count ? SEND0(AT(path, count - 1u), "lastEnd") : NULL;
}

static int tfni_plan_itineraries(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    unsigned i, j;
    for (i = 0; i < base->item_count; ++i) {
        const RbTniItinerary *item = &base->items[i];
        Id prior = NULL, prior_document = NULL;
        for (j = 0; j < item->count; ++j) {
            unsigned ordinal = item->first + j;
            RbTrafitImportRef *ref = &job->itinerary_refs[ordinal];
            const RbJsonValue *shunting;
            Id first = NULL, last = NULL;
            unsigned k;
            for (k = 0; k < job->path_count; ++k) {
                RbTrafitImportPath *path = &job->reviewed[k];
                if (path->shunting_body || path->document != ref->document || path->start != ref->start ||
                    !tni_match_name(path->name, ref->name)) continue;
                if (!CHAR1(path->name, "isEqualToString:", ref->name)) return 0;
                ref->pending = path;
                first = path->owner;
                last = path->last;
                break;
            }
            if (!ref->pending) {
                Id path = tfni_find(ref->document, "findPathWithName:startingAtEndWithID:", ref->name, ref->start);
                if (!observe_exact_class(path, g_lookup("OTPath"))) return 0;
                first = SEND0(path, "firstEnd");
                last = tfni_path_last(path);
                ref->existing = path;
            }
            if (!first || !last || SEND0(first, "document") != ref->document ||
                tni_document_index(base, SEND0(last, "document")) < 0 || INT0(first, "identification") != ref->start ||
                (j && prior != first)) return 0;
            if (ref->pending) {
                if (!tfni_read_span(base, ref->span_index, ref->pending->expected_array_id, last, &shunting) ||
                    shunting) return 0;
            } else if (!tfni_review_path(base, ref->span_index, ref->existing, ref->name, ref->document,
                                         ref->start, &shunting)) return 0;
            if (shunting) {
                base->shunting_reviews[ordinal] = shunting;
                ++base->shunting_references;
            }
            if (j && prior_document != ref->document) ++base->handoffs;
            prior = last;
            prior_document = ref->document;
        }
    }
    return 1;
}

typedef enum {
    TFNI_HEADER, TFNI_ROOT, TFNI_BANK, TFNI_PATHS, TFNI_PATH, TFNI_ITINERARIES, TFNI_ITINERARY,
    TFNI_IGNORED, TFNI_DONE
} RbTrafitImportPhase;

static const char *const tfni_open[] = {
    "<itineraries>", "<paths>", "<routes>", "<shuntings>", "<vertices>", "<edges>"
};
static const char *const tfni_close[] = {
    "</itineraries>", "</paths>", "</routes>", "</shuntings>", "</vertices>", "</edges>"
};

static int tfni_stock_row(const char *line, const char *tag, const char *const *keys, unsigned key_count,
                          unsigned required, int leaf, char *const *values)
{
    size_t size = strlen(tag);
    const char *p = line + 1;
    unsigned seen = 0;
    if (line[0] != '<' || strncmp(p, tag, size) || p[size] != ' ') return 0;
    p += size;
    while (*p == ' ') {
        const char *key;
        size_t length;
        unsigned i;
        /* The original exporter writes its topology rows with " />". */
        if (leaf && !strcmp(p, " />") &&
            (!strcmp(tag, "vertex") || !strcmp(tag, "stationvertex") || !strcmp(tag, "edge"))) {
            ++p;
            break;
        }
        while (*p == ' ') ++p;
        key = p;
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')) ++p;
        length = (size_t)(p - key);
        if (!length || *p++ != '=') return 0;
        for (i = 0; i < key_count; ++i)
            if (strlen(keys[i]) == length && !memcmp(keys[i], key, length)) break;
        if (i == key_count || (seen & (1u << i)) ||
            !treno_attribute_value(&p, values ? values[i] : NULL, RB_TRENO_NAME_TEXT)) return 0;
        seen |= 1u << i;
    }
    return (seen & required) == required && !strcmp(p, leaf ? "/>" : ">");
}

static int tfni_bind_stock_shunting(RbTrafitNetworkImport *job, const char *line)
{
    Id name, document, description;
    int start, has_description;
    unsigned i;
    if (job->active_stock_shunting ||
        !tfni_xml_ref(&job->base, line, "<shunting ", 1, &name, &description, &document, &start, &has_description) ||
        has_description) return 0;
    for (i = 0; i < job->path_count; ++i) {
        RbTrafitImportPath *row = &job->reviewed[i];
        if (!row->shunting_body || row->document != document || row->start != start ||
            !CHAR1(row->name, "isEqualToString:", name)) continue;
        if (*row->shunting_chain_sha) return 0;
        job->active_stock_shunting = row;
        job->shunting_vertex = 0u;
        rb_jbuf_init(&job->stock_shunting_chain);
        rb_jbuf_char(&job->stock_shunting_chain, '[');
        return !job->stock_shunting_chain.failed;
    }
    return 0;
}

static int tfni_stock_shunting_vertex(RbTrafitNetworkImport *job, const char *line)
{
    static const char *const keys[] = {"id", "documentname", "name", "station"};
    char number[RB_TRENO_NAME_TEXT], document[RB_TRENO_NAME_TEXT], stem[RB_TRENO_NAME_TEXT];
    char *values[] = {number, document, NULL, NULL};
    RbTrafitImportPath *row = job->active_stock_shunting;
    Id end;
    const char *tag;
    int id;
    if (!row || job->shunting_vertex >= UINT0(row->shunting_body, "count")) return 0;
    end = AT(row->shunting_body, job->shunting_vertex);
    if (!observe_exact_class(end, g_lookup("OTEndModel"))) return 0;
    tag = CHAR0(end, "isStationEndModel") ? "stationvertex" : "vertex";
    if (!tfni_stock_row(line, tag, keys, _countof(keys), 15u, 1, values) || !tfni_integer(number, &id) ||
        SEND0(end, "document") != row->document || INT0(end, "identification") != id) return 0;
    read_nsstring_utf8(SEND0(row->document, "fileNameWithoutPathAndExtension"), stem, sizeof(stem));
    if (!*stem || strcmp(document, stem)) return 0;
    if (job->shunting_vertex++) rb_jbuf_char(&job->stock_shunting_chain, ',');
    rb_jbuf_char(&job->stock_shunting_chain, '[');
    rb_jbuf_str(&job->stock_shunting_chain, stem);
    rb_jbuf_char(&job->stock_shunting_chain, ',');
    rb_jbuf_int(&job->stock_shunting_chain, id);
    rb_jbuf_char(&job->stock_shunting_chain, ']');
    return !job->stock_shunting_chain.failed;
}

static int tfni_finish_stock_shunting(RbTrafitNetworkImport *job)
{
    RbTrafitImportPath *row = job->active_stock_shunting;
    RbJsonBuf *chain = &job->stock_shunting_chain;
    if (!row || job->shunting_vertex != UINT0(row->shunting_body, "count")) return 0;
    rb_jbuf_char(chain, ']');
    if (chain->failed || !export_db_sha_bytes((const BYTE *)chain->data, (DWORD)chain->len, row->shunting_chain_sha) ||
        !tfni_verify_stock_shunting(row)) return 0;
    rb_jbuf_free(chain);
    job->active_stock_shunting = NULL;
    ++job->shunting_bank_verified;
    return 1;
}

static int tfni_ignored_line(RbTrafitNetworkImport *job, const char *line, RbTrafitImportPhase *phase)
{
    static const char *const movement[] = {"name", "documentname", "id", "description"};
    static const char *const vertices[] = {
        "id", "documentname", "name", "station", "neighbourid", "edge1", "edge2", "neighbourdocumentname"
    };
    static const char *const edges[] = {"id", "documentname", "vertex1", "vertex2", "length"};
    static const char *const aspect[] = {"code"};
    unsigned section = job->ignored_bank;
    int route = section == 2u;
    if (!job->ignored_state) {
        if (!strcmp(line, tfni_close[section])) {
            *phase = TFNI_BANK;
            return 1;
        }
        if (section == 4u) {
            if (!tfni_stock_row(line, "vertex", vertices, _countof(vertices), 31u, 1, NULL) &&
                !tfni_stock_row(line, "stationvertex", vertices, _countof(vertices), 31u, 1, NULL)) return 0;
        } else if (section == 5u) {
            if (!tfni_stock_row(line, "edge", edges, 5u, 31u, 1, NULL)) return 0;
        } else {
            if (!tfni_stock_row(line, route ? "route" : "shunting", movement, route ? 4u : 3u, 7u, 0, NULL) ||
                (!route && job->shunting_declarations && !tfni_bind_stock_shunting(job, line))) return 0;
            job->ignored_state = route ? 1u : 3u;
        }
        ++job->ignored_rows[section - 2u];
        return 1;
    }
    if (job->ignored_state == 1u) {
        if (strcmp(line, "<aspects>")) return 0;
        job->ignored_state = 2u;
        return 1;
    }
    if (job->ignored_state == 2u) {
        if (strcmp(line, "</aspects>")) return tfni_stock_row(line, "aspect", aspect, 1u, 1u, 1, NULL);
        job->ignored_state = 3u;
        return 1;
    }
    if (!strcmp(line, route ? "</route>" : "</shunting>")) {
        if (!route && job->shunting_declarations && !tfni_finish_stock_shunting(job)) return 0;
        job->ignored_state = 0;
        return 1;
    }
    if (!route && job->shunting_declarations) return tfni_stock_shunting_vertex(job, line);
    return tfni_stock_row(line, "vertex", vertices, 4u, 15u, 1, NULL) ||
           tfni_stock_row(line, "stationvertex", vertices, 4u, 15u, 1, NULL);
}

static int tfni_xml_line(RbTrafitNetworkImport *job, const char *line, RbTrafitImportPhase *phase, int *dtd)
{
    static const char empty_itinerary[] = "<itinerary>\n</itinerary>\n";
    RbTni *base = &job->base;
    int has_description = 1;
    while (*line == ' ' || *line == '\t') ++line;
    if (!*line) return 1;
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, line, -1, NULL, 0)) return 0;
    switch (*phase) {
    case TFNI_HEADER:
        if (strcmp(line, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>")) return 0;
        *phase = TFNI_ROOT;
        break;
    case TFNI_ROOT:
        if (!*dtd && !strcmp(line, "<!DOCTYPE trafit SYSTEM \"trafit.dtd\">")) {
            *dtd = 1;
            return 1;
        }
        if (strcmp(line, "<trafIT>")) return 0;
        *phase = TFNI_BANK;
        break;
    case TFNI_BANK: {
        unsigned i;
        for (i = 0; i < _countof(tfni_open); ++i) if (!strcmp(line, tfni_open[i])) break;
        if (i < _countof(tfni_open)) {
            if (job->collection_mask & (1u << i)) return 0;
            if (job->collection_count++ != i) job->stock_order = 0;
            job->collection_mask |= 1u << i;
            if (i == 0u) *phase = TFNI_ITINERARIES;
            else if (i == 1u) *phase = TFNI_PATHS;
            else {
                *phase = TFNI_IGNORED;
                job->ignored_bank = i;
            }
        } else {
            if (strcmp(line, "</trafIT>")) return 0;
            if (job->collection_mask == RB_TFNI_PATH_MASK) {
                static const char begin[] = "<itineraries>\n", end[] = "</itineraries>\n";
                /* The empty private entry resets the stock second-pass scratch without creating an Itinerary. */
                if (!treno_write_bytes(base->stage_file, begin, (DWORD)(sizeof(begin) - 1u)) ||
                    !treno_write_bytes(base->stage_file, empty_itinerary, (DWORD)(sizeof(empty_itinerary) - 1u)) ||
                    !treno_write_bytes(base->stage_file, end, (DWORD)(sizeof(end) - 1u))) return 0;
            } else if (job->collection_mask != RB_TFNI_MOVEMENT_MASK &&
                       (job->collection_mask != RB_TFNI_EXPORT_MASK || !job->stock_order)) return 0;
            *phase = TFNI_DONE;
        }
        break;
    }
    case TFNI_PATHS:
        if (!strcmp(line, "</paths>")) *phase = TFNI_BANK;
        else if (tfni_path_header(job, line, &has_description)) *phase = TFNI_PATH;
        else return 0;
        break;
    case TFNI_PATH:
        if (!strcmp(line, "</path>")) {
            const RbTrafitImportPath *row = &job->reviewed[job->path_count - 1u];
            if (!row->count || (row->retained && row->count != UINT0(row->materialized, "count"))) return 0;
            *phase = TFNI_PATHS;
        } else if (!strncmp(line, "<shunting ", 10u)) {
            if (!tfni_shunting_member(job, line)) return 0;
        } else if (!tfni_route_member(job, line)) return 0;
        break;
    case TFNI_ITINERARIES:
        if (!strcmp(line, "</itineraries>")) {
            /* An empty native entry clears parser scratch for the second pass. */
            if (!base->item_count && !job->retained_count &&
                !treno_write_bytes(base->stage_file, empty_itinerary, (DWORD)(sizeof(empty_itinerary) - 1u))) return 0;
            *phase = TFNI_BANK;
        } else if (tfni_itinerary_header(job, line, &has_description)) *phase = TFNI_ITINERARY;
        else return 0;
        break;
    case TFNI_ITINERARY:
        if (!strcmp(line, "</itinerary>")) {
            if (job->keeping_itinerary) {
                const RbTrafitKeptItinerary *retained = &job->retained[job->retained_count - 1u];
                if (!retained->count || retained->count != UINT0(retained->definition, "count")) return 0;
            } else if (!base->items[base->item_count - 1u].count) return 0;
            *phase = TFNI_ITINERARIES;
        } else if (job->keeping_itinerary) {
            /* The raw row was SHA-bound and just reconciled to the retained
             * object. Leave its private native entry empty so the modal
             * replacement branch is never requested. */
            return tfni_retained_member(job, line);
        } else if (!tfni_itinerary_member(job, line)) return 0;
        break;
    case TFNI_IGNORED:
        if (!tfni_ignored_line(job, line, phase)) return 0;
        break;
    default:
        return 0;
    }
    if (!has_description) {
        static const char description[] = " description=\"\">\n";
        return treno_write_bytes(base->stage_file, line, (DWORD)(strlen(line) - 1u)) &&
               treno_write_bytes(base->stage_file, description, (DWORD)(sizeof(description) - 1u));
    }
    return treno_write_bytes(base->stage_file, line, (DWORD)strlen(line)) && treno_write_bytes(base->stage_file, "\n", 1u);
}

static int tfni_stage_xml(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    RbTrafitImportPhase phase = TFNI_HEADER;
    int dtd = 0;
    LARGE_INTEGER source_size;
    BYTE buffer[8192];
    char line[RB_TRENO_XML_LINE];
    DWORD length, i;
    unsigned used = 0;
    int cross_itinerary_only, path_only;
    job->stock_order = 1;
    if (!GetFileSizeEx(base->source_xml, &source_size) || source_size.QuadPart <= 0 ||
        source_size.QuadPart > RB_TFNI_MAX_XML_BYTES) return 0;
    for (;;) {
        if (!ReadFile(base->source_xml, buffer, (DWORD)sizeof(buffer), &length, NULL)) return 0;
        if (!length) break;
        for (i = 0; i < length; ++i) {
            BYTE byte = buffer[i];
            if (byte == '\n') {
                if (used && line[used - 1u] == '\r') --used;
                line[used] = '\0';
                if (!tfni_xml_line(job, line, &phase, &dtd)) return 0;
                used = 0;
            } else {
                if (!byte || used + 1u >= sizeof(line)) return 0;
                line[used++] = (char)byte;
            }
        }
    }
    if (used) {
        line[used] = '\0';
        if (!tfni_xml_line(job, line, &phase, &dtd)) return 0;
    }
    if (phase != TFNI_DONE || job->shunting_bank_verified != job->shunting_declarations ||
        (base->itinerary_owners && base->item_count != base->itinerary_owners->count) ||
        (job->conflict_names && job->conflict_count != job->conflict_names->count) ||
        (base->expected_spans && job->span_count != base->expected_spans->count) ||
        !tfni_plan_itineraries(job)) return 0;
    /* With no Path declarations, the exact existing ordinary Paths must already
     * resolve across a bound connector handoff, with an explicit worksheet write plan. */
    cross_itinerary_only = base->dependency_count && job->collection_mask == RB_TFNI_MOVEMENT_MASK &&
        !job->path_count && !base->shunting_references && base->expected_spans &&
        base->itinerary_owners && base->handoffs;
    path_only = job->path_count && !base->item_count && !job->retained_count && job->path_writes &&
        base->expected_spans && !base->expected_spans->count && !base->itinerary_owners;
    if (path_only) return FlushFileBuffers(base->stage_file);
    if (job->collection_mask == RB_TFNI_PATH_MASK) return 0;
    return (!base->itinerary_owners || base->itinerary_owners->count || cross_itinerary_only) &&
           (job->collection_mask == RB_TFNI_EXPORT_MASK ||
            ((job->path_count || base->shunting_references) && (job->path_writes || base->item_count + job->retained_count)) ||
            ((!base->dependency_count || cross_itinerary_only) && base->expected_spans &&
             (base->item_count || job->retained_count))) &&
           (!base->dependency_count || base->handoffs || job->added_count || base->itinerary_owners) &&
           FlushFileBuffers(base->stage_file);
}

static int tfni_parser_boundary(Id inspector, int permit_entry_ready)
{
    static const char *const flags[] = {"xmlDestImportIsActive", "xmlItineraryImportIsActive",
        "xmlPathImportIsActive", "xmlTrafitPathImportIsActive", "xmlRouteRuleImportIsActive"};
    Class cls = g_lookup("OTDestInspector");
    unsigned i;
    for (i = 0; i < _countof(flags); ++i) {
        const Ivar *flag = g_get_ivar(cls, flags[i]);
        if (!flag || *((const BYTE *)inspector + flag->offset)) return 0;
    }
    return permit_entry_ready || tni_idle_parser(inspector);
}

static int tfni_native_parse(RbTni *job, Id xml_name, int paths)
{
    Class parser_class = g_lookup("OTXmlParser");
    const Ivar *mode = g_get_ivar(g_lookup("OTDestInspector"), "xmlTrafitPathImportIsActive");
    BYTE *active;
    Id parser;

    if (!parser_class || !mode || mode->offset != 619 || !tfni_parser_boundary(job->inspector, !paths)) return 0;
    active = (BYTE *)job->inspector + mode->offset;
    parser = SEND1(SEND0(parser_class, "alloc"), "initWithFile:", xml_name);
    if (!observe_exact_class(parser, parser_class)) return 0;
    __try {
        VOID_CHAR(parser, "setStandalone:", 1);
        VOID_CHAR(parser, "setDebug:", 0);
        VOID1(parser, "setImportController:", job->inspector);
        *active = (BYTE)(paths != 0);
        VOID0(parser, "parseXML");
    } __finally {
        *active = 0u;
        VOID0(parser, "release");
    }
    return !g_alert_triggered && tfni_parser_boundary(job->inspector, paths);
}

static int tfni_verify_paths(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    unsigned i, j;
    if (!tni_bound(base)) return 0;
    for (i = 0; i < job->path_count; ++i) {
        RbTrafitImportPath *row = &job->reviewed[i];
        Id path_list = SEND0(row->owner, "pathList");
        Id path = tfni_find(row->document, "findPathWithName:startingAtEndWithID:", row->name, row->start);
        unsigned same_owner = 0;
        for (j = 0; j < job->path_count; ++j) {
            if (job->reviewed[j].owner == row->owner && !job->reviewed[j].retained) ++same_owner;
        }
        if (!observe_exact_class(path, g_lookup("OTPath")) ||
            (row->materialized && row->materialized != path) || SEND0(path, "firstEnd") != row->owner ||
            SEND0(row->owner, "document") != row->document || INT0(path, "arrayStartID") != row->start ||
            !tfni_description_same(SEND0(path, "arrayDescription"), row->description) ||
            INT0(path, "arrayID") != row->expected_array_id ||
            INT0(row->owner, "highestGivenRspID") != row->original_highwater + (int)same_owner ||
            UINT0(path_list, "count") != row->owner_count_before + same_owner ||
            UINT0(path, "count") != row->count) return 0;
        if (row->shunting_body) {
            if (!tfni_verify_stock_shunting(row)) return 0;
            continue;
        }
        if (!tfni_path_owner(path, row->name, row->document, row->start, 0)) return 0;
        for (j = 0; j < row->count; ++j) {
            if (AT(path, j) != job->routes[row->first + j]) return 0;
        }
        row->materialized = path;
    }
    return 1;
}

static int tfni_ext_reference_matches(Id info, Id path, Id basename, int start)
{
    return observe_exact_class(info, g_lookup("OTArrayExtInfo")) &&
           CHAR1(SEND0(info, "arrayName"), "isEqualToString:", SEND0(path, "arrayName")) &&
           CHAR1(SEND0(info, "docFileName"), "isEqualToString:", basename) &&
           INT0(info, "arrayID") == INT0(path, "arrayID") && INT0(info, "arrayStartID") == start;
}

static int tfni_verify_kept_itinerary(RbTrafitNetworkImport *job, const RbTrafitKeptItinerary *row)
{
    RbTni *base = &job->base;
    Id local_refs = SEND0(row->definition, "pathInfoArray");
    Id index_refs = SEND0(row->index, "pathInfoExtArray");
    unsigned j;
    if (tfni_exact_member(SEND0(row->document, "destList"), row->name) != row->definition ||
        tni_find(base->global_dests, "arrayName", row->name) != row->definition ||
        tni_find(base->index, "itemName", row->name) != row->index ||
        !tfni_description_same(SEND0(row->definition, "arrayDescription"), row->description) ||
        UINT0(row->definition, "count") != row->count ||
        UINT0(local_refs, "count") != row->count || UINT0(index_refs, "count") != row->count) return 0;
    for (j = 0; j < row->count; ++j) {
        const RbTrafitKeptRef *member = &job->retained_members[row->first + j];
        const RbJsonValue *shunting;
        Id path = member->path;
        Id first = SEND0(path, "firstEnd");
        Id document = SEND0(first, "document");
        Id basename = SEND0(document, "fileNameWithoutPathAndExtension");
        Id name = SEND0(path, "arrayName");
        int start = INT0(first, "identification");
        if (!first || tni_document_index(base, document) < 0 ||
            tfni_find(document, "findPathWithName:startingAtEndWithID:", name, start) != path ||
            AT(row->definition, j) != path || (!j && INT0(row->index, "endIdentification") != start) ||
            !tfni_ext_reference_matches(AT(local_refs, j), path, basename, start) ||
            !tfni_ext_reference_matches(AT(index_refs, j), path, basename, start)) return 0;
        if (member->span_index != UINT_MAX) {
            if (!tfni_review_path(base, member->span_index, path, name, document, start, &shunting)) return 0;
        } else {
            Id body = member->shunting_body;
            if (!tfni_path_owner(path, name, document, start, body != NULL)) return 0;
            if (body && (UINT0(path, "count") != 1u || AT(path, 0) != body ||
                !observe_exact_class(body, g_lookup("OTShunting")) || CHAR0(body, "isDummyShunting") ||
                INT0(body, "indexOfFirstEndInOtherDoc") != -1)) return 0;
        }
    }
    return 1;
}

static int tfni_verify_retained_itineraries(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    unsigned i;
    for (i = 0; i < job->retained_count; ++i)
        if (!tfni_verify_kept_itinerary(job, &job->retained[i])) return 0;
    for (i = 0; i < job->conflict_count; ++i) {
        const RbTrafitKeptItinerary *old = &job->conflicts[i];
        if (!base->itineraries_applied || job->conflict_policy == RB_TFNI_CONFLICT_KEEP) {
            if (!tfni_verify_kept_itinerary(job, old)) return 0;
        } else if (tni_find(SEND0(old->document, "destList"), "arrayName", old->name) == old->definition ||
                   tni_find(base->global_dests, "arrayName", old->name) == old->definition ||
                   tni_find(base->index, "itemName", old->name) == old->index) {
            return 0;
        }
    }
    return 1;
}

static int tfni_link_resolved_paths(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    unsigned i;
    for (i = 0; i < base->references; ++i) {
        RbTrafitImportRef *ref = &job->itinerary_refs[i];
        const RbJsonValue *shunting;
        Id desired = ref->pending ? ref->pending->materialized : ref->existing;
        if (!desired || tfni_find(ref->document, "findPathWithName:startingAtEndWithID:", ref->name, ref->start) != desired ||
            !tfni_review_path(base, ref->span_index, desired, ref->name, ref->document, ref->start, &shunting) ||
            shunting != base->shunting_reviews[i]) return 0;
        base->paths[i] = desired;
    }
    return 1;
}

static int tfni_verify_new_itineraries(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    unsigned i, j;
    if (!tfni_link_resolved_paths(job) || !tni_verify_memory(base)) return 0;
    for (i = 0; i < base->item_count; ++i) {
        const RbTniItinerary *item = &base->items[i];
        if (item->skip) continue;
        Id document = tni_itinerary_document(base, item);
        Id itinerary = tfni_exact_member(SEND0(document, "destList"), item->name);
        Id index = tni_find(base->index, "itemName", item->name);
        Id local_refs = SEND0(itinerary, "pathInfoArray");
        Id index_refs = SEND0(index, "pathInfoExtArray");
        if (!itinerary || UINT0(local_refs, "count") != item->count ||
            UINT0(index_refs, "count") != item->count) return 0;
        for (j = 0; j < item->count; ++j) {
            unsigned ordinal = item->first + j;
            const RbTrafitImportRef *ref = &job->itinerary_refs[ordinal];
            Id path = base->paths[ordinal];
            Id basename = SEND0(ref->document, "fileNameWithoutPathAndExtension");
            if (!tfni_ext_reference_matches(AT(local_refs, j), path, basename, ref->start) ||
                !tfni_ext_reference_matches(AT(index_refs, j), path, basename, ref->start)) return 0;
        }
    }
    return 1;
}

static int tfni_authorize_path_writes(RbTrafitNetworkImport *job)
{
    unsigned i, ordinal = 0;
    for (i = 0; i < job->path_count; ++i) {
        const RbTrafitImportPath *path = &job->reviewed[i];
        const RbJsonValue *row;
        int document, start, array_id, index;
        if (path->retained) continue;
        index = tni_document_index(&job->base, path->document);
        if (index < 0) return 0;
        if (job->path_writes) {
            if (ordinal >= job->path_writes->count) return 0;
            row = job->path_writes->items[ordinal++];
            if (!row || row->type != RB_JSON_ARRAY || row->count != 3u ||
                !rb_json_as_int(row->items[0], &document) || document != index ||
                !rb_json_as_int(row->items[1], &start) || start != path->start ||
                !rb_json_as_int(row->items[2], &array_id) || array_id != path->expected_array_id) return 0;
        } else if (job->base.dependency_count) return 0;
        ++job->path_additions[index];
    }
    return !job->path_writes || ordinal == job->path_writes->count;
}

static int tfni_save_dependency(RbTni *base, RbTniDependency *row)
{
    char expected[65];
    BY_HANDLE_FILE_INFORMATION saved;
    if (!row->expected_dirty || !tni_bound(base) ||
        !save_all_existing_digest(row->path, expected) || strcmp(expected, row->sha)) return 0;
    treno_import_close(&row->copy_lock);
    row->save_attempted = 1;
    if (!((signed char (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
            row->doc, SEL("save:asGModel:"), 0, 0) || g_alert_triggered) return 0;
    row->expected_dirty = 0;
    if (!tni_bound(base) || !export_db_live_digest(&base->encoding, row->doc, expected) ||
        !strcmp(expected, row->sha) || !tni_file(row->path, expected, &row->copy_lock, &saved)) return 0;
    strcpy_s(row->output_sha, sizeof(row->output_sha), expected);
    row->saved = 1;
    return 1;
}

static int tfni_explicit_worksheet_writes(const RbTrafitNetworkImport *job)
{
    /* A one-worksheet span manifest binds every reference without owner or Path write lists. */
    return (!job->base.dependency_count && job->base.expected_spans != NULL) ||
           job->path_writes != NULL || job->base.itinerary_owners != NULL || job->conflict_names != NULL;
}

static int tfni_worksheet_changes(const RbTrafitNetworkImport *job, unsigned index)
{
    return job->path_additions[index] != 0u || job->base.itinerary_additions[index] != 0u ||
           job->base.itinerary_removals[index] != 0u;
}

static int tfni_apply_itineraries(RbTrafitNetworkImport *job, Id xml_name)
{
    RbTni *base = &job->base;
    unsigned i, kept = 0;
    int parsed = 0;
    if (g_trafit_itinerary_prompt) return 0;
    if (base->itinerary_replaced) {
        /* Native replacement retires the old index rows. The new rows already have
         * the candidate paths and must not go through the original-path rebinding. */
        for (i = 0; i < base->rebind_count; ++i) {
            unsigned j;
            for (j = 0; j < job->conflict_count; ++j)
                if (base->rebind_rows[i] == job->conflicts[j].index) break;
            if (j != job->conflict_count) continue;
            base->rebind_rows[kept] = base->rebind_rows[i];
            base->rebind_documents[kept++] = base->rebind_documents[i];
        }
        base->rebind_count = kept;
    }
    g_trafit_itinerary_prompt = job;
    __try {
        parsed = tfni_native_parse(base, xml_name, 0);
    } __finally {
        g_trafit_itinerary_prompt = NULL;
    }
    return parsed && job->conflict_prompts ==
        (job->conflict_policy == RB_TFNI_CONFLICT_REPLACE_ALL ? 1u : job->conflict_count);
}

static int tfni_save_pair(RbTrafitNetworkImport *job)
{
    RbTni *base = &job->base;
    char expected[65], indexed[65];
    BY_HANDLE_FILE_INFORMATION saved_owner;
    unsigned i;
    if (!tni_rebind_old_rows(base) || !export_db_live_digest(&base->encoding, base->index, indexed)) return 0;
    base->status = "worksheet_save_unverified";
    if (!tfni_explicit_worksheet_writes(job) || tfni_worksheet_changes(job, 0u)) {
        treno_import_close(&job->owner_copy_lock);
        base->worksheet_called = 1;
        if (!((signed char (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
                base->doc, SEL("save:asGModel:"), 0, 0) || g_alert_triggered ||
            !tni_bound(base) || CHAR0(base->doc, "isDirty") ||
            !export_db_live_digest(&base->encoding, base->doc, expected) ||
            !save_all_existing_digest(base->worksheet_path, base->worksheet_sha) ||
            strcmp(base->worksheet_sha, expected) ||
            (tfni_explicit_worksheet_writes(job) && (!strcmp(expected, base->source_ws_sha) ||
                 !tni_file(base->worksheet_path, expected, &job->owner_copy_lock, &saved_owner)))) return 0;
        base->worksheet_saved = 1;
    } else {
        if (CHAR0(base->doc, "isDirty") ||
            !save_all_existing_digest(base->worksheet_path, base->worksheet_sha) ||
            strcmp(base->worksheet_sha, base->source_ws_sha)) return 0;
        job->owner_unchanged = 1;
    }
    base->status = "dependency_save_unverified";
    for (i = 0; i < base->dependency_count; ++i) {
        if (tfni_worksheet_changes(job, i + 1u) && !tfni_save_dependency(base, &base->dependencies[i])) return 0;
    }
    base->status = "dest_save_unverified";
    if (!save_all_existing_digest(base->dest_path, expected) || strcmp(expected, base->source_dest_sha) ||
        !tni_backup_safe(base) || !export_db_live_digest(&base->encoding, base->index, expected) ||
        strcmp(expected, indexed)) return 0;
    base->dest_called = 1;
    VOID0(base->inspector, "writeDestInfoToFile");
    if (g_alert_triggered || !save_all_existing_digest(base->dest_path, base->dest_sha) ||
        strcmp(base->dest_sha, indexed) || !tfni_verify_paths(job) || !tfni_verify_new_itineraries(job) ||
        !tfni_verify_retained_itineraries(job)) return 0;
    base->dest_saved = 1;
    base->originals_ok = tni_originals_unchanged(base);
    return base->originals_ok;
}

static void tfni_run(void *raw)
{
    RbTrafitNetworkImport *job = (RbTrafitNetworkImport *)raw;
    RbTni *base = &job->base;
    Id graphics, xml_name;
    char path[RB_TRENO_PATH_TEXT], ansi[RB_MAX_PATH_LEN], stage_sha[65];
    BY_HANDLE_FILE_INFORMATION owner_copy;
    unsigned i;
    if (!tni_bind_inputs(base) || (tfni_explicit_worksheet_writes(job) &&
        !tni_file(base->worksheet_path, base->source_ws_sha, &job->owner_copy_lock, &owner_copy))) return;
    graphics = SEND0(base->doc, "graphicArray");
    if (!base->dependency_count) {
        for (i = 0; i < base->graphics_before; ++i) {
            if (observe_exact_class(AT(graphics, i), g_lookup("OTConnModel"))) return;
        }
    }
    if (!tni_refresh_global_itineraries(base)) return;
    if (!tni_stage(base) || !tfni_stage_xml(job) || !tfni_authorize_path_writes(job) ||
        !tfni_verify_retained_itineraries(job)) return;
    for (i = 0; i < base->item_count; ++i)
        if (!base->items[i].skip) ++base->itinerary_additions[base->items[i].owner_index];
    treno_import_close(&base->stage_file);
    base->stage_lock = CreateFileW(base->stage, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (base->stage_lock == INVALID_HANDLE_VALUE || !save_all_existing_digest(base->stage, job->parser_input_sha) ||
        !treno_import_path_text(base->stage, path, sizeof(path), ansi) ||
        !(xml_name = make_nsstring_ansi(ansi)) || !tni_disk_baselines(base) ||
        !tni_bound(base) || CHAR0(base->doc, "isDirty") || !tni_idle_parser(base->inspector)) return;

    base->status = "native_first_pass_unverified";
    for (i = 0; i < base->dependency_count; ++i)
        base->dependencies[i].expected_dirty = job->path_additions[i + 1u] != 0u;
    base->import_called = 1;
    if (!tfni_native_parse(base, xml_name, 1) || !tfni_verify_paths(job) ||
        !tfni_link_resolved_paths(job) || !tfni_verify_retained_itineraries(job) ||
        (CHAR0(base->doc, "isDirty") != 0) != (job->path_additions[0] != 0u) ||
        UINT0(base->definitions, "count") != base->definitions_before ||
        UINT0(base->global_dests, "count") != base->global_before ||
        UINT0(base->index, "count") != base->index_before) return;
    job->paths_parsed = 1;
    base->status = "native_second_pass_unverified";
    if (!save_all_existing_digest(base->stage, stage_sha) || strcmp(stage_sha, job->parser_input_sha) ||
        !tni_disk_baselines(base) || !tni_originals_unchanged(base) ||
        !tfni_apply_itineraries(job, xml_name)) return;
    base->itineraries_applied = 1;
    for (i = 0; i < base->dependency_count; ++i)
        base->dependencies[i].expected_dirty = tfni_worksheet_changes(job, i + 1u);
    if (!tfni_verify_paths(job) || !tfni_verify_new_itineraries(job) ||
        !tfni_verify_retained_itineraries(job) ||
        (CHAR0(base->doc, "isDirty") != 0) != tfni_worksheet_changes(job, 0u) ||
        !tni_disk_baselines(base) || !tni_originals_unchanged(base)) return;
    job->itineraries_parsed = 1;
    base->memory_verified = 1;
    if (!tfni_save_pair(job)) return;
    base->status = "imported_and_saved_pair";
}

static void tfni_receipt(RbTrafitNetworkImport *job, int invocation)
{
    RbTni *base = &job->base;
    RbExecCtx *ctx = base->ctx;
    RbJsonBuf *out = &ctx->response;
    const char *status = invocation == 1 && base->status ? base->status :
                         invocation == 1 ? "native_preflight_rejected" : "native_exception";
    unsigned i;
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "status", 0); rb_jbuf_str(out, status);
    rb_jbuf_key(out, "native_invocation_returned", 1); rb_jbuf_bool(out, invocation == 1);
    rb_jbuf_key(out, "doc_handle", 1); rb_jbuf_uint(out, base->handle);
    rb_jbuf_key(out, "native_parser_called", 1); rb_jbuf_bool(out, base->import_called);
    rb_jbuf_key(out, "native_paths_verified", 1); rb_jbuf_bool(out, job->paths_parsed);
    rb_jbuf_key(out, "native_itineraries_verified", 1); rb_jbuf_bool(out, job->itineraries_parsed);
    rb_jbuf_key(out, "worksheet_save_attempted", 1); rb_jbuf_bool(out, base->worksheet_called);
    rb_jbuf_key(out, "worksheet_saved", 1); rb_jbuf_bool(out, base->worksheet_saved);
    rb_jbuf_key(out, "owner_worksheet_unchanged", 1); rb_jbuf_bool(out, job->owner_unchanged && base->originals_ok);
    rb_jbuf_key(out, "dest_save_attempted", 1); rb_jbuf_bool(out, base->dest_called);
    rb_jbuf_key(out, "dest_saved", 1); rb_jbuf_bool(out, base->dest_saved);
    rb_jbuf_key(out, "original_sources_unchanged", 1); rb_jbuf_bool(out, base->originals_ok);
    rb_jbuf_key(out, "path_count", 1); rb_jbuf_uint(out, job->added_count);
    rb_jbuf_key(out, "itinerary_count", 1);
    rb_jbuf_uint(out, base->item_count - base->itinerary_skips);
    if (job->conflict_names) {
        rb_jbuf_key(out, "itinerary_addition_count", 1);
        rb_jbuf_uint(out, base->item_count - base->itinerary_replaced - base->itinerary_skips);
        rb_jbuf_key(out, "itinerary_conflict_policy", 1);
        rb_jbuf_str(out, g_trafit_conflict_policy_names[job->conflict_policy]);
        rb_jbuf_key(out, "native_conflict_prompt_count", 1); rb_jbuf_uint(out, job->conflict_prompts);
        rb_jbuf_key(out, "itinerary_replaced_count", 1);
        rb_jbuf_uint(out, job->itineraries_parsed ? base->itinerary_replaced : 0u);
        rb_jbuf_key(out, "itinerary_kept_conflict_count", 1);
        rb_jbuf_uint(out, job->itineraries_parsed ? base->itinerary_skips : 0u);
        rb_jbuf_key(out, "itinerary_conflict_names", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < job->conflict_count; ++i) {
            char name[RB_TRENO_NAME_TEXT];
            read_nsstring_utf8(job->conflicts[i].name, name, sizeof(name));
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_str(out, name);
        }
        rb_jbuf_char(out, ']');
    }
    rb_jbuf_key(out, "reviewed_path_references", 1); rb_jbuf_uint(out, job->span_count);
    rb_jbuf_key(out, "native_shunting_path_references", 1);
    rb_jbuf_uint(out, job->itineraries_parsed ? base->shunting_references : 0u);
    if (base->dependency_count) tni_receipt_dependencies(base, out, base->memory_verified && base->originals_ok);
    if (base->itinerary_owners && job->itineraries_parsed) {
        unsigned written = 0;
        rb_jbuf_key(out, "native_itinerary_owners", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < base->item_count; ++i) {
            if (base->items[i].skip) continue;
            if (written++) rb_jbuf_char(out, ',');
            rb_jbuf_uint(out, base->items[i].owner_index);
        }
        rb_jbuf_char(out, ']');
        rb_jbuf_key(out, "itinerary_additions_by_document", 1); rb_jbuf_char(out, '[');
        for (i = 0; i <= base->dependency_count; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_uint(out, base->itinerary_additions[i]);
        }
        rb_jbuf_char(out, ']');
        if (job->conflict_names) {
            rb_jbuf_key(out, "native_reviewed_itinerary_owners", 1); rb_jbuf_char(out, '[');
            for (i = 0; i < base->item_count; ++i) {
                if (i) rb_jbuf_char(out, ',');
                rb_jbuf_uint(out, base->items[i].owner_index);
            }
            rb_jbuf_char(out, ']');
            rb_jbuf_key(out, "itinerary_removals_by_document", 1); rb_jbuf_char(out, '[');
            for (i = 0; i <= base->dependency_count; ++i) {
                if (i) rb_jbuf_char(out, ',');
                rb_jbuf_uint(out, base->itinerary_removals[i]);
            }
            rb_jbuf_char(out, ']');
        }
    }
    rb_jbuf_key(out, "full_stock_export_layout", 1); rb_jbuf_bool(out, job->collection_mask == RB_TFNI_EXPORT_MASK && job->stock_order);
    rb_jbuf_key(out, "retained_identical_path_count", 1);
    rb_jbuf_uint(out, job->paths_parsed ? job->path_count - job->added_count : 0u);
    rb_jbuf_key(out, "retained_shunting_path_declarations", 1);
    rb_jbuf_uint(out, job->paths_parsed ? job->shunting_declarations : 0u);
    rb_jbuf_key(out, "retained_identical_itinerary_count", 1);
    rb_jbuf_uint(out, job->itineraries_parsed ? job->retained_count : 0u);
    rb_jbuf_key(out, "ignored_collection_counts", 1); rb_jbuf_char(out, '{');
    if (job->collection_mask == RB_TFNI_EXPORT_MASK && job->stock_order) {
        static const char *const keys[] = {"routes", "shuntings", "vertices", "edges"};
        for (i = 0; i < _countof(keys); ++i) {
            rb_jbuf_key(out, keys[i], i != 0u); rb_jbuf_uint(out, job->ignored_rows[i]);
        }
    }
    rb_jbuf_char(out, '}');
    export_db_put_string(out, "source_xml_sha256", *job->parser_input_sha ? base->source_xml_sha : NULL);
    export_db_put_string(out, "parser_input_sha256", *job->parser_input_sha ? job->parser_input_sha : NULL);
    export_db_put_string(out, "candidate_worksheet_path", base->worksheet_text);
    export_db_put_string(out, "candidate_dest_path", base->dest_text);
    export_db_put_string(out, "candidate_worksheet_sha256", *base->worksheet_sha ? base->worksheet_sha : NULL);
    export_db_put_string(out, "candidate_dest_sha256", *base->dest_sha ? base->dest_sha : NULL);
    if (job->paths_parsed) {
        unsigned emitted = 0;
        rb_jbuf_key(out, "native_paths", 1); rb_jbuf_raw(out, "[");
        for (i = 0; i < job->path_count; ++i) {
            char name[RB_TRENO_NAME_TEXT];
            const RbTrafitImportPath *path = &job->reviewed[i];
            if (path->retained) continue;
            read_nsstring_utf8(path->name, name, sizeof(name));
            if (emitted++) rb_jbuf_raw(out, ",");
            rb_jbuf_raw(out, "{");
            rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, name);
            rb_jbuf_key(out, "start_end_id", 1); rb_jbuf_int(out, path->start);
            rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, path->expected_array_id);
            if (base->dependency_count) {
                rb_jbuf_key(out, "document_index", 1);
                rb_jbuf_int(out, tni_document_index(base, path->document));
            }
            rb_jbuf_raw(out, "}");
        }
        rb_jbuf_raw(out, "]");
    }
    end_ok_json(out);
}

static void handle_native_trafit_network_import(RbExecCtx *ctx)
{
    const RbJsonValue *p = ctx->params;
    const char *ws_sha = rb_json_as_string(rb_json_get(p, "source_worksheet_sha256"));
    const char *dest_sha = rb_json_as_string(rb_json_get(p, "source_dest_sha256"));
    const char *xml_sha = rb_json_as_string(rb_json_get(p, "xml_sha256"));
    const RbJsonValue *manifest = rb_json_get(p, "worksheet_dependencies");
    const RbJsonValue *documents = rb_json_get(manifest, "worksheets");
    const RbJsonValue *spans = rb_json_get(manifest, "expected_path_spans");
    const RbJsonValue *path_writes = rb_json_get(manifest, "path_writes");
    const RbJsonValue *owners = rb_json_get(manifest, "itinerary_owners");
    const RbJsonValue *conflicts = rb_json_get(p, "itinerary_conflicts");
    const RbJsonValue *conflict_names = rb_json_get(conflicts, "names");
    RbTrafitConflictPolicy policy = RB_TFNI_CONFLICT_UNREVIEWED;
    RbTrafitNetworkImport *job;
    RbTni *base;
    unsigned i;
    int invocation = -1;
    if (!p || p->count != 8u + (manifest != NULL) + (conflicts != NULL) ||
        !valid_sha256_text(ws_sha) || !valid_sha256_text(dest_sha) ||
        !valid_sha256_text(xml_sha)) goto invalid;
    if (conflicts) {
        const char *choice = rb_json_as_string(rb_json_get(conflicts, "policy"));
        if (conflicts->type != RB_JSON_OBJECT || conflicts->count != 2u || !choice ||
            !conflict_names || conflict_names->type != RB_JSON_ARRAY || !conflict_names->count ||
            conflict_names->count > RB_TNI_MAX_ITEMS) goto invalid;
        for (i = 1u; i < _countof(g_trafit_conflict_policy_names); ++i) {
            if (!strcmp(choice, g_trafit_conflict_policy_names[i])) {
                policy = (RbTrafitConflictPolicy)i;
                break;
            }
        }
        if (policy == RB_TFNI_CONFLICT_UNREVIEWED) goto invalid;
        for (i = 0; i < conflict_names->count; ++i) {
            const char *name = rb_json_as_string(conflict_names->items[i]);
            if (!name || !*name || strlen(name) >= RB_TRENO_NAME_TEXT) goto invalid;
        }
    }
    if (manifest && (manifest->type != RB_JSON_OBJECT ||
                     manifest->count != 2u + (path_writes != NULL) + (owners != NULL) ||
                     !documents || documents->type != RB_JSON_ARRAY ||
                     documents->count >= RB_MAX_DOCS || !spans || spans->type != RB_JSON_ARRAY ||
                     (!spans->count && !path_writes) || spans->count > RB_TNI_MAX_REFS ||
                     (path_writes && (path_writes->type != RB_JSON_ARRAY || (!path_writes->count && spans->count) ||
                                      path_writes->count > RB_TNI_MAX_ITEMS)) ||
                     (owners && (owners->type != RB_JSON_ARRAY ||
                                 (!owners->count && (!documents->count || path_writes)) ||
                                 owners->count > RB_TNI_MAX_ITEMS || owners->count > spans->count)))) goto invalid;
    job = (RbTrafitNetworkImport *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAFIT_NETWORK_IMPORT_UNAVAILABLE", "Allocation failed");
        return;
    }
    base = &job->base;
    if (!tni_convert(rb_json_as_string(rb_json_get(p, "source_worksheet_path")), base->source_ws_path) ||
        !tni_convert(rb_json_as_string(rb_json_get(p, "source_dest_path")), base->source_dest_path) ||
        !tni_convert(rb_json_as_string(rb_json_get(p, "candidate_dest_path")), base->dest_path) ||
        !tni_convert(rb_json_as_string(rb_json_get(p, "xml_path")), base->xml_path) ||
        !worksheet_file_suffix(base->source_ws_path, L".opentrack") ||
        !worksheet_file_suffix(base->source_dest_path, L".dest") || !worksheet_file_suffix(base->dest_path, L".dest") ||
        !worksheet_file_suffix(base->xml_path, L".xml")) {
        HeapFree(GetProcessHeap(), 0, job);
        goto invalid;
    }
    base->ctx = ctx;
    job->conflict_policy = policy;
    job->conflict_names = conflict_names;
    strcpy_s(base->source_ws_sha, sizeof(base->source_ws_sha), ws_sha);
    strcpy_s(base->source_dest_sha, sizeof(base->source_dest_sha), dest_sha);
    strcpy_s(base->source_xml_sha, sizeof(base->source_xml_sha), xml_sha);
    if (manifest) {
        if (documents->count) {
            base->dependencies = (RbTniDependency *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY,
                                                             documents->count * sizeof(*base->dependencies));
            if (!base->dependencies) {
                HeapFree(GetProcessHeap(), 0, job);
                write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRAFIT_NETWORK_IMPORT_UNAVAILABLE",
                                 "Worksheet dependency allocation failed");
                return;
            }
        }
        base->dependency_count = (unsigned)documents->count;
        base->expected_spans = spans;
        base->itinerary_owners = owners;
        job->path_writes = path_writes;
        for (i = 0; i < base->dependency_count; ++i) {
            if (!tni_read_dependency(documents->items[i], &base->dependencies[i], 0)) {
                tni_close_dependencies(base);
                HeapFree(GetProcessHeap(), 0, job);
                goto invalid;
            }
        }
    }
    __try {
        invocation = rb_exception_invoke(tfni_run, job, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    tfni_receipt(job, invocation);
    treno_import_close(&base->stage_lock);
    treno_import_close(&base->stage_file);
    treno_import_close(&job->owner_copy_lock);
    if (*base->stage) (void)DeleteFileW(base->stage);
    treno_import_close(&base->candidate_directory);
    treno_import_close(&base->source_xml);
    treno_import_close(&base->source_dest);
    treno_import_close(&base->source_worksheet);
    tni_close_dependencies(base);
    if (base->ordinary_paths) VOID0(base->ordinary_paths, "release");
    rb_jbuf_free(&job->stock_shunting_chain);
    for (i = 0; i < job->conflict_count; ++i) {
        if (job->conflicts[i].definition) VOID0(job->conflicts[i].definition, "release");
        if (job->conflicts[i].index) VOID0(job->conflicts[i].index, "release");
    }
    HeapFree(GetProcessHeap(), 0, job);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Bind the worksheet candidate, original hashes, candidate Dest, and any complete dependencies or reviewed conflict decisions");
}
