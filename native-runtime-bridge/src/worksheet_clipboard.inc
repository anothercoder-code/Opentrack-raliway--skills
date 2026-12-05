/* Stock worksheet Cut/Copy and clipboard transfers using in-process data.
 * No general pasteboard content is ever passed to an unarchiver. */
#define RB_CLIPBOARD_MAX_MODELS 512u
#define RB_CLIP_ROUTES_MAX 8u

typedef struct {
    RbWorksheetSelectionPlan plan;
    Id before, selected, graphics;
    unsigned graphic_count, view_count, removed_elements;
    int removed_element_ids[RB_CLIPBOARD_MAX_MODELS];
    int dirty, topology_dirty;
} RbWorksheetClipboard;

static int worksheet_clip_selected(const RbWorksheetClipboard *job, Id model)
{
    const Id view = model ? SEND0(model, "graphicView") : NULL;
    return view && SEND0(view, "graphicModel") == model && CHAR1(job->selected, "containsObject:", view);
}

static int worksheet_clip_model_valid(const RbWorksheetClipboard *job, Id model, int cut)
{
    const Id attached = SEND0(model, "label");
    Id a, b;
    if (attached && (cut || !worksheet_clip_selected(job, attached) ||
                     !observe_exact_class(attached, g_lookup("OTLabelModel")) || SEND0(attached, "owner") != model))
        return 0;
    if (observe_exact_class(model, g_lookup("OTLogoModel"))) return 1;
    if (observe_exact_class(model, g_lookup("OTLabelModel"))) {
        Id owner = SEND0(model, "owner");
        return !CHAR0(model, "isTemporaryLabel") && !CHAR0(model, "isSimulationLabel") &&
               (!owner || (!cut && worksheet_clip_selected(job, owner) && SEND0(owner, "label") == model));
    }
    if (cut) return 0;
    if (observe_exact_class(model, g_lookup("OTEdgeModel"))) {
        a = SEND0(model, "end1");
        b = SEND0(model, "end2");
        return a != b && worksheet_clip_selected(job, a) && worksheet_clip_selected(job, b);
    }
    if (observe_exact_class(model, g_lookup("OTSignalModel"))) {
        a = SEND0(model, "end");
        return worksheet_clip_selected(job, a) && SEND0(a, "getSignal") == model;
    }
    if (observe_exact_class(model, g_lookup("OTEndModel"))) {
        a = SEND0(model, "related");
        b = SEND0(model, "getSignal");
        return a != model && worksheet_clip_selected(job, a) && SEND0(a, "related") == model &&
               (!b || worksheet_clip_selected(job, b)) &&
               (!(b = SEND0(model, "getFirstEdge")) || worksheet_clip_selected(job, b)) &&
               (!(b = SEND0(model, "getSecondEdge")) || worksheet_clip_selected(job, b));
    }
    return 0;
}

static int worksheet_clip_source_unchanged(Id app, const RbWorksheetClipboard *job, Id after)
{
    return worksheet_transfer_active(app, &job->plan) && after &&
           CHAR1(job->before, "isEqualToArray:", after) &&
           SEND0(job->plan.canvas, "graphicViews") == job->plan.views &&
           UINT0(job->plan.views, "count") == job->view_count &&
           SEND0(job->plan.doc, "graphicArray") == job->graphics &&
           UINT0(job->graphics, "count") == job->graphic_count &&
           (CHAR0(job->plan.doc, "isDirty") != 0) == job->dirty &&
           (CHAR0(job->plan.doc, "isDirtyTopo") != 0) == job->topology_dirty;
}

static int worksheet_clip_capture(Id app, RbWorksheetClipboard *job, const RbJsonValue *ids, int cut,
                                  Id *models, Id *survivors, int cut_closed)
{
    Id root = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", (unsigned)ids->count);
    unsigned i;
    job->before = worksheet_selection_snapshot(&job->plan);
    job->selected = worksheet_selection_make_set();
    if (!root || !job->before || !job->selected ||
        !worksheet_selection_matches_input(job->before, ids)) return 0;
    for (i = 0; i < (unsigned)ids->count; ++i) {
        Id view = AT(job->before, i);
        int id = INT0(SEND0(view, "graphicModel"), "identification");
        if (find_graphic_by_id(job->plan.doc, id) != SEND0(view, "graphicModel")) return 0;
        VOID1(job->selected, "addObject:", view);
    }
    /* The closed selection passes the original Copy filter unchanged.
     * Original Copy builds its root array from the selection in reverse order. */
    for (i = (unsigned)ids->count; i > 0u; --i) {
        Id model = SEND0(AT(job->before, i - 1u), "graphicModel");
        if (!worksheet_clip_model_valid(job, model, cut && !cut_closed)) return 0;
        VOID1(root, "addObject:", model);
    }
    if (cut && !cut_closed) {
        *survivors = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", job->graphic_count);
        if (!*survivors) return 0;
        for (i = 0; i < job->graphic_count; ++i) {
            Id model = AT(job->graphics, i);
            if (!worksheet_clip_selected(job, model)) VOID1(*survivors, "addObject:", model);
        }
        if (UINT0(*survivors, "count") + ids->count != job->graphic_count) return 0;
    }
    *models = root;
    return worksheet_clip_source_unchanged(app, job, worksheet_selection_snapshot(&job->plan));
}

static const BYTE *worksheet_clip_bytes(Id data, unsigned *length)
{
    const Class cls = g_lookup("NSData");
    *length = 0u;
    if (!data || !cls || !CHAR1(data, "isKindOfClass:", cls)) return NULL;
    *length = UINT0(data, "length");
    if (!*length || *length > RB_LIVE_ARCHIVE_MAX) return NULL;
    return ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(data, SEL("bytes"));
}

static int worksheet_clip_stock_read(Id board, Id type, int wanted, const BYTE *expected, unsigned length)
{
    unsigned actual_length;
    const BYTE *actual;
    Id types, data;
    if (INT0(board, "changeCount") != wanted) return 0;
    types = SEND0(board, "types");
    if (!types || !CHAR1(types, "containsObject:", type) || INT0(board, "changeCount") != wanted) return 0;
    data = SEND1(board, "dataForType:", type);
    actual = worksheet_clip_bytes(data, &actual_length);
    return actual && actual_length == length && !memcmp(actual, expected, length) &&
           INT0(board, "changeCount") == wanted;
}

static int worksheet_clip_cut_verified(Id app, const RbWorksheetClipboard *job, Id survivors, Id after,
                                       unsigned removed, unsigned cascaded, int require_same_topology)
{
    unsigned i, count;
    Id graphics = SEND0(job->plan.doc, "graphicArray");
    if (!worksheet_transfer_active(app, &job->plan) || !after || UINT0(after, "count") ||
        !graphics || SEND0(job->plan.canvas, "graphicViews") != job->plan.views ||
        UINT0(job->plan.views, "count") + removed != job->view_count ||
        !CHAR0(job->plan.doc, "isDirty") ||
        (require_same_topology && (CHAR0(job->plan.doc, "isDirtyTopo") != 0) != job->topology_dirty)) return 0;
    count = UINT0(graphics, "count");
    if (count != UINT0(survivors, "count") || count + removed + cascaded != job->graphic_count) return 0;
    for (i = 0; i < count; ++i) {
        if (AT(graphics, i) != AT(survivors, i)) return 0;
    }
    return 1;
}

/* Native Cut may notify every open worksheet. Restrict the graph action to a
 * single worksheet and to selected components with no operational dependants. */
static int worksheet_clip_same_side(const RbWorksheetClipboard *job, Id model, int selected)
{
    return !model || (SEND0(model, "document") == job->plan.doc &&
                      worksheet_clip_selected(job, model) == selected);
}

static int worksheet_clip_identical_member(Id array, Id model)
{
    unsigned i, count = UINT0(array, "count");
    for (i = 0; i < count; ++i) if (AT(array, i) == model) return 1;
    return 0;
}

typedef struct {
    Id end, shuntings, overlap_path, paths;
    unsigned route_count, path_count;
} RbWorksheetCutRouteOwner;

static int worksheet_clip_closed_cut_models(RbWorksheetClipboard *job, Id *survivors, unsigned removed,
                                            const RbWorksheetCutRouteOwner *owners, unsigned owner_count,
                                            Id reviewed_signals, Id category_signals, int with_paths)
{
    const Id documents = SEND0(g_lookup("OTDocument"), "documentList");
    const Id occupations = SEND0(job->plan.doc, "arrayOfOccupationInfos");
    const Class end_class = g_lookup("OTEndModel"), edge_class = g_lookup("OTEdgeModel");
    const Class signal_class = g_lookup("OTSignalModel"), element_class = g_lookup("OTElement");
    const Class label_class = g_lookup("OTLabelModel"), logo_class = g_lookup("OTLogoModel");
    unsigned i, edges = 0u;
    int saw_route_consequence = 0;
    if (UINT0(documents, "count") != 1u || AT(documents, 0) != job->plan.doc ||
        UINT0(occupations, "count") || !end_class || !edge_class || !signal_class || !element_class ||
        !label_class || !logo_class) return 0;
    *survivors = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", job->graphic_count);
    if (!*survivors) return 0;

    for (i = 0; i < job->graphic_count; ++i) {
        Id model = AT(job->graphics, i);
        int selected = worksheet_clip_selected(job, model);
        if (!model || SEND0(model, "document") != job->plan.doc) return 0;
        if (selected) {
            if (SEND0(model, "label") ||
                (!with_paths && CHAR1(job->plan.doc, "pathConsequencesByDeletionOf:", model))) return 0;
            if (CHAR1(job->plan.doc, "routeConsequencesByDeletionOf:", model)) {
                if (!owner_count) return 0;
                saw_route_consequence = 1;
            }
        }
        if (observe_exact_class(model, end_class)) {
            Id related = SEND0(model, "related"), edge1 = SEND0(model, "getFirstEdge");
            Id edge2 = SEND0(model, "getSecondEdge"), signal = SEND0(model, "getSignal");
            Id element = SEND0(model, "element"), members;
            const RbWorksheetCutRouteOwner *owner = NULL;
            Id shuntings = SEND0(model, "shuntingList"), paths = SEND0(model, "pathList");
            unsigned expected_routes, expected_shuntings, expected_paths, owner_index;
            for (owner_index = 0; owner_index < owner_count; ++owner_index)
                if (owners[owner_index].end == model) owner = &owners[owner_index];
            if (owner && !selected) return 0;
            expected_routes = owner ? owner->route_count : 0u;
            expected_shuntings = owner && owner->overlap_path ? 1u : 0u;
            expected_paths = owner ? owner->path_count : 0u;
            if (!observe_exact_class(element, element_class) || SEND0(element, "document") != job->plan.doc ||
                UINT0(SEND0(model, "tempRouteList"), "count")) return 0;
            members = SEND0(element, "ends");
            if (!CHAR1(members, "containsObject:", model) ||
                (selected && find_graphic_by_id(job->plan.doc, INT0(element, "identification")) != element)) return 0;
            if (!worksheet_clip_same_side(job, related, selected) || !worksheet_clip_same_side(job, edge1, selected) ||
                !worksheet_clip_same_side(job, edge2, selected) || !worksheet_clip_same_side(job, signal, selected))
                return 0;
            if (owner_count &&
                (UINT0(SEND0(model, "routeList"), "count") != expected_routes ||
                 UINT0(shuntings, "count") != expected_shuntings ||
                 UINT0(paths, "count") != expected_paths || (expected_paths && paths != owner->paths) ||
                 (expected_shuntings &&
                  (shuntings != owner->shuntings || AT(shuntings, 0) != owner->overlap_path)))) return 0;
            if (selected && (!related || (!expected_routes && CHAR0(model, "hasRoutes")) ||
                             (!expected_paths && CHAR0(model, "hasPaths")) ||
                             (!expected_shuntings && CHAR0(model, "hasShuntings")) ||
                             CHAR0(model, "belongsToStation") ||
                             SEND0(model, "measuringInstrument") || INT0(element, "occState") ||
                             CHAR0(element, "isPrereserved") || SEND0(element, "reservedForSimCourse"))) return 0;
        } else if (observe_exact_class(model, edge_class)) {
            Id a = SEND0(model, "end1"), b = SEND0(model, "end2");
            Id to = SEND0(model, "xLinkTo"), from = SEND0(model, "xLinkFrom");
            if (!worksheet_clip_same_side(job, a, selected) || !worksheet_clip_same_side(job, b, selected) ||
                !worksheet_clip_same_side(job, to, selected) || !worksheet_clip_same_side(job, from, selected))
                return 0;
            if (selected) {
                if (!observe_exact_class(a, end_class) || !observe_exact_class(b, end_class) || a == b ||
                    (SEND0(a, "getFirstEdge") != model && SEND0(a, "getSecondEdge") != model) ||
                    (SEND0(b, "getFirstEdge") != model && SEND0(b, "getSecondEdge") != model) ||
                    to || from || INT0(model, "dLinkType") != 1 || SEND0(model, "propulsionSegment") ||
                    SEND0(model, "powerSupply") ||
                    CHAR0(model, "isOccupied")) return 0;
                ++edges;
            }
        } else if (observe_exact_class(model, signal_class)) {
            Id end = SEND0(model, "end");
            int reviewed_display = worksheet_clip_identical_member(reviewed_signals, model);
            int category_signal = worksheet_clip_identical_member(category_signals, model);
            if (!worksheet_clip_same_side(job, end, selected) ||
                (selected && (!end || SEND0(end, "getSignal") != model ||
                              (!reviewed_display && !category_signal &&
                               UINT0(SEND0(model, "sigIndList"), "count"))))) return 0;
            /* The original signal delete clears both arrays even when an
             * unrelated type carries stale train-category data. */
            if (selected && !category_signal &&
                (UINT0(SEND0(model, "performanceArray"), "count") ||
                 UINT0(SEND0(model, "coastingArray"), "count"))) return 0;
        } else if (observe_exact_class(model, label_class)) {
            Id owner = SEND0(model, "owner");
            if (!worksheet_clip_same_side(job, owner, selected) || (selected && owner)) return 0;
        } else if (observe_exact_class(model, element_class)) {
            Id members = SEND0(model, "ends");
            unsigned j, member_count = UINT0(members, "count");
            int affected = member_count && worksheet_clip_selected(job, AT(members, 0));
            if (SEND0(model, "graphicView") || !member_count || member_count > job->graphic_count) return 0;
            for (j = 0; j < member_count; ++j) {
                Id member = AT(members, j);
                if (!observe_exact_class(member, end_class) || SEND0(member, "element") != model ||
                    !worksheet_clip_same_side(job, member, affected)) return 0;
            }
            if (affected) {
                int element_id = INT0(model, "identification");
                if (element_id < 0 || job->removed_elements >= RB_CLIPBOARD_MAX_MODELS ||
                    member_count > RB_CLIPBOARD_MAX_MODELS) return 0;
                job->removed_element_ids[job->removed_elements++] = element_id;
                continue;
            }
        } else if (!observe_exact_class(model, logo_class)) {
            /* Other families may carry references this closure check does not cover. */
            return 0;
        }
        if (!selected) VOID1(*survivors, "addObject:", model);
    }
    return edges && UINT0(*survivors, "count") &&
           (!owner_count || saw_route_consequence) &&
           UINT0(*survivors, "count") + removed + job->removed_elements == job->graphic_count;
}

static int worksheet_clip_survivor_sha(Id models, char digest[65])
{
    RbExportDbRun encoding = {0};
    encoding.archiver = g_lookup("NSArchiver");
    return export_db_live_digest(&encoding, models, digest);
}

typedef struct {
    Id app, board, survivors;
    RbWorksheetClipboard *job;
    const WCHAR *source;
    const char *expected_sha;
    char *survivor_sha;
    unsigned removed;
    int board_count, attempted, verified;
} RbWorksheetClosedCut;

static void worksheet_clip_cut_under_guard(void *raw)
{
    RbWorksheetClosedCut *cut = (RbWorksheetClosedCut *)raw;
    RbWorksheetClipboard *job = cut->job;
    char file_sha[65], after_sha[65];
    if (!live_regular_digest(cut->source, file_sha) || strcmp(file_sha, cut->expected_sha) ||
        !worksheet_clip_closed_cut_models(job, &cut->survivors, cut->removed, NULL, 0u, NULL, NULL, 0) ||
        !worksheet_clip_survivor_sha(cut->survivors, cut->survivor_sha) ||
        !worksheet_clip_source_unchanged(cut->app, job, worksheet_selection_snapshot(&job->plan)) ||
        INT0(cut->board, "changeCount") != cut->board_count || g_alert_triggered) return;

    cut->attempted = 1;
    ++g_policy.world_epoch;
    VOID1(cut->app, "cut:", NULL);
    cut->verified = !g_alert_triggered &&
        worksheet_clip_cut_verified(cut->app, job, cut->survivors, worksheet_selection_snapshot(&job->plan),
                                    cut->removed, job->removed_elements, 0) &&
        worksheet_clip_survivor_sha(cut->survivors, after_sha) && !strcmp(cut->survivor_sha, after_sha) &&
        worksheet_clip_cut_verified(cut->app, job, cut->survivors, worksheet_selection_snapshot(&job->plan),
                                    cut->removed, job->removed_elements, 0) &&
        live_regular_digest(cut->source, file_sha) && !strcmp(file_sha, cut->expected_sha) && !g_alert_triggered;
}

/* 0: refused before invoking Cut; -1: Cut ran but could not be confirmed; 1: verified. */
static int worksheet_clip_guarded_cut(Id app, RbWorksheetClipboard *job, const RbDocSlot *slot,
                                      const char *expected_sha, unsigned removed, Id board, int board_count,
                                      char survivor_sha[65])
{
    RbWorksheetClosedCut cut = {0};
    HANDLE guard;
    BY_HANDLE_FILE_INFORMATION info;
    int invocation = 0;

    if (!worksheet_file_suffix(slot->source_path, L".opentrack") || !live_plain_path(slot->source_path, 1) ||
        observe_document(slot->source_path) != job->plan.doc) return 0;
    guard = CreateFileW(slot->source_path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (guard == INVALID_HANDLE_VALUE) return 0;
    cut.app = app;
    cut.board = board;
    cut.job = job;
    cut.source = slot->source_path;
    cut.expected_sha = expected_sha;
    cut.survivor_sha = survivor_sha;
    cut.removed = removed;
    cut.board_count = board_count;
    __try {
        if (GetFileInformationByHandle(guard, &info) &&
            !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
            info.nNumberOfLinks == 1u && !info.nFileSizeHigh && info.nFileSizeLow &&
            info.nFileSizeLow <= RB_LIVE_ARCHIVE_MAX)
            invocation = rb_exception_invoke(worksheet_clip_cut_under_guard, &cut, NULL);
    } __finally {
        CloseHandle(guard);
    }
    if (invocation == 1 && cut.verified) return 1;
    return cut.attempted ? -1 : 0;
}

typedef struct {
    Id archive, rtf, text;
    int change_count;
    char clipboard_sha[65], rtf_sha[65];
} RbClipboardText;

typedef struct { unsigned start, length; } RbClipboardTextRange;
static RbClipboardText g_worksheet_clipboard_text;

static void worksheet_clip_text_reset(void)
{
    if (g_worksheet_clipboard_text.archive) VOID0(g_worksheet_clipboard_text.archive, "release");
    if (g_worksheet_clipboard_text.rtf) VOID0(g_worksheet_clipboard_text.rtf, "release");
    if (g_worksheet_clipboard_text.text) VOID0(g_worksheet_clipboard_text.text, "release");
    memset(&g_worksheet_clipboard_text, 0, sizeof(g_worksheet_clipboard_text));
}

static Id worksheet_clip_label_rtf(Id label, Id *text)
{
    Id editor = SEND0(label, "theText"), data;
    Class editor_class = g_lookup("OTText");
    RbClipboardTextRange range = {0};
    const BYTE *bytes;
    unsigned length;
    *text = SEND0(label, "string");
    if (!observe_exact_class(editor, editor_class) ||
        !g_get_method(editor_class, SEL("RTFFromRange:")) || !*text) return NULL;
    range.length = UINT0(*text, "length");
    if (!range.length || range.length > 16384u) return NULL;
    data = ((Id (__cdecl *)(Id, Sel, RbClipboardTextRange))g_objc_send)(editor, SEL("RTFFromRange:"), range);
    bytes = worksheet_clip_bytes(data, &length);
    return bytes && length > 5u && length <= 1048576u && !memcmp(bytes, "{\\rtf", 5u) ? data : NULL;
}

static int worksheet_clip_capture_text(Id selection, Id *private_rtf, Id *private_text)
{
    Id model = SEND0(AT(selection, 0), "graphicModel");
    Id text, rtf;
    if (!observe_exact_class(model, g_lookup("OTLabelModel")) ||
        SEND0(model, "owner") || SEND0(model, "label") || INT0(model, "labelType") != 0) return 0;
    rtf = worksheet_clip_label_rtf(model, &text);
    if (!rtf) return 0;
    *private_rtf = SEND0(rtf, "copy");
    *private_text = SEND0(text, "copy");
    if (*private_rtf) VOID0(*private_rtf, "autorelease");
    if (*private_text) VOID0(*private_text, "autorelease");
    return *private_rtf && *private_text;
}

static void worksheet_clip_remember_text(Id archive, Id rtf, Id text, int count, const char *sha)
{
    RbClipboardText *saved = &g_worksheet_clipboard_text;
    unsigned length;
    const BYTE *bytes = worksheet_clip_bytes(rtf, &length);
    if (!archive || !rtf || !text || !export_db_sha_bytes(bytes, length, saved->rtf_sha)) return;
    saved->archive = SEND0(archive, "copy");
    if (!saved->archive) return;
    SEND0(rtf, "retain");
    SEND0(text, "retain");
    saved->rtf = rtf;
    saved->text = text;
    saved->change_count = count;
    strcpy_s(saved->clipboard_sha, sizeof(saved->clipboard_sha), sha);
}

static void worksheet_clip_paste_text(RbExecCtx *ctx)
{
    const RbJsonValue *ids = rb_json_get(ctx->params, "expected_selection_ids");
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "clipboard_sha256"));
    RbClipboardText *saved = &g_worksheet_clipboard_text;
    RbWorksheetSelectionPlan plan = {0};
    RbDocSlot *slot;
    char code[64], message[160], actual_sha[65];
    Class label_class = g_lookup("OTLabelModel");
    double x, y;
    OtPoint position;
    OtLoc accepted;
    Id app, views, graphics, before, prior_models, board, type, added, output_text, output_rtf;
    unsigned length, rtf_length, count, i;
    const BYTE *expected, *rtf_bytes;
    int dirty, topo_dirty, new_id, exact_rtf;

    if (ctx->params->count != 7u || !sha || strlen(sha) != 64u ||
        strspn(sha, "0123456789abcdef") != 64u || !ids || ids->type != RB_JSON_ARRAY ||
        ids->count > RB_CLIPBOARD_MAX_MODELS ||
        !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty) ||
        !rb_json_as_double(rb_json_get(ctx->params, "x"), &x) ||
        !rb_json_as_double(rb_json_get(ctx->params, "y"), &y) ||
        !isfinite(x) || !isfinite(y) || fabs(x) > 100000.0 || fabs(y) > 100000.0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use the captured clipboard SHA, exact target selection and a finite canvas position");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    plan.doc = (Id)slot->doc_ptr;
    plan.canvas = SEND0(plan.doc, "documentView");
    plan.view_class = g_lookup("OTGraphicView");
    plan.model_class = g_lookup("OTGraphicModel");
    views = SEND0(plan.canvas, "graphicViews");
    graphics = SEND0(plan.doc, "graphicArray");
    if (!label_class || !views || !graphics || !plan.view_class || !plan.model_class ||
        !worksheet_transfer_active(app, &plan) || !CHAR0(app, "versionAllowsSaving") ||
        (CHAR0(plan.doc, "isDirty") != 0) != dirty) goto target_changed;
    before = worksheet_selection_snapshot(&plan);
    count = UINT0(graphics, "count");
    if (!before || !worksheet_selection_matches_input(before, ids) || count >= RB_SELECTION_MAX_CANVAS_VIEWS)
        goto target_changed;
    prior_models = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", count);
    if (!prior_models) goto target_changed;
    for (i = 0; i < count; ++i) VOID1(prior_models, "addObject:", AT(graphics, i));
    topo_dirty = CHAR0(plan.doc, "isDirtyTopo") != 0;

    expected = worksheet_clip_bytes(saved->archive, &length);
    rtf_bytes = worksheet_clip_bytes(saved->rtf, &rtf_length);
    board = SEND0(g_lookup("NSPasteboard"), "generalPasteboard");
    type = make_nsstring_ansi("OTTypes");
    if (!expected || !rtf_bytes || !board || !type || !saved->text ||
        strcmp(sha, saved->clipboard_sha) ||
        !export_db_sha_bytes(rtf_bytes, rtf_length, actual_sha) || strcmp(actual_sha, saved->rtf_sha) ||
        !worksheet_clip_stock_read(board, type, saved->change_count, expected, length)) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CLIPBOARD_SOURCE_MISMATCH",
                         "Capture one standalone native text label in this session and preserve its clipboard generation");
        return;
    }
    if (!worksheet_transfer_active(app, &plan) || SEND0(plan.doc, "graphicArray") != graphics ||
        UINT0(graphics, "count") != count || (CHAR0(plan.doc, "isDirty") != 0) != dirty ||
        (CHAR0(plan.doc, "isDirtyTopo") != 0) != topo_dirty ||
        !CHAR1(before, "isEqualToArray:", worksheet_selection_snapshot(&plan))) goto target_changed;
    position.x = (float)x;
    position.y = (float)y;
    /* This is the original RTF paste branch with an immutable, in-process RTF
     * value from the authorized source label. No board data enters a parser. */
    ((Id (__cdecl *)(Id, Sel, Id, OtPoint, Id, Id))g_objc_send)(
        label_class, SEL("pasteAt:::withData:"), NULL, position, plan.canvas, saved->rtf);

    if (g_alert_triggered || !worksheet_transfer_active(app, &plan) ||
        SEND0(plan.doc, "graphicArray") != graphics || UINT0(graphics, "count") != count + 1u ||
        !CHAR0(plan.doc, "isDirty") || (CHAR0(plan.doc, "isDirtyTopo") != 0) != topo_dirty) goto target_changed;
    for (i = 0; i < count; ++i) if (AT(graphics, i) != AT(prior_models, i)) goto target_changed;
    added = AT(graphics, count);
    if (!observe_exact_class(added, label_class) || SEND0(added, "owner") ||
        SEND0(added, "document") != plan.doc || !SEND0(added, "graphicView")) goto target_changed;
    new_id = INT0(added, "identification");
    if (new_id < 0 || find_graphic_by_id(plan.doc, new_id) != added) goto target_changed;
    VOID_LOC_OUT(added, "loc:", &accepted);
    output_rtf = worksheet_clip_label_rtf(added, &output_text);
    if (!output_text || !CHAR1(output_text, "isEqualToString:", saved->text) ||
        accepted.origin.x != position.x || accepted.origin.y != position.y) goto target_changed;
    rtf_bytes = worksheet_clip_bytes(output_rtf, &rtf_length);
    exact_rtf = export_db_sha_bytes(rtf_bytes, rtf_length, actual_sha) && !strcmp(actual_sha, saved->rtf_sha);
    ++g_policy.world_epoch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, "paste_text");
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "clipboard_sha256", 1); rb_jbuf_str(&ctx->response, saved->clipboard_sha);
    rb_jbuf_key(&ctx->response, "source_rtf_sha256", 1); rb_jbuf_str(&ctx->response, saved->rtf_sha);
    rb_jbuf_key(&ctx->response, "label_graphic_id", 1); rb_jbuf_int(&ctx->response, new_id);
    rb_jbuf_key(&ctx->response, "x", 1); rb_jbuf_double(&ctx->response, accepted.origin.x);
    rb_jbuf_key(&ctx->response, "y", 1); rb_jbuf_double(&ctx->response, accepted.origin.y);
    rb_jbuf_key(&ctx->response, "rtf_bytes_identical", 1); rb_jbuf_bool(&ctx->response, exact_rtf);
    end_ok_json(&ctx->response);
    return;

target_changed:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CLIPBOARD_TARGET_MISMATCH",
                     "The exact target state or original pasted text label differs");
}

/* Mixed Paste is composed from the stock model operations. Its only decoder
 * input is an immutable bridge-owned copy of the just-reviewed stock archive. */
#define RB_CLIP_MIX_MAX 128u
#define RB_CLIP_CATEGORY_MAX 999u
#define RB_CLIP_CATEGORY_SIGNALS_MAX 16u

typedef enum {
    RB_CLIP_MIX_END, RB_CLIP_MIX_EDGE, RB_CLIP_MIX_SIGNAL, RB_CLIP_MIX_TEXT, RB_CLIP_MIX_IMAGE
} RbClipMixKind;

typedef struct {
    int justification, draws_background;
    float angle;
    char colors_sha[65];
} RbClipMixLabelStyle;

typedef struct {
    int kind, lower_speed, upper_speed, show_type;
    unsigned rows;
    char sha[65];
} RbClipCategorySignal;

typedef struct {
    int id, first, second, signal, pair, unit, value;
    int owner, label;
    RbClipMixKind kind;
    OtLoc location;
    RbClipMixLabelStyle label_style;
    RbClipCategorySignal category_signal;
    char content_sha[65];
} RbClipMixRow;

typedef struct {
    unsigned sizes[3];
    int signals[2], show_types[2], codes[3][RB_SIGNAL_ASPECT_CAPACITY];
    int present;
} RbClipMixDisplay;

typedef struct {
    int present, explicit_anchor, wrapper_id, start_id, release_time_s, reserve_time_s;
    unsigned owner, end_count;
    int ends[RB_CLIP_MIX_MAX], edges[RB_CLIP_MIX_MAX - 1u];
    float speed_kmh;
    char name[129], path_description_sha[65], body_description_sha[65];
} RbClipMixOverlap;

typedef struct {
    RbClipMixDisplay display;
    RbClipMixOverlap overlap;
    int array_id, start_id, start_zone, end_zone;
    unsigned owner, ordinal, end_count, release_count;
    int ends[RB_CLIP_MIX_MAX], edges[RB_CLIP_MIX_MAX - 1u], releases[RB_CLIP_MIX_MAX];
    int integers[7], flags[9];
    float physical[4];
    char name[129], description_sha[65];
} RbClipMixRoute;

typedef struct {
    unsigned owner, ordinal, count, route_indices[RB_CLIP_ROUTES_MAX];
    int array_id, start_id;
    char name[129], description_sha[65];
} RbClipMixPath;

typedef struct {
    Id archive;
    unsigned count, source_handle, source_epoch;
    int route_group, with_overlap, board_count;
    unsigned route_count, path_count, category_count, category_signal_count;
    char sha[65], category_order_sha[65];
    RbClipMixRow rows[RB_CLIP_MIX_MAX];
    RbClipMixRoute routes[RB_CLIP_ROUTES_MAX];
    RbClipMixPath paths[RB_CLIP_ROUTES_MAX];
} RbClipMixArchive;

static RbClipMixArchive g_clipboard_mixed;
static const char *const g_clip_mix_classes[] = {
    "OTEndModel", "OTEdgeModel", "OTSignalModel", "OTLabelModel", "OTLogoModel"
};

static void worksheet_clip_mix_clear(void)
{
    if (g_clipboard_mixed.archive) VOID0(g_clipboard_mixed.archive, "release");
    memset(&g_clipboard_mixed, 0, sizeof(g_clipboard_mixed));
}

static int worksheet_clip_mix_index(const Id *models, unsigned count, Id obj)
{
    unsigned i;
    if (!obj) return -1;
    for (i = 0; i < count; ++i) if (models[i] == obj) return (int)i;
    return -2;
}

static Id worksheet_clip_mix_at(const Id *models, int index)
{
    return index < 0 ? NULL : models[index];
}

static int worksheet_clip_mix_content(Id model, RbClipMixKind kind, int inserted, char sha[65])
{
    if (kind == RB_CLIP_MIX_TEXT) {
        Id text, rtf = worksheet_clip_label_rtf(model, &text);
        unsigned length;
        const BYTE *bytes = worksheet_clip_bytes(rtf, &length);
        return text && export_db_sha_bytes(bytes, length, sha);
    }
    if (kind == RB_CLIP_MIX_IMAGE) {
        Class cls = g_lookup("NSImageRep");
        Id image = inserted ? SEND0(SEND0(model, "graphicView"), "image") : SEND0(model, "creationImage");
        return cls && image && CHAR1(image, "isKindOfClass:", cls) && worksheet_clip_survivor_sha(image, sha);
    }
    return 0;
}

static int worksheet_clip_mix_label_owner(Id model)
{
    return observe_exact_class(model, g_lookup("OTEndModel")) ||
           observe_exact_class(model, g_lookup("OTEdgeModel")) ||
           observe_exact_class(model, g_lookup("OTSignalModel"));
}

static int worksheet_clip_mix_label_style(Id model, int has_view, RbClipMixLabelStyle *style)
{
    Class color_class = g_lookup("NSColor");
    Id foreground = SEND0(model, "textColor"), background = SEND0(model, "backgroundColor"), colors;
    if (!color_class || !foreground || !background ||
        !CHAR1(foreground, "isKindOfClass:", color_class) ||
        !CHAR1(background, "isKindOfClass:", color_class)) return 0;
    style->justification = INT0(model, "justification");
    style->angle = FLOAT0(model, "angle");
    style->draws_background = CHAR0(model, "drawsBackground") != 0;
    if (!isfinite(style->angle)) return 0;
    if (has_view) {
        Id editor = SEND0(model, "theText");
        if (!editor || !CHAR1(foreground, "isEqual:", SEND0(editor, "textColor")) ||
            !CHAR1(background, "isEqual:", SEND0(editor, "backgroundColor")) ||
            (CHAR0(editor, "drawsBackground") != 0) != style->draws_background) return 0;
    }
    colors = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 2u);
    if (!colors) return 0;
    VOID1(colors, "addObject:", foreground);
    VOID1(colors, "addObject:", background);
    return worksheet_clip_survivor_sha(colors, style->colors_sha);
}

static int worksheet_clip_category_signal(Id model, Id owner, RbClipCategorySignal *result)
{
    Id performance = SEND0(model, "performanceArray"), coasting = SEND0(model, "coastingArray");
    unsigned performance_count = UINT0(performance, "count"), coasting_count = UINT0(coasting, "count");
    Class number_class = g_lookup("NSNumber"), performance_class = g_lookup("OTDelayPerformance");
    Id holder;
    RbSignalAspects aspects = {0};
    unsigned words[RB_CLIP_CATEGORY_MAX * 2u + 8u], used = 0u, i;
    float delay;
    memset(result, 0, sizeof(*result));
    if (!performance_count && !coasting_count) return 1;
    result->kind = INT0(model, "signalType");
    if (result->kind == 50 && !coasting_count) {
        holder = performance;
        result->rows = performance_count;
    } else if (result->kind == 49 && !performance_count) {
        holder = coasting;
        result->rows = coasting_count;
        result->lower_speed = INT0(model, "coastingLowerSpeed_kmh");
        result->upper_speed = INT0(model, "coastingUpperSpeed_kmh");
        if (result->lower_speed <= 0 || result->upper_speed <= result->lower_speed ||
            result->upper_speed > 1000) return 0;
    } else return 0;
    if (!result->rows || result->rows > RB_CLIP_CATEGORY_MAX || !number_class || !performance_class ||
        !CHAR1(holder, "isKindOfClass:", g_lookup("NSMutableArray")) ||
        !owner || SEND0(owner, "getSignal") != model || SEND0(model, "end") != owner ||
        !signal_display_read_aspects(model, owner, &aspects) ||
        (aspects.holder && !observe_exact_class(aspects.holder, g_lookup("OTSigIndList"))) ||
        aspects.size > 1u || (aspects.size && aspects.codes[0] != 0)) return 0;
    result->show_type = INT0(model, "signalShowType");
    delay = FLOAT0(model, "signalDelay_s");
    if (!isfinite(delay)) return 0;
    words[used++] = (unsigned)result->kind;
    words[used++] = result->rows;
    words[used++] = (unsigned)result->lower_speed;
    words[used++] = (unsigned)result->upper_speed;
    words[used++] = (unsigned)result->show_type;
    words[used++] = observe_float_bits(delay);
    words[used++] = aspects.holder ? 1u : 0u;
    words[used++] = aspects.size;
    for (i = 0; i < result->rows; ++i) {
        Id row = AT(holder, i);
        if (result->kind == 50) {
            float seconds, percent;
            if (!observe_exact_class(row, performance_class)) return 0;
            seconds = FLOAT0(row, "delay_s");
            percent = FLOAT0(row, "performance");
            if (!isfinite(seconds) || seconds < 0.0f || seconds > 86400.0f ||
                !isfinite(percent) || percent <= 0.0f || percent > 200.0f) return 0;
            words[used++] = observe_float_bits(seconds);
            words[used++] = observe_float_bits(percent);
        } else {
            const char *encoding;
            int value;
            if (!CHAR1(row, "isKindOfClass:", number_class)) return 0;
            encoding = ((const char *(__cdecl *)(Id, Sel))g_objc_send)(row, SEL("objCType"));
            value = INT0(row, "intValue");
            if (!encoding || !encoding[0] || encoding[1] || !strchr("cCsSiIlLB", encoding[0]) ||
                (value != 0 && value != 1)) return 0;
            words[used++] = (unsigned)value;
        }
    }
    return export_db_sha_bytes((const BYTE *)words, used * (unsigned)sizeof(words[0]), result->sha);
}

static int worksheet_clip_category_matches(const RbClipCategorySignal *a, const RbClipCategorySignal *b)
{
    return a->kind == b->kind && a->rows == b->rows &&
           a->lower_speed == b->lower_speed && a->upper_speed == b->upper_speed &&
           a->show_type == b->show_type && !strcmp(a->sha, b->sha);
}

static int worksheet_clip_category_order(Id app, const RbJsonValue *expected, unsigned *size, char sha[65])
{
    Id controller = SEND0(app, "trainController"), categories, names, unique;
    Class string_class = g_lookup("NSString"), item_class = g_lookup("OTTrainCategory");
    unsigned i;
    if (!observe_exact_class(controller, g_lookup("OTTrainController")) || !string_class || !item_class)
        return 0;
    categories = SEND0(controller, "trainCategoryArray");
    *size = UINT0(categories, "count");
    if (!*size || *size > RB_CLIP_CATEGORY_MAX ||
        (expected && (expected->type != RB_JSON_ARRAY || expected->count != *size))) return 0;
    names = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", *size);
    unique = worksheet_selection_make_set();
    if (!names || !unique) return 0;
    for (i = 0; i < *size; ++i) {
        Id item = AT(categories, i), name;
        if (!observe_exact_class(item, item_class)) return 0;
        name = SEND0(item, "categoryName");
        if (!CHAR1(name, "isKindOfClass:", string_class) || !UINT0(name, "length") ||
            UINT0(name, "length") > 128u || CHAR1(unique, "containsObject:", name) ||
            INT1(controller, "indexOfTrainCategoryWithName:", name) != (int)i) return 0;
        if (expected) {
            char ansi[RB_MAX_NAME_LEN + 2u];
            const char *supplied = rb_json_as_string(expected->items[i]);
            Id literal;
            if (!supplied || !supplied[0] || !utf8_to_ansi_text(supplied, ansi, sizeof(ansi))) return 0;
            literal = make_nsstring_ansi(ansi);
            if (!literal || !CHAR1(name, "isEqualToString:", literal)) return 0;
        }
        VOID1(unique, "addObject:", name);
        VOID1(names, "addObject:", name);
    }
    return worksheet_clip_survivor_sha(names, sha);
}

static int worksheet_clip_category_review(Id app, const RbJsonValue *review,
                                          const RbClipMixArchive *saved, unsigned *size, char sha[65])
{
    const RbJsonValue *ids = rb_json_get(review, "graphic_ids");
    const RbJsonValue *order = rb_json_get(review, "category_order");
    unsigned i, j;
    int seen[RB_CLIP_CATEGORY_SIGNALS_MAX];
    if (!saved->category_signal_count) return !review;
    if (!review || review->type != RB_JSON_OBJECT || review->count != 2u || !ids || !order ||
        ids->type != RB_JSON_ARRAY || ids->count != saved->category_signal_count ||
        ids->count > _countof(seen) || !worksheet_clip_category_order(app, order, size, sha)) return 0;
    for (i = 0; i < ids->count; ++i) {
        if (!rb_json_as_int(ids->items[i], &seen[i])) return 0;
        for (j = 0; j < i; ++j) if (seen[j] == seen[i]) return 0;
        for (j = 0; j < saved->count; ++j) {
            const RbClipMixRow *row = &saved->rows[j];
            if (row->id == seen[i] && row->category_signal.kind && row->category_signal.rows <= *size) break;
        }
        if (j == saved->count) return 0;
    }
    return 1;
}

static int worksheet_clip_category_order_unchanged(Id app, const RbClipMixArchive *saved)
{
    unsigned size;
    char sha[65];
    return !saved->category_signal_count ||
           (worksheet_clip_category_order(app, NULL, &size, sha) && size == saved->category_count &&
            !strcmp(sha, saved->category_order_sha));
}

typedef struct {
    Id holders, rows, ends, signals;
    unsigned scanned_rows;
} RbClipCategoryOwners;

static Id worksheet_clip_pointer_key(Id object)
{
    return object ? SEND_UINT(g_lookup("NSNumber"), "numberWithInt:", (unsigned)(ULONG_PTR)object) : NULL;
}

static int worksheet_clip_pointer_has(Id set, Id object)
{
    Id key = worksheet_clip_pointer_key(object);
    return key && CHAR1(set, "containsObject:", key);
}

static int worksheet_clip_pointer_add(Id set, Id object)
{
    Id key = worksheet_clip_pointer_key(object);
    if (!object) return 1;
    if (!key || CHAR1(set, "containsObject:", key)) return 0;
    VOID1(set, "addObject:", key);
    return 1;
}

static int worksheet_clip_category_inbound(RbClipCategoryOwners *saved, Id holder, int indications)
{
    unsigned i, count;
    if (!holder) return 1;
    count = UINT0(holder, "count");
    if (count > RB_CLIP_CATEGORY_MAX || count > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - saved->scanned_rows ||
        worksheet_clip_pointer_has(saved->holders, holder)) return 0;
    saved->scanned_rows += count;
    for (i = 0; i < count; ++i) {
        Id row = AT(holder, i);
        if (!row || worksheet_clip_pointer_has(saved->rows, row)) return 0;
        if (indications &&
            (!observe_exact_class(row, g_lookup("OTSigInd")) ||
             worksheet_clip_pointer_has(saved->ends, SEND0(row, "routeOrEnd")))) return 0;
    }
    return 1;
}

/* Mutable arrays and Performance rows must be owned by only the released
 * signal. Immutable NSNumber coasting flags can be interned by OpenStep. */
static int worksheet_clip_category_graph(const RbClipMixArchive *saved, const Id *models, Id expected_doc,
                                         int installed)
{
    static const char *const fields[] = {"sigIndList", "performanceArray", "coastingArray"};
    static const char *const lists[] = {"routeList", "tempRouteList", "shuntingList"};
    RbClipCategoryOwners owners = {0};
    Id documents = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned d, i, j, k, found = 0u, graphics_count = 0u, movements = 0u;
    if (!saved->category_signal_count) return 1;
    if (!UINT0(documents, "count") || UINT0(documents, "count") > 256u) return 0;
    owners.holders = worksheet_selection_make_set();
    owners.rows = worksheet_selection_make_set();
    owners.ends = worksheet_selection_make_set();
    owners.signals = worksheet_selection_make_set();
    if (!owners.holders || !owners.rows || !owners.ends || !owners.signals) return 0;
    for (i = 0; i < saved->count; ++i) {
        Id signal, end;
        if (!saved->rows[i].category_signal.kind) continue;
        signal = models[i];
        end = SEND0(signal, "end");
        if (!signal || !end || !worksheet_clip_pointer_add(owners.signals, signal) ||
            !worksheet_clip_pointer_add(owners.ends, end)) return 0;
        for (j = 0; j < _countof(fields); ++j) {
            Id holder = SEND0(signal, fields[j]);
            unsigned row_count = UINT0(holder, "count");
            if (row_count > RB_CLIP_CATEGORY_MAX ||
                (holder && j > 0u && !CHAR1(holder, "isKindOfClass:", g_lookup("NSMutableArray"))) ||
                !worksheet_clip_pointer_add(owners.holders, holder)) return 0;
            if (j == 2u) continue;
            for (k = 0; k < row_count; ++k)
                if (!worksheet_clip_pointer_add(owners.rows, AT(holder, k))) return 0;
        }
    }

    for (d = 0; d < UINT0(documents, "count"); ++d) {
        Id doc = AT(documents, d), graphics = SEND0(doc, "graphicArray");
        unsigned count = UINT0(graphics, "count");
        if (!observe_exact_class(doc, g_lookup("OTDocument")) || !graphics ||
            count > RB_SIGNAL_CROSS_GRAPHICS_MAX - graphics_count) return 0;
        graphics_count += count;
        for (i = 0; i < count; ++i) {
            Id model = AT(graphics, i);
            if (observe_exact_class(model, g_lookup("OTSignalModel"))) {
                if (worksheet_clip_pointer_has(owners.signals, model)) {
                    if (!installed || doc != expected_doc || SEND0(model, "document") != expected_doc) return 0;
                    ++found;
                } else {
                    for (j = 0; j < _countof(fields); ++j)
                        if (!worksheet_clip_category_inbound(&owners, SEND0(model, fields[j]), j == 0u)) return 0;
                }
            }
            if (!CHAR0(model, "isEndModel") && !CHAR0(model, "isConnModel")) continue;
            for (j = 0; j < _countof(lists); ++j) {
                Id list = SEND0(model, lists[j]);
                unsigned size = UINT0(list, "count");
                if (size > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - movements) return 0;
                movements += size;
                for (k = 0; k < size; ++k) {
                    Id movement = AT(list, k);
                    if (j == 2u && observe_exact_class(movement, g_lookup("OTPath"))) {
                        if (UINT0(movement, "count") != 1u || !CHAR0(movement, "isShuntingPath")) return 0;
                        movement = AT(movement, 0);
                    }
                    if (!observe_exact_class(movement, g_lookup("OTRoute")) &&
                        !observe_exact_class(movement, g_lookup("OTShunting"))) return 0;
                    if (!worksheet_clip_category_inbound(&owners, SEND0(movement, "sigIndList"), 1)) return 0;
                }
            }
        }
    }
    return found == (installed ? saved->category_signal_count : 0u);
}

static int worksheet_clip_mix_restricted(Id model, RbClipMixKind kind, int allow_local_route,
                                          int allow_display, int allow_shunting, int allow_path)
{
    switch (kind) {
    case RB_CLIP_MIX_END:
        return !CHAR0(model, "belongsToStation") && !SEND0(model, "measuringInstrument") &&
               (allow_local_route || !CHAR0(model, "hasRoutes")) &&
               (allow_path || !CHAR0(model, "hasPaths")) &&
               (allow_shunting || !CHAR0(model, "hasShuntings")) &&
               !UINT0(SEND0(model, "tempRouteList"), "count");
    case RB_CLIP_MIX_EDGE:
        return !SEND0(model, "xLinkTo") && !SEND0(model, "xLinkFrom") &&
               !SEND0(model, "powerSupply") && !SEND0(model, "propulsionSegment") &&
               !CHAR0(model, "isOccupied") && INT0(model, "dLinkType") == 1 && INT0(model, "length") > 0;
    case RB_CLIP_MIX_SIGNAL:
        return allow_display || !UINT0(SEND0(model, "sigIndList"), "count");
    case RB_CLIP_MIX_TEXT:
        return !CHAR0(model, "isTemporaryLabel") && !CHAR0(model, "isSimulationLabel") &&
               (SEND0(model, "owner") || INT0(model, "labelType") == 0);
    case RB_CLIP_MIX_IMAGE:
        return 1;
    }
    return 0;
}

static const char *const g_clip_route_display_keys[] = {"route_aspects", "start_aspects", "end_aspects"};

static int worksheet_clip_route_other_bank(Id entity, const Id owners[3], const RbSignalAspects included[3])
{
    Id bank = SEND0(entity, "sigIndList");
    unsigned i, j, k, count;
    if (!bank) return 1;
    count = UINT0(bank, "count");
    if (count > RB_SIGNAL_ASPECT_CAPACITY) return 0;
    for (i = 0; i < 3u; ++i) if (bank == included[i].holder) return 0;
    for (j = 0; j < count; ++j) {
        Id indication = AT(bank, j), owner;
        if (!observe_exact_class(indication, g_lookup("OTSigInd"))) return 0;
        owner = SEND0(indication, "routeOrEnd");
        for (i = 0; i < 3u; ++i) {
            if (owner == owners[i]) return 0;
            for (k = 0; k < included[i].size; ++k)
                if (indication == AT(included[i].holder, k)) return 0;
        }
    }
    return 1;
}

/* Source pointers can be shared by active worksheets even though only one
 * graph is copied. Inspect the native owners before archiving the selection. */
static int worksheet_clip_route_display_source(Id source, const Id owners[3], const Id entities[3],
                                                const RbSignalAspects included[3])
{
    const char *const movement_lists[] = {"routeList", "tempRouteList", "shuntingList"};
    Id documents = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned documents_count = UINT0(documents, "count"), total = 0u, movements = 0u, d, i, j, k;
    unsigned included_signal_counts[2] = {0};
    int found_source = 0;
    if (!documents_count || documents_count > 256u) return 0;
    for (d = 0; d < documents_count; ++d) {
        Id doc = AT(documents, d), graphics;
        unsigned count;
        if (!observe_exact_class(doc, g_lookup("OTDocument"))) return 0;
        if (doc == source) ++found_source;
        graphics = SEND0(doc, "graphicArray");
        count = UINT0(graphics, "count");
        if (!graphics || count > RB_SIGNAL_CROSS_GRAPHICS_MAX - total) return 0;
        total += count;
        for (i = 0; i < count; ++i) {
            Id model = AT(graphics, i);
            if (observe_exact_class(model, g_lookup("OTSignalModel"))) {
                if (model == entities[1] || model == entities[2]) {
                    unsigned side = model == entities[1] ? 0u : 1u;
                    if (doc != source || SEND0(model, "document") != source || ++included_signal_counts[side] != 1u)
                        return 0;
                } else if (!worksheet_clip_route_other_bank(model, owners, included)) return 0;
            }
            if (!CHAR0(model, "isEndModel") && !CHAR0(model, "isConnModel")) continue;
            for (j = 0; j < _countof(movement_lists); ++j) {
                Id list = SEND0(model, movement_lists[j]);
                unsigned size = UINT0(list, "count");
                if (size > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - movements) return 0;
                movements += size;
                for (k = 0; k < size; ++k) {
                    Id movement = AT(list, k), first, last;
                    if (movement == entities[0]) {
                        if (j != 0u || model != owners[1] || doc != source) return 0;
                        continue;
                    }
                    if (!observe_exact_class(movement, g_lookup("OTRoute")) &&
                        !observe_exact_class(movement, g_lookup("OTShunting"))) return 0;
                    first = SEND0(movement, "firstEnd");
                    last = SEND0(movement, "lastEnd");
                    if (first == owners[1] || first == owners[2] || last == owners[1] || last == owners[2] ||
                        !worksheet_clip_route_other_bank(movement, owners, included)) return 0;
                }
            }
        }
    }
    return found_source == 1 && included_signal_counts[0] == 1u && included_signal_counts[1] == 1u;
}

static int worksheet_clip_route_display_snapshot(const RbClipMixArchive *saved, const Id *models, Id route,
                                                  RbClipMixRoute *row, Id source)
{
    Class bank_class = g_lookup("OTSigIndList");
    Id owners[3] = {route, models[row->ends[0]], models[row->ends[row->end_count - 1u]]};
    Id entities[3] = {route, SEND0(route, "startSignal"), SEND0(route, "endSignal")};
    RbSignalAspects aspects[3] = {0};
    unsigned i, j;
    if (!bank_class || !entities[1] || !entities[2] || entities[1] == entities[2]) return 0;
    for (i = 0; i < 2u; ++i) {
        Id signal = entities[i + 1u], end = owners[i + 1u];
        int index = worksheet_clip_mix_index(models, saved->count, signal);
        if (index < 0 || saved->rows[index].kind != RB_CLIP_MIX_SIGNAL ||
            !observe_exact_class(signal, g_lookup("OTSignalModel")) ||
            SEND0(end, "getSignal") != signal || SEND0(signal, "end") != end) return 0;
        row->display.signals[i] = index;
        row->display.show_types[i] = INT0(signal, "signalShowType");
    }
    for (i = 0; i < 3u; ++i) {
        if (!signal_display_read_aspects(entities[i], owners[i], &aspects[i]) ||
            !observe_exact_class(aspects[i].holder, bank_class)) return 0;
        for (j = 0; j < i; ++j) if (aspects[j].holder == aspects[i].holder) return 0;
        row->display.sizes[i] = aspects[i].size;
        memcpy(row->display.codes[i], aspects[i].codes, aspects[i].size * sizeof(aspects[i].codes[0]));
    }
    if (!row->display.sizes[0] || (source && !worksheet_clip_route_display_source(source, owners, entities, aspects)))
        return 0;
    row->display.present = 1;
    return 1;
}

static int worksheet_clip_overlap_snapshot(const RbClipMixArchive *saved, const Id *models, Id route,
                                           RbClipMixRoute *row, int installed)
{
    RbClipMixOverlap *out = &row->overlap;
    int anchor = INT0(route, "overlapArrayStartEndID");
    Id name = SEND0(route, "overlapArrayName");
    Id terminal = models[row->ends[row->end_count - 1u]];
    Id list = SEND0(terminal, "shuntingList"), path, body, infos, info;
    Id path_name, path_desc, body_desc, routes = SEND0(terminal, "routeList");
    const Ivar *reserve_time = g_get_ivar(g_lookup("OTSecurityArray"), "reserveTime");
    RbSignalAspects indications;
    unsigned i, j;
    if (!reserve_time || !name || !UINT0(name, "length") ||
        (anchor != -1 && anchor != INT0(terminal, "identification")) ||
        !observe_exact_class(list, g_lookup("OTShuntingList")) || UINT0(list, "count") != 1u) return 0;
    path = AT(list, 0);
    if (!observe_exact_class(path, g_lookup("OTPath")) || !CHAR0(path, "isShuntingPath") ||
        UINT0(path, "count") != 1u || SEND0(path, "firstEnd") != terminal ||
        INT0(path, "arrayID") < 0 || INT0(path, "arrayStartID") != INT0(terminal, "identification")) return 0;
    path_name = SEND0(path, "arrayName");
    infos = SEND0(path, "routeInfoArray");
    body = AT(path, 0);
    if (!path_name || !CHAR1(path_name, "isEqualToString:", name) || UINT0(infos, "count") != 1u ||
        !observe_exact_class(body, g_lookup("OTShunting")) || CHAR0(body, "isDummyShunting") ||
        INT0(body, "arrayID") != -1 || INT0(body, "arrayStartID") != -1 ||
        INT0(body, "indexOfFirstEndInOtherDoc") != -1 || CHAR0(body, "isArrayDirty") ||
        CHAR0(body, "allowOccEntry") || UINT0(SEND0(body, "overlapArrayName"), "length") ||
        INT0(body, "overlapArrayStartEndID") != -1 || SEND0(body, "reservedForSimCourse") ||
        CHAR0(body, "isPrereserved") || !CHAR1(SEND0(body, "arrayName"), "isEqualToString:", name) ||
        (installed && SEND0(route, "getOverlap") != body)) return 0;
    info = AT(infos, 0);
    if (!observe_exact_class(info, g_lookup("OTArrayInfo")) ||
        !CHAR1(SEND0(info, "arrayName"), "isEqualToString:", name) ||
        INT0(info, "arrayID") != -1 || INT0(info, "arrayStartID") != -1 ||
        !signal_display_read_aspects(body, body, &indications) ||
        !observe_exact_class(indications.holder, g_lookup("OTSigIndList")) ||
        indications.size != 1u || indications.codes[0] != 0) return 0;
    out->present = 1;
    out->explicit_anchor = anchor >= 0;
    out->owner = (unsigned)row->ends[row->end_count - 1u];
    out->wrapper_id = INT0(path, "arrayID");
    if (UINT0(routes, "count") > RB_CLIP_ROUTES_MAX) return 0;
    for (i = 0; i < UINT0(routes, "count"); ++i)
        if (INT0(AT(routes, i), "arrayID") == out->wrapper_id) return 0;
    out->start_id = INT0(path, "arrayStartID");
    out->release_time_s = INT0(body, "releaseTime_s");
    /* OTShunting inherits reserveTime_s, which returns zero instead of the archived value. */
    memcpy(&out->reserve_time_s, (const BYTE *)body + reserve_time->offset,
           sizeof(out->reserve_time_s));
    out->speed_kmh = FLOAT0(body, "shuntingSpeed_kmh");
    out->end_count = UINT0(body, "count");
    if (out->release_time_s < 0 || out->reserve_time_s < 0 || !isfinite(out->speed_kmh) ||
        out->speed_kmh <= 0.0f || out->speed_kmh > 1000.0f ||
        out->end_count < 2u || out->end_count > saved->count || AT(body, 0) != terminal) return 0;
    read_nsstring_utf8(name, out->name, sizeof(out->name));
    path_desc = SEND0(path, "arrayDescription");
    body_desc = SEND0(body, "arrayDescription");
    if (!out->name[0] || (path_desc && !worksheet_clip_survivor_sha(path_desc, out->path_description_sha)) ||
        (body_desc && !worksheet_clip_survivor_sha(body_desc, out->body_description_sha))) return 0;
    for (i = 0; i < out->end_count; ++i) {
        int position = worksheet_clip_mix_index(models, saved->count, AT(body, i));
        if (position < 0 || saved->rows[position].kind != RB_CLIP_MIX_END) return 0;
        for (j = 0; j < i; ++j) if (out->ends[j] == position) return 0;
        for (j = 0; j + 1u < row->end_count; ++j) if (row->ends[j] == position) return 0;
        out->ends[i] = position;
        if (i) {
            Id depart = models[saved->rows[out->ends[i - 1u]].pair];
            int edge = worksheet_clip_mix_index(models, saved->count, SEND1(depart, "getEdgeTo:", models[position]));
            if (edge < 0 || saved->rows[edge].kind != RB_CLIP_MIX_EDGE) return 0;
            out->edges[i - 1u] = edge;
        }
    }
    return 1;
}

static int worksheet_clip_route_snapshot(const RbClipMixArchive *saved, const Id *models, unsigned owner,
                                         unsigned ordinal, int with_display, int with_overlap,
                                         int installed, Id source, RbClipMixRoute *row)
{
    static const char *const integers[] = {
        "distanceToReleasePoint", "distanceToAnnouncePoint", "releaseTime_s", "reserveTime_s",
        "indexOfFirstEndInOtherDoc", "overlapArrayStartEndID", "distanceToReservationPoint"
    };
    static const char *const flags[] = {
        "isArrayDirty", "allowOccEntry", "occEntryUseSpeed", "occEntryUseTime",
        "isDiscreteForMovingBlockCourse", "useDistanceToReservationPoint",
        "useDistanceToReleasePoint", "reservationWithPrevious", "slowSpeedOnlyForHead"
    };
    static const char *const physical[] = {
        "occEntrySpeed_kmh", "occEntryTime_s", "approachZoneLength_m", "approachZoneSpeed_kmh"
    };
    const Class string_class = g_lookup("NSString");
    Id routes = SEND0(models[owner], "routeList"), route, groups, name, description, overlap;
    unsigned i, j;
    int previous = -1;
    memset(row, 0, sizeof(*row));
    if (!routes || !observe_exact_class(routes, g_lookup("OTRouteList")) ||
        ordinal >= UINT0(routes, "count") || !string_class) return 0;
    row->owner = owner;
    row->ordinal = ordinal;
    route = AT(routes, ordinal);
    if (!observe_exact_class(route, g_lookup("OTRoute")) ||
        (!with_display && UINT0(SEND0(route, "sigIndList"), "count")) ||
        SEND0(route, "reservedForSimCourse") || CHAR0(route, "isPrereserved")) return 0;
    name = SEND0(route, "routeName");
    description = SEND0(route, "arrayDescription");
    overlap = SEND0(route, "overlapArrayName");
    if (!name || !CHAR1(name, "isKindOfClass:", string_class) || !UINT0(name, "length") ||
        (overlap && !CHAR1(overlap, "isKindOfClass:", string_class)) ||
        (with_overlap ? !UINT0(overlap, "length") : UINT0(overlap, "length") != 0u) ||
        (description && (!CHAR1(description, "isKindOfClass:", string_class) ||
                         !worksheet_clip_survivor_sha(description, row->description_sha)))) return 0;
    read_nsstring_utf8(name, row->name, sizeof(row->name));
    row->array_id = INT0(route, "arrayID");
    row->start_id = INT0(route, "arrayStartID");
    row->end_count = UINT0(route, "count");
    if (row->array_id < 0 || row->start_id != INT0(models[owner], "identification") ||
        row->end_count < 2u || row->end_count > saved->count || AT(route, 0) != models[owner] ||
        INT0(route, "indexOfFirstEndInOtherDoc") != -1 ||
        (!with_overlap && INT0(route, "overlapArrayStartEndID") != -1))
        return 0;
    for (i = 0; i < row->end_count; ++i) {
        int position = worksheet_clip_mix_index(models, saved->count, AT(route, i));
        if (position < 0 || saved->rows[position].kind != RB_CLIP_MIX_END) return 0;
        for (j = 0; j < i; ++j) if (row->ends[j] == position) return 0;
        row->ends[i] = position;
        if (i) {
            Id departure = models[saved->rows[row->ends[i - 1u]].pair];
            Id edge = SEND1(departure, "getEdgeTo:", models[position]);
            int index = worksheet_clip_mix_index(models, saved->count, edge);
            if (index < 0 || saved->rows[index].kind != RB_CLIP_MIX_EDGE) return 0;
            row->edges[i - 1u] = index;
        }
    }
    groups = SEND0(route, "groupStartElems");
    row->release_count = UINT0(groups, "count");
    if (row->release_count > row->end_count) return 0;
    for (i = 0; i < row->release_count; ++i) {
        Id boundary = AT(groups, i);
        for (j = (unsigned)(previous + 1); j < row->end_count && models[row->ends[j]] != boundary; ++j) {}
        if (j == row->end_count) return 0;
        row->releases[i] = row->ends[j];
        previous = (int)j;
    }
    row->start_zone = worksheet_clip_mix_index(models, saved->count, SEND0(route, "startZone"));
    row->end_zone = worksheet_clip_mix_index(models, saved->count, SEND0(route, "endZone"));
    if ((row->start_zone == -1) != (row->end_zone == -1) || row->start_zone < -1 || row->end_zone < -1)
        return 0;
    if (row->start_zone >= 0) {
        for (i = 0; i < row->end_count && row->ends[i] != row->start_zone; ++i) {}
        for (j = i + 1u; j < row->end_count && row->ends[j] != row->end_zone; ++j) {}
        if (i >= row->end_count || j >= row->end_count) return 0;
    }
    for (i = 0; i < _countof(integers); ++i) row->integers[i] = INT0(route, integers[i]);
    for (i = 0; i < _countof(flags); ++i) row->flags[i] = CHAR0(route, flags[i]) != 0;
    for (i = 0; i < _countof(physical); ++i) {
        row->physical[i] = FLOAT0(route, physical[i]);
        if (!isfinite(row->physical[i])) return 0;
    }
    return row->name[0] != '\0' &&
           (!with_display || worksheet_clip_route_display_snapshot(saved, models, route, row, source)) &&
           (!with_overlap || worksheet_clip_overlap_snapshot(saved, models, route, row, installed));
}

static int worksheet_clip_mix_component(const int *groups, int item)
{
    while (groups[item] != item) item = groups[item];
    return item;
}

static int worksheet_clip_expect_display(const RbJsonValue *input, RbClipMixDisplay *expected)
{
    unsigned i, j;
    if (!input || input->type != RB_JSON_OBJECT || input->count != 5u ||
        !rb_json_as_int(rb_json_get(input, "start_signal_id"), &expected->signals[0]) || expected->signals[0] < 0 ||
        !rb_json_as_int(rb_json_get(input, "end_signal_id"), &expected->signals[1]) || expected->signals[1] < 0 ||
        expected->signals[0] == expected->signals[1]) return 0;
    for (i = 0; i < _countof(g_clip_route_display_keys); ++i) {
        const RbJsonValue *bank = rb_json_get(input, g_clip_route_display_keys[i]);
        if (!bank || bank->type != RB_JSON_ARRAY || bank->count > RB_SIGNAL_ASPECT_CAPACITY) return 0;
        expected->sizes[i] = (unsigned)bank->count;
        for (j = 0; j < expected->sizes[i]; ++j)
            if (!rb_json_as_int(bank->items[j], &expected->codes[i][j])) return 0;
    }
    expected->present = 1;
    return expected->sizes[0] != 0u;
}

static int worksheet_clip_expected_display_matches(const RbClipMixArchive *saved, const RbClipMixDisplay *actual,
                                                     const RbClipMixDisplay *expected)
{
    unsigned i;
    if (actual->present != expected->present) return 0;
    if (!expected->present) return 1;
    for (i = 0; i < _countof(actual->signals); ++i) {
        int position = actual->signals[i];
        if (position < 0 || (unsigned)position >= saved->count ||
            saved->rows[position].id != expected->signals[i]) return 0;
    }
    return !memcmp(actual->sizes, expected->sizes, sizeof(actual->sizes)) &&
           !memcmp(actual->codes, expected->codes, sizeof(actual->codes));
}

static int worksheet_clip_same_route_displays(const RbClipMixDisplay *actual, const RbClipMixDisplay *reference)
{
    if (actual->present != reference->present) return 0;
    return !reference->present ||
           (!memcmp(actual->signals, reference->signals, sizeof(actual->signals)) &&
            !memcmp(actual->show_types, reference->show_types, sizeof(actual->show_types)) &&
            !memcmp(actual->sizes, reference->sizes, sizeof(actual->sizes)) &&
            !memcmp(actual->codes, reference->codes, sizeof(actual->codes)));
}

typedef struct {
    const char *name, *overlap_name;
    int start_id, array_id, overlap_start_id, overlap_array_id;
    RbClipMixDisplay display;
} RbClipRouteReview;

typedef struct {
    const RbJsonValue *category_signals, *paths;
    unsigned count;
    int with_overlap;
    RbClipRouteReview rows[RB_CLIP_ROUTES_MAX];
} RbClipRouteReviews;

static int worksheet_clip_parse_route_reviews(const RbJsonValue *review, int group, RbClipRouteReviews *result)
{
    const RbJsonValue *items;
    unsigned i, j;
    if (!review) return !group;
    if (review->type != RB_JSON_OBJECT) return 0;
    result->category_signals = rb_json_get(review, "category_signals");
    result->paths = group ? rb_json_get(review, "paths") : NULL;
    items = group ? rb_json_get(review, "routes") : NULL;
    if (result->paths && (result->paths->type != RB_JSON_ARRAY || !result->paths->count ||
                          result->paths->count > RB_CLIP_ROUTES_MAX)) return 0;
    if (group && (!items || items->type != RB_JSON_ARRAY || items->count < (result->paths ? 1u : 2u) ||
                  items->count > RB_CLIP_ROUTES_MAX ||
                  review->count != 1u + (result->category_signals ? 1u : 0u) +
                                      (result->paths ? 1u : 0u))) return 0;
    result->count = group ? (unsigned)items->count : 1u;
    for (i = 0; i < result->count; ++i) {
        const RbJsonValue *item = group ? items->items[i] : review;
        const RbJsonValue *display = rb_json_get(item, "display");
        const RbJsonValue *overlap = rb_json_get(item, "overlap");
        RbClipRouteReview *row = &result->rows[i];
        row->name = rb_json_as_string(rb_json_get(item, "name"));
        if (!item || item->type != RB_JSON_OBJECT ||
            item->count != 3u + (display ? 1u : 0u) + (overlap ? 1u : 0u) +
                                      (!group && result->category_signals ? 1u : 0u) ||
            !row->name || !row->name[0] || strlen(row->name) >= sizeof(((RbClipMixRoute *)0)->name) ||
            !rb_json_as_int(rb_json_get(item, "start_id"), &row->start_id) || row->start_id < 0 ||
            !rb_json_as_int(rb_json_get(item, "array_id"), &row->array_id) || row->array_id < 0 ||
            (display && !worksheet_clip_expect_display(display, &row->display))) return 0;
        if (overlap) {
            row->overlap_name = rb_json_as_string(rb_json_get(overlap, "name"));
            if (overlap->type != RB_JSON_OBJECT || overlap->count != 3u ||
                !row->overlap_name || !row->overlap_name[0] ||
                strlen(row->overlap_name) >= sizeof(((RbClipMixOverlap *)0)->name) ||
                !rb_json_as_int(rb_json_get(overlap, "start_id"), &row->overlap_start_id) ||
                row->overlap_start_id < 0 ||
                !rb_json_as_int(rb_json_get(overlap, "array_id"), &row->overlap_array_id) ||
                row->overlap_array_id < 0) return 0;
            result->with_overlap = 1;
        }
        for (j = 0; j < i; ++j)
            if (row->start_id == result->rows[j].start_id && row->array_id == result->rows[j].array_id) return 0;
    }
    return !result->paths || !result->with_overlap;
}

static unsigned worksheet_clip_review_count_at_end(const RbClipRouteReviews *review, int start_id)
{
    unsigned i, count = 0u;
    for (i = 0; i < review->count; ++i) if (review->rows[i].start_id == start_id) ++count;
    return count;
}

static int worksheet_clip_reviewed_overlap_end(const RbClipRouteReviews *review, int id)
{
    unsigned i;
    for (i = 0; i < review->count; ++i)
        if (review->rows[i].overlap_name && review->rows[i].overlap_start_id == id) return 1;
    return 0;
}

static int worksheet_clip_overlap_owner(const RbClipMixArchive *saved, unsigned position)
{
    unsigned i;
    for (i = 0; i < saved->route_count; ++i)
        if (saved->routes[i].overlap.present && saved->routes[i].overlap.owner == position) return 1;
    return 0;
}

static int worksheet_clip_reviewed_signal(const RbClipRouteReviews *review, int signal_id)
{
    unsigned i;
    for (i = 0; i < review->count; ++i) {
        const RbClipMixDisplay *display = &review->rows[i].display;
        if (display->present && (display->signals[0] == signal_id || display->signals[1] == signal_id)) return 1;
    }
    return 0;
}

static unsigned worksheet_clip_route_count_at_end(const RbClipMixArchive *saved, unsigned owner)
{
    unsigned i, count = 0u;
    for (i = 0; i < saved->route_count; ++i) if (saved->routes[i].owner == owner) ++count;
    return count;
}

static int worksheet_clip_captured_signal(const RbClipMixArchive *saved, unsigned position)
{
    unsigned i;
    for (i = 0; i < saved->route_count; ++i) {
        const RbClipMixDisplay *display = &saved->routes[i].display;
        if (display->present && (display->signals[0] == (int)position || display->signals[1] == (int)position)) return 1;
    }
    return 0;
}

static int worksheet_clip_group_has_display(const RbClipMixArchive *saved)
{
    unsigned i;
    for (i = 0; i < saved->route_count; ++i) if (saved->routes[i].display.present) return 1;
    return 0;
}

static int worksheet_clip_bind_route_reviews(RbClipMixArchive *saved, const Id *models,
                                              const RbClipRouteReviews *review, Id source)
{
    unsigned i, owner, ordinal;
    for (i = 0; i < review->count; ++i) {
        const RbClipRouteReview *expected = &review->rows[i];
        RbClipMixRoute *row = &saved->routes[i];
        Id list;
        unsigned count;
        for (owner = 0; owner < saved->count; ++owner) {
            if (saved->rows[owner].kind == RB_CLIP_MIX_END && saved->rows[owner].id == expected->start_id) break;
        }
        if (owner == saved->count) return 0;
        count = worksheet_clip_review_count_at_end(review, expected->start_id);
        list = SEND0(models[owner], "routeList");
        if (!observe_exact_class(list, g_lookup("OTRouteList")) || UINT0(list, "count") != count) return 0;
        for (ordinal = 0; ordinal < count; ++ordinal) {
            Id route = AT(list, ordinal);
            if (!observe_exact_class(route, g_lookup("OTRoute"))) return 0;
            if (INT0(route, "arrayID") == expected->array_id) break;
        }
        if (ordinal == count ||
            !worksheet_clip_route_snapshot(saved, models, owner, ordinal, expected->display.present,
                                           expected->overlap_name != NULL, 1,
                                           (saved->route_group || saved->with_overlap) ? NULL : source, row) ||
            row->array_id != expected->array_id || row->start_id != expected->start_id ||
            strcmp(row->name, expected->name) ||
            (expected->overlap_name &&
             (strcmp(row->overlap.name, expected->overlap_name) ||
              row->overlap.wrapper_id != expected->overlap_array_id || row->overlap.start_id != expected->overlap_start_id)) ||
            !worksheet_clip_expected_display_matches(saved, &row->display, &expected->display)) return 0;
    }
    saved->route_count = review->count;
    return 1;
}

#include "worksheet_clipboard_path.inc"
#include "worksheet_clipboard_dest.inc"

static int worksheet_clip_register_route_bank(RbClipCategoryOwners *scope, Id bank)
{
    unsigned i, count;
    if (!bank) return 1;
    if (!observe_exact_class(bank, g_lookup("OTSigIndList")) ||
        !worksheet_clip_pointer_add(scope->holders, bank)) return 0;
    count = UINT0(bank, "count");
    if (count > RB_SIGNAL_ASPECT_CAPACITY) return 0;
    for (i = 0; i < count; ++i) {
        Id row = AT(bank, i);
        if (!observe_exact_class(row, g_lookup("OTSigInd")) ||
            !worksheet_clip_pointer_add(scope->rows, row)) return 0;
    }
    return 1;
}

/* A repeated terminal Signal has one End and one owned bank. A bank or
 * indication shared by different native owner objects is out of scope. */
static int worksheet_clip_route_group_banks(const RbClipMixArchive *saved, const Id *models,
                                            Id expected_doc, int installed)
{
    static const char *const fields[] = {"routeList", "tempRouteList", "shuntingList"};
    RbClipCategoryOwners scope = {0};
    Id reviewed, selected_ends, reviewed_shunts, reviewed_bodies, documents;
    unsigned i, j, k, d, route_hits = 0u, shunt_hits = 0u, shunt_count = 0u;
    unsigned signal_hits = 0u, signal_count = 0u, graphics_count = 0u;
    unsigned movements = 0u, end_refs = 0u, doc_count;
    if (!saved->route_group && !saved->with_overlap) return 1;
    reviewed = worksheet_selection_make_set();
    selected_ends = worksheet_selection_make_set();
    reviewed_shunts = worksheet_selection_make_set();
    reviewed_bodies = worksheet_selection_make_set();
    documents = SEND0(g_lookup("OTDocument"), "documentList");
    doc_count = UINT0(documents, "count");
    scope.holders = worksheet_selection_make_set();
    scope.rows = worksheet_selection_make_set();
    scope.ends = worksheet_selection_make_set();
    scope.signals = worksheet_selection_make_set();
    if (!reviewed || !selected_ends || !reviewed_shunts || !reviewed_bodies ||
        !scope.holders || !scope.rows || !scope.ends || !scope.signals || !doc_count || doc_count > 256u) return 0;
    for (i = 0; i < saved->count; ++i) {
        if (saved->rows[i].kind == RB_CLIP_MIX_END &&
            !worksheet_clip_pointer_add(selected_ends, models[i])) return 0;
    }
    for (i = 0; i < saved->route_count; ++i) {
        const RbClipMixRoute *row = &saved->routes[i];
        Id route = AT(SEND0(models[row->owner], "routeList"), row->ordinal);
        if (!route || !worksheet_clip_pointer_add(reviewed, route) ||
            !worksheet_clip_pointer_add(scope.ends, route) ||
            !worksheet_clip_register_route_bank(&scope, SEND0(route, "sigIndList"))) return 0;
        if (row->overlap.present) {
            Id path = AT(SEND0(models[row->overlap.owner], "shuntingList"), 0);
            Id body = AT(path, 0);
            if (!worksheet_clip_pointer_has(reviewed_shunts, path)) {
                if (!path || !body || !worksheet_clip_pointer_add(reviewed_shunts, path) ||
                    !worksheet_clip_pointer_add(reviewed_bodies, body) ||
                    !worksheet_clip_pointer_add(scope.ends, body) ||
                    !worksheet_clip_register_route_bank(&scope, SEND0(body, "sigIndList"))) return 0;
                ++shunt_count;
            }
        }
        for (j = 0; j < 2u; ++j) {
            Id end = models[row->ends[j ? row->end_count - 1u : 0u]], signal = SEND0(end, "getSignal");
            if (!worksheet_clip_pointer_has(scope.ends, end) && !worksheet_clip_pointer_add(scope.ends, end)) return 0;
            if (!signal) continue;
            if (!observe_exact_class(signal, g_lookup("OTSignalModel")) ||
                worksheet_clip_mix_index(models, saved->count, signal) < 0 || SEND0(signal, "end") != end) return 0;
            if (worksheet_clip_pointer_has(scope.signals, signal)) continue;
            if (!worksheet_clip_pointer_add(scope.signals, signal) ||
                !worksheet_clip_register_route_bank(&scope, SEND0(signal, "sigIndList"))) return 0;
            ++signal_count;
        }
    }

    for (d = 0; d < doc_count; ++d) {
        Id doc = AT(documents, d), graphics = SEND0(doc, "graphicArray");
        unsigned count = UINT0(graphics, "count");
        if (!observe_exact_class(doc, g_lookup("OTDocument")) || !graphics ||
            count > RB_SIGNAL_CROSS_GRAPHICS_MAX - graphics_count) return 0;
        graphics_count += count;
        for (i = 0; i < count; ++i) {
            Id model = AT(graphics, i);
            if (observe_exact_class(model, g_lookup("OTSignalModel"))) {
                if (worksheet_clip_pointer_has(scope.signals, model)) {
                    if (!installed || doc != expected_doc || SEND0(model, "document") != expected_doc) return 0;
                    ++signal_hits;
                } else if (!worksheet_clip_category_inbound(&scope, SEND0(model, "sigIndList"), 1)) return 0;
            }
            if (!CHAR0(model, "isEndModel") && !CHAR0(model, "isConnModel")) continue;
            for (j = 0; j < _countof(fields); ++j) {
                Id list = SEND0(model, fields[j]);
                unsigned size = UINT0(list, "count");
                if (size > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - movements) return 0;
                movements += size;
                for (k = 0; k < size; ++k) {
                    Id movement = AT(list, k);
                    unsigned end_count, end_index;
                    if (worksheet_clip_pointer_has(reviewed, movement)) {
                        if (!installed || j != 0u || doc != expected_doc || SEND0(movement, "firstEnd") != model)
                            return 0;
                        ++route_hits;
                        continue;
                    }
                    if (j == 2u && observe_exact_class(movement, g_lookup("OTPath"))) {
                        if (UINT0(movement, "count") != 1u || !CHAR0(movement, "isShuntingPath")) return 0;
                        if (worksheet_clip_pointer_has(reviewed_shunts, movement)) {
                            if (!installed || doc != expected_doc || SEND0(movement, "firstEnd") != model) return 0;
                            ++shunt_hits;
                            continue;
                        }
                        movement = AT(movement, 0);
                        if (worksheet_clip_pointer_has(reviewed_bodies, movement)) return 0;
                    }
                    if (!observe_exact_class(movement, g_lookup("OTRoute")) &&
                        !observe_exact_class(movement, g_lookup("OTShunting"))) return 0;
                    if (saved->with_overlap) {
                        Id name = SEND0(movement, "overlapArrayName");
                        if (name && !CHAR1(name, "isKindOfClass:", g_lookup("NSString"))) return 0;
                        if (UINT0(name, "length")) {
                            Id prior_overlap = SEND0(movement, "getOverlap");
                            if (worksheet_clip_pointer_has(reviewed_bodies, prior_overlap)) return 0;
                            if (!installed && doc == expected_doc && !prior_overlap) {
                                unsigned route_index;
                                char observed[129];
                                read_nsstring_utf8(name, observed, sizeof(observed));
                                for (route_index = 0; route_index < saved->route_count; ++route_index) {
                                    const RbClipMixOverlap *overlap = &saved->routes[route_index].overlap;
                                    if (overlap->present && !strcmp(observed, overlap->name)) return 0;
                                }
                            }
                        }
                    }
                    end_count = UINT0(movement, "count");
                    if (end_count > RB_SIGNAL_CROSS_ALL_ROUTES_MAX - end_refs) return 0;
                    end_refs += end_count;
                    for (end_index = 0; end_index < end_count; ++end_index)
                        if (worksheet_clip_pointer_has(selected_ends, AT(movement, end_index))) return 0;
                    if (!worksheet_clip_category_inbound(&scope, SEND0(movement, "sigIndList"), 1)) return 0;
                }
            }
        }
    }
    return route_hits == (installed ? saved->route_count : 0u) &&
           signal_hits == (installed ? signal_count : 0u) && shunt_hits == (installed ? shunt_count : 0u);
}

static int worksheet_clip_mix_capture(const RbWorksheetClipboard *job, unsigned count,
                                      const RbJsonValue *expected_routes, int group, RbClipMixArchive *saved)
{
    Id models[RB_CLIP_MIX_MAX], units[RB_CLIP_MIX_MAX] = {0};
    int groups[RB_CLIP_MIX_MAX];
    RbClipRouteReviews review = {0};
    unsigned i, j, edges = 0u;
    if (!count || count > RB_CLIP_MIX_MAX || g_alert_triggered ||
        !worksheet_clip_parse_route_reviews(expected_routes, group, &review)) return 0;
    saved->route_group = group;
    saved->with_overlap = review.with_overlap;
    saved->count = count;
    for (i = 0; i < count; ++i) {
        models[i] = SEND0(AT(job->before, count - i - 1u), "graphicModel");
        groups[i] = (int)i;
    }
    for (i = 0; i < count; ++i) {
        RbClipMixRow *row = &saved->rows[i];
        Id model = models[i];
        unsigned kind;
        int local_owner, display_signal;
        for (kind = 0; kind < _countof(g_clip_mix_classes); ++kind)
            if (observe_exact_class(model, g_lookup(g_clip_mix_classes[kind]))) break;
        if (kind == _countof(g_clip_mix_classes)) return 0;
        row->kind = (RbClipMixKind)kind;
        row->id = INT0(model, "identification");
        local_owner = row->kind == RB_CLIP_MIX_END && worksheet_clip_review_count_at_end(&review, row->id);
        display_signal = row->kind == RB_CLIP_MIX_SIGNAL && worksheet_clip_reviewed_signal(&review, row->id);
        if (row->kind == RB_CLIP_MIX_SIGNAL) {
            if (!worksheet_clip_category_signal(model, SEND0(model, "end"), &row->category_signal)) return 0;
            if (row->category_signal.kind && (!review.category_signals || display_signal ||
                ++saved->category_signal_count > RB_CLIP_CATEGORY_SIGNALS_MAX)) return 0;
        }
        if (!worksheet_clip_mix_restricted(model, row->kind, local_owner,
                                           display_signal || row->category_signal.kind,
                                           worksheet_clip_reviewed_overlap_end(&review, row->id),
                                           row->kind == RB_CLIP_MIX_END &&
                                           worksheet_clip_reviewed_path_end(review.paths, row->id))) return 0;
        row->first = row->second = row->signal = row->pair = row->unit = -1;
        row->owner = row->label = -1;
        {
            Id label = SEND0(model, "label");
            if (label) {
                row->label = worksheet_clip_mix_index(models, count, label);
                if (row->label < 0 || !worksheet_clip_mix_label_owner(model) ||
                    !observe_exact_class(label, g_lookup("OTLabelModel")) || SEND0(label, "owner") != model)
                    return 0;
            }
        }
        VOID_LOC_OUT(model, "loc:", &row->location);
        if (!isfinite(row->location.origin.x) || !isfinite(row->location.origin.y)) return 0;
        if (row->kind == RB_CLIP_MIX_END) {
            Id related = SEND0(model, "related");
            Id unit = SEND0(model, "element"), members;
            row->pair = worksheet_clip_mix_index(models, count, related);
            row->first = worksheet_clip_mix_index(models, count, SEND0(model, "getFirstEdge"));
            row->second = worksheet_clip_mix_index(models, count, SEND0(model, "getSecondEdge"));
            row->signal = worksheet_clip_mix_index(models, count, SEND0(model, "getSignal"));
            if (row->pair < 0 || SEND0(related, "related") != model || row->first < -1 ||
                row->second < -1 || row->signal < -1 || (row->first < 0 && row->second >= 0) ||
                !observe_exact_class(unit, g_lookup("OTElement")) || SEND0(unit, "document") != job->plan.doc ||
                INT0(unit, "occState") || CHAR0(unit, "isPrereserved") || SEND0(unit, "reservedForSimCourse"))
                return 0;
            members = SEND0(unit, "ends");
            if (!members || !UINT0(members, "count") || UINT0(members, "count") > count ||
                !CHAR1(members, "containsObject:", model)) return 0;
            for (j = 0; j < UINT0(members, "count"); ++j) {
                Id end = AT(members, j);
                if (worksheet_clip_mix_index(models, count, end) < 0 ||
                    !observe_exact_class(end, g_lookup("OTEndModel")) || SEND0(end, "element") != unit) return 0;
            }
            units[i] = unit;
        } else if (row->kind == RB_CLIP_MIX_EDGE) {
            Id a = SEND0(model, "end1"), b = SEND0(model, "end2");
            int first = worksheet_clip_mix_index(models, count, a), second = worksheet_clip_mix_index(models, count, b);
            if (first < 0 || second < 0 || first == second ||
                (SEND0(a, "getFirstEdge") != model && SEND0(a, "getSecondEdge") != model) ||
                (SEND0(b, "getFirstEdge") != model && SEND0(b, "getSecondEdge") != model) ||
                SEND0(a, "related") == b) return 0;
            row->first = first;
            row->second = second;
            row->value = INT0(model, "length");
            groups[worksheet_clip_mix_component(groups, second)] = worksheet_clip_mix_component(groups, first);
            ++edges;
        } else if (row->kind == RB_CLIP_MIX_SIGNAL) {
            Id end = SEND0(model, "end");
            row->first = worksheet_clip_mix_index(models, count, end);
            row->value = INT0(model, "signalType");
            if (row->first < 0 || SEND0(end, "getSignal") != model) return 0;
        } else {
            if (row->kind == RB_CLIP_MIX_TEXT) {
                Id owner = SEND0(model, "owner");
                row->value = INT0(model, "labelType");
                if (owner) {
                    row->owner = worksheet_clip_mix_index(models, count, owner);
                    if (row->owner < 0 || !worksheet_clip_mix_label_owner(owner) ||
                        SEND0(owner, "label") != model ||
                        !worksheet_clip_mix_label_style(model, 1, &row->label_style)) return 0;
                }
            }
            if (!worksheet_clip_mix_content(model, row->kind, 1, row->content_sha)) return 0;
        }
    }
    for (i = 0; i < count; ++i) {
        if (saved->rows[i].kind != RB_CLIP_MIX_END) continue;
        saved->rows[i].unit = worksheet_clip_mix_component(groups, (int)i);
        for (j = 0; j < i; ++j) {
            if (units[j] && ((units[j] == units[i]) !=
                             (saved->rows[j].unit == saved->rows[i].unit))) return 0;
        }
    }
    return edges != 0u && worksheet_clip_bind_route_reviews(saved, models, &review, job->plan.doc) &&
           worksheet_clip_bind_paths(saved, models, review.paths, get_controller(), job->plan.doc) &&
           worksheet_clip_route_group_banks(saved, models, job->plan.doc, 1) &&
           worksheet_clip_category_review(get_controller(), review.category_signals, saved,
                                          &saved->category_count, saved->category_order_sha) &&
           worksheet_clip_category_graph(saved, models, job->plan.doc, 1);
}

typedef struct {
    RbWorksheetSelectionPlan plan;
    Id app, graphics, root;
    Id models[RB_CLIP_MIX_MAX];
    OtLoc locations[RB_CLIP_MIX_MAX];
    unsigned count;
    int attempted, verified;
} RbClipMixPaste;

static int worksheet_clip_overlap_matches(const RbClipMixArchive *saved, const Id *models,
                                          const RbClipMixOverlap *actual, const RbClipMixOverlap *expected,
                                          int renumbered)
{
    if (actual->present != expected->present) return 0;
    if (!expected->present) return 1;
    return actual->owner == expected->owner &&
           actual->start_id == (renumbered ? INT0(models[expected->owner], "identification") : expected->start_id) &&
           actual->wrapper_id == (renumbered ? (int)worksheet_clip_route_count_at_end(saved, expected->owner) :
                                              expected->wrapper_id) &&
           actual->explicit_anchor == expected->explicit_anchor &&
           actual->end_count == expected->end_count && actual->speed_kmh == expected->speed_kmh &&
           actual->release_time_s == expected->release_time_s && actual->reserve_time_s == expected->reserve_time_s &&
           !strcmp(actual->name, expected->name) &&
           !strcmp(actual->path_description_sha, expected->path_description_sha) &&
           !strcmp(actual->body_description_sha, expected->body_description_sha) &&
           !memcmp(actual->ends, expected->ends, sizeof(actual->ends)) &&
           !memcmp(actual->edges, expected->edges, sizeof(actual->edges));
}

static int worksheet_clip_routes_readback(const RbClipMixArchive *saved, const Id *models,
                                           Id doc, int renumbered, int installed)
{
    unsigned i;
    for (i = 0; i < saved->route_count; ++i) {
        const RbClipMixRoute *expected = &saved->routes[i];
        RbClipMixRoute actual;
        Id owner = models[expected->owner], list = SEND0(owner, "routeList");
        if (UINT0(list, "count") != worksheet_clip_route_count_at_end(saved, expected->owner) ||
            !worksheet_clip_route_snapshot(saved, models, expected->owner, expected->ordinal,
                                           expected->display.present, expected->overlap.present, installed,
                                           installed && !renumbered && !saved->route_group && !saved->with_overlap ? doc : NULL,
                                           &actual) ||
            !worksheet_clip_overlap_matches(saved, models, &actual.overlap, &expected->overlap, renumbered) ||
            actual.array_id != (renumbered ? (int)expected->ordinal : expected->array_id) ||
            actual.start_id != (renumbered ? INT0(owner, "identification") : expected->start_id) ||
            !worksheet_clip_same_route_displays(&actual.display, &expected->display) ||
            actual.start_zone != expected->start_zone || actual.end_zone != expected->end_zone ||
            actual.end_count != expected->end_count || actual.release_count != expected->release_count ||
            strcmp(actual.name, expected->name) || strcmp(actual.description_sha, expected->description_sha) ||
            memcmp(actual.ends, expected->ends, sizeof(actual.ends)) ||
            memcmp(actual.edges, expected->edges, sizeof(actual.edges)) ||
            memcmp(actual.releases, expected->releases, sizeof(actual.releases)) ||
            memcmp(actual.flags, expected->flags, sizeof(actual.flags)) ||
            memcmp(actual.physical, expected->physical, sizeof(actual.physical))) return 0;
        /* The native lookup above has already rechecked the transformed anchor. */
        if (renumbered && expected->overlap.present) actual.integers[5] = expected->integers[5];
        if (memcmp(actual.integers, expected->integers, sizeof(actual.integers))) return 0;
    }
    return worksheet_clip_route_group_banks(saved, models, doc, installed);
}

static int worksheet_clip_mix_graph(const RbClipMixPaste *job, const RbClipMixArchive *saved, int inserted)
{
    unsigned i, j;
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        Id model = job->models[i];
        Id a = worksheet_clip_mix_at(job->models, row->first), b = worksheet_clip_mix_at(job->models, row->second);
        int id = INT0(model, "identification");
        int display_signal = row->kind == RB_CLIP_MIX_SIGNAL && worksheet_clip_captured_signal(saved, i);
        if (!worksheet_clip_mix_restricted(model, row->kind,
                                           row->kind == RB_CLIP_MIX_END && worksheet_clip_route_count_at_end(saved, i),
                                           display_signal || row->category_signal.kind,
                                           worksheet_clip_overlap_owner(saved, i),
                                           worksheet_clip_path_count_at_end(saved, i) != 0u) ||
            SEND0(model, "label") != worksheet_clip_mix_at(job->models, row->label)) return 0;
        if (row->kind == RB_CLIP_MIX_TEXT) {
            Id owner = worksheet_clip_mix_at(job->models, row->owner);
            if (SEND0(model, "owner") != owner || INT0(model, "labelType") != row->value) return 0;
            if (owner) {
                RbClipMixLabelStyle style;
                if (SEND0(owner, "label") != model ||
                    !worksheet_clip_mix_label_style(model, inserted, &style) ||
                    style.angle != row->label_style.angle || style.justification != row->label_style.justification ||
                    style.draws_background != row->label_style.draws_background ||
                    strcmp(style.colors_sha, row->label_style.colors_sha)) return 0;
            }
        }
        if (inserted) {
            Id view = SEND0(model, "graphicView");
            OtLoc actual = {0};
            if (id < 0 || find_graphic_by_id(job->plan.doc, id) != model || !view ||
                SEND0(model, "document") != job->plan.doc || SEND0(view, "graphicModel") != model ||
                SEND0(view, "superview") != job->plan.canvas || !CHAR1(job->plan.views, "containsObject:", view))
                return 0;
            for (j = 0; j < i; ++j) if (INT0(job->models[j], "identification") == id) return 0;
            VOID_LOC_OUT(model, "loc:", &actual);
            if (!isfinite(actual.origin.x) || !isfinite(actual.origin.y) ||
                fabsf(actual.origin.x - job->locations[i].origin.x) > 0.02f ||
                fabsf(actual.origin.y - job->locations[i].origin.y) > 0.02f ||
                (row->kind != RB_CLIP_MIX_EDGE &&
                 (actual.align.x != row->location.align.x || actual.align.y != row->location.align.y))) return 0;
        } else if (id != row->id || SEND0(model, "graphicView") || SEND0(model, "document")) return 0;
        if (row->kind == RB_CLIP_MIX_END) {
            Id related = inserted ? worksheet_clip_mix_at(job->models, row->pair) : NULL;
            Id unit = SEND0(model, "element");
            if (SEND0(model, "related") != related || SEND0(model, "getFirstEdge") != a ||
                SEND0(model, "getSecondEdge") != b ||
                SEND0(model, "getSignal") != worksheet_clip_mix_at(job->models, row->signal)) return 0;
            if (inserted) {
                Id members;
                unsigned n = 0u;
                if (!observe_exact_class(unit, g_lookup("OTElement")) || SEND0(unit, "document") != job->plan.doc ||
                    SEND0(unit, "graphicView") || find_graphic_by_id(job->plan.doc, INT0(unit, "identification")) != unit)
                    return 0;
                members = SEND0(unit, "ends");
                for (j = 0; j < saved->count; ++j) {
                    const RbClipMixRow *other = &saved->rows[j];
                    if (other->kind != RB_CLIP_MIX_END) continue;
                    if ((SEND0(job->models[j], "element") == unit) != (other->unit == row->unit)) return 0;
                    if (other->unit == row->unit) {
                        if (!CHAR1(members, "containsObject:", job->models[j])) return 0;
                        ++n;
                    }
                }
                if (UINT0(members, "count") != n) return 0;
            } else if (unit || INT0(model, "idOfRelated") != saved->rows[row->pair].id) return 0;
        } else if (row->kind == RB_CLIP_MIX_EDGE) {
            if (SEND0(model, "end1") != a || SEND0(model, "end2") != b || INT0(model, "length") != row->value) return 0;
        } else if (row->kind == RB_CLIP_MIX_SIGNAL) {
            RbClipCategorySignal current;
            if (SEND0(model, "end") != a || INT0(model, "signalType") != row->value ||
                !worksheet_clip_category_signal(model, a, &current) ||
                !worksheet_clip_category_matches(&current, &row->category_signal)) return 0;
        } else {
            char sha[65];
            if (!worksheet_clip_mix_content(model, row->kind, inserted, sha) || strcmp(sha, row->content_sha)) return 0;
        }
    }
    return worksheet_clip_routes_readback(saved, job->models, job->plan.doc, inserted, inserted) &&
           worksheet_clip_paths_readback(saved, job->models, inserted, inserted) &&
           worksheet_clip_path_scope(saved, job->models, job->app, job->plan.doc, inserted, 0) &&
           worksheet_clip_category_order_unchanged(job->app, saved) &&
           worksheet_clip_category_graph(saved, job->models, job->plan.doc, inserted);
}

static void worksheet_clip_mix_insert(void *raw)
{
    RbClipMixPaste *job = (RbClipMixPaste *)raw;
    const RbClipMixArchive *saved = &g_clipboard_mixed;
    Class element_class = g_lookup("OTElement");
    unsigned i, group_count = 0u;
    if (!element_class) return;
    job->attempted = 1;
    ++g_policy.world_epoch;
    VOID0(job->plan.canvas, "deselectAll");
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        Id model = job->models[i];
        if (row->kind == RB_CLIP_MIX_EDGE) continue;
        VOID_LOC_OUT(model, "setLoc:", &job->locations[i]);
        if (!SEND1(model, "createView:", job->plan.canvas) || SEND0(model, "document") != job->plan.doc) return;
        VOID1(job->plan.doc, "addObject:", model);
        if (row->kind == RB_CLIP_MIX_END &&
            !SEND1(SEND0(element_class, "alloc"), "initWithEnd:", model)) return;
        if (row->kind == RB_CLIP_MIX_END && row->unit == (int)i) ++group_count;
    }
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        Id a, b, unit;
        if (row->kind != RB_CLIP_MIX_EDGE) continue;
        a = job->models[row->first];
        b = job->models[row->second];
        if (!SEND1(job->models[i], "createView:", job->plan.canvas) ||
            SEND0(job->models[i], "document") != job->plan.doc) return;
        VOID1(job->plan.doc, "addObject:", job->models[i]);
        unit = SEND0(a, "element");
        if (!unit || !SEND0(b, "element") || SEND2(unit, "unionEndElements::", a, b) != unit) return;
    }
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        if (row->kind != RB_CLIP_MIX_END) continue;
        VOID1(job->models[i], "setRelated:", job->models[row->pair]);
        VOID0(job->models[i], "resetAllRspID");
    }
    for (i = 0; i < saved->count; ++i) {
        if (saved->rows[i].kind == RB_CLIP_MIX_END &&
            (worksheet_clip_route_count_at_end(saved, i) || worksheet_clip_overlap_owner(saved, i)))
            VOID0(job->models[i], "removeUncompleteRoutesAndShuntings");
    }
    for (i = 0; i < saved->route_count; ++i) {
        const RbClipMixRoute *row = &saved->routes[i];
        if (row->overlap.present && row->overlap.explicit_anchor) {
            Id list = SEND0(job->models[row->owner], "routeList");
            if (row->ordinal >= UINT0(list, "count") ||
                UINT0(list, "count") != worksheet_clip_route_count_at_end(saved, row->owner)) return;
            VOID_INT(AT(list, row->ordinal), "setOverlapArrayStartEndID:",
                     INT0(job->models[row->overlap.owner], "identification"));
        }
    }
    if (!worksheet_clip_restore_paths(saved, job->models)) return;
    ((void (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
        job->plan.doc, SEL("setDirty:updateTopo:"), 1, 1);
    VOID0(job->plan.canvas, "validateRect");
    job->verified = !g_alert_triggered && worksheet_transfer_active(job->app, &job->plan) &&
                    SEND0(job->plan.doc, "graphicArray") == job->graphics &&
                    UINT0(job->graphics, "count") == job->count + saved->count + group_count &&
                    CHAR0(job->plan.doc, "isDirty") && CHAR0(job->plan.doc, "isDirtyTopo") &&
                    worksheet_clip_mix_graph(job, saved, 1);
}

static void worksheet_clip_route_graphic_ids(RbJsonBuf *out, const char *key, const RbClipMixArchive *saved,
                                             const int *positions, unsigned count, const Id *target)
{
    unsigned i;
    rb_jbuf_key(out, key, 1); rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, target ? INT0(target[positions[i]], "identification") : saved->rows[positions[i]].id);
    }
    rb_jbuf_char(out, ']');
}

static void worksheet_clip_write_route_display(RbJsonBuf *out, const RbClipMixArchive *saved,
                                            const RbClipMixDisplay *display, const Id *target)
{
    unsigned i, j;
    rb_jbuf_key(out, "display", 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "source_start_signal_id", 0); rb_jbuf_int(out, saved->rows[display->signals[0]].id);
    rb_jbuf_key(out, "source_end_signal_id", 1); rb_jbuf_int(out, saved->rows[display->signals[1]].id);
    rb_jbuf_key(out, "start_show_type", 1); rb_jbuf_int(out, display->show_types[0]);
    rb_jbuf_key(out, "end_show_type", 1); rb_jbuf_int(out, display->show_types[1]);
    if (target) {
        rb_jbuf_key(out, "target_start_signal_id", 1); rb_jbuf_int(out, INT0(target[display->signals[0]], "identification"));
        rb_jbuf_key(out, "target_end_signal_id", 1); rb_jbuf_int(out, INT0(target[display->signals[1]], "identification"));
        rb_jbuf_key(out, "new_bank_owners_verified", 1); rb_jbuf_bool(out, 1);
    }
    for (i = 0; i < _countof(g_clip_route_display_keys); ++i) {
        rb_jbuf_key(out, g_clip_route_display_keys[i], 1); rb_jbuf_char(out, '[');
        for (j = 0; j < display->sizes[i]; ++j) {
            if (j) rb_jbuf_char(out, ',');
            rb_jbuf_int(out, display->codes[i][j]);
        }
        rb_jbuf_char(out, ']');
    }
    rb_jbuf_char(out, '}');
}

static void worksheet_clip_write_category_signals(RbJsonBuf *out, const RbClipMixArchive *saved, const Id *target)
{
    unsigned i, written = 0u;
    if (!saved->category_signal_count) return;
    rb_jbuf_key(out, "category_order_sha256", 1); rb_jbuf_str(out, saved->category_order_sha);
    rb_jbuf_key(out, "category_count", 1); rb_jbuf_uint(out, saved->category_count);
    rb_jbuf_key(out, "category_signals", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        const RbClipCategorySignal *profile = &row->category_signal;
        if (!profile->kind) continue;
        if (written++) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "source_signal_id", 0); rb_jbuf_int(out, row->id);
        if (target) {
            rb_jbuf_key(out, "target_signal_id", 1); rb_jbuf_int(out, INT0(target[i], "identification"));
        }
        rb_jbuf_key(out, "type", 1); rb_jbuf_str(out, profile->kind == 50 ? "performance_category" : "coasting");
        rb_jbuf_key(out, "stored_rows", 1); rb_jbuf_uint(out, profile->rows);
        rb_jbuf_key(out, "profile_sha256", 1); rb_jbuf_str(out, profile->sha);
        if (profile->kind == 49) {
            rb_jbuf_key(out, "lower_speed_kmh", 1); rb_jbuf_int(out, profile->lower_speed);
            rb_jbuf_key(out, "upper_speed_kmh", 1); rb_jbuf_int(out, profile->upper_speed);
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void worksheet_clip_write_terminal_ids(RbJsonBuf *out, const char *key, const RbClipMixArchive *saved,
                                             const RbClipMixRoute *route, const Id *target)
{
    unsigned i;
    rb_jbuf_key(out, key, 1); rb_jbuf_char(out, '[');
    for (i = 0; i < 2u; ++i) {
        int position = saved->rows[route->ends[i ? route->end_count - 1u : 0u]].signal;
        if (i) rb_jbuf_char(out, ',');
        if (position < 0) rb_jbuf_null(out);
        else rb_jbuf_int(out, target ? INT0(target[position], "identification") : saved->rows[position].id);
    }
    rb_jbuf_char(out, ']');
}

static void worksheet_clip_write_overlap(RbJsonBuf *out, const RbClipMixArchive *saved,
                                         const RbClipMixOverlap *overlap, const Id *target)
{
    rb_jbuf_key(out, "overlap", 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, overlap->name);
    rb_jbuf_key(out, "source_start_id", 1); rb_jbuf_int(out, overlap->start_id);
    rb_jbuf_key(out, "source_array_id", 1); rb_jbuf_int(out, overlap->wrapper_id);
    rb_jbuf_key(out, "source_anchor_end_id", 1);
    rb_jbuf_int(out, overlap->explicit_anchor ? overlap->start_id : -1);
    rb_jbuf_key(out, "speed_kmh", 1); rb_jbuf_double(out, overlap->speed_kmh);
    rb_jbuf_key(out, "release_time_s", 1); rb_jbuf_int(out, overlap->release_time_s);
    rb_jbuf_key(out, "reservation_time_s", 1); rb_jbuf_int(out, overlap->reserve_time_s);
    worksheet_clip_route_graphic_ids(out, "source_end_ids", saved, overlap->ends, overlap->end_count, NULL);
    worksheet_clip_route_graphic_ids(out, "source_edge_ids", saved, overlap->edges, overlap->end_count - 1u, NULL);
    if (target) {
        Id end = target[overlap->owner], path = AT(SEND0(end, "shuntingList"), 0);
        int target_end_id = INT0(end, "identification");
        rb_jbuf_key(out, "target_start_id", 1); rb_jbuf_int(out, target_end_id);
        rb_jbuf_key(out, "target_array_id", 1); rb_jbuf_int(out, INT0(path, "arrayID"));
        rb_jbuf_key(out, "target_anchor_end_id", 1);
        rb_jbuf_int(out, overlap->explicit_anchor ? target_end_id : -1);
        rb_jbuf_key(out, "original_lookup_verified", 1); rb_jbuf_bool(out, 1);
        worksheet_clip_route_graphic_ids(out, "target_end_ids", saved, overlap->ends, overlap->end_count, target);
        worksheet_clip_route_graphic_ids(out, "target_edge_ids", saved, overlap->edges, overlap->end_count - 1u, target);
    }
    rb_jbuf_char(out, '}');
}

static void worksheet_clip_write_route(RbJsonBuf *out, const RbClipMixArchive *saved,
                                       const RbClipMixRoute *route, const Id *target)
{
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "name", 0); rb_jbuf_str(out, route->name);
    rb_jbuf_key(out, "source_array_id", 1); rb_jbuf_int(out, route->array_id);
    rb_jbuf_key(out, "source_start_id", 1); rb_jbuf_int(out, route->start_id);
    worksheet_clip_route_graphic_ids(out, "source_end_ids", saved, route->ends, route->end_count, NULL);
    worksheet_clip_route_graphic_ids(out, "source_edge_ids", saved, route->edges, route->end_count - 1u, NULL);
    worksheet_clip_route_graphic_ids(out, "source_release_end_ids", saved, route->releases, route->release_count, NULL);
    if (target) {
        Id owner = target[route->owner];
        Id inserted = AT(SEND0(owner, "routeList"), route->ordinal);
        rb_jbuf_key(out, "target_array_id", 1); rb_jbuf_int(out, INT0(inserted, "arrayID"));
        rb_jbuf_key(out, "target_start_id", 1); rb_jbuf_int(out, INT0(inserted, "arrayStartID"));
        worksheet_clip_route_graphic_ids(out, "target_end_ids", saved, route->ends, route->end_count, target);
        worksheet_clip_route_graphic_ids(out, "target_edge_ids", saved, route->edges, route->end_count - 1u, target);
        worksheet_clip_route_graphic_ids(out, "target_release_end_ids", saved, route->releases, route->release_count, target);
    }
    if (saved->route_group) {
        rb_jbuf_key(out, "native_list_ordinal", 1); rb_jbuf_uint(out, route->ordinal);
        worksheet_clip_write_terminal_ids(out, "source_terminal_signal_ids", saved, route, NULL);
        if (target) worksheet_clip_write_terminal_ids(out, "target_terminal_signal_ids", saved, route, target);
    }
    if (route->display.present) worksheet_clip_write_route_display(out, saved, &route->display, target);
    if (route->overlap.present) worksheet_clip_write_overlap(out, saved, &route->overlap, target);
    if (!saved->route_group) worksheet_clip_write_category_signals(out, saved, target);
    rb_jbuf_char(out, '}');
}

static void worksheet_clip_write_routes(RbJsonBuf *out, const RbClipMixArchive *saved, const Id *target)
{
    unsigned i;
    if (!saved->route_count) return;
    if (!saved->route_group) {
        rb_jbuf_key(out, "local_route", 1);
        worksheet_clip_write_route(out, saved, &saved->routes[0], target);
        return;
    }
    rb_jbuf_key(out, "local_routes", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < saved->route_count; ++i) {
        if (i) rb_jbuf_char(out, ',');
        worksheet_clip_write_route(out, saved, &saved->routes[i], target);
    }
    rb_jbuf_char(out, ']');
    worksheet_clip_write_category_signals(out, saved, target);
    worksheet_clip_write_paths(out, saved, target);
}

static void worksheet_clip_paste_closed(RbExecCtx *ctx)
{
    const RbJsonValue *ids = rb_json_get(ctx->params, "expected_selection_ids");
    const char *sha = rb_json_as_string(rb_json_get(ctx->params, "clipboard_sha256"));
    const RbClipMixArchive *saved = &g_clipboard_mixed;
    RbClipMixPaste job = {0};
    RbClipPriorPaths prior_paths = {0};
    RbClipTargetDestCatalog target_dests = {0};
    RbDocSlot *slot;
    Id simulation, before, prior;
    Class array_class, unarchiver;
    char code[64], message[192], actual_sha[65], old_sha[65], readback_sha[65];
    char catalog_sha[65], catalog_readback_sha[65];
    unsigned i, length, view_count, attached_labels = 0u;
    Id selection_after;
    const BYTE *bytes;
    double dx, dy;
    int dirty, topo_dirty, state, invoked;
    if (ctx->params->count != 7u || !valid_sha256_text(sha) || !ids || ids->type != RB_JSON_ARRAY ||
        ids->count > RB_CLIPBOARD_MAX_MODELS ||
        !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty) ||
        !rb_json_as_double(rb_json_get(ctx->params, "dx"), &dx) ||
        !rb_json_as_double(rb_json_get(ctx->params, "dy"), &dy) ||
        !isfinite(dx) || !isfinite(dy) || fabs(dx) > 100000.0 || fabs(dy) > 100000.0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use the captured clipboard SHA, reviewed target and finite canvas offsets dx/dy");
        return;
    }
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    bytes = worksheet_clip_bytes(saved->archive, &length);
    if (!saved->count || saved->count > RB_CLIP_MIX_MAX || strcmp(sha, saved->sha) ||
        !export_db_sha_bytes(bytes, length, actual_sha) || strcmp(actual_sha, saved->sha)) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CLIPBOARD_SOURCE_MISMATCH",
                         "Use the SHA of an eligible closed selection copied in this original session");
        return;
    }
    job.app = get_controller();
    job.plan.doc = (Id)slot->doc_ptr;
    job.plan.canvas = SEND0(job.plan.doc, "documentView");
    job.plan.view_class = g_lookup("OTGraphicView");
    job.plan.model_class = g_lookup("OTGraphicModel");
    job.plan.views = SEND0(job.plan.canvas, "graphicViews");
    job.graphics = SEND0(job.plan.doc, "graphicArray");
    simulation = active_simulation();
    state = simulation ? observe_state(simulation) : 0;
    if (!worksheet_transfer_active(job.app, &job.plan) || !job.plan.view_class || !job.plan.model_class ||
        !job.plan.views || !job.graphics || (state != 0 && state != 3) ||
        !CHAR0(job.app, "versionAllowsSaving") || slot->retained_worksheet ||
        (CHAR0(job.plan.doc, "isDirty") != 0) != dirty || g_alert_triggered) goto unverified;
    job.count = UINT0(job.graphics, "count");
    view_count = UINT0(job.plan.views, "count");
    topo_dirty = CHAR0(job.plan.doc, "isDirtyTopo") != 0;
    before = worksheet_selection_snapshot(&job.plan);
    if (!before || !worksheet_selection_matches_input(before, ids) ||
        job.count > RB_SELECTION_MAX_CANVAS_VIEWS - saved->count * 2u ||
        view_count > RB_SELECTION_MAX_CANVAS_VIEWS - saved->count) goto unverified;
    prior = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", job.count);
    if (!prior) goto unverified;
    for (i = 0; i < job.count; ++i) VOID1(prior, "addObject:", AT(job.graphics, i));
    if (saved->path_count &&
        (!worksheet_clip_prior_paths_snapshot(prior, job.plan.doc, &prior_paths) ||
         !worksheet_clip_target_dests_snapshot(job.app, job.plan.doc, &prior_paths, &target_dests) ||
         !worksheet_clip_target_dest_digest(&target_dests, catalog_sha))) goto unverified;
    if (!worksheet_clip_survivor_sha(prior, old_sha) ||
        (saved->path_count &&
         (!worksheet_clip_prior_paths_unchanged(prior, job.plan.doc, &prior_paths) ||
          !worksheet_clip_target_dests_unchanged(job.app, job.plan.doc, &prior_paths, &target_dests)))) goto unverified;

    unarchiver = g_lookup("NSUnarchiver");
    array_class = g_lookup("NSArray");
    if (!unarchiver || !array_class) goto unverified;
    job.root = SEND1(unarchiver, "unarchiveObjectWithData:", saved->archive);
    if (!job.root || !CHAR1(job.root, "isKindOfClass:", array_class) || UINT0(job.root, "count") != saved->count)
        goto unverified;
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        job.models[i] = AT(job.root, i);
        if (!observe_exact_class(job.models[i], g_lookup(g_clip_mix_classes[row->kind]))) goto unverified;
        VOID_LOC_OUT(job.models[i], "loc:", &job.locations[i]);
        if (!isfinite(job.locations[i].origin.x) || !isfinite(job.locations[i].origin.y) ||
            fabsf(job.locations[i].origin.x - row->location.origin.x) > 0.02f ||
            fabsf(job.locations[i].origin.y - row->location.origin.y) > 0.02f ||
            (row->kind != RB_CLIP_MIX_EDGE &&
             (job.locations[i].align.x != row->location.align.x ||
              job.locations[i].align.y != row->location.align.y))) goto unverified;
        job.locations[i].origin.x += (float)dx;
        job.locations[i].origin.y += (float)dy;
        if (fabsf(job.locations[i].origin.x) > 100000.0f || fabsf(job.locations[i].origin.y) > 100000.0f)
            goto unverified;
    }
    if (!worksheet_clip_mix_graph(&job, saved, 0) || !worksheet_transfer_active(job.app, &job.plan) ||
        SEND0(job.plan.doc, "graphicArray") != job.graphics || UINT0(job.graphics, "count") != job.count ||
        SEND0(job.plan.canvas, "graphicViews") != job.plan.views || UINT0(job.plan.views, "count") != view_count ||
        (CHAR0(job.plan.doc, "isDirty") != 0) != dirty || (CHAR0(job.plan.doc, "isDirtyTopo") != 0) != topo_dirty ||
        !CHAR1(before, "isEqualToArray:", worksheet_selection_snapshot(&job.plan)) || g_alert_triggered) goto unverified;
    invoked = rb_exception_invoke(worksheet_clip_mix_insert, &job, NULL);
    if (invoked != 1 || !job.verified || UINT0(job.plan.views, "count") != view_count + saved->count)
        goto unverified;
    for (i = 0; i < job.count; ++i) if (AT(job.graphics, i) != AT(prior, i)) goto unverified;
    if (saved->path_count &&
        (!worksheet_clip_prior_paths_unchanged(prior, job.plan.doc, &prior_paths) ||
         !worksheet_clip_target_dests_unchanged(job.app, job.plan.doc, &prior_paths, &target_dests) ||
         !worksheet_clip_target_dest_digest(&target_dests, catalog_readback_sha) ||
         strcmp(catalog_sha, catalog_readback_sha))) goto unverified;
    if (!worksheet_clip_survivor_sha(prior, readback_sha) || strcmp(old_sha, readback_sha) ||
        (saved->path_count &&
         (!worksheet_clip_prior_paths_unchanged(prior, job.plan.doc, &prior_paths) ||
          !worksheet_clip_target_dests_unchanged(job.app, job.plan.doc, &prior_paths, &target_dests))) ||
        g_alert_triggered) goto unverified;
    selection_after = worksheet_selection_snapshot(&job.plan);
    if (!selection_after) goto unverified;
    for (i = 0; i < UINT0(selection_after, "count"); ++i) {
        Id model = SEND0(AT(selection_after, i), "graphicModel");
        if (worksheet_clip_mix_index(job.models, saved->count, model) < 0) goto unverified;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, "paste_closed");
    rb_jbuf_key(&ctx->response, "doc_handle", 1); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "clipboard_sha256", 1); rb_jbuf_str(&ctx->response, saved->sha);
    rb_jbuf_key(&ctx->response, "private_archive_consumed", 1); rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "dx", 1); rb_jbuf_double(&ctx->response, (float)dx);
    rb_jbuf_key(&ctx->response, "dy", 1); rb_jbuf_double(&ctx->response, (float)dy);
    rb_jbuf_key(&ctx->response, "saved", 1); rb_jbuf_bool(&ctx->response, 0);
    rb_jbuf_key(&ctx->response, "prior_target_models_sha256", 1); rb_jbuf_str(&ctx->response, old_sha);
    if (saved->path_count) {
        worksheet_clip_write_prior_paths(&ctx->response, &prior_paths);
        worksheet_clip_write_target_dests(&ctx->response, &target_dests, catalog_sha);
    }
    worksheet_clip_write_routes(&ctx->response, saved, job.models);
    for (i = 0; i < saved->count; ++i) if (saved->rows[i].owner >= 0) ++attached_labels;
    rb_jbuf_key(&ctx->response, "attached_label_count", 1); rb_jbuf_uint(&ctx->response, attached_labels);
    rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < UINT0(selection_after, "count"); ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, INT0(SEND0(AT(selection_after, i), "graphicModel"), "identification"));
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "graphics", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "source_graphic_id", 0); rb_jbuf_int(&ctx->response, row->id);
        rb_jbuf_key(&ctx->response, "target_graphic_id", 1);
        rb_jbuf_int(&ctx->response, INT0(job.models[i], "identification"));
        rb_jbuf_key(&ctx->response, "class_name", 1); rb_jbuf_str(&ctx->response, g_clip_mix_classes[row->kind]);
        if (row->kind == RB_CLIP_MIX_END) {
            rb_jbuf_key(&ctx->response, "target_safety_element_id", 1);
            rb_jbuf_int(&ctx->response, INT0(SEND0(job.models[i], "element"), "identification"));
        }
        if (row->content_sha[0]) {
            rb_jbuf_key(&ctx->response, "content_sha256", 1); rb_jbuf_str(&ctx->response, row->content_sha);
        }
        if (row->owner >= 0) {
            rb_jbuf_key(&ctx->response, "source_owner_graphic_id", 1);
            rb_jbuf_int(&ctx->response, saved->rows[row->owner].id);
            rb_jbuf_key(&ctx->response, "target_owner_graphic_id", 1);
            rb_jbuf_int(&ctx->response, INT0(job.models[row->owner], "identification"));
            rb_jbuf_key(&ctx->response, "label_colors_sha256", 1);
            rb_jbuf_str(&ctx->response, row->label_style.colors_sha);
            rb_jbuf_key(&ctx->response, "label_justification", 1);
            rb_jbuf_int(&ctx->response, row->label_style.justification);
            rb_jbuf_key(&ctx->response, "label_draws_background", 1);
            rb_jbuf_bool(&ctx->response, row->label_style.draws_background);
        }
        if (row->label >= 0) {
            rb_jbuf_key(&ctx->response, "target_label_graphic_id", 1);
            rb_jbuf_int(&ctx->response, INT0(job.models[row->label], "identification"));
        }
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
    return;
unverified:
    write_error_json(&ctx->response, ctx->id_val,
                     job.attempted ? "WORKSHEET_PASTE_RESULT_UNVERIFIED" : "WORKSHEET_PASTE_SCOPE",
                     job.attempted ? "Inspect or discard the live candidate before saving the attempted paste" :
                                     "The target or privately decoded closed group does not meet the reviewed scope");
}

static void worksheet_clip_write_ids(RbJsonBuf *out, const RbJsonValue *ids, unsigned count)
{
    unsigned i;
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        int id = 0;
        rb_json_as_int(ids->items[i], &id);
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, id);
    }
    rb_jbuf_char(out, ']');
}

typedef enum {
    RB_ROUTE_CUT_QUEUED, RB_ROUTE_CUT_WAITING, RB_ROUTE_CUT_COMPLETE,
    RB_ROUTE_CUT_NO_REMOVALS, RB_ROUTE_CUT_STALE, RB_ROUTE_CUT_UNVERIFIED
} RbClipRouteCutState;

typedef struct {
    unsigned id, handle, epoch, world_epoch, count, removed_elements, overlap_count, path_count;
    UINT_PTR timer;
    RbClipRouteCutState state;
    int original_called, clipboard_verified, topology_dirty_after, route_group, with_display, with_categories;
    int with_overlap;
    int ids[RB_CLIP_MIX_MAX], element_ids[RB_CLIP_MIX_MAX];
    WCHAR source[RB_MAX_PATH_LEN];
    char source_sha[65], clipboard_sha[65], before_sha[65], survivor_sha[65], catalog_sha[65];
} RbClipRouteCut;

typedef struct {
    RbWorksheetClipboard clip;
    Id app, survivors, selected_models, board, type;
    RbWorksheetCutRouteOwner owners[2u * RB_CLIP_ROUTES_MAX];
    unsigned owner_count, overlap_count;
} RbClipRouteCutScope;

static RbClipRouteCut g_clip_route_cut;
static unsigned g_clip_route_cut_next;

static int worksheet_clip_route_cut_pending(void)
{
    return g_clip_route_cut.id &&
           (g_clip_route_cut.state == RB_ROUTE_CUT_QUEUED || g_clip_route_cut.state == RB_ROUTE_CUT_WAITING);
}

static int worksheet_clip_route_cut_catalogs(Id app, Id doc, char digest[65])
{
    Id inspector = SEND0(app, "getDestInspector"), courses, roots, lists[3];
    courses = export_db_root(export_db_controller(app, &g_export_db_spec[2]), &g_export_db_spec[2]);
    if (!observe_exact_class(inspector, g_lookup("OTDestInspector")) ||
        !observe_exact_class(courses, g_lookup("OTCourseList")) ||
        UINT0(SEND0(courses, "incidentArray"), "count")) return 0;
    lists[0] = SEND0(doc, "destList");
    lists[1] = SEND0(inspector, "destList");
    lists[2] = courses;
    roots = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", (unsigned)_countof(lists));
    if (!roots) return 0;
    for (unsigned i = 0; i < _countof(lists); ++i) {
        if (!lists[i] || UINT0(lists[i], "count")) return 0;
        VOID1(roots, "addObject:", lists[i]);
    }
    return worksheet_clip_survivor_sha(roots, digest);
}

static int worksheet_clip_route_cut_binding(const RbClipRouteCut *job, Id doc)
{
    const RbDocSlot *slot = rb_policy_find_doc(&g_policy, job->handle);
    char file_sha[65];
    return slot && slot->doc_ptr == doc && slot->doc_epoch == job->epoch && !slot->retained_worksheet &&
           !wcscmp(slot->source_path, job->source) && doc_is_live(doc) &&
           worksheet_file_suffix(job->source, L".opentrack") && live_plain_path(job->source, 1) &&
           observe_document(job->source) == doc && live_regular_digest(job->source, file_sha) &&
           !strcmp(file_sha, job->source_sha);
}

static int worksheet_clip_route_cut_closure(const RbClipMixArchive *saved, RbClipRouteCutScope *scope,
                                            Id *reviewed_signals)
{
    Id models[RB_CLIP_MIX_MAX], root = scope->selected_models, doc = scope->clip.plan.doc;
    unsigned i;
    if (!saved->route_count || saved->count > _countof(models) || UINT0(root, "count") != saved->count)
        return 0;
    *reviewed_signals = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", saved->route_count * 2u);
    if (!*reviewed_signals) return 0;
    for (i = 0; i < saved->count; ++i) {
        models[i] = AT(root, i);
        if (!models[i] || INT0(models[i], "identification") != saved->rows[i].id) return 0;
        if (saved->rows[i].kind == RB_CLIP_MIX_SIGNAL && worksheet_clip_captured_signal(saved, i))
            VOID1(*reviewed_signals, "addObject:", models[i]);
        if (saved->rows[i].kind == RB_CLIP_MIX_END) {
            unsigned routes = worksheet_clip_route_count_at_end(saved, i);
            unsigned paths = worksheet_clip_path_count_at_end(saved, i);
            int overlap = worksheet_clip_overlap_owner(saved, i);
            RbWorksheetCutRouteOwner *owner;
            if (!routes && !overlap) continue;
            if (scope->owner_count >= _countof(scope->owners) ||
                find_end_by_id(doc, saved->rows[i].id) != models[i]) return 0;
            owner = &scope->owners[scope->owner_count++];
            owner->end = models[i];
            owner->route_count = routes;
            owner->path_count = paths;
            if (paths) {
                owner->paths = SEND0(owner->end, "pathList");
                if (!observe_exact_class(owner->paths, g_lookup("OTPathList")) ||
                    UINT0(owner->paths, "count") != paths) return 0;
            }
            if (overlap) {
                owner->shuntings = SEND0(owner->end, "shuntingList");
                if (!observe_exact_class(owner->shuntings, g_lookup("OTShuntingList")) ||
                    UINT0(owner->shuntings, "count") != 1u) return 0;
                owner->overlap_path = AT(owner->shuntings, 0);
                if (!observe_exact_class(owner->overlap_path, g_lookup("OTPath"))) return 0;
                ++scope->overlap_count;
            }
        }
    }
    return scope->owner_count && (scope->overlap_count != 0u) == saved->with_overlap &&
           worksheet_clip_routes_readback(saved, models, doc, 0, 1) &&
           worksheet_clip_paths_readback(saved, models, 0, 1) &&
           worksheet_clip_path_scope(saved, models, scope->app, doc, 1, 1);
}

static int worksheet_clip_route_cut_movements(const RbClipMixArchive *saved, const RbClipRouteCutScope *scope,
                                              int retired)
{
    unsigned i;
    /* selected_models owns the deleted Ends until the original UI callback returns.
     * Actual End deletion clears its original ordinary Path and Shunting containers. */
    for (i = 0; i < scope->owner_count; ++i) {
        const RbWorksheetCutRouteOwner *owner = &scope->owners[i];
        if (owner->paths && (SEND0(owner->end, "pathList") != owner->paths ||
                             UINT0(owner->paths, "count") != (retired ? 0u : owner->path_count))) return 0;
        if (owner->shuntings && (SEND0(owner->end, "shuntingList") != owner->shuntings ||
                                UINT0(owner->shuntings, "count") != (retired ? 0u : 1u) ||
                                (!retired && AT(owner->shuntings, 0) != owner->overlap_path))) return 0;
    }
    return retired || worksheet_clip_paths_after_copy(saved, scope->selected_models);
}

static int worksheet_clip_route_cut_categories(Id app, const RbClipMixArchive *saved,
                                                 Id doc, Id root, Id *selected_signals)
{
    Id models[RB_CLIP_MIX_MAX];
    unsigned i;
    if (!saved->category_signal_count || saved->count > _countof(models) ||
        UINT0(root, "count") != saved->count || !worksheet_clip_category_order_unchanged(app, saved)) return 0;
    *selected_signals = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", saved->category_signal_count);
    if (!*selected_signals) return 0;
    for (i = 0; i < saved->count; ++i) {
        const RbClipMixRow *row = &saved->rows[i];
        models[i] = AT(root, i);
        if (!models[i] || INT0(models[i], "identification") != row->id) return 0;
        if (row->kind == RB_CLIP_MIX_SIGNAL) {
            RbClipCategorySignal current;
            if (!worksheet_clip_category_signal(models[i], SEND0(models[i], "end"), &current) ||
                !worksheet_clip_category_matches(&current, &row->category_signal)) return 0;
            if (current.kind) VOID1(*selected_signals, "addObject:", models[i]);
        }
    }
    return UINT0(*selected_signals, "count") == saved->category_signal_count &&
           worksheet_clip_category_graph(saved, models, doc, 1);
}

static int worksheet_clip_route_cut_snapshot(RbClipRouteCut *job, RbClipRouteCutScope *scope, int initialize)
{
    const RbClipMixArchive *saved = &g_clipboard_mixed;
    const RbDocSlot *slot = rb_policy_find_doc(&g_policy, job->handle);
    RbWorksheetClipboard *clip = &scope->clip;
    RbWorksheetCanvasRect bounds = {0};
    RbJsonValue ids = {0}, id_values[RB_CLIP_MIX_MAX] = {0}, *id_items[RB_CLIP_MIX_MAX];
    Id simulation, archive, reviewed_signals = NULL, category_signals = NULL;
    const BYTE *expected;
    unsigned expected_length, i;
    char actual[65], before[65], survivor[65], catalog[65];
    int state;
    if (!slot || !saved->archive || !saved->route_count || saved->route_group != job->route_group ||
        worksheet_clip_group_has_display(saved) != job->with_display || saved->with_overlap != job->with_overlap ||
        (saved->category_signal_count != 0u) != job->with_categories ||
        saved->path_count != job->path_count || saved->source_handle != job->handle ||
        saved->source_epoch != job->epoch || saved->count != job->count || saved->board_count < 1 ||
        saved->board_count == 2147483647 || strcmp(saved->sha, job->clipboard_sha) ||
        g_policy.world_epoch != job->world_epoch || g_alert_triggered) return 0;
    clip->plan.doc = (Id)slot->doc_ptr;
    if (!worksheet_clip_route_cut_binding(job, clip->plan.doc)) return 0;
    scope->app = get_controller();
    clip->plan.canvas = SEND0(clip->plan.doc, "documentView");
    clip->plan.model_class = g_lookup("OTGraphicModel");
    clip->plan.view_class = g_lookup("OTGraphicView");
    clip->plan.views = SEND0(clip->plan.canvas, "graphicViews");
    clip->graphics = SEND0(clip->plan.doc, "graphicArray");
    simulation = active_simulation();
    state = simulation ? observe_state(simulation) : 0;
    if (!worksheet_transfer_active(scope->app, &clip->plan) || !clip->plan.model_class || !clip->plan.view_class ||
        !clip->plan.views || !clip->graphics || (state != 0 && state != 3) || SEND0(scope->app, "currentEngineDocument") ||
        !CHAR0(scope->app, "isLicensed") || !CHAR0(scope->app, "versionAllowsSaving") ||
        CHAR0(clip->plan.doc, "isDirty")) return 0;
    clip->view_count = UINT0(clip->plan.views, "count");
    clip->graphic_count = UINT0(clip->graphics, "count");
    clip->topology_dirty = CHAR0(clip->plan.doc, "isDirtyTopo") != 0;
    if (clip->view_count > RB_SELECTION_MAX_CANVAS_VIEWS || clip->graphic_count > RB_SELECTION_MAX_CANVAS_VIEWS)
        return 0;
    ids.type = RB_JSON_ARRAY;
    ids.count = job->count;
    ids.items = id_items;
    for (i = 0; i < job->count; ++i) {
        if (job->ids[i] != saved->rows[job->count - i - 1u].id) return 0;
        id_items[i] = &id_values[i];
        id_values[i].type = RB_JSON_NUMBER;
        id_values[i].is_int = 1;
        id_values[i].int_val = job->ids[i];
    }
    if (!worksheet_clip_capture(scope->app, clip, &ids, 1, &scope->selected_models, &scope->survivors, 1) ||
        !worksheet_transfer_get_bounds(clip->plan.canvas, clip->before, &bounds) ||
        bounds.width > RB_SELECTION_TIFF_MAX_AXIS || bounds.height > RB_SELECTION_TIFF_MAX_AXIS ||
        (double)bounds.width * bounds.height > RB_SELECTION_TIFF_MAX_PIXELS) return 0;
    if (!worksheet_clip_route_cut_closure(saved, scope, &reviewed_signals) ||
        (job->with_categories &&
         !worksheet_clip_route_cut_categories(scope->app, saved, clip->plan.doc, scope->selected_models,
                                              &category_signals)) ||
        !worksheet_clip_closed_cut_models(clip, &scope->survivors, job->count, scope->owners, scope->owner_count,
                                         reviewed_signals, category_signals, saved->path_count != 0u) ||
        clip->removed_elements > RB_CLIP_MIX_MAX ||
        !worksheet_clip_route_cut_catalogs(scope->app, clip->plan.doc, catalog) ||
        !worksheet_clip_survivor_sha(scope->selected_models, actual) || strcmp(actual, job->clipboard_sha) ||
        !worksheet_clip_survivor_sha(clip->graphics, before) ||
        !worksheet_clip_survivor_sha(scope->survivors, survivor)) return 0;
    scope->board = SEND0(g_lookup("NSPasteboard"), "generalPasteboard");
    scope->type = make_nsstring_ansi("OTTypes");
    archive = saved->archive;
    expected = worksheet_clip_bytes(archive, &expected_length);
    if (!scope->board || !scope->type || !expected ||
        !worksheet_clip_stock_read(scope->board, scope->type, saved->board_count, expected, expected_length) ||
        !worksheet_clip_source_unchanged(scope->app, clip, worksheet_selection_snapshot(&clip->plan)) ||
        g_alert_triggered) return 0;
    if (initialize) {
        strcpy_s(job->before_sha, sizeof(job->before_sha), before);
        strcpy_s(job->survivor_sha, sizeof(job->survivor_sha), survivor);
        strcpy_s(job->catalog_sha, sizeof(job->catalog_sha), catalog);
        job->removed_elements = clip->removed_elements;
        job->overlap_count = scope->overlap_count;
        memcpy(job->element_ids, clip->removed_element_ids, job->removed_elements * sizeof(job->element_ids[0]));
        return 1;
    }
    return !strcmp(job->before_sha, before) && !strcmp(job->survivor_sha, survivor) &&
           !strcmp(job->catalog_sha, catalog) && job->removed_elements == clip->removed_elements &&
           job->overlap_count == scope->overlap_count &&
           !memcmp(job->element_ids, clip->removed_element_ids, job->removed_elements * sizeof(job->element_ids[0]));
}

static void worksheet_clip_route_cut_run(void *raw)
{
    RbClipRouteCut *job = (RbClipRouteCut *)raw;
    RbClipRouteCutScope scope = {0};
    RbWorksheetClipboard *clip = &scope.clip;
    RbClipMixArchive *saved = &g_clipboard_mixed;
    Id after;
    HANDLE lock;
    BY_HANDLE_FILE_INFORMATION info;
    const BYTE *expected;
    unsigned length, i;
    int board_before;
    char actual[65], catalog[65];
    if (!live_plain_path(job->source, 1)) return;
    lock = CreateFileW(job->source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (lock == INVALID_HANDLE_VALUE) return;
    __try {
        if (!GetFileInformationByHandle(lock, &info) ||
            (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
            info.nNumberOfLinks != 1u || info.nFileSizeHigh || !info.nFileSizeLow ||
            info.nFileSizeLow > RB_LIVE_ARCHIVE_MAX || !worksheet_clip_route_cut_snapshot(job, &scope, 0)) __leave;
        expected = worksheet_clip_bytes(saved->archive, &length);
        board_before = saved->board_count;
        job->original_called = 1;
        ++g_policy.world_epoch;
        /* This UI timer is outside RPC. Only the operator answers the actual stock modal. */
        VOID1(scope.app, "cut:", NULL);
        job->clipboard_verified = worksheet_clip_stock_read(scope.board, scope.type, board_before + 1, expected, length);
        if (!job->clipboard_verified || !worksheet_clip_route_cut_binding(job, clip->plan.doc) ||
            !worksheet_transfer_active(scope.app, &clip->plan) ||
            !worksheet_clip_category_order_unchanged(scope.app, saved) ||
            !worksheet_clip_route_cut_catalogs(scope.app, clip->plan.doc, catalog) ||
            strcmp(catalog, job->catalog_sha) || g_alert_triggered) __leave;
        after = worksheet_selection_snapshot(&clip->plan);
        if (worksheet_clip_source_unchanged(scope.app, clip, after) &&
            worksheet_clip_route_cut_movements(saved, &scope, 0) &&
            worksheet_clip_survivor_sha(clip->graphics, actual) && !strcmp(actual, job->before_sha)) {
            saved->board_count = board_before + 1;
            job->state = RB_ROUTE_CUT_NO_REMOVALS;
            __leave;
        }
        if (!worksheet_clip_cut_verified(scope.app, clip, scope.survivors, after, job->count, job->removed_elements, 0) ||
            !worksheet_clip_route_cut_movements(saved, &scope, 1) ||
            !worksheet_clip_survivor_sha(scope.survivors, actual) || strcmp(actual, job->survivor_sha)) __leave;
        for (i = 0; i < job->count; ++i) if (find_graphic_by_id(clip->plan.doc, job->ids[i])) __leave;
        for (i = 0; i < job->removed_elements; ++i)
            if (find_graphic_by_id(clip->plan.doc, job->element_ids[i])) __leave;
        saved->board_count = board_before + 1;
        job->topology_dirty_after = CHAR0(clip->plan.doc, "isDirtyTopo") != 0;
        job->state = RB_ROUTE_CUT_COMPLETE;
    } __finally {
        CloseHandle(lock);
    }
}

static VOID CALLBACK worksheet_clip_route_cut_timer(HWND window, UINT message, UINT_PTR timer, DWORD time)
{
    RbClipRouteCut *job = &g_clip_route_cut;
    Id pool = NULL;
    int invoked = -1;
    (void)window; (void)message; (void)time;
    KillTimer(NULL, timer);
    if (job->state != RB_ROUTE_CUT_QUEUED || job->timer != timer) return;
    job->timer = 0;
    job->state = RB_ROUTE_CUT_WAITING;
    if (rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) && !g_in_rpc_call) {
        __try {
            pool = SEND0(SEND0(g_lookup("NSAutoreleasePool"), "alloc"), "init");
            if (pool) {
                __try {
                    invoked = rb_exception_invoke(worksheet_clip_route_cut_run, job, NULL);
                } __finally {
                    VOID0(pool, "release");
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            invoked = -1;
        }
    }
    if (invoked != 1 || job->state == RB_ROUTE_CUT_QUEUED || job->state == RB_ROUTE_CUT_WAITING)
        job->state = job->original_called ? RB_ROUTE_CUT_UNVERIFIED : RB_ROUTE_CUT_STALE;
}

static void worksheet_clip_route_cut_receipt(RbExecCtx *ctx, const RbClipRouteCut *job)
{
    static const char *const states[] = {
        "queued", "waiting_for_original_confirmation", "cut_verified", "no_removals_verified",
        "source_changed_before_cut", "native_cut_unverified"
    };
    RbJsonBuf *out = &ctx->response;
    const RbClipMixArchive *saved = &g_clipboard_mixed;
    unsigned i;
    int complete = job->state == RB_ROUTE_CUT_COMPLETE;
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "job_id", 0); rb_jbuf_uint(out, job->id);
    rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, states[job->state]);
    rb_jbuf_key(out, "doc_handle", 1); rb_jbuf_uint(out, job->handle);
    rb_jbuf_key(out, "doc_epoch", 1); rb_jbuf_uint(out, job->epoch);
    rb_jbuf_key(out, "original_cut_called", 1); rb_jbuf_bool(out, job->original_called);
    rb_jbuf_key(out, "clipboard_verified", 1); rb_jbuf_bool(out, job->clipboard_verified);
    rb_jbuf_key(out, "source_sha256", 1); rb_jbuf_str(out, job->source_sha);
    rb_jbuf_key(out, "saved", 1); rb_jbuf_bool(out, 0);
    if (complete || job->state == RB_ROUTE_CUT_NO_REMOVALS) {
        rb_jbuf_key(out, "source_disk_unchanged", 1); rb_jbuf_bool(out, 1);
        rb_jbuf_key(out, "destination_and_course_catalogs_unchanged", 1); rb_jbuf_bool(out, 1);
        if (job->path_count) {
            rb_jbuf_key(out, "source_ordinary_path_count", 1); rb_jbuf_uint(out, job->path_count);
            rb_jbuf_key(out, complete ? "source_ordinary_paths_retired" : "source_ordinary_paths_unchanged", 1);
            rb_jbuf_bool(out, 1);
        }
        if (job->with_overlap) {
            rb_jbuf_key(out, "source_named_overlap_count", 1); rb_jbuf_uint(out, job->overlap_count);
            rb_jbuf_key(out, complete ? "source_named_overlaps_retired" : "source_named_overlaps_unchanged", 1);
            rb_jbuf_bool(out, 1);
        }
    }
    if (job->state == RB_ROUTE_CUT_NO_REMOVALS) {
        rb_jbuf_key(out, "source_models_archive_sha256", 1); rb_jbuf_str(out, job->before_sha);
        rb_jbuf_key(out, "source_selection_unchanged", 1); rb_jbuf_bool(out, 1);
        rb_jbuf_key(out, "clipboard_sha256", 1); rb_jbuf_str(out, job->clipboard_sha);
        if (job->with_display) {
            rb_jbuf_key(out, "source_signal_displays_unchanged", 1); rb_jbuf_bool(out, 1);
        }
        if (job->with_categories) {
            rb_jbuf_key(out, "source_category_signals_unchanged", 1); rb_jbuf_bool(out, 1);
        }
        if ((job->route_group || job->with_overlap) && saved->archive && saved->route_group == job->route_group &&
            saved->source_handle == job->handle && saved->source_epoch == job->epoch &&
            !strcmp(saved->sha, job->clipboard_sha)) {
            worksheet_clip_write_routes(out, saved, NULL);
        }
    }
    if (complete) {
        rb_jbuf_key(out, "surviving_models_archive_sha256", 1); rb_jbuf_str(out, job->survivor_sha);
        rb_jbuf_key(out, "topology_dirty_after", 1); rb_jbuf_bool(out, job->topology_dirty_after);
        rb_jbuf_key(out, "removed_graphic_ids", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < job->count; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_int(out, job->ids[i]);
        }
        rb_jbuf_char(out, ']');
        rb_jbuf_key(out, "removed_safety_element_ids", 1); rb_jbuf_char(out, '[');
        for (i = 0; i < job->removed_elements; ++i) {
            if (i) rb_jbuf_char(out, ',');
            rb_jbuf_int(out, job->element_ids[i]);
        }
        rb_jbuf_char(out, ']');
        if (saved->archive && saved->route_count && saved->source_handle == job->handle &&
            saved->source_epoch == job->epoch && !strcmp(saved->sha, job->clipboard_sha)) {
            rb_jbuf_key(out, "clipboard_sha256", 1); rb_jbuf_str(out, job->clipboard_sha);
            rb_jbuf_key(out, "paste_closed_available", 1); rb_jbuf_bool(out, 1);
            worksheet_clip_write_routes(out, saved, NULL);
            if (job->with_display) {
                rb_jbuf_key(out, "closed_route_displays_available_for_paste", 1); rb_jbuf_bool(out, 1);
            }
        }
    }
    end_ok_json(out);
}

static void worksheet_clip_route_cut_request(RbExecCtx *ctx, int status, int group)
{
    const RbJsonValue *ids = rb_json_get(ctx->params, "expected_selection_ids");
    const RbJsonValue *routes = rb_json_get(ctx->params, group ? "expected_local_routes" : "expected_local_route");
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *clipboard_sha = rb_json_as_string(rb_json_get(ctx->params, "clipboard_sha256"));
    const RbClipMixArchive *saved = &g_clipboard_mixed;
    RbClipRouteCut job = {0};
    RbClipRouteCutScope scope = {0};
    RbClipRouteReviews review = {0};
    RbDocSlot *slot;
    char code[64], message[192], category_order_sha[65] = {0};
    int job_id, dirty, approved;
    unsigned i, category_count = 0u;
    if (status) {
        if (ctx->params->count != 2u || !rb_json_as_int(rb_json_get(ctx->params, "job_id"), &job_id) ||
            job_id <= 0 || (unsigned)job_id != g_clip_route_cut.id) goto invalid;
        worksheet_clip_route_cut_receipt(ctx, &g_clip_route_cut);
        return;
    }
    if (worksheet_clip_route_cut_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CUT_CONFIRMATION_PENDING",
                         "Finish the open original Cut confirmation and read its job status");
        return;
    }
    if (ctx->params->count != 8u || !ids || ids->type != RB_JSON_ARRAY || !ids->count || ids->count > RB_CLIP_MIX_MAX ||
        !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &dirty) || dirty ||
        !rb_json_as_bool(rb_json_get(ctx->params, "allow_native_cut"), &approved) || !approved ||
        !valid_sha256_text(source_sha) || !valid_sha256_text(clipboard_sha) ||
        !routes || !worksheet_clip_parse_route_reviews(routes, group, &review)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    if (!saved->route_count || saved->route_count != review.count || saved->route_group != group ||
        !worksheet_clip_path_reviews_match(saved, review.paths) || saved->with_overlap != review.with_overlap ||
        !worksheet_clip_category_review(get_controller(), review.category_signals, saved,
                                       &category_count, category_order_sha) ||
        category_count != saved->category_count || strcmp(category_order_sha, saved->category_order_sha)) goto scope;
    for (i = 0; i < review.count; ++i) {
        const RbClipRouteReview *expected = &review.rows[i];
        const RbClipMixRoute *row = &saved->routes[i];
        if (strcmp(expected->name, row->name) || expected->start_id != row->start_id ||
            expected->array_id != row->array_id || row->overlap.present != (expected->overlap_name != NULL) ||
            (row->overlap.present && (strcmp(row->overlap.name, expected->overlap_name) ||
                                     row->overlap.wrapper_id != expected->overlap_array_id ||
                                     row->overlap.start_id != expected->overlap_start_id)) ||
            !worksheet_clip_expected_display_matches(saved, &row->display, &expected->display)) goto scope;
    }
    job.route_group = group;
    job.with_display = worksheet_clip_group_has_display(saved);
    job.with_categories = saved->category_signal_count != 0u;
    job.with_overlap = saved->with_overlap;
    job.path_count = saved->path_count;
    job.handle = slot->handle_id;
    job.epoch = slot->doc_epoch;
    job.world_epoch = g_policy.world_epoch;
    job.count = (unsigned)ids->count;
    for (i = 0; i < job.count; ++i)
        if (!rb_json_as_int(ids->items[i], &job.ids[i]) || job.ids[i] < 0) goto invalid;
    wcscpy_s(job.source, _countof(job.source), slot->source_path);
    strcpy_s(job.source_sha, sizeof(job.source_sha), source_sha);
    strcpy_s(job.clipboard_sha, sizeof(job.clipboard_sha), clipboard_sha);
    if (!worksheet_clip_route_cut_snapshot(&job, &scope, 1) || g_clip_route_cut_next >= 2147483647u) goto scope;
    job.id = ++g_clip_route_cut_next;
    job.state = RB_ROUTE_CUT_QUEUED;
    job.timer = SetTimer(NULL, 0, 1u, worksheet_clip_route_cut_timer);
    if (!job.timer) goto scope;
    g_clip_route_cut = job;
    worksheet_clip_route_cut_receipt(ctx, &g_clip_route_cut);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Bind a clean source, reviewed ordered selection, local Route, native Copy SHA and explicit Cut approval");
    return;
scope:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CUT_SCOPE",
                     "Require one source worksheet, unchanged native Copy, exact local Routes, displays and Overlaps, and no other operating dependencies");
}

static void handle_native_worksheet_clipboard(RbExecCtx *ctx)
{
    const RbJsonValue *ids = rb_json_get(ctx->params, "expected_selection_ids");
    const RbJsonValue *route = rb_json_get(ctx->params, "expected_local_route");
    const RbJsonValue *routes = rb_json_get(ctx->params, "expected_local_routes");
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    RbWorksheetClipboard job = {0};
    RbClipMixArchive capture = {0};
    RbWorksheetCanvasRect bounds = {0};
    char code[64], message[192], sha[65], survivor_sha[65];
    RbDocSlot *slot;
    Id app, models = NULL, archive, survivors = NULL, after, board, type, private_rtf = NULL, private_text = NULL;
    Class archiver;
    const BYTE *expected;
    int cut, cut_closed, copy_route, copy_group, board_count, verified, capture_text = 0;
    unsigned length, removed = 0u;

    if (ctx->params && action && !strcmp(action, "cut_closed_route_status")) {
        worksheet_clip_route_cut_request(ctx, 1, 0);
        return;
    }
    if (worksheet_clip_route_cut_pending()) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CUT_CONFIRMATION_PENDING",
                         "Finish the open original Cut confirmation and read its job status");
        return;
    }
    if (ctx->params && action && !strcmp(action, "start_cut_closed_route")) {
        worksheet_clip_route_cut_request(ctx, 0, 0);
        return;
    }
    if (ctx->params && action && !strcmp(action, "start_cut_closed_routes")) {
        worksheet_clip_route_cut_request(ctx, 0, 1);
        return;
    }
    if (ctx->params && action && !strcmp(action, "paste_text")) {
        worksheet_clip_paste_text(ctx);
        return;
    }
    if (ctx->params && action && !strcmp(action, "paste_closed")) {
        worksheet_clip_paste_closed(ctx);
        return;
    }
    cut_closed = action && !strcmp(action, "cut_closed");
    copy_route = action && !strcmp(action, "copy_closed_route");
    copy_group = action && !strcmp(action, "copy_closed_routes");
    if (!ctx->params || ctx->params->count != ((cut_closed || copy_route || copy_group) ? 5u : 4u) || !action ||
        (!cut_closed && !copy_route && !copy_group && strcmp(action, "copy") && strcmp(action, "cut")) ||
        (cut_closed && !valid_sha256_text(source_sha)) || (!cut_closed && source_sha) ||
        copy_route != (route != NULL) || copy_group != (routes != NULL) ||
        !ids || ids->type != RB_JSON_ARRAY ||
        !ids->count || ids->count > RB_CLIPBOARD_MAX_MODELS ||
        !rb_json_as_bool(rb_json_get(ctx->params, "expected_dirty"), &job.dirty)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use native copy or cut and the exact ordered worksheet selection");
        return;
    }
    cut = cut_closed || !strcmp(action, "cut");
    slot = resolve_live_doc(ctx->params, code, sizeof(code), message, sizeof(message));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, message);
        return;
    }
    app = get_controller();
    job.plan.doc = (Id)slot->doc_ptr;
    job.plan.canvas = SEND0(job.plan.doc, "documentView");
    job.plan.view_class = g_lookup("OTGraphicView");
    job.plan.model_class = g_lookup("OTGraphicModel");
    if (!worksheet_transfer_active(app, &job.plan) || !job.plan.view_class || !job.plan.model_class ||
        (CHAR0(job.plan.doc, "isDirty") != 0) != job.dirty) goto changed;
    if (cut && (job.dirty || slot->retained_worksheet || !CHAR0(app, "versionAllowsSaving"))) {
        write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CUT_SCOPE",
                         "Native cut requires a clean worksheet opened by the owned editing session");
        return;
    }
    job.plan.views = SEND0(job.plan.canvas, "graphicViews");
    job.graphics = SEND0(job.plan.doc, "graphicArray");
    if (!job.plan.views || !job.graphics) goto changed;
    job.view_count = UINT0(job.plan.views, "count");
    job.graphic_count = UINT0(job.graphics, "count");
    job.topology_dirty = CHAR0(job.plan.doc, "isDirtyTopo") != 0;
    if (job.view_count > RB_SELECTION_MAX_CANVAS_VIEWS || job.graphic_count > RB_SELECTION_MAX_CANVAS_VIEWS ||
        !worksheet_clip_capture(app, &job, ids, cut, &models, &survivors, cut_closed) ||
        !worksheet_transfer_get_bounds(job.plan.canvas, job.before, &bounds) ||
        bounds.width > RB_SELECTION_TIFF_MAX_AXIS || bounds.height > RB_SELECTION_TIFF_MAX_AXIS ||
        (double)bounds.width * bounds.height > RB_SELECTION_TIFF_MAX_PIXELS || g_alert_triggered) goto scope;
    if (copy_route || copy_group) {
        Id simulation = active_simulation();
        int state = simulation ? observe_state(simulation) : 0;
        if ((state != 0 && state != 3) || slot->retained_worksheet ||
            !worksheet_clip_mix_capture(&job, (unsigned)ids->count, copy_group ? routes : route,
                                        copy_group, &capture)) goto scope;
    }
    archiver = g_lookup("NSArchiver");
    if (!archiver) goto scope;
    archive = SEND1(archiver, "archivedDataWithRootObject:", models);
    expected = worksheet_clip_bytes(archive, &length);
    if (!export_db_sha_bytes(expected, length, sha) || g_alert_triggered) goto scope;

    board = SEND0(g_lookup("NSPasteboard"), "generalPasteboard");
    type = make_nsstring_ansi("OTTypes");
    board_count = board ? INT0(board, "changeCount") : -1;
    if (!board || !type || board_count < 0 || board_count == 2147483647) goto scope;
    if (ids->count == 1u) capture_text = worksheet_clip_capture_text(job.before, &private_rtf, &private_text);
    if (!worksheet_clip_source_unchanged(app, &job, worksheet_selection_snapshot(&job.plan)) ||
        INT0(board, "changeCount") != board_count || g_alert_triggered) goto changed;
    worksheet_clip_mix_clear();
    if (cut_closed) {
        int outcome;
        removed = (unsigned)ids->count;
        outcome = worksheet_clip_guarded_cut(app, &job, slot, source_sha, removed, board, board_count,
                                             survivor_sha);
        if (!outcome) {
            write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CUT_SCOPE",
                             "The source SHA, single worksheet or closed operational dependency scope could not be proved");
            return;
        }
        worksheet_clip_text_reset();
        if (outcome < 0) {
            write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CUT_UNVERIFIED",
                             "Original Cut was invoked; inspect or discard the unsaved worksheet before saving");
            return;
        }
    } else {
        worksheet_clip_text_reset();
        VOID1(app, cut ? "cut:" : "copy:", NULL);
        after = worksheet_selection_snapshot(&job.plan);
        if (cut) {
            removed = (unsigned)ids->count;
            if (!worksheet_clip_cut_verified(app, &job, survivors, after, removed, 0, 1)) goto changed;
            ++g_policy.world_epoch;
        } else if (!worksheet_clip_source_unchanged(app, &job, after)) goto changed;
    }
    verified = worksheet_clip_stock_read(board, type, board_count + 1, expected, length);
    if (verified && capture_text) worksheet_clip_remember_text(archive, private_rtf, private_text, board_count + 1, sha);
    if (verified && !cut &&
        (copy_route || copy_group || worksheet_clip_mix_capture(&job, (unsigned)ids->count, NULL, 0, &capture)) &&
        worksheet_clip_paths_after_copy(&capture, models) &&
        worksheet_clip_source_unchanged(app, &job, worksheet_selection_snapshot(&job.plan)) && !g_alert_triggered) {
        capture.archive = SEND0(archive, "copy");
        if (capture.archive) {
            strcpy_s(capture.sha, sizeof(capture.sha), sha);
            capture.source_handle = slot->handle_id;
            capture.source_epoch = slot->doc_epoch;
            capture.board_count = board_count + 1;
            g_clipboard_mixed = capture;
        }
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0); rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1); rb_jbuf_uint(&ctx->response, slot->doc_epoch);
    rb_jbuf_key(&ctx->response, "action", 1); rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "clipboard_verified", 1); rb_jbuf_bool(&ctx->response, verified);
    if (cut_closed) {
        unsigned index;
        rb_jbuf_key(&ctx->response, "source_sha256", 1); rb_jbuf_str(&ctx->response, source_sha);
        rb_jbuf_key(&ctx->response, "source_disk_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "surviving_models_archive_sha256", 1); rb_jbuf_str(&ctx->response, survivor_sha);
        rb_jbuf_key(&ctx->response, "topology_dirty_before", 1); rb_jbuf_bool(&ctx->response, job.topology_dirty);
        rb_jbuf_key(&ctx->response, "topology_dirty_after", 1);
        rb_jbuf_bool(&ctx->response, CHAR0(job.plan.doc, "isDirtyTopo") != 0);
        rb_jbuf_key(&ctx->response, "removed_safety_element_ids", 1); rb_jbuf_char(&ctx->response, '[');
        for (index = 0; index < job.removed_elements; ++index) {
            if (index) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_int(&ctx->response, job.removed_element_ids[index]);
        }
        rb_jbuf_char(&ctx->response, ']');
    }
    if (verified) {
        rb_jbuf_key(&ctx->response, "clipboard_sha256", 1); rb_jbuf_str(&ctx->response, sha);
        rb_jbuf_key(&ctx->response, "clipboard_bytes", 1); rb_jbuf_uint(&ctx->response, length);
        rb_jbuf_key(&ctx->response, "clipboard_change_count", 1); rb_jbuf_int(&ctx->response, board_count + 1);
    }
    rb_jbuf_key(&ctx->response, "paste_closed_available", 1);
    rb_jbuf_bool(&ctx->response, g_clipboard_mixed.archive != NULL);
    if (g_clipboard_mixed.archive) worksheet_clip_write_routes(&ctx->response, &g_clipboard_mixed, NULL);
    rb_jbuf_key(&ctx->response, "paste_text_available", 1);
    rb_jbuf_bool(&ctx->response, g_worksheet_clipboard_text.rtf != NULL);
    rb_jbuf_key(&ctx->response, "selected_graphic_ids", 1);
    worksheet_clip_write_ids(&ctx->response, ids, (unsigned)ids->count);
    rb_jbuf_key(&ctx->response, "removed_graphic_ids", 1);
    worksheet_clip_write_ids(&ctx->response, ids, removed);
    end_ok_json(&ctx->response);
    return;

scope:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CLIPBOARD_SCOPE",
                     "The selected model closure, render bounds or stock pasteboard is outside the reviewed scope");
    return;
changed:
    write_error_json(&ctx->response, ctx->id_val, "WORKSHEET_CLIPBOARD_STATE_MISMATCH",
                     "The exact worksheet selection or resulting document membership differs");
}
