/* Licensed Course and Itinerary Inspector actions, keeping the stock Save panel. */
#define RB_COURSE_CORRIDOR_CATALOGS 4u
#define RB_COURSE_CORRIDOR_SIGNS 256u
#define RB_COURSE_CORRIDOR_OPEN 256u

typedef enum {
    RB_COURSE_CORRIDOR_INSPECTED, RB_COURSE_CORRIDOR_QUEUED, RB_COURSE_CORRIDOR_PANEL,
    RB_COURSE_CORRIDOR_SAVED, RB_COURSE_CORRIDOR_NO_CREATION,
    RB_COURSE_CORRIDOR_STALE, RB_COURSE_CORRIDOR_UNVERIFIED, RB_COURSE_CORRIDOR_CANCELLED
} RbCourseCorridorState;

typedef enum {
    RB_CORRIDOR_PANEL_OPERATOR, RB_CORRIDOR_PANEL_SAVE, RB_CORRIDOR_PANEL_CANCEL
} RbCorridorPanelDecision;

typedef struct {
    int path_result, spec_result, folder_result;
    char path[MAX_PATH], spec[MAX_PATH], folder[MAX_PATH];
} RbCorridorPanelProbe;

typedef struct {
    unsigned handle, epoch;
    Id object;
    HANDLE lock;
    WCHAR path[RB_MAX_PATH_LEN];
    char sha[65];
} RbCourseCorridorDocument;

typedef struct {
    Id root;
    HANDLE lock;
    WCHAR path[RB_MAX_PATH_LEN];
    char sha[65], live_sha[65];
} RbCourseCorridorCatalog;

typedef struct {
    Id controller, course, info, dest, first_end;
    int row;
    char course_id[RB_MAX_NAME_LEN + 1u], itinerary_name[RB_MAX_NAME_LEN + 1u];
} RbCourseCorridorSelection;

typedef struct {
    unsigned id, document_count, open_count, sign_count, axis_count;
    UINT_PTR timer;
    RbCourseCorridorState state;
    RbCorridorPanelDecision panel_decision;
    int panel_observed, panel_response_verified;
    const char *panel_stage;
    int panel_command_posted, panel_dialog_returned, panel_dialog_accepted, panel_file_ok_seen;
    DWORD panel_dialog_error;
    char panel_native_filename[MAX_PATH];
    RbCorridorPanelProbe panel_initial, panel_ready, panel_file_ok;
    int from_course;
    Id app, preferences, inspector, timetable, document_controller;
    RbCourseCorridorSelection selection;
    Id open[RB_COURSE_CORRIDOR_OPEN];
    RbCourseCorridorDocument documents[RB_MAX_DOCS];
    RbCourseCorridorCatalog catalogs[RB_COURSE_CORRIDOR_CATALOGS];
    char signs[RB_COURSE_CORRIDOR_SIGNS][RB_MAX_NAME_LEN + 1u];
    WCHAR target[RB_MAX_PATH_LEN];
    char target_text[RB_SAVE_ALL_TEXT], target_ansi[RB_MAX_PATH_LEN], output_sha[65];
} RbCourseCorridorJob;

static RbCourseCorridorJob *g_course_corridor;
static unsigned g_course_corridor_next;

#include "native_course_corridor_save_panel.inc"

static int native_course_corridor_pending(void)
{
    return g_course_corridor && (g_course_corridor->state == RB_COURSE_CORRIDOR_QUEUED ||
                                 g_course_corridor->state == RB_COURSE_CORRIDOR_PANEL);
}

static void course_corridor_unlock(RbCourseCorridorJob *job)
{
    unsigned i;
    for (i = 0; i < job->document_count; ++i) treno_import_close(&job->documents[i].lock);
    for (i = 0; i < RB_COURSE_CORRIDOR_CATALOGS; ++i) treno_import_close(&job->catalogs[i].lock);
}

static Id course_corridor_course_outlet(Id controller, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTCourseController"), name);
    Id result = NULL;
    if (ivar) memcpy(&result, (const BYTE *)controller + ivar->offset, sizeof(result));
    return result;
}

static int course_corridor_bind_documents(RbCourseCorridorJob *job, const RbJsonValue *documents)
{
    size_t i;
    if (!course_search_documents(documents, SEND0(g_lookup("OTDocument"), "documentList"))) return 0;
    for (i = 0; i < documents->count; ++i) {
        const RbJsonValue *item = documents->items[i];
        const char *sha = rb_json_as_string(rb_json_get(item, "sha256"));
        RbCourseCorridorDocument *document = &job->documents[i];
        BY_HANDLE_FILE_INFORMATION info;
        RbDocSlot *slot;
        int handle;
        if (!rb_json_as_int(rb_json_get(item, "doc_handle"), &handle)) return 0;
        slot = rb_policy_find_doc(&g_policy, (unsigned)handle);
        if (!slot) return 0;
        job->document_count++;
        document->handle = slot->handle_id;
        document->epoch = slot->doc_epoch;
        document->object = (Id)slot->doc_ptr;
        wcscpy_s(document->path, _countof(document->path), slot->source_path);
        strcpy_s(document->sha, sizeof(document->sha), sha);
        if (!tni_file(document->path, document->sha, &document->lock, &info)) return 0;
    }
    return 1;
}

static int course_corridor_documents_current(const RbCourseCorridorJob *job)
{
    Id documents = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned i;
    if (!documents || UINT0(documents, "count") != job->document_count) return 0;
    for (i = 0; i < job->document_count; ++i) {
        const RbCourseCorridorDocument *document = &job->documents[i];
        RbDocSlot *slot = rb_policy_find_doc(&g_policy, document->handle);
        char sha[65];
        if (!slot || slot->doc_epoch != document->epoch || slot->doc_ptr != document->object ||
            _wcsicmp(slot->source_path, document->path) || !doc_is_live(document->object) ||
            CHAR0(document->object, "isDirty") || observe_document(document->path) != document->object ||
            !live_regular_digest(document->path, sha) || strcmp(sha, document->sha)) return 0;
    }
    return 1;
}

static Id course_corridor_catalog_root(const RbCourseCorridorJob *job, unsigned index)
{
    const RbExportDbSpec *spec = &g_export_db_spec[index + 2u];
    Id controller, root;
    if (index == 3u) {
        root = SEND0(job->inspector, "destInfoList");
        return observe_exact_class(root, g_lookup("OTDestInfoList")) ? root : NULL;
    }
    controller = export_db_controller(job->app, spec);
    root = export_db_root(controller, spec);
    if (index == 0u) return observe_exact_class(root, g_lookup("OTCourseList")) ? root : NULL;
    return CHAR1(root, "isKindOfClass:", g_lookup("NSDictionary")) ? root : NULL;
}

static int course_corridor_catalogs(RbCourseCorridorJob *job, const RbJsonValue *manifest)
{
    static const WCHAR *const suffixes[] = {L".courses", L".timetable", L".stations", L".dest"};
    RbExportDbRun encoder = {0};
    unsigned i;
    encoder.archiver = g_lookup("NSArchiver");
    if (manifest && (manifest->type != RB_JSON_ARRAY || manifest->count != RB_COURSE_CORRIDOR_CATALOGS)) return 0;
    for (i = 0; i < RB_COURSE_CORRIDOR_CATALOGS; ++i) {
        const RbExportDbSpec *spec = &g_export_db_spec[i + 2u];
        RbCourseCorridorCatalog *catalog = &job->catalogs[i];
        WCHAR current[RB_MAX_PATH_LEN];
        char live_sha[65], disk_sha[65];
        Id root = course_corridor_catalog_root(job, i);
        if (!root || !document_set_wide_path(SEND0(job->preferences, spec->preference), current)) return 0;
        if (manifest) {
            const RbJsonValue *entry = NULL;
            const char *sha;
            BY_HANDLE_FILE_INFORMATION info;
            size_t j;
            for (j = 0; j < manifest->count; ++j) {
                const RbJsonValue *candidate = manifest->items[j];
                const char *family = rb_json_as_string(rb_json_get(candidate, "family"));
                if (!family || strcmp(family, spec->family)) continue;
                if (entry || candidate->type != RB_JSON_OBJECT || candidate->count != 3u) return 0;
                entry = candidate;
            }
            if (!entry) return 0;
            sha = rb_json_as_string(rb_json_get(entry, "sha256"));
            if (!valid_sha256_text(sha) || !tni_convert(rb_json_as_string(rb_json_get(entry, "path")), catalog->path) ||
                _wcsicmp(catalog->path, current) || !worksheet_file_suffix(catalog->path, suffixes[i]) ||
                !tni_file(catalog->path, sha, &catalog->lock, &info) ||
                !export_db_live_digest(&encoder, root, catalog->live_sha)) return 0;
            catalog->root = root;
            strcpy_s(catalog->sha, sizeof(catalog->sha), sha);
        } else if (root != catalog->root || _wcsicmp(current, catalog->path) ||
                   !live_regular_digest(catalog->path, disk_sha) || strcmp(disk_sha, catalog->sha) ||
                   !export_db_live_digest(&encoder, root, live_sha) || strcmp(live_sha, catalog->live_sha)) {
            return 0;
        }
    }
    return 1;
}

static int course_corridor_controller_current(const RbCourseCorridorJob *job, int require_idle)
{
    return job->app && get_controller() == job->app &&
           CHAR0(job->app, "isLicensed") && CHAR0(job->app, "versionAllowsSaving") &&
           (!require_idle || treno_course_idle(job->app)) &&
           SEND0(job->app, "preferencesController") == job->preferences &&
           SEND0(job->app, "getDestInspector") == job->inspector &&
           SEND0(job->app, "timetableController") == job->timetable &&
           SEND0(job->app, "oTTTimeTableController") == job->document_controller;
}

static Id course_corridor_named_itinerary(Id inspector, Id name)
{
    Id list = SEND0(inspector, "destInfoList");
    unsigned i, count;
    if (!itinerary_documents_unique_name(inspector, name)) return NULL;
    count = UINT0(list, "count");
    for (i = 0; i < count; ++i) {
        Id info = itinerary_documents_info_at(inspector, (int)i);
        if (info && CHAR1(SEND0(info, "itemName"), "isEqualToString:", name)) return info;
    }
    return NULL;
}

static int course_corridor_course_row(Id list, Id course, const char *course_id)
{
    unsigned n = UINT0(list, "count"), i;
    int row = -1;
    if (!n || n > RB_ITINERARY_DOC_MAX_ROWS) return -1;
    for (i = 0; i < n; ++i) {
        Id item = AT(list, i);
        if (!observe_exact_class(item, g_lookup("OTCourse"))) return -1;
        if (!itinerary_documents_name_matches(SEND0(item, "courseID"), course_id)) continue;
        if (row >= 0 || item != course) return -1;
        row = (int)i;
    }
    return row;
}

static const char *course_corridor_select_course(const RbCourseCorridorJob *job, const char *course_id,
                                               const char *first_itinerary)
{
    Id controller = SEND0(job->app, "courseController"), list, course, panel, table;
    int row;
    if (!observe_exact_class(controller, g_lookup("OTCourseController"))) return "The original course controller is unavailable";
    list = SEND0(controller, "courseList");
    if (list != job->catalogs[0].root) return "The original course list does not match the reviewed catalog";
    course = SEND1(list, "getItemWithCourseID:", make_nsstring_ansi(course_id));
    if (!observe_exact_class(course, g_lookup("OTCourse"))) return "The reviewed course ID did not resolve in the original list";
    if (!itinerary_documents_name_matches(SEND0(course, "firstDestName"), first_itinerary))
        return "The original course's first itinerary differs from the reviewed selection";
    if (course_corridor_course_row(list, course, course_id) < 0) return "The reviewed course does not have a unique original row";

    panel = course_corridor_course_outlet(controller, "coursePanel");
    if (!panel || !CHAR0(panel, "isVisible")) {
        VOID1(controller, "courses:", NULL);
        panel = course_corridor_course_outlet(controller, "coursePanel");
    }
    table = course_corridor_course_outlet(controller, "courseTableView");
    if (g_alert_triggered || !panel || !CHAR0(panel, "isVisible") || CHAR0(panel, "isMiniaturized") ||
        !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != panel ||
        SEND0(controller, "courseList") != list) return "The original Courses panel or its table did not open in the reviewed context";
    row = course_corridor_course_row(list, course, course_id);
    if (row < 0 || row >= INT0(table, "numberOfRows")) return "The reviewed course is absent from the opened table";
    ((void (__cdecl *)(Id, Sel, int, signed char))g_objc_send)(
        table, SEL("selectRow:byExtendingSelection:"), row, 0);
    if (itinerary_documents_selected_row(table) != row) return "The original table did not select the reviewed row";
    VOID_INT(table, "scrollRowToVisible:", row);
    VOID1(controller, "newCourseSelected:", table);
    if (g_alert_triggered || itinerary_documents_selected_row(table) != row ||
        course_corridor_course_outlet(controller, "actSelectedCourse") != course ||
        !itinerary_documents_name_matches(SEND0(course, "firstDestName"), first_itinerary))
        return "The original course selection callback did not bind the reviewed row and itinerary";
    return NULL;
}

static int course_corridor_selection(const RbCourseCorridorJob *job, RbCourseCorridorSelection *selection)
{
    Id table, window, name, first_document;
    WCHAR path[RB_MAX_PATH_LEN];
    unsigned i, paths;
    if (job->from_course) {
        Id list, course_id;
        selection->controller = SEND0(job->app, "courseController");
        if (!observe_exact_class(selection->controller, g_lookup("OTCourseController"))) return 0;
        table = course_corridor_course_outlet(selection->controller, "courseTableView");
        selection->course = course_corridor_course_outlet(selection->controller, "actSelectedCourse");
        if (!observe_exact_class(selection->course, g_lookup("OTCourse"))) return 0;
        list = SEND0(selection->controller, "courseList");
        course_id = SEND0(selection->course, "courseID");
        read_nsstring_utf8(course_id, selection->course_id, sizeof(selection->course_id));
        if (list != job->catalogs[0].root || !valid_observe_course_id(selection->course_id) ||
            SEND1(list, "getItemWithCourseID:", course_id) != selection->course ||
            !UINT0(SEND0(selection->course, "destNameArray"), "count")) return 0;
        name = SEND0(selection->course, "firstDestName");
        selection->info = course_corridor_named_itinerary(job->inspector, name);
    } else {
        selection->controller = job->inspector;
        table = itinerary_documents_outlet(job->inspector, "destTableView");
    }
    if (!CHAR1(table, "isKindOfClass:", g_lookup("NSTableView"))) return 0;
    window = SEND0(table, "window");
    if (!window || !CHAR0(window, "isVisible") || CHAR0(window, "isMiniaturized")) return 0;
    selection->row = itinerary_documents_selected_row(table);
    if (selection->row < 0) return 0;
    if (!job->from_course) {
        if (window != itinerary_documents_outlet(job->inspector, "destInspectorPanel")) return 0;
        selection->info = itinerary_documents_info_at(job->inspector, selection->row);
        name = SEND0(selection->info, "itemName");
        if (!itinerary_documents_unique_name(job->inspector, name)) return 0;
    } else {
        name = SEND0(selection->info, "itemName");
    }
    if (!selection->info || !name || !tni_row_path(selection->info, path)) return 0;
    read_nsstring_utf8(name, selection->itinerary_name, sizeof(selection->itinerary_name));
    if (!selection->itinerary_name[0]) return 0;
    selection->dest = SEND1(SEND0(job->inspector, "destList"), "getDestWithName:", name);
    if (!observe_exact_class(selection->dest, g_lookup("OTDest"))) return 0;
    paths = UINT0(SEND0(selection->info, "pathInfoExtArray"), "count");
    if (!paths || paths > RB_ITINERARY_DOC_MAX_PATHS ||
        !itinerary_documents_all_paths_resolved(selection->dest, paths)) return 0;
    selection->first_end = SEND0(selection->dest, "firstEnd");
    if (!observe_exact_class(selection->first_end, g_lookup("OTEndModel"))) return 0;
    first_document = SEND0(selection->first_end, "document");
    for (i = 0; i < job->document_count; ++i) {
        const RbCourseCorridorDocument *document = &job->documents[i];
        int end_id = INT0(selection->info, "endIdentification");
        if (document->object == first_document && !_wcsicmp(document->path, path) && end_id >= 0 &&
            find_graphic_by_id(first_document, end_id) == selection->first_end) return 1;
    }
    return 0;
}

static int course_corridor_signs(RbCourseCorridorJob *job, Id dest, int verify)
{
    Id signs = SEND1(job->timetable, "arrayOfRelevantStationSignsForDest:", dest);
    unsigned i, count = UINT0(signs, "count");
    int match = 0;
    __try {
        if (!signs || count > RB_COURSE_CORRIDOR_SIGNS || (verify && count != job->sign_count)) __leave;
        if (!verify) job->axis_count = count;
        for (i = 0; i < count; ++i) {
            char sign[RB_MAX_NAME_LEN + 1u];
            unsigned j;
            read_nsstring_utf8(AT(signs, i), sign, sizeof(sign));
            if (!sign[0] || (verify && strcmp(sign, job->signs[i]))) __leave;
            if (verify) continue;
            for (j = 0; j < i; ++j) {
                if (!strcmp(sign, job->signs[j]) && i < job->axis_count) job->axis_count = i;
            }
            strcpy_s(job->signs[i], sizeof(job->signs[i]), sign);
        }
        if (!verify) job->sign_count = count;
        match = 1;
    } __finally {
        VOID0(signs, "release");
    }
    return match;
}

static int course_corridor_axis(const RbCourseCorridorJob *job, Id corridor)
{
    Id axis;
    unsigned i;
    if (!observe_exact_class(corridor, g_lookup("OTCorridorDocument"))) return 0;
    axis = SEND0(corridor, "corridorStationArray");
    if (!axis || UINT0(axis, "count") != job->axis_count) return 0;
    for (i = 0; i < job->axis_count; ++i) {
        Id station = AT(axis, i);
        char sign[RB_MAX_NAME_LEN + 1u];
        if (!observe_exact_class(station, g_lookup("OTCorridorStation"))) return 0;
        read_nsstring_utf8(SEND0(station, "stationSign"), sign, sizeof(sign));
        if (strcmp(sign, job->signs[i])) return 0;
    }
    return 1;
}

static int course_corridor_uses_target(const RbCourseCorridorJob *job, Id corridor)
{
    WCHAR path[RB_MAX_PATH_LEN];
    return observe_exact_class(corridor, g_lookup("OTCorridorDocument")) &&
           document_set_wide_path(SEND0(corridor, "docFileName"), path) && !_wcsicmp(path, job->target);
}

static int course_corridor_saved_axis(RbCourseCorridorJob *job)
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE lock = NULL;
    Id decoder = g_lookup("NSUnarchiver"), file = make_nsstring_ansi(job->target_ansi);
    int match = 0;
    __try {
        if (!decoder || !file || !save_all_existing_digest(job->target, job->output_sha) ||
            !tni_file(job->target, job->output_sha, &lock, &info)) __leave;
        {
            Id corridor = SEND1(decoder, "unarchiveObjectWithFile:", file);
            match = course_corridor_uses_target(job, corridor) && course_corridor_axis(job, corridor);
        }
    } __finally {
        treno_import_close(&lock);
    }
    return match;
}

static Id course_corridor_open_current(const RbCourseCorridorJob *job, unsigned extra)
{
    Id open = SEND0(job->document_controller, "documents");
    unsigned i;
    if (!open || UINT0(open, "count") != job->open_count + extra) return NULL;
    for (i = 0; i < job->open_count; ++i) {
        if (AT(open, i) != job->open[i]) return NULL;
    }
    return open;
}

static int course_corridor_selection_current(RbCourseCorridorJob *job)
{
    RbCourseCorridorSelection selected = {0};
    const RbCourseCorridorSelection *expected = &job->selection;
    return course_corridor_selection(job, &selected) &&
           selected.controller == expected->controller && selected.row == expected->row &&
           selected.course == expected->course && selected.info == expected->info &&
           selected.dest == expected->dest && selected.first_end == expected->first_end &&
           !strcmp(selected.course_id, expected->course_id) &&
           !strcmp(selected.itinerary_name, expected->itinerary_name) && course_corridor_signs(job, selected.dest, 1);
}

static void course_corridor_run_stock(void *raw)
{
    RbCourseCorridorJob *job = raw;
    Id open, corridor;
    if (!course_corridor_controller_current(job, 1) || !course_corridor_documents_current(job) ||
        !course_corridor_catalogs(job, NULL) || !course_corridor_open_current(job, 0u) ||
        !course_corridor_selection_current(job) || !live_plain_path(job->target, 0) ||
        !native_otml_absent(job->target)) {
        job->state = RB_COURSE_CORRIDOR_STALE;
        return;
    }
    if (job->panel_decision != RB_CORRIDOR_PANEL_OPERATOR && !course_corridor_panel_begin(job)) return;
    VOID1(job->selection.controller, "createTrainDiagramPressed:", NULL);
    if (!course_corridor_panel_end(job) ||
        (job->panel_decision != RB_CORRIDOR_PANEL_OPERATOR && !job->panel_response_verified)) return;
    if (!course_corridor_controller_current(job, 0) || !course_corridor_documents_current(job) ||
        !course_corridor_catalogs(job, NULL)) return;
    if (native_otml_absent(job->target) && course_corridor_open_current(job, 0u)) {
        if (job->panel_decision == RB_CORRIDOR_PANEL_CANCEL) job->state = RB_COURSE_CORRIDOR_CANCELLED;
        else if (job->panel_decision == RB_CORRIDOR_PANEL_OPERATOR) job->state = RB_COURSE_CORRIDOR_NO_CREATION;
        return;
    }
    if (job->panel_decision == RB_CORRIDOR_PANEL_CANCEL) return;
    open = course_corridor_open_current(job, 1u);
    if (!open) return;
    corridor = AT(open, job->open_count);
    if (!course_corridor_uses_target(job, corridor) || CHAR0(corridor, "isDirty") ||
        !course_corridor_axis(job, corridor) || !course_corridor_saved_axis(job)) return;
    job->state = RB_COURSE_CORRIDOR_SAVED;
}

static VOID CALLBACK course_corridor_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbCourseCorridorJob *job = g_course_corridor;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (!job || job->state != RB_COURSE_CORRIDOR_QUEUED || job->timer != timer) return;
    job->timer = 0;
    job->state = RB_COURSE_CORRIDOR_PANEL;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            invoked = rb_exception_invoke(course_corridor_run_stock, job, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (!course_corridor_panel_end(job) || invoked != 1 || job->state == RB_COURSE_CORRIDOR_PANEL)
        job->state = RB_COURSE_CORRIDOR_UNVERIFIED;
    course_corridor_unlock(job);
}

static void course_corridor_write_signs(RbExecCtx *ctx, const RbCourseCorridorJob *job, unsigned count)
{
    unsigned i;
    rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, job->signs[i]);
    }
    rb_jbuf_char(&ctx->response, ']');
}

static void course_corridor_receipt(RbExecCtx *ctx, const RbCourseCorridorJob *job)
{
    const char *status;
    switch (job->state) {
    case RB_COURSE_CORRIDOR_INSPECTED: status = "inspected"; break;
    case RB_COURSE_CORRIDOR_QUEUED: status = "queued"; break;
    case RB_COURSE_CORRIDOR_PANEL: status = "waiting_for_native_save_panel"; break;
    case RB_COURSE_CORRIDOR_SAVED: status = "native_corridor_saved"; break;
    case RB_COURSE_CORRIDOR_CANCELLED: status = "native_corridor_cancelled"; break;
    case RB_COURSE_CORRIDOR_NO_CREATION: status = "no_corridor_created"; break;
    case RB_COURSE_CORRIDOR_STALE: status = "binding_changed_before_native_action"; break;
    default: status = "native_corridor_unverified"; break;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, status);
    rb_jbuf_key(&ctx->response, "origin", 1); rb_jbuf_str(&ctx->response, job->from_course ? "course" : "itinerary");
    if (job->from_course) {
        rb_jbuf_key(&ctx->response, "course_id", 1); rb_jbuf_str(&ctx->response, job->selection.course_id);
    }
    rb_jbuf_key(&ctx->response, "itinerary_name", 1); rb_jbuf_str(&ctx->response, job->selection.itinerary_name);
    rb_jbuf_key(&ctx->response, "selected_row", 1); rb_jbuf_uint(&ctx->response, (unsigned)job->selection.row);
    rb_jbuf_key(&ctx->response, "station_signs", 1); course_corridor_write_signs(ctx, job, job->sign_count);
    rb_jbuf_key(&ctx->response, "expected_axis", 1); course_corridor_write_signs(ctx, job, job->axis_count);
    if (job->id) {
        rb_jbuf_key(&ctx->response, "job_id", 1); rb_jbuf_uint(&ctx->response, job->id);
        rb_jbuf_key(&ctx->response, "native_save_path", 1); rb_jbuf_str(&ctx->response, job->target_text);
    }
    if (job->panel_decision != RB_CORRIDOR_PANEL_OPERATOR) {
        rb_jbuf_key(&ctx->response, "panel_decision", 1);
        rb_jbuf_str(&ctx->response, job->panel_decision == RB_CORRIDOR_PANEL_SAVE ? "save" : "cancel");
        rb_jbuf_key(&ctx->response, "native_panel_observed", 1); rb_jbuf_bool(&ctx->response, job->panel_observed);
        rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1);
        rb_jbuf_bool(&ctx->response, job->panel_response_verified);
        course_corridor_panel_diagnostics(&ctx->response, job);
    }
    if (job->state == RB_COURSE_CORRIDOR_SAVED) {
        rb_jbuf_key(&ctx->response, "station_axis", 1); course_corridor_write_signs(ctx, job, job->axis_count);
        rb_jbuf_key(&ctx->response, "output_sha256", 1); rb_jbuf_str(&ctx->response, job->output_sha);
        rb_jbuf_key(&ctx->response, "native_archive_readback", 1); rb_jbuf_bool(&ctx->response, 1);
    }
    end_ok_json(&ctx->response);
}

static int course_corridor_start_matches(RbCourseCorridorJob *job, const RbJsonValue *params)
{
    const char *name = rb_json_as_string(rb_json_get(params, "expected_itinerary_name"));
    const RbJsonValue *signs = rb_json_get(params, "expected_station_signs");
    const RbJsonValue *course_arg = rb_json_get(params, "expected_course_id");
    const char *course = rb_json_as_string(course_arg);
    const char *target = rb_json_as_string(rb_json_get(params, "native_save_path"));
    Id open;
    char error[128];
    unsigned i;
    if (!name || strcmp(name, job->selection.itinerary_name) ||
        (job->from_course ? (!course || strcmp(course, job->selection.course_id)) : course_arg != NULL) ||
        !signs || signs->type != RB_JSON_ARRAY || signs->count != job->sign_count || job->axis_count < 2u ||
        !target || !rb_policy_validate_fresh_save_path(&g_policy, target, job->target, RB_MAX_PATH_LEN,
             job->target_ansi, sizeof(job->target_ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(job->target, L".otsimcor") || !live_plain_path(job->target, 0) ||
        !native_otml_absent(job->target) || strlen(target) >= sizeof(job->target_text)) return 0;
    for (i = 0; i < job->sign_count; ++i) {
        const char *sign = rb_json_as_string(signs->items[i]);
        if (!sign || strcmp(sign, job->signs[i])) return 0;
    }
    open = SEND0(job->document_controller, "documents");
    job->open_count = UINT0(open, "count");
    if (!open || job->open_count >= RB_COURSE_CORRIDOR_OPEN) return 0;
    for (i = 0; i < job->open_count; ++i) {
        job->open[i] = AT(open, i);
        if (course_corridor_uses_target(job, job->open[i])) return 0;
    }
    strcpy_s(job->target_text, sizeof(job->target_text), target);
    return 1;
}

static void handle_native_course_corridor(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *origin = rb_json_as_string(rb_json_get(ctx->params, "origin"));
    const RbJsonValue *panel_arg = rb_json_get(ctx->params, "panel_decision");
    const char *panel_decision = rb_json_as_string(panel_arg);
    const char *select_id = NULL, *select_itinerary = NULL;
    const char *code = "COURSE_CORRIDOR_BINDING";
    const char *detail = "Bind every clean original worksheet, the configured catalogs, and one selected source row";
    RbCourseCorridorJob *job;
    int start, select, from_course, id, finished = 0;

    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "status")) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &id) ||
            id < 1 || !g_course_corridor || (unsigned)id != g_course_corridor->id) goto invalid;
        course_corridor_receipt(ctx, g_course_corridor);
        return;
    }
    start = !strcmp(action, "start");
    select = !strcmp(action, "select_course");
    from_course = origin && !strcmp(origin, "course");
    if ((!start && !select && strcmp(action, "inspect")) || (!from_course && (!origin || strcmp(origin, "itinerary"))) ||
        (panel_arg && (!start || !panel_decision || (strcmp(panel_decision, "save") && strcmp(panel_decision, "cancel")))) ||
        ctx->params->count != (start ? (from_course ? 8u : 7u) + (panel_arg != NULL) : (select ? 6u : 4u))) goto invalid;
    if (select) {
        select_id = rb_json_as_string(rb_json_get(ctx->params, "expected_course_id"));
        select_itinerary = rb_json_as_string(rb_json_get(ctx->params, "expected_itinerary_name"));
        if (!from_course || !select_id || !valid_observe_course_id(select_id) ||
            !select_itinerary || !*select_itinerary || strlen(select_itinerary) > RB_MAX_NAME_LEN) goto invalid;
    }
    if (native_course_corridor_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_CORRIDOR_BUSY", "Finish the open original save action first");
        return;
    }
    job = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job));
    if (!job) {
        write_error_json(&ctx->response, ctx->id_val, "COURSE_CORRIDOR_MEMORY", "Cannot allocate the station-axis snapshot");
        return;
    }
    __try {
        job->from_course = from_course;
        if (panel_decision) job->panel_decision = !strcmp(panel_decision, "save") ? RB_CORRIDOR_PANEL_SAVE : RB_CORRIDOR_PANEL_CANCEL;
        job->app = get_controller();
        job->preferences = SEND0(job->app, "preferencesController");
        job->inspector = SEND0(job->app, "getDestInspector");
        job->timetable = SEND0(job->app, "timetableController");
        job->document_controller = SEND0(job->app, "oTTTimeTableController");
        if (!course_corridor_controller_current(job, 1)) {
            code = "COURSE_CORRIDOR_UNAVAILABLE";
            detail = "Use an idle original session with saving licensed";
            __leave;
        }
        if (!observe_exact_class(job->preferences, g_lookup("OTPreferencesController")) ||
            !observe_exact_class(job->inspector, g_lookup("OTDestInspector")) ||
            !observe_exact_class(job->timetable, g_lookup("OTTimetableController")) ||
            !observe_exact_class(job->document_controller, g_lookup("OTTController")) ||
            !course_corridor_bind_documents(job, rb_json_get(ctx->params, "documents")) ||
            !course_corridor_catalogs(job, rb_json_get(ctx->params, "catalogs"))) __leave;
        if (select) {
            const char *failure = course_corridor_select_course(job, select_id, select_itinerary);
            if (failure) { detail = failure; __leave; }
            if (!course_corridor_documents_current(job) || !course_corridor_catalogs(job, NULL)) {
                detail = "The original Courses action changed a reviewed worksheet or catalog binding";
                __leave;
            }
        }
        if (!course_corridor_selection(job, &job->selection) ||
            !course_corridor_signs(job, job->selection.dest, 0)) __leave;
        if (!start) {
            course_corridor_receipt(ctx, job);
            finished = 1;
            __leave;
        }
        if (!course_corridor_start_matches(job, ctx->params)) {
            code = "COURSE_CORRIDOR_TARGET";
            detail = "Confirm the current selected row and full station signs, and supply a fresh .otsimcor path";
            __leave;
        }
        job->timer = SetTimer(NULL, 0, USER_TIMER_MINIMUM, course_corridor_timer);
        if (!job->timer) {
            code = "COURSE_CORRIDOR_TIMER";
            detail = "Could not queue the original user-interface action";
            __leave;
        }
        job->id = g_course_corridor_next >= 0x7ffffffeu ? 1u : g_course_corridor_next + 1u;
        g_course_corridor_next = job->id;
        job->state = RB_COURSE_CORRIDOR_QUEUED;
        if (g_course_corridor) HeapFree(GetProcessHeap(), 0, g_course_corridor);
        g_course_corridor = job;
        course_corridor_receipt(ctx, job);
        finished = 1;
    } __finally {
        if (g_course_corridor != job) {
            course_corridor_unlock(job);
            HeapFree(GetProcessHeap(), 0, job);
        }
    }
    if (!finished) write_error_json(&ctx->response, ctx->id_val, code, detail);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "COURSE_CORRIDOR_ARGUMENT",
                     "Use inspect or start with a course or itinerary origin, select_course with exact course and itinerary, or status with a job ID");
}
