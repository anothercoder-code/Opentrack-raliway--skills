/* Original Course "Search Itineraries" accepts explicit loaded documents and
 * private copies of the two SHA-bound catalog archives in a one-shot worker. */
#define RB_COURSE_SEARCH_COURSES 16u
#define RB_COURSE_SEARCH_NAMES 32u
#define RB_COURSE_SEARCH_ROWS 50000u

static int g_course_itinerary_search_used = 0;

typedef struct {
    const char *id;
    Id course;
    Id before;
    Id after;
    unsigned visits;
} RbCourseSearchRow;

static int course_search_bound_file(const char *path, const char *sha, const WCHAR *extension,
                                    WCHAR *wide, char *ansi)
{
    char error[120], digest[65];
    return valid_sha256_text(sha) &&
           rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, RB_MAX_PATH_LEN, error, sizeof(error)) &&
           worksheet_file_suffix(wide, extension) &&
           live_regular_digest(wide, digest) && !strcmp(sha, digest);
}

static int course_search_documents(const RbJsonValue *documents, Id list)
{
    size_t i, j;
    int handles[RB_MAX_DOCS];
    dismiss_startup_empty_untitled_docs(get_controller());
    list = SEND0(g_lookup("OTDocument"), "documentList");
    if (!documents || documents->type != RB_JSON_ARRAY || !documents->count ||
        documents->count > RB_MAX_DOCS || !list || UINT0(list, "count") != documents->count)
        return 0;
    for (i = 0; i < documents->count; ++i) {
        const RbJsonValue *item = documents->items[i];
        const char *sha = rb_json_as_string(rb_json_get(item, "sha256"));
        RbDocSlot *slot;
        char digest[65];
        if (!item || item->type != RB_JSON_OBJECT || item->count != 2u || !valid_sha256_text(sha) ||
            !rb_json_as_int(rb_json_get(item, "doc_handle"), &handles[i]) || handles[i] < 1) return 0;
        for (j = 0; j < i; ++j) if (handles[j] == handles[i]) return 0;
        slot = rb_policy_find_doc(&g_policy, (unsigned)handles[i]);
        if (!slot || !doc_is_live((Id)slot->doc_ptr) || CHAR0((Id)slot->doc_ptr, "isDirty") ||
            observe_document(slot->source_path) != (Id)slot->doc_ptr ||
            !live_regular_digest(slot->source_path, digest) || strcmp(sha, digest)) return 0;
    }
    return 1;
}

static int course_search_valid_names(Id names)
{
    unsigned i, count;
    if (!names) return 0;
    count = UINT0(names, "count");
    if (count > RB_COURSE_SEARCH_NAMES) return 0;
    for (i = 0; i < count; ++i) {
        char name[RB_MAX_NAME_LEN + 1u];
        read_nsstring_utf8(AT(names, i), name, sizeof(name));
        if (!name[0]) return 0;
    }
    return 1;
}

static void course_search_write_names(RbExecCtx *ctx, Id names, unsigned from)
{
    unsigned i, count = UINT0(names, "count");
    rb_jbuf_char(&ctx->response, '[');
    for (i = from; i < count; ++i) {
        char name[RB_MAX_NAME_LEN + 1u];
        read_nsstring_utf8(AT(names, i), name, sizeof(name));
        if (i != from) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, name);
    }
    rb_jbuf_char(&ctx->response, ']');
}

static void handle_search_course_itineraries(RbExecCtx *ctx)
{
    const RbJsonValue *documents = rb_json_get(ctx->params, "documents");
    const RbJsonValue *ids = rb_json_get(ctx->params, "course_ids");
    const char *courses_path = rb_json_as_string(rb_json_get(ctx->params, "courses_path"));
    const char *courses_sha = rb_json_as_string(rb_json_get(ctx->params, "courses_sha256"));
    const char *timetable_path = rb_json_as_string(rb_json_get(ctx->params, "timetable_path"));
    const char *timetable_sha = rb_json_as_string(rb_json_get(ctx->params, "timetable_sha256"));
    const char *target_path = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    WCHAR courses_wide[RB_MAX_PATH_LEN], timetable_wide[RB_MAX_PATH_LEN], target_wide[RB_MAX_PATH_LEN];
    char courses_ansi[RB_MAX_PATH_LEN], timetable_ansi[RB_MAX_PATH_LEN], target_ansi[RB_MAX_PATH_LEN];
    char error[120], digest[65];
    Id app = get_controller(), doc_list = SEND0(g_lookup("OTDocument"), "documentList");
    Id inspector, controller, timetable_controller, old_timetable, courses, timetable, file;
    Id unarchiver = g_lookup("NSUnarchiver"), archiver = g_lookup("NSArchiver");
    const Ivar *timetable_ivar = g_get_ivar(g_lookup("OTTimetableController"), "timetableDict");
    RbCourseSearchRow rows[RB_COURSE_SEARCH_COURSES];
    unsigned itinerary_count;
    size_t i, j;

    if (!ctx->params || ctx->params->count != 7u || !ids || ids->type != RB_JSON_ARRAY ||
        !ids->count || ids->count > RB_COURSE_SEARCH_COURSES ||
        !course_search_documents(documents, doc_list) ||
        !course_search_bound_file(courses_path, courses_sha, L".courses", courses_wide, courses_ansi) ||
        !course_search_bound_file(timetable_path, timetable_sha, L".timetable", timetable_wide, timetable_ansi) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target_path, target_wide, RB_MAX_PATH_LEN,
                                            target_ansi, sizeof(target_ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(target_wide, L".courses") || !live_plain_path(target_wide, 0)) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_SEARCH_BINDING",
                         "Bind all clean original worksheets and the two catalog hashes, with a fresh .courses target");
        return;
    }
    if (!app || !unarchiver || !archiver || !timetable_ivar || !CHAR0(app, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_SEARCH_UNAVAILABLE",
                         "The dedicated original session cannot save the result");
        return;
    }
    controller = SEND0(app, "courseController");
    inspector = SEND0(app, "getDestInspector");
    timetable_controller = SEND0(app, "timetableController");
    if (!observe_exact_class(controller, g_lookup("OTCourseController")) ||
        !observe_exact_class(inspector, g_lookup("OTDestInspector")) ||
        !observe_exact_class(timetable_controller, g_lookup("OTTimetableController")) ||
        !SEND0(inspector, "destList")) goto invalid_catalog;

    g_course_itinerary_search_used = 1;
    courses = SEND1(unarchiver, "unarchiveObjectWithFile:", make_nsstring_ansi(courses_ansi));
    timetable = SEND1(unarchiver, "unarchiveObjectWithFile:", make_nsstring_ansi(timetable_ansi));
    file = make_nsstring_ansi(target_ansi);
    if (!observe_exact_class(courses, g_lookup("OTCourseList")) || !timetable || !file ||
        !CHAR1(timetable, "isKindOfClass:", g_lookup("NSDictionary")) ||
        !UINT0(timetable, "count") || UINT0(timetable, "count") > RB_COURSE_SEARCH_ROWS) goto invalid_catalog;
    for (i = 0; i < ids->count; ++i) {
        const char *id = rb_json_as_string(ids->items[i]);
        Id course, native_id, names;
        if (!valid_observe_course_id(id)) goto invalid_catalog;
        for (j = 0; j < i; ++j) if (!strcmp(rows[j].id, id)) goto invalid_catalog;
        native_id = make_nsstring_ansi(id);
        course = SEND1(courses, "getItemWithCourseID:", native_id);
        if (!observe_exact_class(course, g_lookup("OTCourse")) ||
            !CHAR1(SEND0(course, "courseID"), "isEqualToString:", native_id)) goto invalid_catalog;
        names = SEND0(course, "destNameArray");
        if (!course_search_valid_names(names)) goto invalid_catalog;
        rows[i].id = id;
        rows[i].course = course;
        rows[i].before = SEND1(g_lookup("NSArray"), "arrayWithArray:", names);
        if (!rows[i].before) goto invalid_catalog;
    }
    VOID0(inspector, "updateDestList");
    itinerary_count = UINT0(SEND0(inspector, "destList"), "count");
    if (!itinerary_count || itinerary_count > RB_COURSE_SEARCH_ROWS) goto invalid_catalog;

    /* No persistence or controller bank changes extend beyond this call. An
     * exception retires the isolated process before another editing request. */
    memcpy(&old_timetable, (const BYTE *)timetable_controller + timetable_ivar->offset, sizeof(Id));
    memcpy((BYTE *)timetable_controller + timetable_ivar->offset, &timetable, sizeof(Id));
    for (i = 0; i < ids->count; ++i) {
        Id id = SEND0(rows[i].course, "courseID");
        Id visits = SEND1(timetable_controller, "arrayOfTimetableEntriesForCourseID:", id);
        unsigned before;
        rows[i].visits = visits ? UINT0(visits, "count") : 0u;
        if (visits) VOID0(visits, "release");
        if (!rows[i].visits || rows[i].visits > RB_COURSE_SEARCH_ROWS) goto restore_invalid;
        VOID1(controller, "searchItinerariesForCourse:", rows[i].course);
        rows[i].after = SEND0(rows[i].course, "destNameArray");
        before = UINT0(rows[i].before, "count");
        if (!course_search_valid_names(rows[i].after) || UINT0(rows[i].after, "count") < before)
            goto restore_invalid;
        for (j = 0; j < before; ++j) {
            if (!CHAR1(AT(rows[i].after, (unsigned)j), "isEqualToString:", AT(rows[i].before, (unsigned)j)))
                goto restore_invalid;
        }
    }
    memcpy((BYTE *)timetable_controller + timetable_ivar->offset, &old_timetable, sizeof(Id));

    if (!live_regular_digest(courses_wide, digest) || strcmp(digest, courses_sha) ||
        !live_regular_digest(timetable_wide, digest) || strcmp(digest, timetable_sha) ||
        !course_search_documents(documents, doc_list) ||
        GetFileAttributesW(target_wide) != INVALID_FILE_ATTRIBUTES ||
        !BOOL2(archiver, "archiveRootObject:toFile:", courses, file) || !live_regular_digest(target_wide, digest)) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_SEARCH_SAVE_FAILED",
                         "The original Course catalog could not be saved from the bound inputs");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "native_itineraries", 0); rb_jbuf_uint(&ctx->response, itinerary_count);
    rb_jbuf_key(&ctx->response, "target_sha256", 1); rb_jbuf_str(&ctx->response, digest);
    rb_jbuf_key(&ctx->response, "courses", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < ids->count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, rows[i].id);
        rb_jbuf_key(&ctx->response, "timetable_visit_count", 1); rb_jbuf_uint(&ctx->response, rows[i].visits);
        rb_jbuf_key(&ctx->response, "old_itineraries", 1); course_search_write_names(ctx, rows[i].before, 0);
        rb_jbuf_key(&ctx->response, "new_itineraries", 1);
        course_search_write_names(ctx, rows[i].after, UINT0(rows[i].before, "count"));
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;

restore_invalid:
    memcpy((BYTE *)timetable_controller + timetable_ivar->offset, &old_timetable, sizeof(Id));
invalid_catalog:
    write_error_json(&ctx->response, ctx->id_val, "COURSE_SEARCH_CATALOG",
                     "Unable to resolve a supported Course, timetable row set, or original itinerary catalog");
}

