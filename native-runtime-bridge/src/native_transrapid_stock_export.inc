/* Export reviewed itineraries through both original Transrapid panels.
 * Include after native_legacy_infrastructure_picker_cancel.inc. */
static const char g_transrapid_diamond_sha256[] =
    "410f04baef6f217c26f482f2ab3ddd445ecfea5648787832fae57e3b8e440874";
static const char g_transrapid_asymmetric_sha256[] =
    "61e0c5258ae93a0adaae957ff0384ea49f759efcc84048a11cf1fcfa39d6c678";

typedef struct {
    Id app, output, panel, itinerary;
    RbProtimFilter picker;
    RbTrenoNetworkExport *network;
    const RbJsonValue *movement;
    const char *stage;
    unsigned edge_count;
    int saved, reviewed, movement_verified, documents_preserved;
} RbTransrapidExport;

#define RB_TRANSRAPID_EXPORT_MAX_EDGES 999u
#define RB_TRANSRAPID_EXPORT_MAX_DISTANCE_M 10000000u

static int transrapid_export_name(const char *name)
{
    const unsigned char *ch = (const unsigned char *)name;
    size_t size = name ? strlen(name) : 0u;
    int nonblank = 0;
    if (!size || size > RB_MAX_NAME_LEN) return 0;
    for (; *ch; ++ch) {
        if (*ch < 32u || *ch > 126u) return 0;
        if (*ch != ' ') nonblank = 1;
    }
    return nonblank;
}

static int transrapid_export_named_dest(Id list, Id name, Id itinerary)
{
    unsigned index, matches = 0, count;
    if (!observe_exact_class(list, g_lookup("OTDestList")) && !observe_exact_class(list, g_lookup("OTMutableArray"))) return 0;
    count = UINT0(list, "count");
    if (count > RB_TRENO_NETWORK_ITEMS) return 0;
    for (index = 0; index < count; ++index) {
        Id item = AT(list, index);
        if (!observe_exact_class(item, g_lookup("OTDest"))) return 0;
        if (!CHAR1(SEND0(item, "arrayName"), "isEqualToString:", name)) continue;
        if (item != itinerary) return 0;
        ++matches;
    }
    return matches == 1u;
}

static int transrapid_export_local_end(Id end, Id doc)
{
    return observe_exact_class(end, g_lookup("OTEndModel")) && SEND0(end, "document") == doc;
}

static const RbJsonValue *transrapid_export_position(const RbTransrapidExport *job, unsigned index)
{
    const RbJsonValue *row;
    if (index >= job->movement->count) return NULL;
    row = job->movement->items[index];
    return row && row->type == RB_JSON_ARRAY && row->count == 5u ? row : NULL;
}

static int transrapid_export_bound_end(const RbTransrapidExport *job, Id end,
                                       const RbJsonValue *position, unsigned column)
{
    int document, identification;
    return position && rb_json_as_int(position->items[column], &document) && document >= 0 &&
           (unsigned)document < job->network->document_count &&
           rb_json_as_int(position->items[column + 1u], &identification) && identification >= 0 &&
           transrapid_export_local_end(end, job->network->documents[document].doc) &&
           INT0(end, "identification") == identification;
}

static int transrapid_export_route(RbTransrapidExport *job, Id route, Id doc, Id *previous, unsigned *distance)
{
    unsigned index, count;
    Id start;
    job->stage = "checking_original_transrapid_route_type";
    if (!observe_exact_class(route, g_lookup("OTRoute"))) return 0;
    count = UINT0(route, "count");
    if (count < 2u || count - 1u > RB_TRANSRAPID_EXPORT_MAX_EDGES - job->edge_count) return 0;
    start = AT(route, 0);
    job->stage = "checking_original_transrapid_route_continuity";
    if ((!job->movement && !transrapid_export_local_end(start, doc)) || (*previous && *previous != start)) return 0;
    for (index = 0; index + 1u < count; ++index) {
        Id stop = AT(route, index + 1u);
        Id paired = SEND0(start, "actualRelated"), edge, end1, end2;
        const RbJsonValue *position = NULL;
        int length;
        job->stage = "checking_original_transrapid_edge_ends";
        if (job->movement) {
            unsigned position_index = job->edge_count + index;
            position = transrapid_export_position(job, position_index);
            if (!transrapid_export_bound_end(job, start, position, 0) ||
                !transrapid_export_bound_end(job, paired, position, 2) ||
                !transrapid_export_bound_end(job, stop, transrapid_export_position(job, position_index + 1u), 0))
                return 0;
        } else if (!transrapid_export_local_end(stop, doc) || !transrapid_export_local_end(paired, doc)) return 0;
        edge = SEND_UINT(route, "edgeAtIndex:", index);
        job->stage = "checking_original_transrapid_edge_identity";
        if (!observe_exact_class(edge, g_lookup("OTEdgeModel"))) return 0;
        if (position) {
            int edge_id;
            Id edge_doc = SEND0(paired, "document");
            if (!rb_json_as_int(position->items[4], &edge_id) || edge_id < 0 ||
                INT0(edge, "identification") != edge_id || SEND0(edge, "document") != edge_doc ||
                SEND0(stop, "document") != edge_doc) return 0;
        } else if (SEND0(edge, "document") != doc) return 0;
        end1 = SEND0(edge, "end1");
        end2 = SEND0(edge, "end2");
        job->stage = "checking_original_transrapid_edge_location";
        if (!((end1 == paired && end2 == stop) || (end2 == paired && end1 == stop))) return 0;
        length = INT0(edge, "length");
        if (length <= 0 || (unsigned)length > RB_TRANSRAPID_EXPORT_MAX_DISTANCE_M - *distance) return 0;
        *distance += (unsigned)length;
        start = stop;
    }
    if (!job->movement && !transrapid_export_local_end(SEND0(start, "actualRelated"), doc)) return 0;
    *previous = start;
    job->edge_count += count - 1u;
    return 1;
}

static int transrapid_export_reviewed_itinerary(RbTransrapidExport *job, Id doc, Id inspector_list, Id name)
{
    Id itinerary = job->itinerary, previous = NULL;
    unsigned i, j, count, distance = 0;
    job->stage = "checking_original_transrapid_inspector_itinerary";
    if (!observe_exact_class(itinerary, g_lookup("OTDest")) ||
        !transrapid_export_named_dest(inspector_list, name, itinerary)) return 0;
    job->stage = "checking_original_transrapid_document_itinerary";
    if (!transrapid_export_named_dest(SEND0(doc, "destList"), name, itinerary) ||
        !transrapid_export_local_end(SEND0(itinerary, "firstEnd"), doc)) return 0;
    count = UINT0(itinerary, "count");
    if (!count || count > RB_TRANSRAPID_EXPORT_MAX_EDGES ||
        (job->movement && !itinerary_documents_all_paths_resolved(itinerary, count))) return 0;
    for (i = 0; i < count; ++i) {
        Id path = AT(itinerary, i);
        unsigned routes;
        job->stage = "checking_original_transrapid_path";
        if (!observe_exact_class(path, g_lookup("OTPath")) || CHAR0(path, "isShuntingPath")) return 0;
        routes = UINT0(path, "count");
        if (!routes || routes > RB_TRANSRAPID_EXPORT_MAX_EDGES - job->edge_count ||
            SEND0(path, "firstEnd") != (previous ? previous : SEND0(itinerary, "firstEnd"))) return 0;
        for (j = 0; j < routes; ++j) {
            if (!transrapid_export_route(job, AT(path, j), doc, &previous, &distance)) return 0;
        }
        if (SEND0(path, "lastEnd") != previous) return 0;
    }
    if (!job->edge_count || SEND0(itinerary, "lastEnd") != previous) return 0;
    if (job->movement) {
        const RbJsonValue *terminal = transrapid_export_position(job, job->edge_count);
        int edge_id;
        if (job->edge_count + 1u != job->movement->count ||
            !transrapid_export_bound_end(job, previous, terminal, 0) ||
            !transrapid_export_bound_end(job, SEND0(previous, "actualRelated"), terminal, 2) ||
            !rb_json_as_int(terminal->items[4], &edge_id) || edge_id != -1) return 0;
        job->movement_verified = 1;
    }
    return 1;
}

static int transrapid_export_bind_worksheets(RbTransrapidExport *job, const RbJsonValue *rows,
                                             const RbDocSlot *owner, const char *source_sha,
                                             size_t directory_size, const RbExportDbRun *encoder,
                                             char before[RB_MAX_DOCS][65])
{
    RbTrenoNetworkExport *network = job->network;
    unsigned index;
    const RbTrenoNetworkDocument *owner_entry;
    network->app = job->app;
    network->io.output_controller = job->output;
    if (!treno_network_open_docs(network, rows) || !treno_network_documents_unchanged(network)) return 0;
    owner_entry = &network->documents[network->document_count - 1u];
    if (owner_entry->doc != (Id)owner->doc_ptr || owner_entry->handle != owner->handle_id ||
        strcmp(source_sha, owner_entry->sha)) return 0;
    for (index = 0; index < network->document_count; ++index) {
        const RbTrenoNetworkDocument *member = &network->documents[index];
        BY_HANDLE_FILE_INFORMATION info;
        if (wcslen(member->path) <= directory_size || _wcsnicmp(member->path, owner->source_path, directory_size) ||
            wcschr(member->path + directory_size, L'\\') ||
            !GetFileInformationByHandle(member->lock, &info) || info.nNumberOfLinks != 1u ||
            !export_db_live_digest(encoder, member->doc, before[index])) return 0;
    }
    return 1;
}

static int transrapid_export_worksheets_preserved(RbTransrapidExport *job, const RbExportDbRun *encoder,
                                                  char before[RB_MAX_DOCS][65])
{
    unsigned index;
    char after[65];
    if (!treno_network_documents_unchanged(job->network)) return 0;
    for (index = 0; index < job->network->document_count; ++index) {
        if (!export_db_live_digest(encoder, job->network->documents[index].doc, after) ||
            strcmp(before[index], after)) return 0;
    }
    return 1;
}

static int transrapid_export_stage(RbProtimFilter *picker, const WCHAR *target,
                                   WCHAR directory[RB_MAX_PATH_LEN], HANDLE *directory_lock)
{
    WCHAR parent[RB_MAX_PATH_LEN], *leaf;
    BY_HANDLE_FILE_INFORMATION info;
    unsigned attempt;
    int path_bytes;
    wcscpy_s(parent, _countof(parent), target);
    leaf = wcsrchr(parent, L'\\');
    if (!leaf) return 0;
    leaf[1] = 0;
    for (attempt = 0; attempt < 32u; ++attempt) {
        if (_snwprintf_s(directory, RB_MAX_PATH_LEN, _TRUNCATE, L"%ls.otr-transrapid-%lu-%u",
                         parent, GetCurrentProcessId(), ++g_treno_stage_number) < 0) {
            directory[0] = 0;
            return 0;
        }
        if (CreateDirectoryW(directory, NULL)) break;
        directory[0] = 0;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return 0;
    }
    if (!*directory) return 0;
    *directory_lock = CreateFileW(directory, FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (*directory_lock == INVALID_HANDLE_VALUE || !GetFileInformationByHandle(*directory_lock, &info) ||
        !(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        _snwprintf_s(picker->target, _countof(picker->target), _TRUNCATE,
                     L"%ls\\Transrapid.txt", directory) < 0 ||
        !live_plain_path(picker->target, 0) || !native_otml_absent(picker->target)) return 0;
    path_bytes = WideCharToMultiByte(CP_ACP, 0, picker->target, -1, picker->target_ansi,
                                    (int)sizeof(picker->target_ansi), NULL, NULL);
    return path_bytes > 1 && path_bytes <= MAX_PATH && protim_ascii_path(picker->target_ansi);
}

static Id transrapid_export_outlet(Id output, const char *name, int offset)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTOutputController"), name);
    Id object = NULL;
    if (ivar && ivar->offset == offset && ivar->types && !strcmp(ivar->types, "@"))
        memcpy(&object, (const BYTE *)output + ivar->offset, sizeof(object));
    return object;
}

static void transrapid_export_stock(void *raw)
{
    RbTransrapidExport *job = raw;
    Id table, rows;
    const Ivar *format = g_get_ivar(g_lookup("OTOutputController"), "actualExportFormat");
    unsigned row, count, selected = 0, matches = 0;
    int native_format;
    if (!format || format->offset != 56 || !format->types || strcmp(format->types, "i")) return;
    job->stage = "opening_original_transrapid_itinerary_panel";
    VOID1(job->app, "exportNetworkDataTransrapid:", NULL);
    job->panel = transrapid_export_outlet(job->output, "exportPanel", 84);
    table = transrapid_export_outlet(job->output, "exportTableView", 88);
    rows = transrapid_export_outlet(job->output, "exportDestList", 200);
    memcpy(&native_format, (const BYTE *)job->output + format->offset, sizeof(native_format));
    if (native_format != 7 || !job->panel || !CHAR0(job->panel, "isVisible") ||
        !CHAR1(table, "isKindOfClass:", g_lookup("NSTableView")) || SEND0(table, "window") != job->panel ||
        !observe_exact_class(rows, g_lookup("OTDestList"))) return;
    count = UINT0(rows, "count");
    if ((!job->reviewed && count != 2u) || !count || count > RB_TRENO_NETWORK_ITEMS ||
        UINT0(table, "numberOfRows") != count) return;
    for (row = 0; row < count; ++row) {
        if (AT(rows, row) != job->itinerary) continue;
        selected = row;
        ++matches;
    }
    job->stage = "selecting_exact_stock_transrapid_itinerary";
    if (matches != 1u || !protim_select_row(table, selected)) return;
    job->stage = "original_transrapid_save_panel";
    job->saved = protim_picker(&job->picker, job->output, "exportPressed:", NULL, 1);
}

static void transrapid_export_close_panel(void *raw)
{
    RbTransrapidExport *job = raw;
    if (job->panel && CHAR0(job->panel, "isVisible") && legacy_infrastructure_normal_loop())
        VOID1(job->output, "exportCancelPressed:", NULL);
}

static void handle_native_transrapid_stock_export(RbExecCtx *ctx)
{
    const char *source_sha = rb_json_as_string(rb_json_get(ctx->params, "source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    const RbJsonValue *itinerary_arg = rb_json_get(ctx->params, "itinerary");
    const RbJsonValue *reviewed_arg = rb_json_get(ctx->params, "reviewed");
    const RbJsonValue *dependencies = rb_json_get(ctx->params, "worksheet_dependencies");
    const RbJsonValue *documents = rb_json_get(dependencies, "documents");
    const char *itinerary = itinerary_arg ? rb_json_as_string(itinerary_arg) : "IT-A";
    Class output_class = g_lookup("OTOutputController");
    RbTransrapidExport job = {0};
    RbExportDbRun encoder = {0};
    RbDocSlot *slot;
    Id doc, inspector, itineraries, name, path;
    HANDLE source_lock = INVALID_HANDLE_VALUE, result_lock = INVALID_HANDLE_VALUE;
    HANDLE directory_lock = INVALID_HANDLE_VALUE;
    char code[64], error[160], disk_sha[65], before[65], after[65], result_sha[65] = {0};
    char before_worksheets[RB_MAX_DOCS][65];
    char stage_sha[65], retained_path[RB_MAX_PATH_LEN] = {0};
    WCHAR cwd[RB_MAX_PATH_LEN], now[RB_MAX_PATH_LEN], *separator;
    WCHAR final_path[RB_MAX_PATH_LEN], stage_directory[RB_MAX_PATH_LEN] = {0};
    DWORD cwd_size;
    size_t dir_size;
    unsigned document_count = 1u;
    int invocation = 0, verified = 0, cwd_restored = 0;

    if (!ctx->params || !source_sha || !itinerary || !target) goto invalid;
    if (reviewed_arg) {
        if (ctx->params->count != 5u + (dependencies != NULL) || !itinerary_arg || !rb_json_as_bool(reviewed_arg, &job.reviewed) ||
            !job.reviewed || !valid_sha256_text(source_sha) || !transrapid_export_name(itinerary)) goto invalid;
        if (dependencies) {
            job.movement = rb_json_get(dependencies, "movement");
            if (dependencies->type != RB_JSON_OBJECT || dependencies->count != 2u ||
                !documents || documents->type != RB_JSON_ARRAY || documents->count < 2u || documents->count > RB_MAX_DOCS ||
                !job.movement || job.movement->type != RB_JSON_ARRAY || job.movement->count < 2u ||
                job.movement->count > RB_TRANSRAPID_EXPORT_MAX_EDGES + 1u) goto invalid;
            document_count = (unsigned)documents->count;
        }
    } else if (ctx->params->count != 3u + (itinerary_arg != NULL) ||
        !((!strcmp(itinerary, "IT-A") && !strcmp(source_sha, g_transrapid_diamond_sha256)) ||
          (!strcmp(itinerary, "IT-B") && !strcmp(source_sha, g_transrapid_asymmetric_sha256)))) goto invalid;
    if (!rb_policy_utf8_to_wide_and_ansi(target, final_path, _countof(final_path),
                                        job.picker.target_ansi, sizeof(job.picker.target_ansi), error, sizeof(error)) ||
        !protim_ascii_path(job.picker.target_ansi) || !live_plain_path(final_path, 0) ||
        !native_otml_absent(final_path)) goto invalid;
    slot = resolve_live_doc(ctx->params, code, sizeof(code), error, sizeof(error));
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, code, error);
        return;
    }
    separator = wcsrchr(slot->source_path, L'\\');
    if (!separator || (job.reviewed ? !worksheet_file_suffix(slot->source_path, L".opentrack") :
                      _wcsicmp(separator + 1, L"Diamond.opentrack"))) goto invalid;
    dir_size = (size_t)(separator + 1 - slot->source_path);
    if (wcslen(final_path) <= dir_size || _wcsnicmp(final_path, slot->source_path, dir_size) ||
        wcschr(final_path + dir_size, L'\\') ||
        (job.reviewed ? !worksheet_file_suffix(final_path, L".txt") :
                        _wcsicmp(final_path + dir_size, L"Transrapid.txt"))) goto invalid;
    if (!job.reviewed) wcscpy_s(job.picker.target, _countof(job.picker.target), final_path);

    doc = (Id)slot->doc_ptr;
    job.app = get_controller();
    job.output = SEND0(job.app, "outputController");
    job.stage = "binding_original_transrapid_export";
    encoder.archiver = g_lookup("NSArchiver");
    cwd_size = GetCurrentDirectoryW(_countof(cwd), cwd);
    __try {
        if (!cwd_size || cwd_size >= _countof(cwd) || !legacy_infrastructure_ordinary_editor(job.app) ||
            !legacy_infrastructure_normal_loop() || !observe_exact_class(job.output, output_class) ||
            !slot->retained_worksheet || SEND0(job.app, "currentDocument") != doc || CHAR0(doc, "isDirty") ||
            rb_policy_active_doc_count(&g_policy) != document_count ||
            !protim_method(g_lookup("OTController"), "exportNetworkDataTransrapid:", "v12@0:4@8", 0x4306a0u) ||
            !protim_method(output_class, "exportNetworkDataWithFormat:", "v12@0:4i8", 0x536f78u) ||
            !protim_method(output_class, "exportPressed:", "v12@0:4@8", 0x53704cu) ||
            !protim_method(output_class, "exportCancelPressed:", "v12@0:4@8", 0x537034u) ||
            !protim_method(output_class, "exportTopoDescriptionTransrapidForItineraryWithName:", "v12@0:4@8", 0x53829cu)) __leave;
        if (documents) {
            job.stage = "binding_original_transrapid_worksheets";
            job.network = (RbTrenoNetworkExport *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*job.network));
            if (!job.network || !transrapid_export_bind_worksheets(&job, documents, slot, source_sha, dir_size,
                                                                  &encoder, before_worksheets)) __leave;
        } else if (!pref_session_file(slot->source_path, &source_lock, disk_sha) || strcmp(disk_sha, source_sha) ||
                   !export_db_live_digest(&encoder, doc, before)) __leave;
        job.stage = job.reviewed ? "checking_reviewed_transrapid_itinerary" : "checking_original_diamond_itinerary";
        inspector = SEND0(job.app, "getDestInspector");
        if (!observe_exact_class(inspector, g_lookup("OTDestInspector"))) __leave;
        VOID0(inspector, "updateDestList");
        itineraries = SEND0(inspector, "destList");
        if (g_alert_triggered || !observe_exact_class(itineraries, g_lookup("OTDestList"))) __leave;
        name = make_nsstring_ansi(itinerary);
        job.itinerary = SEND1(itineraries, "getDestWithName:", name);
        if (g_alert_triggered) __leave;
        if (job.reviewed) {
            if (!protim_method(g_lookup("OTSecurityArray"), "edgeAtIndex:", "@12@0:4i8", 0x5c19e8u) ||
                !protim_method(g_lookup("OTEndModel"), "actualRelated", "@8@0:4", 0x4c2190u) ||
                !transrapid_export_reviewed_itinerary(&job, doc, itineraries, name)) __leave;
            job.stage = "preparing_reviewed_transrapid_output";
            if (!transrapid_export_stage(&job.picker, final_path, stage_directory, &directory_lock)) __leave;
        } else {
            path = UINT0(job.itinerary, "count") == 1u ? AT(job.itinerary, 0) : NULL;
            if (!observe_exact_class(path, g_lookup("OTPath")) || UINT0(path, "count") != 2u ||
                SEND0(SEND0(path, "firstEnd"), "document") != doc ||
                !CHAR1(SEND0(job.itinerary, "arrayName"), "isEqualToString:", name)) __leave;
        }
        invocation = rb_exception_invoke(transrapid_export_stock, &job, NULL);
        job.stage = invocation == 1 && job.saved ? "checking_transrapid_export_readback" : job.stage;
        if (invocation != 1 || !job.saved || !job.panel || CHAR0(job.panel, "isVisible") ||
            g_alert_triggered || !legacy_infrastructure_normal_loop()) __leave;
        if (job.network) {
            job.documents_preserved = transrapid_export_worksheets_preserved(&job, &encoder, before_worksheets);
            if (!job.documents_preserved) __leave;
        } else if (observe_document(slot->source_path) != doc || CHAR0(doc, "isDirty") ||
                   !live_regular_digest(slot->source_path, disk_sha) || strcmp(disk_sha, source_sha) ||
                   !export_db_live_digest(&encoder, doc, after) || strcmp(before, after)) __leave;
        if (!pref_session_file(job.picker.target, &result_lock, job.reviewed ? stage_sha : result_sha)) __leave;
        verified = 1;
    } __finally {
        if (job.panel && !verified) rb_exception_invoke(transrapid_export_close_panel, &job, NULL);
        if (source_lock != INVALID_HANDLE_VALUE) CloseHandle(source_lock);
        if (result_lock != INVALID_HANDLE_VALUE) CloseHandle(result_lock);
        if (job.network) {
            unsigned index;
            for (index = 0; index < job.network->document_count; ++index)
                treno_import_close(&job.network->documents[index].lock);
            HeapFree(GetProcessHeap(), 0, job.network);
            job.network = NULL;
        }
        if (cwd_size && cwd_size < _countof(cwd)) {
            DWORD size = GetCurrentDirectoryW(_countof(now), now);
            if (size && size < _countof(now) && wcscmp(cwd, now) && SetCurrentDirectoryW(cwd)) {
                size = GetCurrentDirectoryW(_countof(now), now);
                cwd_restored = size && size < _countof(now) && !wcscmp(cwd, now);
            }
            if (!size || size >= _countof(now) || wcscmp(cwd, now)) verified = 0;
        }
    }
    if (job.reviewed) {
        if (verified) {
            job.stage = "publishing_reviewed_transrapid_output";
            verified = live_plain_path(final_path, 0) && native_otml_absent(final_path) &&
                MoveFileExW(job.picker.target, final_path, MOVEFILE_WRITE_THROUGH) &&
                live_regular_digest(final_path, result_sha) && !strcmp(stage_sha, result_sha);
        }
        if (!verified && *job.picker.target && live_plain_path(job.picker.target, 1))
            strcpy_s(retained_path, sizeof(retained_path), job.picker.target_ansi);
        if (directory_lock != INVALID_HANDLE_VALUE) CloseHandle(directory_lock);
        if (*stage_directory) (void)RemoveDirectoryW(stage_directory);
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "status", 0); rb_jbuf_str(&ctx->response, verified ? "saved" : "export_unverified");
    export_db_put_string(&ctx->response, "stage", verified ? "original_transrapid_export_verified" : job.stage);
    export_db_put_string(&ctx->response, "save_picker_stage", job.picker.save.stage);
    export_db_put_string(&ctx->response, "output_sha256", *result_sha ? result_sha : NULL);
    export_db_put_string(&ctx->response, "itinerary", itinerary);
    rb_jbuf_key(&ctx->response, "native_panel_response_verified", 1); rb_jbuf_bool(&ctx->response, job.picker.save.verified);
    rb_jbuf_key(&ctx->response, "panel_hook_restored", 1); rb_jbuf_bool(&ctx->response, job.picker.save.restored);
    rb_jbuf_key(&ctx->response, "process_directory_restored", 1); rb_jbuf_bool(&ctx->response, cwd_restored);
    if (job.reviewed) {
        rb_jbuf_key(&ctx->response, "reviewed", 1); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "itinerary_edge_count", 1); rb_jbuf_uint(&ctx->response, job.edge_count);
        export_db_put_string(&ctx->response, "source_sha256", source_sha);
        export_db_put_string(&ctx->response, "target_path", target);
        export_db_put_string(&ctx->response, "retained_stage_path", *retained_path ? retained_path : NULL);
        if (dependencies) {
            rb_jbuf_key(&ctx->response, "document_count", 1); rb_jbuf_uint(&ctx->response, document_count);
            rb_jbuf_key(&ctx->response, "native_pid", 1); rb_jbuf_uint(&ctx->response, GetCurrentProcessId());
            rb_jbuf_key(&ctx->response, "movement_verified", 1); rb_jbuf_bool(&ctx->response, job.movement_verified);
            rb_jbuf_key(&ctx->response, "documents_preserved", 1); rb_jbuf_bool(&ctx->response, job.documents_preserved);
        }
    }
    end_ok_json(&ctx->response);
    return;

invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use the frozen Diamond fixture or reviewed=true with a bound worksheet, exact itinerary and adjacent fresh text output");
}
