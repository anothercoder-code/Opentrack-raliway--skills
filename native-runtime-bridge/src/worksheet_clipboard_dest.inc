/* Retained local destinations for ordinary Path paste. The stock resolver is not invoked
 * here: matching every reference against its exact owner prevents the name-fallback setter. */
#define RB_CLIP_TARGET_DESTS_MAX 32u

typedef struct {
    Id dest, infos, references[RB_CLIP_ROUTES_MAX];
    unsigned count, path_rows[RB_CLIP_ROUTES_MAX];
    int array_id, start_id, first_end, last_end;
    char name[129];
} RbClipTargetDest;

typedef struct {
    Id entry, infos, references[RB_CLIP_ROUTES_MAX];
    unsigned dest_row;
} RbClipTargetDestInfo;

typedef struct {
    Id dests, inspector_dests, inspector_infos, courses;
    unsigned count, inspector_count, info_count;
    unsigned inspector_rows[RB_CLIP_TARGET_DESTS_MAX];
    RbClipTargetDest rows[RB_CLIP_TARGET_DESTS_MAX];
    RbClipTargetDestInfo info_rows[RB_CLIP_TARGET_DESTS_MAX];
    char native_stem[129];
} RbClipTargetDestCatalog;

static int worksheet_clip_dest_ref(Id ref, const RbClipPriorPath *path, Id stem)
{
    Id file, name;
    if (!observe_exact_class(ref, g_lookup("OTArrayExtInfo")) ||
        INT0(ref, "arrayID") != path->array_id || INT0(ref, "arrayStartID") != path->start_id) return 0;
    file = SEND0(ref, "docFileName");
    name = SEND0(ref, "arrayName");
    return file && name && CHAR1(file, "isKindOfClass:", g_lookup("NSString")) &&
           CHAR1(name, "isKindOfClass:", g_lookup("NSString")) &&
           CHAR1(file, "isEqualToString:", stem) &&
           CHAR1(name, "isEqualToString:", SEND0(path->path, "arrayName"));
}

static int worksheet_clip_target_dest(Id dest, const RbClipPriorPaths *prior, Id stem, RbClipTargetDest *row)
{
    unsigned i, j;
    int next_id;
    row->dest = dest;
    if (!observe_exact_class(dest, g_lookup("OTDest")) ||
        !worksheet_clip_prior_path_name(SEND0(dest, "arrayName"), row->name, sizeof(row->name))) return 0;
    row->count = UINT0(dest, "count");
    row->infos = SEND0(dest, "pathInfoArray");
    row->array_id = INT0(dest, "arrayID");
    row->start_id = INT0(dest, "arrayStartID");
    if (!row->count || row->count > RB_CLIP_ROUTES_MAX || UINT0(row->infos, "count") != row->count) return 0;
    next_id = INT0(SEND0(dest, "firstEnd"), "identification");
    row->first_end = next_id;
    if (row->array_id < -1 || (row->start_id != -1 && row->start_id != next_id)) return 0;
    for (i = 0; i < row->count; ++i) {
        const RbClipPriorPath *path;
        Id actual = AT(dest, i), ref = AT(row->infos, i);
        unsigned matches = 0u;
        for (j = 0; j < prior->count; ++j) {
            if (prior->rows[j].path == actual) {
                ++matches;
                row->path_rows[i] = j;
            }
        }
        if (matches != 1u) return 0;
        path = &prior->rows[row->path_rows[i]];
        if (path->start_id != next_id || !worksheet_clip_dest_ref(ref, path, stem) ||
            SEND0(path->owner, "pathList") != path->list) return 0;
        for (j = 0; j < prior->count; ++j)
            if (j != row->path_rows[i] && prior->rows[j].start_id == next_id &&
                prior->rows[j].array_id == path->array_id) return 0;
        for (j = 0; j < i; ++j) if (row->references[j] == ref) return 0;
        row->references[i] = ref;
        next_id = path->routes[path->count - 1u].terminal_id;
    }
    row->last_end = next_id;
    {
        const RbClipPriorPath *first = &prior->rows[row->path_rows[0]];
        const RbClipPriorPath *last = &prior->rows[row->path_rows[row->count - 1u]];
        Id terminal = SEND0(last->routes[last->count - 1u].route, "lastEnd");
        return SEND0(dest, "firstEnd") == first->owner && SEND0(dest, "lastEnd") == terminal &&
               INT0(terminal, "identification") == next_id;
    }
}

static int worksheet_clip_target_dest_info(Id info, const RbClipPriorPaths *prior,
                                            const RbClipTargetDestCatalog *catalog, Id doc, Id stem,
                                            RbClipTargetDestInfo *row)
{
    Id item_name, file;
    unsigned i, matches = 0u;
    if (!observe_exact_class(info, g_lookup("OTDestInfo"))) return 0;
    item_name = SEND0(info, "itemName");
    file = SEND0(info, "docFileName");
    if (!item_name || !file || !CHAR1(item_name, "isKindOfClass:", g_lookup("NSString")) ||
        !CHAR1(file, "isKindOfClass:", g_lookup("NSString")) ||
        !CHAR1(file, "isEqualToString:", SEND0(doc, "docFileName"))) return 0;
    row->entry = info;
    for (i = 0; i < catalog->count; ++i) {
        if (CHAR1(item_name, "isEqualToString:", SEND0(catalog->rows[i].dest, "arrayName"))) {
            row->dest_row = i;
            ++matches;
        }
    }
    if (matches != 1u) return 0;
    {
        const RbClipTargetDest *dest = &catalog->rows[row->dest_row];
        row->infos = SEND0(info, "pathInfoExtArray");
        if (INT0(info, "endIdentification") != dest->first_end ||
            UINT0(row->infos, "count") != dest->count) return 0;
        for (i = 0; i < dest->count; ++i) {
            Id ref = AT(row->infos, i);
            if (!worksheet_clip_dest_ref(ref, &prior->rows[dest->path_rows[i]], stem)) return 0;
            row->references[i] = ref;
        }
    }
    return 1;
}

static int worksheet_clip_target_dests_snapshot(Id app, Id doc, const RbClipPriorPaths *prior,
                                                RbClipTargetDestCatalog *out)
{
    Id inspector = SEND0(app, "getDestInspector"), stem;
    unsigned i, j;
    memset(out, 0, sizeof(*out));
    out->courses = export_db_root(export_db_controller(app, &g_export_db_spec[2]), &g_export_db_spec[2]);
    if (!observe_exact_class(inspector, g_lookup("OTDestInspector")) ||
        !observe_exact_class(out->courses, g_lookup("OTCourseList")) ||
        UINT0(out->courses, "count") || UINT0(SEND0(out->courses, "incidentArray"), "count")) return 0;
    out->dests = SEND0(doc, "destList");
    out->inspector_dests = SEND0(inspector, "destList");
    out->inspector_infos = SEND0(inspector, "destInfoList");
    if ((!observe_exact_class(out->dests, g_lookup("OTMutableArray")) &&
         !observe_exact_class(out->dests, g_lookup("OTDestList"))) ||
        !observe_exact_class(out->inspector_dests, g_lookup("OTDestList")) ||
        (out->inspector_infos && !observe_exact_class(out->inspector_infos, g_lookup("OTDestInfoList")))) return 0;
    out->count = UINT0(out->dests, "count");
    out->inspector_count = UINT0(out->inspector_dests, "count");
    out->info_count = UINT0(out->inspector_infos, "count");
    if (out->count > RB_CLIP_TARGET_DESTS_MAX || out->inspector_count > out->count || out->info_count > out->count)
        return 0;
    if (!out->count) return 1;
    stem = SEND0(doc, "fileNameWithoutPathAndExtension");
    if (!worksheet_clip_prior_path_name(stem, out->native_stem, sizeof(out->native_stem))) return 0;
    for (i = 0; i < out->count; ++i) {
        if (!worksheet_clip_target_dest(AT(out->dests, i), prior, stem, &out->rows[i])) return 0;
        for (j = 0; j < i; ++j) if (!strcmp(out->rows[i].name, out->rows[j].name)) return 0;
    }
    for (i = 0; i < out->inspector_count; ++i) {
        Id actual = AT(out->inspector_dests, i);
        for (j = 0; j < out->count; ++j) if (actual == out->rows[j].dest) break;
        if (j == out->count) return 0;
        out->inspector_rows[i] = j;
        for (j = 0; j < i; ++j) if (out->inspector_rows[j] == out->inspector_rows[i]) return 0;
    }
    for (i = 0; i < out->info_count; ++i) {
        if (!worksheet_clip_target_dest_info(AT(out->inspector_infos, i), prior, out, doc, stem, &out->info_rows[i]))
            return 0;
        for (j = 0; j < i; ++j) if (out->info_rows[j].dest_row == out->info_rows[i].dest_row) return 0;
    }
    return 1;
}

static int worksheet_clip_target_dests_unchanged(Id app, Id doc, const RbClipPriorPaths *prior,
                                                 const RbClipTargetDestCatalog *expected)
{
    RbClipTargetDestCatalog observed;
    return worksheet_clip_target_dests_snapshot(app, doc, prior, &observed) &&
           !memcmp(expected, &observed, sizeof(observed));
}

static int worksheet_clip_target_dest_digest(const RbClipTargetDestCatalog *catalog, char digest[65])
{
    Id roots = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 4u);
    if (!roots) return 0;
    VOID1(roots, "addObject:", catalog->dests);
    VOID1(roots, "addObject:", catalog->inspector_dests);
    if (catalog->inspector_infos) VOID1(roots, "addObject:", catalog->inspector_infos);
    VOID1(roots, "addObject:", catalog->courses);
    return worksheet_clip_survivor_sha(roots, digest);
}

static void worksheet_clip_write_target_dests(RbJsonBuf *out, const RbClipTargetDestCatalog *catalog,
                                               const char *sha)
{
    unsigned i, j;
    rb_jbuf_key(out, "prior_target_catalog_sha256", 1); rb_jbuf_str(out, sha);
    rb_jbuf_key(out, "prior_target_catalog_objects_unchanged", 1); rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "prior_target_document_stem", 1); rb_jbuf_str(out, catalog->native_stem);
    rb_jbuf_key(out, "prior_target_itineraries", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < catalog->count; ++i) {
        const RbClipTargetDest *row = &catalog->rows[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, row->name);
        rb_jbuf_key(out, "array_id", 1); rb_jbuf_int(out, row->array_id);
        rb_jbuf_key(out, "array_start_id", 1); rb_jbuf_int(out, row->start_id);
        rb_jbuf_key(out, "first_end_id", 1); rb_jbuf_int(out, row->first_end);
        rb_jbuf_key(out, "last_end_id", 1); rb_jbuf_int(out, row->last_end);
        rb_jbuf_key(out, "prior_path_indices", 1); rb_jbuf_char(out, '[');
        for (j = 0; j < row->count; ++j) {
            if (j) rb_jbuf_char(out, ',');
            rb_jbuf_uint(out, row->path_rows[j]);
        }
        rb_jbuf_char(out, ']');
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "prior_target_inspector_dests", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < catalog->inspector_count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_uint(out, catalog->inspector_rows[i]);
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "prior_target_inspector_dest_infos", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < catalog->info_count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_uint(out, catalog->info_rows[i].dest_row);
    }
    rb_jbuf_char(out, ']');
}
