/* Stock Refresh and the explicit, post-confirmation branch of File Revert. */
#define RB_REVERT_MAX_NATIVE_DOCS 100u
typedef struct {
    Id doc;
    Id window;
    int dirty;
} RbOtherWorksheet;

static int worksheet_action_show_states(Id graphic_array, unsigned *shown, unsigned *normal)
{
    Ivar *ivar = g_get_ivar(g_lookup("OTGraphicView"), "showState");
    Class view_class = g_lookup("OTGraphicView"), model_class = g_lookup("OTGraphicModel");
    unsigned index, count = UINT0(graphic_array, "count");
    if (!ivar || !view_class || !model_class) return 0;
    *shown = *normal = 0;
    for (index = 0; index < count; ++index) {
        Id graphic = AT(graphic_array, index), view;
        int state;
        if (!graphic || !CHAR1(graphic, "isKindOfClass:", model_class)) continue;
        view = SEND0(graphic, "graphicView");
        if (!view || !CHAR1(view, "isKindOfClass:", view_class)) continue;
        memcpy(&state, (BYTE *)view + ivar->offset, sizeof(state));
        ++*shown;
        if (state == 1) ++*normal;
    }
    return 1;
}

static int worksheet_action_others(Id target, RbOtherWorksheet others[RB_REVERT_MAX_NATIVE_DOCS], unsigned *others_count)
{
    Id list = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned index, count = list ? UINT0(list, "count") : 0u;
    int found = 0;
    *others_count = 0;
    if (!count || count > RB_REVERT_MAX_NATIVE_DOCS) return 0;
    for (index = 0; index < count; ++index) {
        Id doc = AT(list, index);
        RbOtherWorksheet *other;
        if (doc == target) { found = 1; continue; }
        if (!observe_exact_class(doc, g_lookup("OTDocument"))) return 0;
        other = &others[(*others_count)++];
        other->doc = doc;
        other->window = SEND0(doc, "docWindow");
        other->dirty = CHAR0(doc, "isDirty") != 0;
    }
    return found;
}

static int worksheet_action_others_match(Id target, const RbOtherWorksheet *expected, unsigned count)
{
    RbOtherWorksheet actual[RB_REVERT_MAX_NATIVE_DOCS];
    unsigned index, found;
    if (!worksheet_action_others(target, actual, &found) || found != count) return 0;
    for (index = 0; index < count; ++index) {
        if (actual[index].doc != expected[index].doc || actual[index].window != expected[index].window ||
            actual[index].dirty != expected[index].dirty) return 0;
    }
    return 1;
}

static int worksheet_action_lock_saved(RbExecCtx *ctx, const WCHAR *path, const char *expected, char digest[65])
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!live_plain_path(path, 1)) return 0;
    ctx->worksheet_revert_guard = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                                               OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (ctx->worksheet_revert_guard == INVALID_HANDLE_VALUE) return 0;
    if (!GetFileInformationByHandle(ctx->worksheet_revert_guard, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
        info.nFileSizeHigh || !info.nFileSizeLow || info.nFileSizeLow > RB_LIVE_ARCHIVE_MAX) return 0;
    return live_regular_digest(path, digest) && !strcmp(digest, expected);
}

static void worksheet_action_write_receipt(RbExecCtx *ctx, const char *action, const char *status,
                                           unsigned old_handle, RbDocSlot *slot, int dirty_before,
                                           int dirty_after, int topo_after, const char *sha,
                                           unsigned shown, unsigned normal, unsigned others,
                                           int updated)
{
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "status", 1); rb_jbuf_str(&ctx->response, status);
    rb_jbuf_key(&ctx->response, "previous_doc_handle", 1); rb_jbuf_uint(&ctx->response, old_handle);
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "source_sha256", 1);
    if (sha && *sha) rb_jbuf_str(&ctx->response, sha); else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "dirty_before", 1); rb_jbuf_bool(&ctx->response, dirty_before);
    rb_jbuf_key(&ctx->response, "dirty", 1); rb_jbuf_bool(&ctx->response, dirty_after);
    rb_jbuf_key(&ctx->response, "global_topology_dirty", 1); rb_jbuf_bool(&ctx->response, topo_after);
    rb_jbuf_key(&ctx->response, "graphic_views", 1); rb_jbuf_uint(&ctx->response, shown);
    rb_jbuf_key(&ctx->response, "normal_show_state_views", 1); rb_jbuf_uint(&ctx->response, normal);
    rb_jbuf_key(&ctx->response, "unchanged_other_worksheets", 1); rb_jbuf_uint(&ctx->response, others);
    rb_jbuf_key(&ctx->response, "refreshed_native_controllers", 1); rb_jbuf_char(&ctx->response, '[');
    if (updated) {
        rb_jbuf_str(&ctx->response, "Simulation"); rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_str(&ctx->response, "Course");
        if (updated > 1) { rb_jbuf_char(&ctx->response, ','); rb_jbuf_str(&ctx->response, "RWS"); }
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
}

typedef struct {
    Id doc, window, controller;
} RbWorksheetClose;

static void worksheet_action_native_close(void *raw)
{
    RbWorksheetClose *state = (RbWorksheetClose *)raw;
    VOID_CHAR(state->doc, "setDirty:", 0);
    VOID1(state->window, "performClose:", state->controller);
}

static int worksheet_action_close(Id doc, Id window, Id controller)
{
    RbWorksheetClose state;
    int completed = -1;
    state.doc = doc; state.window = window; state.controller = controller;
    __try {
        completed = rb_exception_invoke(worksheet_action_native_close, &state, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        completed = -1;
    }
    if (!doc_is_live(doc)) return completed == 1;
    if (SEND0(doc, "docWindow") == window && !CHAR0(doc, "isDirty")) {
        ((void (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
            doc, SEL("setDirty:updateTopo:"), 1, 0);
    }
    return 0;
}

static void handle_worksheet_document_action(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const RbJsonValue *confirm_value = rb_json_get(ctx->params, "confirm_discard");
    const RbJsonValue *dirty_value = rb_json_get(ctx->params, "expected_dirty");
    const char *status;
    char code[64], message[160], digest[65] = {0};
    WCHAR path[RB_MAX_PATH_LEN];
    int revert, refresh, confirm = 0, expected_dirty = 0, dirty, topo_dirty, retain_old, updated;
    unsigned old_handle, shown, normal, before_shown, other_count = 0;
    RbOtherWorksheet others[RB_REVERT_MAX_NATIVE_DOCS];
    RbDocSlot *slot;
    Id app, doc, window, graphics, filename, reopened, sim, course, rws;
    Ivar *rws_ivar;
    if (!ctx->params || !action) goto invalid;
    refresh = !strcmp(action, "refresh");
    revert = !strcmp(action, "revert");
    if (revert) {
        if (ctx->params->count != 5u || !valid_sha256_text(sha) ||
            !rb_json_as_bool(confirm_value, &confirm) ||
            !rb_json_as_bool(dirty_value, &expected_dirty)) goto invalid;
    } else if ((strcmp(action, "inspect") && !refresh) || ctx->params->count != 2u) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    doc = (Id)slot->doc_ptr;
    app = get_controller();
    window = SEND0(doc, "docWindow");
    graphics = SEND0(doc, "graphicArray");
    if (!app || !window || !graphics || !SEND0(doc, "documentView") ||
        SEND0(app, "currentDocument") != doc) goto inactive;
    if (!worksheet_action_show_states(graphics, &shown, &normal)) goto inactive;
    dirty = CHAR0(doc, "isDirty") != 0;
    topo_dirty = CHAR0(doc, "isDirtyTopo") != 0;
    old_handle = slot->handle_id;
    if (!revert) {
        if (refresh) {
            before_shown = shown;
            VOID1(app, "documentRefresh:", NULL);
            if (!doc_is_live(doc) || SEND0(app, "currentDocument") != doc ||
                SEND0(doc, "graphicArray") != graphics || SEND0(doc, "docWindow") != window ||
                (CHAR0(doc, "isDirty") != 0) != dirty || (CHAR0(doc, "isDirtyTopo") != 0) != topo_dirty ||
                !worksheet_action_show_states(graphics, &shown, &normal) || shown != before_shown || shown != normal) {
                write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REFRESH_MISMATCH",
                                 "Original Refresh did not preserve the active worksheet and normalize its display");
                return;
            }
        } else if (slot->source_path[0] && observe_document(slot->source_path) == doc) {
            live_regular_digest(slot->source_path, digest);
        }
        worksheet_action_write_receipt(ctx, action, refresh ? "refreshed" : "inspected", old_handle, slot,
                                       dirty, dirty, topo_dirty, digest, shown, normal, 0u, 0);
        return;
    }
    if (!worksheet_file_suffix(slot->source_path, L".opentrack") ||
        observe_document(slot->source_path) != doc || dirty != expected_dirty ||
        !worksheet_action_lock_saved(ctx, slot->source_path, sha, digest)) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REVERT_STATE_CHANGED",
                         "The active worksheet, expected dirty state or exclusive read binding differs");
        return;
    }
    if (!confirm || !dirty) {
        status = confirm ? "already_saved" : "cancelled";
        worksheet_action_write_receipt(ctx, action, status, old_handle, slot,
                                       dirty, dirty, topo_dirty, digest, shown, normal, 0u, 0);
        return;
    }
    rws_ivar = g_get_ivar(g_lookup("OTController"), "rwsController");
    sim = SEND0(app, "simController");
    course = SEND0(app, "courseController");
    rws = rws_ivar ? *(Id *)((BYTE *)app + rws_ivar->offset) : NULL;
    filename = SEND0(doc, "docFileName");
    if (!filename || !rws_ivar || !observe_exact_class(sim, g_lookup("OTSimController")) ||
        !observe_exact_class(course, g_lookup("OTCourseController")) ||
        (rws && !observe_exact_class(rws, g_lookup("OTRWSController"))) ||
        !worksheet_action_others(doc, others, &other_count)) goto inactive;
    filename = SEND0(filename, "copy");
    if (!filename) goto inactive;
    VOID0(filename, "autorelease");
    wcsncpy_s(path, RB_MAX_PATH_LEN, slot->source_path, _TRUNCATE);

    /* Invalidate before native close. An exception or close failure cannot
     * make the previous caller handle valid for a different document. */
    retain_old = slot->retained_worksheet;
    rb_policy_unregister_doc(&g_policy, old_handle);
    if (g_locate_marked_handle == old_handle) g_locate_marked_handle = 0;
    if (retain_old) VOID0(doc, "release");
    if (!worksheet_action_close(doc, window, app)) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REVERT_CLOSE_FAILED",
                         "Original close did not complete; the previous handle was invalidated");
        return;
    }
    reopened = SEND_OPEN(app, "doOpen:asGModel:openWithoutImages:", filename, 0, 0);
    if (!reopened || observe_document(path) != reopened) goto reopen_failed;
    VOID0(sim, "update");
    VOID0(course, "update");
    if (rws) VOID0(rws, "update");
    updated = rws ? 2 : 1;
    if (!worksheet_action_others_match(reopened, others, other_count) ||
        SEND0(app, "currentDocument") != reopened || CHAR0(reopened, "isDirty") ||
        !live_regular_digest(path, digest) || strcmp(digest, sha)) goto reopen_failed;
    graphics = SEND0(reopened, "graphicArray");
    if (!graphics || !worksheet_action_show_states(graphics, &shown, &normal)) goto reopen_failed;
    slot = rb_policy_find_doc(&g_policy, rb_policy_register_doc(&g_policy, reopened, path));
    if (!slot || slot->handle_id == old_handle) goto reopen_failed;
    if (retain_old) {
        SEND0(reopened, "retain");
        slot->retained_worksheet = 1;
    }
    worksheet_action_write_receipt(ctx, action, "reverted", old_handle, slot, dirty, 0,
                                   CHAR0(reopened, "isDirtyTopo") != 0, digest, shown, normal, other_count, updated);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use inspect, refresh or revert with explicit expected_dirty, source SHA-256 and confirmation");
    return;
inactive:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_ACTION_UNAVAILABLE",
                     "The exact worksheet must be active in the owned original editing session");
    return;
reopen_failed:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_REVERT_REOPEN_FAILED",
                     "The original close/reopen sequence could not be verified; the previous handle was invalidated");
}
