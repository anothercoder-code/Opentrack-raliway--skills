/* Closed ordinary worksheet Path dependencies for the private stock OTTypes package. */
static int worksheet_clip_route_cut_catalogs(Id app, Id doc, char digest[65]);

static Id worksheet_clip_route_at_row(const Id *models, const RbClipMixRoute *row)
{
    Id list = SEND0(models[row->owner], "routeList");
    return row->ordinal < UINT0(list, "count") ? AT(list, row->ordinal) : NULL;
}

static unsigned worksheet_clip_path_count_at_end(const RbClipMixArchive *saved, unsigned owner)
{
    unsigned i, count = 0u;
    for (i = 0; i < saved->path_count; ++i) if (saved->paths[i].owner == owner) ++count;
    return count;
}

static int worksheet_clip_reviewed_path_end(const RbJsonValue *paths, int id)
{
    unsigned i;
    if (!paths) return 0;
    for (i = 0; i < paths->count; ++i) {
        int start;
        if (rb_json_as_int(rb_json_get(paths->items[i], "start_id"), &start) && start == id) return 1;
    }
    return 0;
}

static Id worksheet_clip_path_at(const Id *models, const RbClipMixPath *row)
{
    Id list = SEND0(models[row->owner], "pathList");
    if (!observe_exact_class(list, g_lookup("OTPathList")) || row->ordinal >= UINT0(list, "count")) return NULL;
    return AT(list, row->ordinal);
}

static int worksheet_clip_path_scope(const RbClipMixArchive *saved, const Id *models, Id app,
                                    Id doc, int installed, int source)
{
    Id graphics, documents;
    unsigned i, found = 0u;
    char catalog_sha[65];
    if (!saved->path_count) return 1;
    if (source) dismiss_startup_empty_untitled_docs(app);
    documents = SEND0(g_lookup("OTDocument"), "documentList");
    if ((source && (UINT0(documents, "count") != 1u || AT(documents, 0) != doc)) ||
        UINT0(SEND0(doc, "arrayOfOccupationInfos"), "count") ||
        (source && !worksheet_clip_route_cut_catalogs(app, doc, catalog_sha))) return 0;
    graphics = SEND0(doc, "graphicArray");
    if (!graphics || UINT0(graphics, "count") > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
    for (i = 0; i < UINT0(graphics, "count"); ++i) {
        Id model = AT(graphics, i);
        unsigned count;
        int position;
        if (!CHAR0(model, "isEndModel") && !CHAR0(model, "isConnModel")) continue;
        count = UINT0(SEND0(model, "pathList"), "count");
        if (!count) continue;
        position = worksheet_clip_mix_index(models, saved->count, model);
        if (position < 0 && !source) continue; /* Existing target Paths have their own before/after audit. */
        if (!installed || position < 0 || count != worksheet_clip_path_count_at_end(saved, (unsigned)position) ||
            count > saved->path_count - found) return 0;
        found += count;
    }
    return found == (installed ? saved->path_count : 0u);
}

static int worksheet_clip_paths_readback(const RbClipMixArchive *saved, const Id *models,
                                        int renumbered, int expanded)
{
    Id checked_infos[RB_CLIP_ROUTES_MAX * RB_CLIP_ROUTES_MAX];
    unsigned i, j, checked_count = 0u;
    for (i = 0; i < saved->path_count; ++i) {
        const RbClipMixPath *row = &saved->paths[i];
        Id path = worksheet_clip_path_at(models, row), infos, name, desc;
        int start = renumbered ? INT0(models[row->owner], "identification") : row->start_id;
        int id = renumbered ? (int)(worksheet_clip_route_count_at_end(saved, row->owner) + row->ordinal) :
                              row->array_id;
        char observed_name[129], observed_desc[65] = {0};
        if (!observe_exact_class(path, g_lookup("OTPath")) || CHAR0(path, "isShuntingPath") ||
            UINT0(path, "count") != (expanded ? row->count : 1u) ||
            INT0(path, "arrayID") != id || INT0(path, "arrayStartID") != start ||
            SEND0(path, "firstEnd") != models[row->owner]) return 0;
        infos = SEND0(path, "routeInfoArray");
        name = SEND0(path, "arrayName");
        desc = SEND0(path, "arrayDescription");
        if (UINT0(infos, "count") != row->count || !name ||
            !CHAR1(name, "isKindOfClass:", g_lookup("NSString")) ||
            (desc && (!CHAR1(desc, "isKindOfClass:", g_lookup("NSString")) ||
                      !worksheet_clip_survivor_sha(desc, observed_desc)))) return 0;
        read_nsstring_utf8(name, observed_name, sizeof(observed_name));
        if (strcmp(observed_name, row->name) || strcmp(observed_desc, row->description_sha)) return 0;
        for (j = 0; j < row->count; ++j) {
            const RbClipMixRoute *reviewed = &saved->routes[row->route_indices[j]];
            Id route = worksheet_clip_route_at_row(models, reviewed), info = AT(infos, j), saved_name;
            unsigned previous;
            if (!observe_exact_class(route, g_lookup("OTRoute")) ||
                !observe_exact_class(info, g_lookup("OTArrayInfo")) ||
                INT0(info, "arrayID") != INT0(route, "arrayID") ||
                INT0(info, "arrayStartID") != INT0(route, "arrayStartID") ||
                ((expanded || !j) && AT(path, j) != route)) return 0;
            saved_name = SEND0(info, "arrayName");
            if (!saved_name || !CHAR1(saved_name, "isKindOfClass:", g_lookup("NSString")) ||
                !CHAR1(saved_name, "isEqualToString:", SEND0(route, "arrayName"))) return 0;
            for (previous = 0; previous < checked_count; ++previous)
                if (checked_infos[previous] == info) return 0;
            if (checked_count >= _countof(checked_infos)) return 0;
            checked_infos[checked_count++] = info;
        }
    }
    return 1;
}

static int worksheet_clip_bind_paths(RbClipMixArchive *saved, const Id *models, const RbJsonValue *paths,
                                     Id app, Id doc)
{
    unsigned i, j;
    if (!paths) return 1;
    for (i = 0; i < paths->count; ++i) {
        const RbJsonValue *item = paths->items[i], *indices = rb_json_get(item, "route_indices");
        const char *name = rb_json_as_string(rb_json_get(item, "name"));
        RbClipMixPath *row = &saved->paths[i];
        Id list, path, desc;
        unsigned entries, used = 0u;
        if (!item || item->type != RB_JSON_OBJECT || item->count != 4u || !name || !name[0] ||
            strlen(name) >= sizeof(row->name) || !indices || indices->type != RB_JSON_ARRAY ||
            !indices->count || indices->count > saved->route_count ||
            !rb_json_as_int(rb_json_get(item, "array_id"), &row->array_id) || row->array_id < 0 ||
            !rb_json_as_int(rb_json_get(item, "start_id"), &row->start_id) || row->start_id < 0) return 0;
        row->count = (unsigned)indices->count;
        for (j = 0; j < row->count; ++j) {
            const RbClipMixRoute *route;
            int index;
            if (!rb_json_as_int(indices->items[j], &index) || index < 0 || (unsigned)index >= saved->route_count ||
                (used & (1u << (unsigned)index))) return 0;
            used |= 1u << (unsigned)index;
            row->route_indices[j] = (unsigned)index;
            route = &saved->routes[index];
            if (j) {
                const RbClipMixRoute *prior = &saved->routes[row->route_indices[j - 1u]];
                if (prior->ends[prior->end_count - 1u] != (int)route->owner) return 0;
            } else {
                if (route->start_id != row->start_id) return 0;
                row->owner = route->owner;
            }
        }
        list = SEND0(models[row->owner], "pathList");
        entries = UINT0(list, "count");
        if (!observe_exact_class(list, g_lookup("OTPathList")) || !entries || entries > paths->count) return 0;
        for (row->ordinal = 0u; row->ordinal < entries; ++row->ordinal)
            if (INT0(AT(list, row->ordinal), "arrayID") == row->array_id) break;
        if (row->ordinal == entries) return 0;
        path = AT(list, row->ordinal);
        if (!observe_exact_class(path, g_lookup("OTPath"))) return 0;
        for (j = 0; j < i; ++j)
            if (row->owner == saved->paths[j].owner && row->ordinal == saved->paths[j].ordinal) return 0;
        for (j = 0; j < saved->route_count; ++j)
            if (saved->routes[j].owner == row->owner && saved->routes[j].array_id == row->array_id) return 0;
        strcpy_s(row->name, sizeof(row->name), name);
        desc = SEND0(path, "arrayDescription");
        if (desc && (!CHAR1(desc, "isKindOfClass:", g_lookup("NSString")) ||
                     !worksheet_clip_survivor_sha(desc, row->description_sha))) return 0;
    }
    saved->path_count = (unsigned)paths->count;
    return worksheet_clip_paths_readback(saved, models, 0, 1) &&
           worksheet_clip_path_scope(saved, models, app, doc, 1, 1);
}

static int worksheet_clip_path_reviews_match(const RbClipMixArchive *saved, const RbJsonValue *paths)
{
    unsigned i, j;
    if (!saved->path_count) return paths == NULL;
    if (!paths || paths->count != saved->path_count) return 0;
    for (i = 0; i < saved->path_count; ++i) {
        const RbClipMixPath *row = &saved->paths[i];
        const RbJsonValue *item = paths->items[i], *indices = rb_json_get(item, "route_indices");
        const char *name = rb_json_as_string(rb_json_get(item, "name"));
        int id, start;
        if (!item || item->type != RB_JSON_OBJECT || item->count != 4u || !name || strcmp(name, row->name) ||
            !rb_json_as_int(rb_json_get(item, "array_id"), &id) || id != row->array_id ||
            !rb_json_as_int(rb_json_get(item, "start_id"), &start) || start != row->start_id ||
            !indices || indices->type != RB_JSON_ARRAY || indices->count != row->count) return 0;
        for (j = 0; j < row->count; ++j) {
            int index;
            if (!rb_json_as_int(indices->items[j], &index) || index < 0 ||
                (unsigned)index != row->route_indices[j]) return 0;
        }
    }
    return 1;
}

static int worksheet_clip_paths_after_copy(const RbClipMixArchive *saved, Id root)
{
    Id models[RB_CLIP_MIX_MAX];
    unsigned i;
    if (!saved->path_count) return 1;
    if (UINT0(root, "count") != saved->count) return 0;
    for (i = 0; i < saved->count; ++i) models[i] = AT(root, i);
    return worksheet_clip_paths_readback(saved, models, 0, 1);
}

static int worksheet_clip_restore_paths(const RbClipMixArchive *saved, const Id *models)
{
    unsigned i, j;
    for (i = 0; i < saved->path_count; ++i) {
        const RbClipMixPath *row = &saved->paths[i];
        Id path = worksheet_clip_path_at(models, row), infos = SEND0(path, "routeInfoArray");
        if (UINT0(infos, "count") != row->count) return 0;
        for (j = 0; j < row->count; ++j) {
            Id info = AT(infos, j), route = worksheet_clip_route_at_row(models, &saved->routes[row->route_indices[j]]);
            if (!observe_exact_class(route, g_lookup("OTRoute")) ||
                !observe_exact_class(info, g_lookup("OTArrayInfo"))) return 0;
            VOID_INT(info, "setArrayID:", INT0(route, "arrayID"));
            VOID_INT(info, "setArrayStartID:", INT0(route, "arrayStartID"));
        }
    }
    for (i = 0; i < saved->count; ++i) {
        if (!worksheet_clip_path_count_at_end(saved, i)) continue;
        VOID0(models[i], "removePathWithUncompleteFirstRoute");
        VOID0(models[i], "updatePath");
    }
    return worksheet_clip_paths_readback(saved, models, 1, 1);
}

static void worksheet_clip_write_paths(RbJsonBuf *out, const RbClipMixArchive *saved, const Id *target)
{
    unsigned i, j;
    if (!saved->path_count) return;
    rb_jbuf_key(out, "local_paths", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < saved->path_count; ++i) {
        const RbClipMixPath *row = &saved->paths[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "source_start_id", 1); rb_jbuf_int(out, row->start_id);
        rb_jbuf_key(out, "source_array_id", 1); rb_jbuf_int(out, row->array_id);
        rb_jbuf_key(out, "native_list_ordinal", 1); rb_jbuf_uint(out, row->ordinal);
        rb_jbuf_key(out, "route_indices", 1); rb_jbuf_char(out, '[');
        for (j = 0; j < row->count; ++j) {
            if (j) rb_jbuf_char(out, ',');
            rb_jbuf_uint(out, row->route_indices[j]);
        }
        rb_jbuf_char(out, ']');
        if (target) {
            Id path = worksheet_clip_path_at(target, row);
            rb_jbuf_key(out, "target_start_id", 1); rb_jbuf_int(out, INT0(path, "arrayStartID"));
            rb_jbuf_key(out, "target_array_id", 1); rb_jbuf_int(out, INT0(path, "arrayID"));
            rb_jbuf_key(out, "original_expansion_verified", 1); rb_jbuf_bool(out, 1);
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}


#define RB_CLIP_PRIOR_TARGET_PATHS_MAX 32u
#define RB_CLIP_PRIOR_TARGET_OWNER_ROUTES_MAX 64u

typedef struct {
    Id route, list, info;
    int start_id, array_id, terminal_id;
    unsigned ordinal;
    char name[129], route_order_sha[65];
} RbClipPriorPathRoute;

typedef struct {
    Id owner, list, path, infos;
    int start_id, array_id;
    unsigned ordinal, count;
    char name[129];
    RbClipPriorPathRoute routes[RB_CLIP_ROUTES_MAX];
} RbClipPriorPath;

typedef struct {
    unsigned count;
    RbClipPriorPath rows[RB_CLIP_PRIOR_TARGET_PATHS_MAX];
} RbClipPriorPaths;

static int worksheet_clip_prior_path_name(Id name, char *out, size_t cap)
{
    if (!name || !CHAR1(name, "isKindOfClass:", g_lookup("NSString"))) return 0;
    read_nsstring_utf8(name, out, cap);
    return out[0] && strlen(out) < cap - 1u;
}

static int worksheet_clip_prior_path_routes(Id path, Id owner, Id doc, RbClipPriorPath *row)
{
    Id next = owner;
    unsigned i, j;
    row->infos = SEND0(path, "routeInfoArray");
    row->count = UINT0(path, "count");
    if (!row->count || row->count > RB_CLIP_ROUTES_MAX || UINT0(row->infos, "count") != row->count) return 0;
    for (i = 0; i < row->count; ++i) {
        RbClipPriorPathRoute *record = &row->routes[i];
        Id route = AT(path, i), info = AT(row->infos, i), name, info_name, terminal;
        LONG list_ids[2u * RB_CLIP_PRIOR_TARGET_OWNER_ROUTES_MAX];
        unsigned ends;
        if (!observe_exact_class(route, g_lookup("OTRoute")) ||
            !observe_exact_class(info, g_lookup("OTArrayInfo")) ||
            INT0(route, "indexOfFirstEndInOtherDoc") != -1 || SEND0(route, "firstEnd") != next) return 0;
        record->start_id = INT0(next, "identification");
        record->array_id = INT0(route, "arrayID");
        record->list = SEND0(next, "routeList");
        record->info = info;
        record->route = route;
        if (!observe_exact_class(record->list, g_lookup("OTRouteList")) ||
            record->array_id < 0 || INT0(route, "arrayStartID") != record->start_id ||
            INT0(info, "arrayID") != record->array_id || INT0(info, "arrayStartID") != record->start_id) return 0;
        ends = UINT0(route, "count");
        if (ends < 2u || ends > RB_SELECTION_MAX_CANVAS_VIEWS) return 0;
        for (j = 0; j < ends; ++j) {
            Id end = AT(route, j);
            if (!observe_exact_class(end, g_lookup("OTEndModel")) || SEND0(end, "document") != doc ||
                find_end_by_id(doc, INT0(end, "identification")) != end) return 0;
        }
        terminal = AT(route, ends - 1u);
        record->terminal_id = INT0(terminal, "identification");
        for (j = 0; j < i; ++j)
            if (row->routes[j].info == info) return 0;
        ends = UINT0(record->list, "count");
        if (!ends || ends > RB_CLIP_PRIOR_TARGET_OWNER_ROUTES_MAX) return 0;
        record->ordinal = ends;
        for (j = 0; j < ends; ++j) {
            Id candidate = AT(record->list, j);
            if (!observe_exact_class(candidate, g_lookup("OTRoute"))) return 0;
            list_ids[2u * j] = INT0(candidate, "arrayID");
            list_ids[2u * j + 1u] = INT0(candidate, "arrayStartID");
            if (list_ids[2u * j] != record->array_id) continue;
            if (candidate != route || record->ordinal != ends) return 0;
            record->ordinal = j;
        }
        if (!export_db_sha_bytes((const BYTE *)list_ids, (DWORD)(2u * ends * sizeof(list_ids[0])),
                                 record->route_order_sha)) return 0;
        name = SEND0(route, "arrayName");
        info_name = SEND0(info, "arrayName");
        if (record->ordinal == ends || !name || !info_name ||
            !CHAR1(info_name, "isKindOfClass:", g_lookup("NSString")) ||
            !CHAR1(info_name, "isEqualToString:", name) ||
            !worksheet_clip_prior_path_name(name, record->name, sizeof(record->name))) return 0;
        next = terminal;
    }
    return 1;
}

static int worksheet_clip_prior_paths_snapshot(Id prior, Id doc, RbClipPriorPaths *out)
{
    unsigned i, j;
    memset(out, 0, sizeof(*out));
    for (i = 0; i < UINT0(prior, "count"); ++i) {
        Id model = AT(prior, i), list;
        unsigned count;
        if (!CHAR0(model, "isEndModel") && !CHAR0(model, "isConnModel")) continue;
        list = SEND0(model, "pathList");
        count = UINT0(list, "count");
        if (!count) continue;
        if (!observe_exact_class(model, g_lookup("OTEndModel")) || SEND0(model, "document") != doc ||
            !observe_exact_class(list, g_lookup("OTPathList")) ||
            count > RB_CLIP_PRIOR_TARGET_PATHS_MAX - out->count) return 0;
        for (j = 0; j < count; ++j) {
            Id path = AT(list, j);
            RbClipPriorPath *row = &out->rows[out->count++];
            row->owner = model;
            row->list = list;
            row->path = path;
            row->ordinal = j;
            row->start_id = INT0(model, "identification");
            row->array_id = INT0(path, "arrayID");
            if (!observe_exact_class(path, g_lookup("OTPath")) || CHAR0(path, "isShuntingPath") ||
                row->array_id < 0 || INT0(path, "arrayStartID") != row->start_id ||
                SEND0(path, "firstEnd") != model ||
                !worksheet_clip_prior_path_name(SEND0(path, "arrayName"), row->name, sizeof(row->name)) ||
                !worksheet_clip_prior_path_routes(path, model, doc, row)) return 0;
        }
    }
    return 1;
}

static int worksheet_clip_prior_paths_unchanged(Id prior, Id doc, const RbClipPriorPaths *expected)
{
    RbClipPriorPaths observed;
    return worksheet_clip_prior_paths_snapshot(prior, doc, &observed) &&
           !memcmp(expected, &observed, sizeof(observed));
}

static void worksheet_clip_write_prior_paths(RbJsonBuf *out, const RbClipPriorPaths *paths)
{
    unsigned i, j;
    rb_jbuf_key(out, "prior_target_paths", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < paths->count; ++i) {
        const RbClipPriorPath *row = &paths->rows[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "start_id", 1); rb_jbuf_int(out, row->start_id);
        rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, row->array_id);
        rb_jbuf_key(out, "native_list_ordinal", 1); rb_jbuf_uint(out, row->ordinal);
        rb_jbuf_key(out, "routes", 1); rb_jbuf_char(out, '[');
        for (j = 0; j < row->count; ++j) {
            const RbClipPriorPathRoute *route = &row->routes[j];
            if (j) rb_jbuf_char(out, ',');
            rb_jbuf_char(out, '{');
            rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, route->name);
            rb_jbuf_key(out, "start_id", 1); rb_jbuf_int(out, route->start_id);
            rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, route->array_id);
            rb_jbuf_key(out, "terminal_id", 1); rb_jbuf_int(out, route->terminal_id);
            rb_jbuf_key(out, "native_list_ordinal", 1); rb_jbuf_uint(out, route->ordinal);
            rb_jbuf_key(out, "owner_route_order_sha256", 1); rb_jbuf_str(out, route->route_order_sha);
            rb_jbuf_char(out, '}');
        }
        rb_jbuf_char(out, ']');
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "prior_target_path_objects_unchanged", 1); rb_jbuf_bool(out, 1);
}
