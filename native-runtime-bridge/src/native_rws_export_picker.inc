/* Bind the original RWS writer and reader to two reviewed native-saved worksheets. */
typedef struct {
    WCHAR path[RB_MAX_PATH_LEN];
    char ansi[MAX_PATH];
    RbOttOpenReceipt save, reopen;
} RbRwsWriterPicker;

static const RbRwsWriterPicker *g_rws_writer_picker;

static int rws_writer_target_fresh(const RbRwsWriterPicker *picker)
{
    return picker && live_plain_path(picker->path, 0) && native_otml_absent(picker->path);
}

static BOOL WINAPI rws_writer_native_save(LPOPENFILENAMEA frame)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    RbOttOpenReceipt *receipt = binding->receipt;
    OPENFILENAMEA request = {0};
    char filename[MAX_PATH], directory[MAX_PATH], type[24], *separator;
    Class cls = g_lookup("NSSavePanel");
    Method *required_type;
    if (!receipt || GetCurrentThreadId() != binding->thread ||
        _ReturnAddress() != binding->appkit + RB_OTML_SAVE_RETURN_RVA) return binding->original(frame);
    receipt->stage = "validating_original_rws_save_call";
    if (binding->attempted++ || !frame || frame->lStructSize != OPENFILENAME_SIZE_VERSION_400A ||
        (frame->Flags & (OFN_EXPLORER | OFN_ENABLEHOOK)) != (OFN_EXPLORER | OFN_ENABLEHOOK) ||
        frame->lpfnHook != (LPOFNHOOKPROC)(binding->appkit + RB_OTML_SAVE_EXPLORER_HOOK_RVA) ||
        !frame->lpstrFile || frame->nMaxFile != MAX_PATH ||
        !observe_exact_class((Id)frame->lCustData, cls) || !rws_writer_target_fresh(g_rws_writer_picker)) return FALSE;
    required_type = g_get_method(cls, SEL("requiredFileType"));
    if (!required_type || !required_type->types || strcmp(required_type->types, "@8@0:4") ||
        required_type->imp != binding->appkit + RB_OTML_SAVE_REQUIRED_TYPE_RVA) return FALSE;
    read_nsstring_utf8(SEND0((Id)frame->lCustData, "requiredFileType"), type, sizeof(type));
    if (strcmp(type, "RWS") || strcpy_s(directory, _countof(directory), binding->path) ||
        strcpy_s(filename, _countof(filename), binding->proceed ? binding->path : "")) return FALSE;
    separator = strrchr(directory, '\\');
    if (!separator) return FALSE;
    separator[1] = '\0';
    memcpy(&request, frame, frame->lStructSize);
    request.lpstrFile = filename;
    request.lpstrInitialDir = directory;
    request.Flags |= OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    request.lpfnHook = ott_open_callback;
    binding->previous = frame->lpfnHook;
    binding->frame = &request;
    receipt->stage = "waiting_for_original_rws_save_panel";
    receipt->accepted = binding->original(&request) != FALSE;
    if (!receipt->accepted) receipt->dialog_error = binding->extended_error();
    binding->frame = NULL;
    binding->window = NULL;
    if (!receipt->accepted) {
        receipt->verified = !binding->proceed && receipt->observed && receipt->posted &&
                            !receipt->dialog_error && !receipt->timed_out && rws_writer_target_fresh(g_rws_writer_picker);
        if (receipt->verified) receipt->stage = "original_rws_cancel_verified";
        return FALSE;
    }
    receipt->stage = "checking_original_rws_save_result";
    if (!binding->proceed || !receipt->file_ok || receipt->timed_out ||
        !ott_open_path_equal(filename, binding->path) || !rws_writer_target_fresh(g_rws_writer_picker) ||
        strcpy_s(frame->lpstrFile, frame->nMaxFile, filename)) return FALSE;
    frame->nFilterIndex = request.nFilterIndex;
    frame->nFileOffset = request.nFileOffset;
    frame->nFileExtension = request.nFileExtension;
    receipt->verified = 1;
    receipt->stage = "original_rws_output_path_verified";
    return TRUE;
}

static int rws_writer_save_picker(Id app, RbRwsWriterPicker *picker, int proceed)
{
    RbOttOpenBinding *binding = &g_ott_open_binding;
    RbReviewedPickerAction action = { app, NULL, "produceRWSFile:" };
    RbOttOpenReceipt *receipt = &picker->save;
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll"), dialogs = GetModuleHandleW(L"comdlg32.dll");
    int invoked = 0;
    receipt->stage = "binding_original_rws_save_picker";
    if (!g_fingerprinted || binding->receipt || g_rws_writer_picker || !appkit || !dialogs) return 0;
    ZeroMemory(binding, sizeof(*binding));
    binding->appkit = (BYTE *)appkit;
    binding->slot = (PVOID volatile *)(binding->appkit + RB_OTML_SAVE_IAT_RVA);
    binding->original = (RbOtMlNativeSave)GetProcAddress(dialogs, "GetSaveFileNameA");
    binding->extended_error = (RbOtMlExtendedError)GetProcAddress(dialogs, "CommDlgExtendedError");
    binding->thread = GetCurrentThreadId();
    if (!binding->original || !binding->extended_error || !course_corridor_panel_swap(
        binding->slot, (PVOID)binding->original, (PVOID)rws_writer_native_save)) return 0;
    binding->receipt = receipt;
    binding->path = picker->ansi;
    binding->proceed = proceed;
    g_rws_writer_picker = picker;
    __try {
        invoked = rb_exception_invoke(reviewed_native_open_picker_action, &action, NULL);
    } __finally {
        g_rws_writer_picker = NULL;
        binding->receipt = NULL;
        binding->frame = NULL;
        receipt->restored = course_corridor_panel_swap(binding->slot, (PVOID)rws_writer_native_save, (PVOID)binding->original);
        if (receipt->restored) ZeroMemory(binding, sizeof(*binding));
    }
    if (invoked != 1) receipt->stage = "original_rws_writer_failed";
    return invoked == 1 && receipt->restored && receipt->verified;
}

static int rws_writer_graph_digest(Id doc, char result[65])
{
    RbExportDbRun encoder = {0};
    Id graphics = SEND0(doc, "graphicArray"), permanent;
    unsigned index, total = UINT0(graphics, "count");
    if (!graphics || total < 57u || total > 65u) return 0;
    permanent = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", 57u);
    if (!permanent) return 0;
    for (index = 0; index < total; ++index) {
        Id graphic = AT(graphics, index);
        if (!diagnostic_is_temporary_label(graphic)) VOID1(permanent, "addObject:", graphic);
    }
    encoder.archiver = g_lookup("NSArchiver");
    return UINT0(permanent, "count") == 57u && export_db_live_digest(&encoder, permanent, result);
}

static int rws_writer_method(Class cls, const char *selector, int class_method, DWORD va)
{
    Method *method = cls ? (class_method ? g_get_class_method(cls, SEL(selector)) : g_get_method(cls, SEL(selector))) : NULL;
    BYTE *stock = (BYTE *)GetModuleHandleW(NULL);
    return stock && method && method->types && !strcmp(method->types, "v12@0:4@8") &&
           method->imp == stock + (va - 0x400000u);
}

static int rws_writer_fill_projected(Id doc_class, Id *links, Id *routes)
{
    *links = SEND0(SEND_UINT(SEND0(g_lookup("OTRWSLinkArray"), "alloc"), "initWithCapacity:", 8u), "autorelease");
    *routes = SEND0(SEND_UINT(SEND0(g_lookup("OTRWSRouteArray"), "alloc"), "initWithCapacity:", 4u), "autorelease");
    if (!*links || !*routes || !rws_writer_method(doc_class, "fillAllRWSLinksInList:", 1, 0x497e94u) ||
        !rws_writer_method(doc_class, "fillAllRWSRoutesInList:", 1, 0x4983ecu)) return 0;
    VOID1(doc_class, "fillAllRWSLinksInList:", *links);
    VOID1(doc_class, "fillAllRWSRoutesInList:", *routes);
    return UINT0(*links, "count") == 8u && UINT0(*routes, "count") == 4u;
}

static int rws_writer_rows(RbJsonBuf *out, const char *key, Id links, Id routes, RbJsonBuf *wire)
{
    static const RbRwsPickerField link_fields[] = {
        {"link_id", "linkID"}, {"length_m", "linkLength"}, {"gradient", "linkGradient"},
        {"info", "linkInfo"}, {"info_addition", "linkInfoAddition"},
    };
    static const RbRwsPickerField route_fields[] = {
        {"route_id", "routeID"}, {"route_spec", "routeSpec"}, {"release_time_s", "routeReleaseTime"},
        {"sight_m", "routeSight"}, {"speed_kmh", "routeSpeed"}, {"dlink_1", "routeDLinkID1"},
        {"dlink_2", "routeDLinkID2"}, {"xlink_1", "routeXLinkID1"}, {"xlink_2", "routeXLinkID2"},
        {"slow_start_index", "routeSlowStartIndex"}, {"slow_stop_index", "routeSlowStopIndex"},
    };
    const unsigned route_sizes[] = {1u, 3u, 1u, 3u};
    unsigned index;
    if (UINT0(links, "count") != 8u || UINT0(routes, "count") != _countof(route_sizes)) return 0;
    rb_jbuf_key(out, key, 1); rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "links", 0); rb_jbuf_char(out, '[');
    if (wire) rb_jbuf_raw(wire, "OpenTrack to RWS\n0800 1200 2 0\nLinkeingabe\n");
    for (index = 0; index < 8u; ++index) {
        Id row = AT(links, index);
        int id, length, gradient, info, addition;
        char line[128];
        if (!observe_exact_class(row, g_lookup("OTRWSLink"))) return 0;
        id = INT0(row, "linkID"); length = INT0(row, "linkLength"); gradient = INT0(row, "linkGradient");
        info = INT0(row, "linkInfo"); addition = INT0(row, "linkInfoAddition");
        if (id != (int)index + 1 || length <= 0 || length > 10000) return 0;
        if (wire) {
            int size = addition ? snprintf(line, sizeof(line), "%5i %5i %3i %5i %4i\n", id, length, gradient, info, addition)
                                : snprintf(line, sizeof(line), "%5i %5i %3i %5i\n", id, length, gradient, info);
            if (size <= 0 || size >= (int)sizeof(line)) return 0;
            rb_jbuf_raw(wire, line);
        }
        if (index) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rws_picker_numbers(out, row, link_fields, _countof(link_fields));
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    rb_jbuf_key(out, "routes", 1); rb_jbuf_char(out, '[');
    if (wire) rb_jbuf_raw(wire, "0\nFahrstrasseneingabe\n");
    for (index = 0; index < _countof(route_sizes); ++index) {
        Id row = AT(routes, index), ids;
        char indications[16], line[128];
        int id, spec, release, sight, speed, d1, d2, x1, x2;
        unsigned link;
        if (!observe_exact_class(row, g_lookup("OTRWSRoute")) || CHAR0(row, "converted")) return 0;
        id = INT0(row, "routeID"); spec = INT0(row, "routeSpec"); release = INT0(row, "routeReleaseTime");
        sight = INT0(row, "routeSight"); speed = INT0(row, "routeSpeed"); d1 = INT0(row, "routeDLinkID1");
        d2 = INT0(row, "routeDLinkID2"); x1 = INT0(row, "routeXLinkID1"); x2 = INT0(row, "routeXLinkID2");
        read_nsstring_utf8(SEND0(row, "routeSigIndString"), indications, sizeof(indications));
        ids = SEND0(row, "routeArrayOfLinkID");
        if (id != (int)index + 1 && id != -((int)index + 1)) return 0;
        if (!*indications || strspn(indications + (indications[0] == '-'), "0123456789") !=
            strlen(indications) - (indications[0] == '-') || UINT0(ids, "count") != route_sizes[index]) return 0;
        if (wire) {
            int size = id < 0 ? snprintf(line, sizeof(line), "%5i %s %3i %3i %4i %4i %5i %5i %5i %5i ",
                                         id, indications, spec, release, sight, speed, d1, d2, x1, x2)
                              : snprintf(line, sizeof(line), "%5i %s %3i %4i %4i %5i %5i %5i %5i ",
                                         id, indications, spec, sight, speed, d1, d2, x1, x2);
            if (size <= 0 || size >= 100) return 0;
            rb_jbuf_raw(wire, line);
        }
        if (index) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rws_picker_numbers(out, row, route_fields, _countof(route_fields));
        rb_jbuf_key(out, "signal_indications", 1); rb_jbuf_str(out, indications);
        rb_jbuf_key(out, "signed_link_ids", 1); rb_jbuf_char(out, '[');
        for (link = 0; link < route_sizes[index]; ++link) {
            Id value = AT(ids, link);
            int link_id;
            if (!CHAR1(value, "isKindOfClass:", g_lookup("NSNumber"))) return 0;
            link_id = INT0(value, "intValue");
            if (!link_id || link_id < -8 || link_id > 8) return 0;
            if (wire) {
                snprintf(line, sizeof(line), "%5i  ", link_id);
                rb_jbuf_raw(wire, line);
            }
            if (link) rb_jbuf_char(out, ',');
            rb_jbuf_int(out, link_id);
        }
        if (wire) rb_jbuf_char(wire, '\n');
        rb_jbuf_raw(out, "]}");
    }
    rb_jbuf_raw(out, "]}");
    if (wire) rb_jbuf_raw(wire, "0\n");
    return !out->failed && (!wire || !wire->failed);
}

static int rws_writer_verify_publication(HANDLE file, const RbJsonBuf *wire, size_t *matched)
{
    char bytes[4096];
    DWORD length, read;
    LARGE_INTEGER size, start = {0};
    size_t index;
    *matched = 0;
    if (!wire->data || !wire->len || !GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > (LONGLONG)sizeof(bytes) || !SetFilePointerEx(file, start, NULL, FILE_BEGIN)) return 0;
    length = (DWORD)size.QuadPart;
    if (!ReadFile(file, bytes, length, &read, NULL) || read != length) return 0;
    for (index = 0; index < length; ++index) {
        if (bytes[index] == '\r' && index + 1u < length && bytes[index + 1u] == '\n') continue;
        if (*matched >= wire->len || bytes[index] != wire->data[*matched]) return 0;
        ++*matched;
    }
    return *matched == wire->len;
}

static int rws_writer_reimport(Id controller, RbRwsWriterPicker *picker, Id *links, Id *routes)
{
    Id panel, table;
    if (!rws_ivar(controller, "rwsPanel") &&
        !BOOL2(g_lookup("NSBundle"), "loadNibNamed:owner:", make_nsstring_ansi("OTRWSController"), controller)) return 0;
    panel = rws_ivar(controller, "rwsPanel");
    table = rws_ivar(controller, "rwsTableView");
    if (!CHAR1(panel, "isKindOfClass:", g_lookup("NSPanel")) || CHAR0(panel, "isVisible") ||
        !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != panel) return 0;
    if (!reviewed_native_open_picker(controller, "loadRWSFilePressed:", NULL, picker->ansi, 1, &picker->reopen)) return 0;
    *links = rws_ivar(controller, "rwsLinkArray");
    *routes = rws_ivar(controller, "rwsRouteArray");
    return !CHAR0(panel, "isVisible") && INT0(table, "numberOfRows") == 4 &&
           observe_exact_class(*links, g_lookup("OTRWSLinkArray")) && UINT0(*links, "count") == 8u &&
           observe_exact_class(*routes, g_lookup("OTRWSRouteArray")) && UINT0(*routes, "count") == 4u;
}

static void handle_native_rws_export_picker(RbExecCtx *ctx)
{
    const char *decision = rb_json_as_string(rb_json_get(ctx->params, "panel_decision"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    static const char explicit_sha[] = "9bc766dbe28c597b43d7ec2d34f4957454bce8f15e2d96d594f2401e2d28d279";
    static const char ordinary_sha[] = "5d813307220c248041b57db1ee2c50afaf340a1c29835d542386525453f8091f";
    const char *detail = "The original writer requires one clean, uniquely bound reviewed worksheet";
    RbRwsWriterPicker picker = {0};
    HANDLE source_lock = INVALID_HANDLE_VALUE, publication_lock = INVALID_HANDLE_VALUE;
    RbJsonBuf wire, rows;
    RbDocSlot *slot;
    Class doc_class = g_lookup("OTDocument");
    Id app, doc, documents, graphics, controller, projected_links, projected_routes, read_links, read_routes;
    const WCHAR *separator;
    size_t directory_length;
    char error[160], code[64], sha[65], output_sha[65], graph_before[65], graph_after[65];
    size_t wire_matched;
    int temporary_ids[RB_MAX_BATCH_IDS], proceed, completed = 0;
    unsigned temporary_count = 0;

    if (!ctx->params || ctx->params->count != 5u || !decision || !target || !source_sha ||
        (strcmp(decision, "save") && strcmp(decision, "cancel")) ||
        (strcmp(source_sha, explicit_sha) && strcmp(source_sha, ordinary_sha)) ||
        !rb_policy_validate_fresh_save_path(&g_policy, target, picker.path, _countof(picker.path), picker.ansi,
                                           sizeof(picker.ansi), error, sizeof(error)) || !rws_writer_target_fresh(&picker)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) { write_error_json(&ctx->response, ctx->id_val, code, error); return; }
    separator = wcsrchr(slot->source_path, L'\\');
    if (!separator || _wcsicmp(separator + 1, !strcmp(source_sha, explicit_sha) ?
                               L"ExplicitRelease.opentrack" : L"OrdinaryRelease.opentrack")) goto invalid;
    directory_length = (size_t)(separator + 1 - slot->source_path);
    if (wcslen(picker.path) <= directory_length || _wcsnicmp(picker.path, slot->source_path, directory_length) ||
        wcscmp(picker.path + directory_length, L"Original.RWS")) goto invalid;

    proceed = !strcmp(decision, "save");
    app = get_controller();
    doc = (Id)slot->doc_ptr;
    rb_jbuf_init(&wire);
    rb_jbuf_init(&rows);
    __try {
        if (!app || !treno_course_idle(app) || slot->retained_worksheet ||
            rb_policy_active_doc_count(&g_policy) != 1u || !CHAR0(app, "isLicensed") ||
            !CHAR0(app, "versionAllowsSaving") || CHAR0(doc, "isDirty") ||
            !pref_session_file(slot->source_path, &source_lock, sha) || strcmp(sha, source_sha)) __leave;
        dismiss_startup_empty_untitled_docs(app);
        documents = SEND0(doc_class, "documentList");
        controller = rws_application_controller(app);
        graphics = SEND0(doc, "graphicArray");
        if (!documents || UINT0(documents, "count") != 1u || AT(documents, 0) != doc ||
            !controller || observe_document(slot->source_path) != doc || !rws_writer_graph_digest(doc, graph_before) ||
            !diagnostic_temporary_labels(graphics, temporary_ids, &temporary_count) || temporary_count ||
            !rws_writer_method(g_lookup("OTController"), "produceRWSFile:", 0, 0x430fdcu) ||
            !rws_writer_method(g_lookup("OTRWSController"), "produceRWSFile:", 0, 0x5bb904u)) __leave;
        detail = "The original Link and Route projection could not bind the reviewed worksheet";
        if (proceed && (!rws_writer_fill_projected(doc_class, &projected_links, &projected_routes) ||
            !rws_writer_rows(&rows, "projected", projected_links, projected_routes, &wire) ||
            !rws_writer_graph_digest(doc, graph_after) || strcmp(graph_before, graph_after))) __leave;
        if (!rws_writer_save_picker(app, &picker, proceed)) {
            detail = picker.save.stage;
            __leave;
        }
        detail = "The original RWS writer produced a file or changed the target on cancel";
        if (!proceed && !rws_writer_target_fresh(&picker)) __leave;
        if (proceed) {
            detail = "The original RWS Save did not produce a readable local file";
            if (!pref_session_file(picker.path, &publication_lock, output_sha)) __leave;
            if (!rws_writer_verify_publication(publication_lock, &wire, &wire_matched)) {
                snprintf(error, sizeof(error), "Original RWS output differs at normalized byte %zu of %zu", wire_matched, wire.len);
                detail = error;
                __leave;
            }
            if (!rws_writer_reimport(controller, &picker, &read_links, &read_routes)) {
                detail = picker.reopen.stage ? picker.reopen.stage : "The original RWS reader panel was unavailable";
                if (picker.reopen.verified) detail = "The original RWS reader table did not contain eight Links and four Routes";
                __leave;
            }
            detail = "The original RWS reader rows or output digest did not match the reviewed file";
            if (!rws_writer_rows(&rows, "readback", read_links, read_routes, NULL) ||
                !live_regular_digest(picker.path, sha) || strcmp(sha, output_sha)) __leave;
        }
        detail = "The original RWS operation changed the live worksheet binding or source bytes";
        if (g_alert_triggered || !doc_is_live(doc) || !treno_course_idle(app) ||
            observe_document(slot->source_path) != doc || rws_application_controller(app) != controller ||
            SEND0(doc, "graphicArray") != graphics || !live_regular_digest(slot->source_path, sha) || strcmp(sha, source_sha)) __leave;
        detail = "The original RWS operation changed the permanent worksheet graph";
        if (!rws_writer_graph_digest(doc, graph_after) || strcmp(graph_before, graph_after)) __leave;
        detail = "The original RWS operation did not preserve the expected temporary Edge labels and Cancel state";
        if (!diagnostic_temporary_labels(graphics, temporary_ids, &temporary_count) ||
            temporary_count != (proceed ? 8u : 0u) || (!proceed && CHAR0(doc, "isDirty"))) __leave;
        begin_ok_json(&ctx->response, ctx->id_val);
        rb_jbuf_key(&ctx->response, "panel_decision", 0); rb_jbuf_str(&ctx->response, decision);
        rb_jbuf_key(&ctx->response, "permanent_graph_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "source_file_unchanged", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "worksheet_dirty_after", 1); rb_jbuf_bool(&ctx->response, CHAR0(doc, "isDirty") != 0);
        rb_jbuf_key(&ctx->response, "temporary_edge_labels", 1);
        rws_write_ids(&ctx->response, temporary_ids, temporary_count);
        ott_panel_picker_receipt(&ctx->response, "save_picker", &picker.save);
        if (proceed) {
            ott_panel_picker_receipt(&ctx->response, "readback_picker", &picker.reopen);
            rb_jbuf_key(&ctx->response, "output_sha256", 1); rb_jbuf_str(&ctx->response, output_sha);
            rb_jbuf_raw(&ctx->response, rows.data);
        }
        end_ok_json(&ctx->response);
        completed = 1;
    } __finally {
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
        if (publication_lock != INVALID_HANDLE_VALUE) CloseHandle(publication_lock);
        rb_jbuf_free(&wire);
        rb_jbuf_free(&rows);
    }
    if (!completed) write_error_json(&ctx->response, ctx->id_val, "NATIVE_RWS_WRITER_UNVERIFIED", detail);
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use a reviewed native-saved RWS worksheet and a fresh sibling Original.RWS target");
}
