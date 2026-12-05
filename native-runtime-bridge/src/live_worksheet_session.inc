/* Continue one safely bound worksheet in the bridge-owned original editor. */
#define RB_LIVE_EDGE_NAMES 2u

static const struct {
    const char *field, *getter, *setter;
} rb_live_edge_names[RB_LIVE_EDGE_NAMES] = {
    {"track_name", "trackName", "setTrackName:"},
    {"line_name", "lineName", "setLineName:"},
};

enum {
    RB_LIVE_EDGE_TUNNEL,
    RB_LIVE_EDGE_LOOP,
    RB_LIVE_EDGE_DLINK,
    RB_LIVE_EDGE_RACK,
    RB_LIVE_EDGE_TRACK_FIELD_COUNT
};

static const struct {
    const char *field, *native_key;
} rb_live_edge_track_fields[RB_LIVE_EDGE_TRACK_FIELD_COUNT] = {
    {"tunnel_type_raw", "trackType"},
    {"loop_type_raw", "loopType"},
    {"dlink_type_raw", "dLinkType"},
    {"rack_rail", "rackRail"},
};

typedef struct {
    int length, has_equal_speed, equal_speed;
    float gradient, radius;
    unsigned track_flags, name_flags;
    int track_values[RB_LIVE_EDGE_TRACK_FIELD_COUNT];
    const char *name_text[RB_LIVE_EDGE_NAMES];
    Id native_name[RB_LIVE_EDGE_NAMES];
} RbLiveEdgeProfile;

typedef struct {
    RbExecCtx *ctx;
    RbCloseLiveRun observed;
    RbExportDbRun encoding;
    RbDocSlot *slot;
    const char *action, *expected_title, *expected_live, *source_sha, *target;
    const char *status;
    int window_number, expected_dirty, named_before, named_after, verified, native_saved;
    int edge_id, edge_ends[2], edge_edit, profile_edit, edge_attempted, edge_rollback_verified, candidate_published;
    RbLiveEdgeProfile before, after;
    char live_sha[65], saved_sha[65], revised_live_sha[65];
} RbLiveWorksheetSession;

static int live_session_worksheet_is_untitled(Id doc)
{
    Id window, bundle, marker, upper_title, name;
    if (!observe_exact_class(doc, g_lookup("OTDocument")) || !doc_is_live(doc)) return 0;
    name = SEND0(doc, "docFileName");
    if (!name || UINT0(name, "length")) return 0;
    window = SEND0(doc, "docWindow");
    if (!window || !SEND0(doc, "documentView") ||
        close_live_doc_for_window(RB_SAVE_ALL_WORKSHEET, window) != doc) return 0;
    bundle = SEND0(g_lookup("NSBundle"), "mainBundle");
    if (!bundle) return 0;
    marker = SEND3(bundle, "localizedStringForKey:value:table:",
                   make_nsstring_ansi("Untitled"), make_nsstring_ansi("Untitled"), NULL);
    if (!marker || !UINT0(marker, "length")) return 0;
    upper_title = SEND0(SEND0(window, "title"), "uppercaseString");
    return upper_title && CHAR1(upper_title, "hasPrefix:", SEND0(marker, "uppercaseString"));
}

static int live_worksheet_session_observe(RbLiveWorksheetSession *session)
{
    RbCloseLiveRun *seen = &session->observed;
    RbSaveAllEntry *entry = &seen->save.entries[0];
    seen->ctx = session->ctx;
    seen->family = RB_SAVE_ALL_WORKSHEET;
    seen->window_number = session->window_number;
    if (!close_live_observe(seen) || !entry->doc || !SEND0(entry->doc, "documentView") ||
        !SEND0(entry->doc, "graphicArray")) return 0;
    session->named_before = *entry->path != '\0';
    session->named_after = session->named_before;
    if (session->named_before) {
        return entry->source[0] && worksheet_file_suffix(entry->source, L".opentrack") &&
               observe_document(entry->source) == entry->doc && valid_sha256_text(entry->prior_sha);
    }
    return live_session_worksheet_is_untitled(entry->doc);
}

static int live_worksheet_session_archive(RbLiveWorksheetSession *session, Id doc, Id staged_file, char digest[65])
{
    Id info = SEND0(doc, "printInfo"), dictionary, before;
    int digested = 0, restored = 0;
    session->encoding.archiver = g_lookup("NSArchiver");
    if (!session->encoding.archiver) return 0;
    if (!info) return staged_file ? BOOL2(session->encoding.archiver, "archiveRootObject:toFile:", doc, staged_file) :
                                  export_db_live_digest(&session->encoding, doc, digest);
    dictionary = SEND0(info, "dictionary");
    if (!dictionary || !CHAR1(dictionary, "respondsToSelector:", SEL("setDictionary:")) ||
        !CHAR1(dictionary, "respondsToSelector:", SEL("isEqualToDictionary:"))) return 0;
    before = SEND0(dictionary, "copy");
    if (!before) return 0;
    __try {
        digested = staged_file ? BOOL2(session->encoding.archiver, "archiveRootObject:toFile:", doc, staged_file) :
                                 export_db_live_digest(&session->encoding, doc, digest);
    } __finally {
        /* OTDocument.encodeWithCoder: clears printInfo's printer as part of
         * stock serialization. Do not leave that incidental change after a digest. */
        dictionary = SEND0(info, "dictionary");
        if (dictionary && CHAR1(dictionary, "respondsToSelector:", SEL("setDictionary:")) &&
            CHAR1(dictionary, "respondsToSelector:", SEL("isEqualToDictionary:"))) {
            if (!CHAR1(dictionary, "isEqualToDictionary:", before)) VOID1(dictionary, "setDictionary:", before);
            restored = CHAR1(SEND0(info, "dictionary"), "isEqualToDictionary:", before);
        }
        VOID0(before, "release");
    }
    return digested && restored;
}

static int live_worksheet_session_live_digest(RbLiveWorksheetSession *session, Id doc, char digest[65])
{
    return live_worksheet_session_archive(session, doc, NULL, digest);
}

static int live_worksheet_session_matches_slot(const RbLiveWorksheetSession *session)
{
    const RbSaveAllEntry *entry = &session->observed.save.entries[0];
    const RbDocSlot *slot = session->slot;
    return slot && slot->retained_worksheet && slot->doc_ptr == entry->doc &&
           (session->named_before ? !_wcsicmp(slot->source_path, entry->source) :
                                    slot->source_path[0] == 0);
}

static int live_worksheet_session_adopt(RbLiveWorksheetSession *session)
{
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    unsigned handle;
    if (session->named_before || entry->dirty != session->expected_dirty ||
        strcmp(entry->title, session->expected_title)) return 0;
    handle = rb_policy_register_doc(&g_policy, entry->doc, NULL);
    session->slot = rb_policy_find_doc(&g_policy, handle);
    if (!session->slot || session->slot->source_path[0]) return 0;
    if (!session->slot->retained_worksheet) {
        SEND0(entry->doc, "retain");
        session->slot->retained_worksheet = 1;
    }
    return 1;
}

static int live_worksheet_session_bind_save(RbLiveWorksheetSession *session)
{
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    const RbJsonValue *params = session->ctx->params;
    char ansi[RB_MAX_PATH_LEN], error[96];
    if (!session->expected_dirty || !entry->dirty ||
        !UINT0(SEND0(entry->doc, "graphicArray"), "count") ||
        strcmp(session->expected_live, session->live_sha) ||
        !close_live_rebind(&session->observed) || !live_worksheet_session_matches_slot(session)) return 0;
    if (session->named_before) {
        if (!valid_sha256_text(session->source_sha) || strcmp(session->source_sha, entry->prior_sha) ||
            rb_json_get(params, "target_path")) return 0;
        wcsncpy_s(entry->target, RB_MAX_PATH_LEN, entry->source, _TRUNCATE);
        return 1;
    }
    if (rb_json_get(params, "source_sha256") || !session->target ||
        !rb_policy_validate_fresh_save_path(&g_policy, session->target, entry->target, RB_MAX_PATH_LEN,
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(entry->target, L".opentrack") || !live_plain_path(entry->target, 0)) return 0;
    entry->target_name = make_nsstring_ansi(ansi);
    return entry->target_name != NULL;
}

static void live_worksheet_session_restore_untitled(RbLiveWorksheetSession *session, Id original_name, Id original_title)
{
    RbCloseLiveRun *seen = &session->observed;
    RbSaveAllEntry *entry = &seen->save.entries[0];
    DWORD attrs;
    if (session->named_before || !original_name || !original_title || !close_live_rebind(seen) ||
        !CHAR1(SEND0(entry->doc, "docFileName"), "isEqualToString:", entry->target_name)) return;
    attrs = GetFileAttributesW(entry->target);
    if (attrs != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) return;
    /* Only restore the original name when the approved fresh file is absent.
     * prepUntitled would also register the object a second time. */
    VOID1(entry->doc, "setFileName:", original_name);
    VOID1(entry->window, "setTitle:", original_title);
    if (live_session_worksheet_is_untitled(entry->doc)) {
        session->slot->source_path[0] = 0;
        if (!save_all_dirty(entry)) close_live_set_dirty(entry, 1);
    }
}

static void live_worksheet_session_save(RbLiveWorksheetSession *session)
{
    RbCloseLiveRun *seen = &session->observed;
    RbSaveAllEntry *entry = &seen->save.entries[0];
    Id original_name = SEND0(SEND0(entry->doc, "docFileName"), "copy");
    Id original_title = SEND0(SEND0(entry->window, "title"), "copy");
    char readback[65] = {0};
    if (original_name) VOID0(original_name, "autorelease");
    if (original_title) VOID0(original_title, "autorelease");
    if (!original_name || !original_title) {
        session->status = "save_unverified";
        return;
    }

    /* Reuse the ordinary worksheet save and its exact-window/path checks.
     * Unlike close_live_document, this leaves the native document alive. */
    session->native_saved = close_live_save(seen);
    if (!session->native_saved) live_worksheet_session_restore_untitled(session, original_name, original_title);
    if (close_live_rebind(seen)) {
        Id name = SEND0(entry->doc, "docFileName");
        session->named_after = UINT0(name, "length") != 0;
        seen->dirty_read = save_all_read_path(name, seen->current_path, sizeof(seen->current_path));
        seen->dirty_after = save_all_dirty(entry);
    }
    if (session->native_saved && seen->dirty_read && !seen->dirty_after &&
        session->named_after && observe_document(entry->target) == entry->doc &&
        !_wcsicmp(session->slot->source_path, entry->target) &&
        save_all_existing_digest(entry->target, session->saved_sha) &&
        !strcmp(session->saved_sha, seen->verified_sha) &&
        live_worksheet_session_live_digest(session, entry->doc, readback) &&
        !strcmp(readback, session->saved_sha)) {
        session->verified = 1;
        session->status = "saved";
    } else {
        if (session->native_saved && seen->dirty_read && !seen->dirty_after) {
            close_live_set_dirty(entry, 1);
            seen->dirty_after = save_all_dirty(entry);
        }
        session->status = session->native_saved ? "saved_file_unverified" : "save_unverified";
    }
}

typedef struct {
    RbLiveWorksheetSession *session;
    Id edge, canvas, stage_name;
    const Ivar *track_ivars[RB_LIVE_EDGE_TRACK_FIELD_COUNT];
    signed char original_rack_rail;
    int original_topology_dirty;
    WCHAR staged[RB_MAX_PATH_LEN];
} RbLiveWorksheetEdgeEdit;

static int live_worksheet_edge_name_matches(Id stored, const char *expected)
{
    char observed[RB_MAX_NAME_LEN + 1u];
    if (!expected) return stored == NULL;
    if (!stored) return 0;
    if (!*expected) return UINT0(stored, "length") == 0u;
    read_nsstring_utf8(stored, observed, sizeof(observed));
    return !strcmp(observed, expected);
}

static int live_worksheet_edge_track_value(Id edge, unsigned field)
{
    const char *key = rb_live_edge_track_fields[field].native_key;
    return field == RB_LIVE_EDGE_RACK ? CHAR0(edge, key) != 0 : INT0(edge, key);
}

/* The original Inspector writes these primitive ivars directly at 0x004bc8d8.
 * Activation verifies each ivar's layout against the pinned PE contract. */
static int live_worksheet_session_bind_edge_track(RbLiveWorksheetEdgeEdit *edit)
{
    unsigned i;
    for (i = 0; i < RB_LIVE_EDGE_TRACK_FIELD_COUNT; ++i) {
        const Ivar *ivar;
        if (!(edit->session->before.track_flags & (1u << i))) continue;
        ivar = g_get_ivar(g_lookup("OTEdgeModel"), rb_live_edge_track_fields[i].native_key);
        if (!ivar || !ivar->types || strcmp(ivar->types, i == RB_LIVE_EDGE_RACK ? "c" : "i")) return 0;
        edit->track_ivars[i] = ivar;
        if (i == RB_LIVE_EDGE_RACK)
            edit->original_rack_rail = CHAR0(edit->edge, "rackRail");
    }
    return 1;
}

static int live_worksheet_session_edge_matches(RbLiveWorksheetEdgeEdit *edit, const RbLiveEdgeProfile *profile)
{
    RbLiveWorksheetSession *session = edit->session;
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    Id first, second, view;
    unsigned i;
    if (!close_live_rebind(&session->observed) || !live_worksheet_session_matches_slot(session) ||
        observe_document(entry->source) != entry->doc ||
        SEND0(entry->doc, "documentView") != edit->canvas ||
        SEND0(edit->edge, "document") != entry->doc || find_graphic_by_id(entry->doc, session->edge_id) != edit->edge ||
        !CHAR0(entry->doc, "isDirty") ||
        (CHAR0(entry->doc, "isDirtyTopo") != 0) != edit->original_topology_dirty ||
        INT0(edit->edge, "length") != profile->length) return 0;
    if (session->profile_edit &&
        (observe_float_bits(FLOAT0(edit->edge, "gradient")) != observe_float_bits(profile->gradient) ||
         observe_float_bits(FLOAT0(edit->edge, "radius")) != observe_float_bits(profile->radius))) return 0;
    if (profile->has_equal_speed && (CHAR0(edit->edge, "equalSpeed") != 0) != profile->equal_speed) return 0;
    for (i = 0; i < RB_LIVE_EDGE_TRACK_FIELD_COUNT; ++i)
        if ((profile->track_flags & (1u << i)) &&
            live_worksheet_edge_track_value(edit->edge, i) != profile->track_values[i]) return 0;
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i)
        if ((profile->name_flags & (1u << i)) &&
            !live_worksheet_edge_name_matches(SEND0(edit->edge, rb_live_edge_names[i].getter),
                                               profile->name_text[i])) return 0;
    view = SEND0(edit->edge, "graphicView");
    if (!view || SEND0(view, "graphicModel") != edit->edge || SEND0(view, "superview") != edit->canvas) return 0;
    first = SEND0(edit->edge, "end1");
    second = SEND0(edit->edge, "end2");
    return first != second && observe_exact_class(first, g_lookup("OTEndModel")) &&
           observe_exact_class(second, g_lookup("OTEndModel")) &&
           find_graphic_by_id(entry->doc, session->edge_ends[0]) == first &&
           find_graphic_by_id(entry->doc, session->edge_ends[1]) == second &&
           SEND0(first, "document") == entry->doc && SEND0(second, "document") == entry->doc &&
           (SEND0(first, "getFirstEdge") == edit->edge || SEND0(first, "getSecondEdge") == edit->edge) &&
           (SEND0(second, "getFirstEdge") == edit->edge || SEND0(second, "getSecondEdge") == edit->edge);
}

static int live_worksheet_session_bind_edge_names(RbLiveWorksheetEdgeEdit *edit)
{
    RbLiveEdgeProfile *before = &edit->session->before, *after = &edit->session->after;
    unsigned i;
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i) {
        char ansi[RB_MAX_NAME_LEN + 2u];
        Id replacement, original;
        if (!(before->name_flags & (1u << i))) continue;
        original = SEND0(edit->edge, rb_live_edge_names[i].getter);
        if (!live_worksheet_edge_name_matches(original, before->name_text[i])) return 0;
        if (original) {
            before->native_name[i] = SEND0(original, "retain");
            if (before->native_name[i] != original) return 0;
        }
        if (live_worksheet_edge_name_matches(original, after->name_text[i])) {
            replacement = original;
        } else {
            if (!utf8_to_ansi_text(after->name_text[i], ansi, sizeof(ansi))) return 0;
            replacement = make_nsstring_ansi(ansi);
            if (!live_worksheet_edge_name_matches(replacement, after->name_text[i])) return 0;
        }
        after->native_name[i] = SEND0(replacement, "retain");
        if (after->native_name[i] != replacement) return 0;
    }
    return 1;
}

static void live_worksheet_session_release_edge_names(RbLiveWorksheetSession *session)
{
    unsigned i;
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i) {
        if (session->before.native_name[i]) VOID0(session->before.native_name[i], "release");
        if (session->after.native_name[i]) VOID0(session->after.native_name[i], "release");
    }
}

static void live_worksheet_session_edge_set(RbLiveWorksheetEdgeEdit *edit, const RbLiveEdgeProfile *profile)
{
    unsigned i;
    if (INT0(edit->edge, "length") != profile->length)
        VOID_INT(edit->edge, "setLength:", profile->length);
    if (!edit->session->profile_edit) return;
    if (observe_float_bits(FLOAT0(edit->edge, "gradient")) != observe_float_bits(profile->gradient))
        VOID_FLOAT(edit->edge, "setGradient:", profile->gradient);
    if (observe_float_bits(FLOAT0(edit->edge, "radius")) != observe_float_bits(profile->radius))
        VOID_FLOAT(edit->edge, "setRadius:", profile->radius);
    if (profile->has_equal_speed && (CHAR0(edit->edge, "equalSpeed") != 0) != profile->equal_speed)
        VOID_CHAR(edit->edge, "setEqualSpeed:", (signed char)profile->equal_speed);
    for (i = 0; i < RB_LIVE_EDGE_TRACK_FIELD_COUNT; ++i) {
        if (!(profile->track_flags & (1u << i)) ||
            live_worksheet_edge_track_value(edit->edge, i) == profile->track_values[i]) continue;
        if (i == RB_LIVE_EDGE_RACK) {
            signed char flag = profile == &edit->session->before ? edit->original_rack_rail :
                               (signed char)profile->track_values[i];
            memcpy((BYTE *)edit->edge + edit->track_ivars[i]->offset, &flag, sizeof(flag));
        } else {
            memcpy((BYTE *)edit->edge + edit->track_ivars[i]->offset, &profile->track_values[i], sizeof(int));
        }
    }
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i)
        if ((profile->name_flags & (1u << i)) &&
            SEND0(edit->edge, rb_live_edge_names[i].getter) != profile->native_name[i])
            VOID1(edit->edge, rb_live_edge_names[i].setter, profile->native_name[i]);
}

static void live_worksheet_session_edge_restore(void *raw)
{
    RbLiveWorksheetEdgeEdit *edit = (RbLiveWorksheetEdgeEdit *)raw;
    RbLiveWorksheetSession *session = edit->session;
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    char restored[65];
    if (!close_live_rebind(&session->observed) ||
        find_graphic_by_id(entry->doc, session->edge_id) != edit->edge) return;
    live_worksheet_session_edge_set(edit, &session->before);
    session->edge_rollback_verified =
        live_worksheet_session_edge_matches(edit, &session->before) &&
        live_worksheet_session_live_digest(session, entry->doc, restored) && !strcmp(restored, session->live_sha);
}

static void live_worksheet_session_edge_restore_safely(RbLiveWorksheetSession *session,
                                                       RbLiveWorksheetEdgeEdit *edit)
{
    __try {
        (void)rb_exception_invoke(live_worksheet_session_edge_restore, edit, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        session->edge_rollback_verified = 0;
    }
}

static void live_worksheet_session_edge_edit(void *raw)
{
    RbLiveWorksheetEdgeEdit *edit = (RbLiveWorksheetEdgeEdit *)raw;
    RbLiveWorksheetSession *session = edit->session;
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    char source[65], published[65];
    if (!live_worksheet_session_edge_matches(edit, &session->before) || g_alert_triggered) return;
    session->edge_attempted = 1;
    live_worksheet_session_edge_set(edit, &session->after);
    if (!live_worksheet_session_edge_matches(edit, &session->after) ||
        !live_worksheet_session_archive(session, entry->doc, edit->stage_name, NULL) ||
        !live_regular_digest(edit->staged, session->saved_sha) || !strcmp(session->saved_sha, session->live_sha) ||
        g_alert_triggered) return;

    /* The complete live archive must match after rolling back the authorized fields. */
    live_worksheet_session_edge_restore(edit);
    if (!session->edge_rollback_verified || g_alert_triggered) return;
    session->edge_rollback_verified = 0;
    live_worksheet_session_edge_set(edit, &session->after);
    if (!live_worksheet_session_live_digest(session, entry->doc, session->revised_live_sha) ||
        strcmp(session->saved_sha, session->revised_live_sha) ||
        !live_worksheet_session_edge_matches(edit, &session->after) ||
        !live_regular_digest(entry->source, source) || strcmp(source, session->source_sha) ||
        !live_plain_path(entry->target, 0) || g_alert_triggered ||
        !MoveFileExW(edit->staged, entry->target, MOVEFILE_WRITE_THROUGH)) return;
    session->candidate_published = 1;
    edit->staged[0] = 0;
    if (!live_regular_digest(entry->target, published) || strcmp(published, session->saved_sha) ||
        !live_worksheet_session_edge_matches(edit, &session->after) ||
        !live_regular_digest(entry->source, source) || strcmp(source, session->source_sha) || g_alert_triggered) return;
    session->verified = 1;
    session->status = session->profile_edit ? "edge_profile_candidate_written" : "edge_length_candidate_written";
}

static int live_worksheet_session_edit_ids_unique(const RbLiveWorksheetSession *session, Id doc)
{
    Id graphics = SEND0(doc, "graphicArray");
    unsigned i, edge_count = 0u, first_count = 0u, second_count = 0u;
    if (!graphics) return 0;
    for (i = 0; i < UINT0(graphics, "count"); ++i) {
        int id = INT0(AT(graphics, i), "identification");
        edge_count += id == session->edge_id;
        first_count += id == session->edge_ends[0];
        second_count += id == session->edge_ends[1];
    }
    return edge_count == 1u && first_count == 1u && second_count == 1u;
}

static int live_worksheet_session_edit_edge_candidate(RbLiveWorksheetSession *session)
{
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    Id app = session->observed.save.controller, simulation = active_simulation();
    RbLiveWorksheetEdgeEdit edit = {0};
    HANDLE source_lock = INVALID_HANDLE_VALUE, folder_lock = INVALID_HANDLE_VALUE;
    BY_HANDLE_FILE_INFORMATION info;
    WCHAR folder[RB_MAX_PATH_LEN], *slash;
    char ansi[RB_MAX_PATH_LEN], error[96], source[65];
    int state = simulation ? observe_state(simulation) : 0;
    if (!session->named_before || !entry->dirty || strcmp(session->live_sha, session->expected_live) ||
        !strcmp(session->live_sha, session->source_sha) || strcmp(entry->prior_sha, session->source_sha) ||
        !CHAR0(app, "isLicensed") || (state != 0 && state != 3) ||
        SEND0(app, "currentDocument") != entry->doc || !live_plain_path(entry->source, 1) ||
        !rb_policy_validate_fresh_save_path(&g_policy, session->target, entry->target, _countof(entry->target),
                                            ansi, sizeof(ansi), error, sizeof(error)) ||
        !worksheet_file_suffix(entry->target, L".opentrack") || !live_plain_path(entry->target, 0)) return 0;
    edit.session = session;
    edit.edge = find_graphic_by_id(entry->doc, session->edge_id);
    edit.canvas = SEND0(entry->doc, "documentView");
    edit.original_topology_dirty = CHAR0(entry->doc, "isDirtyTopo") != 0;
    if (SEND0(app, "currentDocView") != edit.canvas || !observe_exact_class(edit.edge, g_lookup("OTEdgeModel")) ||
        !live_worksheet_session_edit_ids_unique(session, entry->doc) ||
        !live_worksheet_session_bind_edge_track(&edit) ||
        !live_worksheet_session_edge_matches(&edit, &session->before) ||
        (session->after.has_equal_speed && session->after.equal_speed &&
         !CHAR0(edit.edge, "allSpeed12EqualToSpeed21"))) return 0;

    wcsncpy_s(folder, _countof(folder), entry->target, _TRUNCATE);
    slash = wcsrchr(folder, L'\\');
    if (!slash) return 0;
    slash[slash == folder + 2 ? 1 : 0] = 0;
    if (wcslen(folder) >= MAX_PATH - 14u) return 0;

    session->status = session->profile_edit ? "edge_profile_candidate_not_written" : "edge_length_candidate_not_written";
    __try {
        source_lock = CreateFileW(entry->source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                                  FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (source_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(source_lock, &info) ||
            info.nNumberOfLinks != 1u ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            !live_regular_digest(entry->source, source) || strcmp(source, session->source_sha)) __leave;
        folder_lock = CreateFileW(folder, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
        if (folder_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(folder_lock, &info) ||
            !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            !GetTempFileNameW(folder, L"otl", 0, edit.staged)) __leave;
        if (WideCharToMultiByte(CP_ACP, 0, edit.staged, -1, ansi, sizeof(ansi), NULL, NULL))
            edit.stage_name = make_nsstring_ansi(ansi);
        if (!edit.stage_name || !live_worksheet_session_bind_edge_names(&edit)) __leave;
        __try {
            (void)rb_exception_invoke(live_worksheet_session_edge_edit, &edit, NULL);
        } __except (EXCEPTION_EXECUTE_HANDLER) { }
    } __finally {
        if (session->edge_attempted && !session->verified) {
            live_worksheet_session_edge_restore_safely(session, &edit);
            if (session->profile_edit)
                session->status = session->edge_rollback_verified ? "edge_profile_edit_rolled_back" : "edge_profile_edit_unverified";
            else
                session->status = session->edge_rollback_verified ? "edge_length_edit_rolled_back" : "edge_length_edit_unverified";
        }
        live_worksheet_session_release_edge_names(session);
        if (*edit.staged) DeleteFileW(edit.staged);
        if (folder_lock != INVALID_HANDLE_VALUE) CloseHandle(folder_lock);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
    }
    if (session->edge_attempted && !session->edge_rollback_verified) ++g_policy.world_epoch;
    return 1;
}

static void live_worksheet_session_profile_json(RbJsonBuf *out, const RbLiveEdgeProfile *profile)
{
    unsigned i;
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "length_m", 0); rb_jbuf_int(out, profile->length);
    rb_jbuf_key(out, "gradient", 1); rb_jbuf_double(out, profile->gradient);
    rb_jbuf_key(out, "radius_m", 1); rb_jbuf_double(out, profile->radius);
    if (profile->has_equal_speed) {
        rb_jbuf_key(out, "equal_directional_speed_flag", 1); rb_jbuf_bool(out, profile->equal_speed);
    }
    for (i = 0; i < RB_LIVE_EDGE_TRACK_FIELD_COUNT; ++i) {
        if (!(profile->track_flags & (1u << i))) continue;
        rb_jbuf_key(out, rb_live_edge_track_fields[i].field, 1);
        if (i == RB_LIVE_EDGE_RACK) rb_jbuf_bool(out, profile->track_values[i]);
        else rb_jbuf_int(out, profile->track_values[i]);
    }
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i) {
        if (!(profile->name_flags & (1u << i))) continue;
        rb_jbuf_key(out, rb_live_edge_names[i].field, 1);
        if (profile->name_text[i]) rb_jbuf_str(out, profile->name_text[i]); else rb_jbuf_null(out);
    }
    rb_jbuf_char(out, '}');
}

static void live_worksheet_session_receipt(RbLiveWorksheetSession *session)
{
    RbCloseLiveRun *seen = &session->observed;
    const RbSaveAllEntry *entry = &seen->save.entries[0];
    RbJsonBuf *out = &session->ctx->response;
    int save = !strcmp(session->action, "save");
    begin_ok_json(out, session->ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, session->action);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, session->status);
    rb_jbuf_key(out, "doc_handle", 1); rb_jbuf_uint(out, session->slot->handle_id);
    rb_jbuf_key(out, "doc_epoch", 1); rb_jbuf_uint(out, session->slot->doc_epoch);
    rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, entry->window_number);
    rb_jbuf_key(out, "title", 1); rb_jbuf_str(out, entry->title);
    rb_jbuf_key(out, "untitled", 1); rb_jbuf_bool(out, !session->named_after);
    rb_jbuf_key(out, "source_path", 1);
    if (session->named_before) rb_jbuf_str(out, entry->path); else rb_jbuf_null(out);
    rb_jbuf_key(out, "source_sha256", 1);
    if (*entry->prior_sha) rb_jbuf_str(out, entry->prior_sha); else rb_jbuf_null(out);
    rb_jbuf_key(out, "dirty", 1);
    if (session->edge_edit) {
        if (close_live_rebind(seen)) rb_jbuf_bool(out, CHAR0(entry->doc, "isDirty") != 0);
        else rb_jbuf_null(out);
    } else if (!save || seen->dirty_read) rb_jbuf_bool(out, save ? seen->dirty_after : entry->dirty);
    else rb_jbuf_null(out);
    rb_jbuf_key(out, "live_sha256", 1);
    if (*session->live_sha) rb_jbuf_str(out, session->live_sha); else rb_jbuf_null(out);
    if (save) {
        rb_jbuf_key(out, "current_path", 1);
        if (seen->dirty_read && *seen->current_path) rb_jbuf_str(out, seen->current_path); else rb_jbuf_null(out);
        rb_jbuf_key(out, "saved_sha256", 1);
        if (*session->saved_sha) rb_jbuf_str(out, session->saved_sha);
        else if (*seen->verified_sha) rb_jbuf_str(out, seen->verified_sha);
        else rb_jbuf_null(out);
        rb_jbuf_key(out, "written_bytes_match_live", 1); rb_jbuf_bool(out, session->verified);
        rb_jbuf_key(out, "native_save_completed", 1); rb_jbuf_bool(out, session->native_saved);
        rb_jbuf_key(out, "native_alert", 1);
        if (*seen->save.alert) rb_jbuf_str(out, seen->save.alert); else rb_jbuf_null(out);
    }
    if (session->edge_edit) {
        rb_jbuf_key(out, "edge_id", 1); rb_jbuf_int(out, session->edge_id);
        rb_jbuf_key(out, "end_ids", 1); rb_jbuf_char(out, '[');
        rb_jbuf_int(out, session->edge_ends[0]); rb_jbuf_char(out, ','); rb_jbuf_int(out, session->edge_ends[1]);
        rb_jbuf_char(out, ']');
        if (session->profile_edit) {
            rb_jbuf_key(out, "before_profile", 1); live_worksheet_session_profile_json(out, &session->before);
            rb_jbuf_key(out, "after_profile", 1); live_worksheet_session_profile_json(out, &session->after);
        } else {
            rb_jbuf_key(out, "before_length_m", 1); rb_jbuf_int(out, session->before.length);
            rb_jbuf_key(out, "after_length_m", 1); rb_jbuf_int(out, session->after.length);
        }
        rb_jbuf_key(out, "target_path", 1); rb_jbuf_str(out, session->target);
        rb_jbuf_key(out, "candidate_published", 1); rb_jbuf_bool(out, session->candidate_published);
        rb_jbuf_key(out, "candidate_written_without_rebind", 1); rb_jbuf_bool(out, session->verified);
        rb_jbuf_key(out, "edge_edit_attempted", 1); rb_jbuf_bool(out, session->edge_attempted);
        rb_jbuf_key(out, "prior_live_state_restored", 1); rb_jbuf_bool(out, session->edge_rollback_verified);
        if (session->verified) {
            rb_jbuf_key(out, "live_sha256_after", 1); rb_jbuf_str(out, session->revised_live_sha);
            rb_jbuf_key(out, "candidate_sha256", 1); rb_jbuf_str(out, session->saved_sha);
            rb_jbuf_key(out, "current_path", 1); rb_jbuf_str(out, entry->path);
            rb_jbuf_key(out, "window_binding_unchanged", 1); rb_jbuf_bool(out, 1);
            rb_jbuf_key(out, "source_disk_unchanged", 1); rb_jbuf_bool(out, 1);
            rb_jbuf_key(out, session->profile_edit ? "prior_live_archive_preserved_except_edge_profile" :
                                                     "prior_live_archive_preserved_except_length", 1);
            rb_jbuf_bool(out, 1);
        }
    }
    end_ok_json(out);
}

static void live_worksheet_session_dispatch(void *raw)
{
    RbLiveWorksheetSession *session = (RbLiveWorksheetSession *)raw;
    RbExecCtx *ctx = session->ctx;
    RbSaveAllEntry *entry = &session->observed.save.entries[0];
    int adopt = !strcmp(session->action, "adopt_untitled");
    int save = !strcmp(session->action, "save");
    char code[64], message[160];
    if (!adopt) {
        session->slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
        if (!session->slot) {
            write_error_json(&ctx->response, ctx->id_val, code, message);
            return;
        }
        int actual_window = INT0(SEND0((Id)session->slot->doc_ptr, "docWindow"), "windowNumber");
        if (session->edge_edit && actual_window != session->window_number) goto state_changed;
        session->window_number = actual_window;
    }
    if (!live_worksheet_session_observe(session)) goto state_changed;
    if (adopt) {
        if (!live_worksheet_session_adopt(session)) goto state_changed;
        session->status = "adopted";
    } else {
        if (!live_worksheet_session_matches_slot(session)) goto state_changed;
        if (!CHAR0(session->observed.save.controller, "versionAllowsSaving")) {
            write_error_json(&ctx->response, ctx->id_val, "ORIGINAL_SAVE_UNAVAILABLE", "The authorized original session does not allow saving");
            return;
        }
        if (!live_worksheet_session_live_digest(session, entry->doc, session->live_sha)) goto state_changed;
        if (save) {
            if (!live_worksheet_session_bind_save(session)) goto state_changed;
            live_worksheet_session_save(session);
        } else if (session->edge_edit) {
            if (!live_worksheet_session_edit_edge_candidate(session)) goto state_changed;
        } else {
            session->status = "inspected";
        }
    }
    live_worksheet_session_receipt(session);
    return;
state_changed:
    write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_SESSION_CHANGED",
                     "Bind the exact open worksheet and reviewed dirty/live state and choose its existing SHA or an authorized fresh name");
}

static int live_worksheet_session_parse_edge_profile(const RbJsonValue *value, RbLiveEdgeProfile *profile)
{
    double gradient, radius;
    const RbJsonValue *equal = rb_json_get(value, "equal_directional_speed_flag");
    unsigned i, fields = equal ? 4u : 3u;
    if (!value || value->type != RB_JSON_OBJECT ||
        (equal && !rb_json_as_bool(equal, &profile->equal_speed)) ||
        !rb_json_as_int(rb_json_get(value, "length_m"), &profile->length) || profile->length < 0 ||
        !rb_json_as_double(rb_json_get(value, "gradient"), &gradient) || !isfinite(gradient) ||
        gradient < -FLT_MAX || gradient > FLT_MAX ||
        !rb_json_as_double(rb_json_get(value, "radius_m"), &radius) || !isfinite(radius) ||
        radius < -FLT_MAX || radius > FLT_MAX) return 0;
    profile->gradient = (float)gradient;
    profile->radius = (float)radius;
    profile->has_equal_speed = equal != NULL;
    for (i = 0; i < RB_LIVE_EDGE_TRACK_FIELD_COUNT; ++i) {
        const RbJsonValue *field = rb_json_get(value, rb_live_edge_track_fields[i].field);
        if (!field) continue;
        if (!(i == RB_LIVE_EDGE_RACK ? rb_json_as_bool(field, &profile->track_values[i]) :
                                      rb_json_as_int(field, &profile->track_values[i]))) return 0;
        profile->track_flags |= 1u << i;
        ++fields;
    }
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i) {
        const RbJsonValue *text = rb_json_get(value, rb_live_edge_names[i].field);
        if (!text) continue;
        const unsigned char *character;
        profile->name_text[i] = rb_json_as_string(text);
        if ((!profile->name_text[i] && text->type != RB_JSON_NULL) ||
            (profile->name_text[i] && strlen(profile->name_text[i]) > RB_MAX_NAME_LEN)) return 0;
        for (character = (const unsigned char *)profile->name_text[i]; character && *character; ++character)
            if (*character < 0x20u || *character == 0x7fu) return 0;
        profile->name_flags |= 1u << i;
        ++fields;
    }
    return value->count == fields;
}

static int live_worksheet_session_review_edge_names(const RbLiveEdgeProfile *before,
                                                   const RbLiveEdgeProfile *after, int *changed)
{
    unsigned i;
    if (before->name_flags != after->name_flags) return 0;
    for (i = 0; i < RB_LIVE_EDGE_NAMES; ++i) {
        if (!(after->name_flags & (1u << i))) continue;
        /* The original Inspector accepts an empty string but cannot submit nil. */
        if (!after->name_text[i]) return 0;
        if (!before->name_text[i] || strcmp(before->name_text[i], after->name_text[i])) *changed = 1;
    }
    return 1;
}

static int live_worksheet_session_review_track_fields(const RbLiveEdgeProfile *before,
                                                      const RbLiveEdgeProfile *after, int *changed)
{
    unsigned i;
    if (before->track_flags != after->track_flags) return 0;
    for (i = 0; i < RB_LIVE_EDGE_TRACK_FIELD_COUNT; ++i) {
        int value = after->track_values[i];
        if (!(after->track_flags & (1u << i)) || value == before->track_values[i]) continue;
        if (i == RB_LIVE_EDGE_TUNNEL && !((value >= 1 && value <= 5) ||
            (value >= 10005 && value <= 10060) ||
            (value >= 10070 && value <= 10500 && value % 10 == 0))) return 0;
        if ((i == RB_LIVE_EDGE_LOOP || i == RB_LIVE_EDGE_DLINK) && (value != 1 && value != 2)) return 0;
        *changed = 1;
    }
    return 1;
}

static void handle_live_worksheet_session(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *title = rb_json_as_string(rb_json_get(ctx->params, "expected_title"));
    const char *expected_live = rb_json_as_string(rb_json_get(ctx->params, "expected_live_sha256"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *ends = rb_json_get(ctx->params, "expected_end_ids");
    int dirty = 0, window_number = 0, invocation = -1;
    int edge_id = -1, edge_ends[2] = {-1, -1}, edge_edit = 0, profile_edit = 0;
    RbLiveEdgeProfile before = {0}, after = {0};
    RbLiveWorksheetSession *session;
    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "adopt_untitled")) {
        if (ctx->params->count != 4u || !title || !*title ||
            !rb_json_as_int(rb_json_get(ctx->params, "window_number"), &window_number) || window_number <= 0 ||
            !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty)) goto invalid;
    } else if (!strcmp(action, "inspect")) {
        if (ctx->params->count != 2u) goto invalid;
    } else if (!strcmp(action, "edit_edge_length_candidate") || !strcmp(action, "edit_edge_profile_candidate")) {
        edge_edit = 1;
        profile_edit = !strcmp(action, "edit_edge_profile_candidate");
        if (ctx->params->count != 11u || !target || !valid_sha256_text(source_sha) ||
            !valid_sha256_text(expected_live) || !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty) || !dirty ||
            !rb_json_as_int(rb_json_get(ctx->params, "window_number"), &window_number) || window_number <= 0 ||
            !rb_json_as_int(rb_json_get(ctx->params, "edge_id"), &edge_id) || edge_id < 0 ||
            !ends || ends->type != RB_JSON_ARRAY || ends->count != 2u ||
            !rb_json_as_int(ends->items[0], &edge_ends[0]) || edge_ends[0] < 0 ||
            !rb_json_as_int(ends->items[1], &edge_ends[1]) || edge_ends[1] < 0 || edge_ends[0] == edge_ends[1]) goto invalid;
        if (profile_edit) {
            int extra_fields_changed = 0;
            if (!live_worksheet_session_parse_edge_profile(rb_json_get(ctx->params, "before_profile"), &before) ||
                !live_worksheet_session_parse_edge_profile(rb_json_get(ctx->params, "after_profile"), &after) ||
                !live_worksheet_session_review_edge_names(&before, &after, &extra_fields_changed) ||
                !live_worksheet_session_review_track_fields(&before, &after, &extra_fields_changed)) goto invalid;
            int gradient_changed = observe_float_bits(before.gradient) != observe_float_bits(after.gradient);
            int radius_changed = observe_float_bits(before.radius) != observe_float_bits(after.radius);
            if (before.has_equal_speed != after.has_equal_speed ||
                (gradient_changed && (after.gradient < -500.0f || after.gradient > 500.0f)) ||
                (radius_changed && (after.radius < -1000000.0f || after.radius > 1000000.0f)) ||
                (before.length != after.length && (after.length <= 0 || after.length > 10000000)) ||
                (before.length == after.length && !gradient_changed && !radius_changed &&
                 before.equal_speed == after.equal_speed && !extra_fields_changed)) goto invalid;
        } else if (!rb_json_as_int(rb_json_get(ctx->params, "before_length_m"), &before.length) || before.length < 0 ||
                   !rb_json_as_int(rb_json_get(ctx->params, "after_length_m"), &after.length) ||
                   after.length <= 0 || after.length > 10000000 || before.length == after.length) goto invalid;
    } else if (!strcmp(action, "save")) {
        if (ctx->params->count != 5u || !valid_sha256_text(expected_live) ||
            !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty) || !dirty ||
            ((source_sha != NULL) == (target != NULL)) || (source_sha && !valid_sha256_text(source_sha))) goto invalid;
    } else {
        goto invalid;
    }
    session = (RbLiveWorksheetSession *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*session));
    if (!session) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_SESSION_UNAVAILABLE", "Worksheet session allocation failed");
        return;
    }
    session->ctx = ctx;
    session->action = action;
    session->window_number = window_number;
    session->expected_dirty = dirty;
    session->expected_title = title;
    session->expected_live = expected_live;
    session->source_sha = source_sha;
    session->target = target;
    session->edge_id = edge_id;
    session->edge_ends[0] = edge_ends[0];
    session->edge_ends[1] = edge_ends[1];
    session->edge_edit = edge_edit;
    session->profile_edit = profile_edit;
    session->before = before;
    session->after = after;
    __try {
        invocation = rb_exception_invoke(live_worksheet_session_dispatch, session, NULL);
    } __finally {
        HeapFree(GetProcessHeap(), 0, session);
    }
    if (invocation != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_SESSION_RESULT_UNVERIFIED",
                         "Inspect the original worksheet and resulting file before retrying");
    }
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use adopt_untitled, inspect, save, edit_edge_length_candidate or edit_edge_profile_candidate with exact original live/disk identities");
}
