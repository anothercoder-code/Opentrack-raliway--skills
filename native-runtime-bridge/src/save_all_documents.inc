/* The fixed Save All action in the owned original editing session. */
#define RB_SAVE_ALL_ITEMS 32u
#define RB_SAVE_ALL_TEXT (4u * RB_MAX_PATH_LEN)

typedef enum {
    RB_SAVE_ALL_WORKSHEET,
    RB_SAVE_ALL_DEPOT,
    RB_SAVE_ALL_CORRIDOR,
    RB_SAVE_ALL_FAMILY_COUNT
} RbSaveAllFamily;

typedef struct {
    const char *name;
    const char *doc_class;
    const WCHAR *suffix;
    const char *set_path;
    const char *save;
} RbSaveAllSpec;

static const RbSaveAllSpec g_save_all_spec[RB_SAVE_ALL_FAMILY_COUNT] = {
    {"worksheet", "OTDocument", L".opentrack", "setFileName:", "save:asGModel:"},
    {"depot", "OTEngineDocument", L".depot", "setFileName:", "fileSave:"},
    {"corridor", "OTCorridorDocument", L".otsimcor", "setDocFileName:", "saveDoc:asGModel:"}
};

typedef struct {
    RbSaveAllFamily family;
    unsigned index;
    Id doc, window, name;
    int window_number, dirty, needs_name, will_save, cancel, simulation_network;
    unsigned document_binding;
    char title[RB_SAVE_ALL_TEXT], path[RB_SAVE_ALL_TEXT], prior_sha[65], final_sha[65];
    WCHAR source[RB_MAX_PATH_LEN], target[RB_MAX_PATH_LEN];
    Id target_name;
    const char *status;
    int dirty_after, dirty_after_read;
} RbSaveAllEntry;

typedef struct {
    Id controller, upper_marker, simulation_marker;
    unsigned count, unsupported_corridors, simulation_networks;
    RbSaveAllEntry entries[RB_SAVE_ALL_ITEMS];
    char alert[192];
} RbSaveAllPlan;

typedef struct {
    Id controller, doc;
    unsigned index, token;
} RbSaveAllSimulationBinding;

static RbSaveAllSimulationBinding g_save_all_simulation_bindings[RB_SAVE_ALL_ITEMS];
static unsigned g_save_all_next_simulation_binding;

static const char *save_all_family_name(const RbSaveAllEntry *entry)
{
    return entry->simulation_network ? "simulation_network" : g_save_all_spec[entry->family].name;
}

static Id save_all_entry_title(const RbSaveAllEntry *entry)
{
    return entry->simulation_network ? SEND0(entry->doc, "documentName") : SEND0(entry->window, "title");
}

static void save_all_clear_simulation_bindings(void)
{
    unsigned i;
    for (i = 0; i < RB_SAVE_ALL_ITEMS; ++i) {
        RbSaveAllSimulationBinding *binding = &g_save_all_simulation_bindings[i];
        Id held = binding->doc;
        memset(binding, 0, sizeof(*binding));
        if (held) VOID0(held, "release");
    }
}

static void save_all_issue_simulation_bindings(RbSaveAllPlan *plan)
{
    unsigned i;
    save_all_clear_simulation_bindings();
    for (i = 0; i < plan->count; ++i) {
        RbSaveAllEntry *entry = &plan->entries[i];
        RbSaveAllSimulationBinding *binding;
        if (!entry->simulation_network || !entry->will_save) continue;
        binding = &g_save_all_simulation_bindings[entry->index];
        g_save_all_next_simulation_binding = g_save_all_next_simulation_binding >= 0x7ffffffeu ?
                                                  1u : g_save_all_next_simulation_binding + 1u;
        binding->controller = plan->controller;
        binding->doc = SEND0(entry->doc, "retain");
        binding->index = entry->index;
        binding->token = g_save_all_next_simulation_binding;
        entry->document_binding = binding->token;
    }
}

static int save_all_bind_simulation_row(const RbSaveAllPlan *plan, RbSaveAllEntry *entry, const RbJsonValue *row)
{
    const RbSaveAllSimulationBinding *binding = &g_save_all_simulation_bindings[entry->index];
    int token;
    if (!rb_json_as_int(rb_json_get(row, "document_binding"), &token) || token <= 0 ||
        binding->token != (unsigned)token || binding->controller != plan->controller ||
        binding->doc != entry->doc || binding->index != entry->index) return 0;
    entry->document_binding = binding->token;
    return 1;
}

static int save_all_simulation_idle(void)
{
    Id sim = active_simulation();
    int state = sim ? observe_state(sim) : 0;
    return state == 0 || state == 3;
}

static int save_all_simulation_needs_name(const RbSaveAllPlan *plan, Id name)
{
    /* Stock OTSimDocument.saveDoc tests the localized last component
     * case-sensitively. Corridor documents perform a different test. */
    return CHAR1(SEND0(name, "lastPathComponent"), "hasPrefix:", plan->simulation_marker);
}

static int save_all_dirty(const RbSaveAllEntry *entry)
{
    return entry->family == RB_SAVE_ALL_DEPOT ? CHAR0(entry->window, "isDocumentEdited") != 0 :
                                               CHAR0(entry->doc, "isDirty") != 0;
}

static Id save_all_list(Id controller, RbSaveAllFamily family)
{
    switch (family) {
    case RB_SAVE_ALL_WORKSHEET:
        return SEND0(g_lookup("OTDocument"), "documentList");
    case RB_SAVE_ALL_DEPOT:
        return SEND0(SEND0(controller, "engineController"), "engineDocuments");
    case RB_SAVE_ALL_CORRIDOR:
        return SEND0(SEND0(controller, "oTTTimeTableController"), "documents");
    default:
        return NULL;
    }
}

static int save_all_has_marker(const RbSaveAllPlan *plan, RbSaveAllFamily family, Id path, Id title)
{
    Id value;
    if (family == RB_SAVE_ALL_DEPOT) {
        if (!path || !UINT0(path, "length")) return 1;
        /* Case-insensitive, anywhere in the original absolute name. A
         * string split avoids the old NSRange return ABI. */
        value = SEND0(path, "uppercaseString");
        return UINT0(SEND1(value, "componentsSeparatedByString:", plan->upper_marker), "count") > 1u;
    }
    value = family == RB_SAVE_ALL_WORKSHEET ? title : SEND0(path, "lastPathComponent");
    return value && CHAR1(SEND0(value, "uppercaseString"), "hasPrefix:", plan->upper_marker);
}

static int save_all_read_path(Id name, char *out, size_t cap)
{
    const char *ansi = name ? CSTR0(name) : NULL;
    if (!ansi || !*ansi) { out[0] = '\0'; return 1; }
    ansi_to_utf8_safe(ansi, out, cap);
    return *out != '\0';
}

static int save_all_existing_digest(const WCHAR *path, char sha[65])
{
    BY_HANDLE_FILE_INFORMATION info;
    HANDLE file;
    int ok;
    if (!live_plain_path(path, 1)) return 0;
    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    ok = GetFileInformationByHandle(file, &info) &&
         !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
         info.nNumberOfLinks == 1 && live_regular_digest(path, sha);
    CloseHandle(file);
    return ok;
}

static int save_all_snapshot(RbSaveAllPlan *plan)
{
    RbSaveAllFamily family;
    Id bundle = SEND0(g_lookup("NSBundle"), "mainBundle"), marker;
    Class simulation_class = g_lookup("OTSimDocument");
    plan->controller = get_controller();
    if (!plan->controller || !bundle) return 0;
    marker = SEND3(bundle, "localizedStringForKey:value:table:",
                         make_nsstring_ansi("Untitled"), make_nsstring_ansi("Untitled"), NULL);
    plan->upper_marker = SEND0(marker, "uppercaseString");
    if (!UINT0(plan->upper_marker, "length")) return 0;
    for (family = RB_SAVE_ALL_WORKSHEET; family < RB_SAVE_ALL_FAMILY_COUNT; ++family) {
        const RbSaveAllSpec *spec = &g_save_all_spec[family];
        Class cls = g_lookup(spec->doc_class);
        Id list = save_all_list(plan->controller, family);
        unsigned index, count = UINT0(list, "count");
        if (!cls || count > RB_SAVE_ALL_ITEMS) return 0;
        for (index = 0; index < count; ++index) {
            Id doc = AT(list, index), title;
            RbSaveAllEntry *entry;
            char ansi[RB_MAX_PATH_LEN], error[80];
            int simulation_network = family == RB_SAVE_ALL_CORRIDOR && observe_exact_class(doc, simulation_class);
            if (!observe_exact_class(doc, cls) && !simulation_network) {
                if (family == RB_SAVE_ALL_CORRIDOR) ++plan->unsupported_corridors;
                continue;
            }
            if (simulation_network && !plan->simulation_marker) {
                plan->simulation_marker = SEND3(bundle, "localizedStringForKey:value:table:",
                                              make_nsstring_ansi("Untitled"), make_nsstring_ansi(""), NULL);
                if (!UINT0(plan->simulation_marker, "length")) return 0;
            }
            if (plan->count >= RB_SAVE_ALL_ITEMS) return 0;
            entry = &plan->entries[plan->count++];
            entry->family = family;
            entry->index = index;
            entry->doc = doc;
            entry->simulation_network = simulation_network;
            entry->window = SEND0(doc, "docWindow");
            if (simulation_network) {
                if (entry->window) return 0;
                ++plan->simulation_networks;
            } else {
                entry->window_number = INT0(entry->window, "windowNumber");
            }
            entry->name = SEND0(doc, "docFileName");
            title = save_all_entry_title(entry);
            if (!save_all_read_path(title, entry->title, sizeof(entry->title)) ||
                !save_all_read_path(entry->name, entry->path, sizeof(entry->path))) return 0;
            entry->dirty = save_all_dirty(entry);
            if (family == RB_SAVE_ALL_DEPOT &&
                !CHAR1(plan->upper_marker, "respondsToSelector:", SEL("componentsSeparatedByString:"))) return 0;
            entry->needs_name = simulation_network ? save_all_simulation_needs_name(plan, entry->name) :
                                                     save_all_has_marker(plan, family, entry->name, title);
            entry->will_save = entry->dirty;
            if (*entry->path &&
                rb_policy_utf8_to_wide_and_ansi(entry->path, entry->source, RB_MAX_PATH_LEN,
                                               ansi, sizeof(ansi), error, sizeof(error))) {
                save_all_existing_digest(entry->source, entry->prior_sha);
            } else {
                entry->source[0] = 0;
            }
        }
    }
    return 1;
}

static int save_all_entry_open(const RbSaveAllPlan *plan, const RbSaveAllEntry *entry)
{
    unsigned i, count;
    Id list;
    if (entry->family != RB_SAVE_ALL_DEPOT) {
        list = save_all_list(plan->controller, entry->family);
        return entry->index < UINT0(list, "count") && AT(list, entry->index) == entry->doc;
    }

    /* engineDocuments filters on isDocumentEdited. A successful save removes
     * that item and shifts the array, while its native window stays live. */
    list = SEND0(SEND0(g_lookup("NSApplication"), "sharedApplication"), "windows");
    count = UINT0(list, "count");
    for (i = 0; i < count; ++i) {
        Id window = AT(list, i);
        if (window == entry->window) {
            Id view = SEND0(window, "delegate");
            Class cls = g_lookup("OTEngineDocView");
            return cls && view && CHAR1(view, "isKindOfClass:", cls) && SEND0(view, "document") == entry->doc;
        }
    }
    return 0;
}

static int save_all_entry_match(const RbSaveAllPlan *plan, const RbSaveAllEntry *entry)
{
    char value[RB_SAVE_ALL_TEXT];
    Id name;
    if (!save_all_entry_open(plan, entry)) return 0;
    name = SEND0(entry->doc, "docFileName");
    return
           SEND0(entry->doc, "docWindow") == entry->window &&
           (entry->simulation_network || INT0(entry->window, "windowNumber") == entry->window_number) &&
           save_all_dirty(entry) == entry->dirty &&
           save_all_read_path(save_all_entry_title(entry), value, sizeof(value)) && !strcmp(value, entry->title) &&
           save_all_read_path(name, value, sizeof(value)) && !strcmp(value, entry->path);
}

static int save_all_validate_row(const RbSaveAllPlan *plan, RbSaveAllEntry *entry, const RbJsonValue *row)
{
    const char *known_family = save_all_family_name(entry);
    const WCHAR *suffix = entry->simulation_network ? L".otsimnet" : g_save_all_spec[entry->family].suffix;
    const char *save_decision = entry->simulation_network ? "save_individually" : "save";
    const char *family = rb_json_as_string(rb_json_get(row, "family"));
    const char *title = rb_json_as_string(rb_json_get(row, "expected_title"));
    const char *path = rb_json_as_string(rb_json_get(row, "expected_path"));
    const char *decision = rb_json_as_string(rb_json_get(row, "decision"));
    const char *sha = rb_json_as_string(rb_json_get(row, "source_sha256"));
    const char *target = rb_json_as_string(rb_json_get(row, "target_path"));
    char ansi[RB_MAX_PATH_LEN], error[96];
    unsigned identity_fields = entry->simulation_network ? 8u : 7u;
    int index, dirty, window_number;
    if (!row || row->type != RB_JSON_OBJECT || !family || strcmp(family, known_family) ||
        !rb_json_as_int(rb_json_get(row, "index"), &index) || index < 0 || (unsigned)index != entry->index ||
        !title || strcmp(title, entry->title) || !path || strcmp(path, entry->path) ||
        !rb_json_as_int(rb_json_get(row, "window_number"), &window_number) ||
        window_number != entry->window_number || (!entry->simulation_network && !entry->window) ||
        !rb_json_as_bool(rb_json_get(row, "expected_dirty"), &dirty) || dirty != entry->dirty || !decision ||
        (entry->simulation_network && !save_all_bind_simulation_row(plan, entry, row))) return 0;

    if (!strcmp(decision, "cancel")) {
        if ((!entry->simulation_network && !entry->needs_name) || row->count != identity_fields) return 0;
        entry->cancel = 1;
        return 1;
    }
    if (strcmp(decision, save_decision) || row->count != identity_fields + 1u ||
        (entry->simulation_network && !save_all_simulation_idle())) return 0;
    if (entry->needs_name) {
        /* Windowless simulation networks have an exact retained object and
         * controller index; other unnamed documents require a live window. */
        if ((!entry->simulation_network && entry->window_number <= 0) || !target ||
            !rb_policy_validate_fresh_save_path(&g_policy, target, entry->target, RB_MAX_PATH_LEN,
                                                ansi, sizeof(ansi), error, sizeof(error)) ||
            !worksheet_file_suffix(entry->target, suffix) ||
            !live_plain_path(entry->target, 0)) return 0;
        entry->target_name = make_nsstring_ansi(ansi);
        if (!entry->target_name) return 0;
        /* Worksheet save:asGModel: does not make a second Untitled decision.
         * Depot and corridor save methods do, so reject a target that would
         * send either method into an unreviewed modal panel. */
        if (entry->simulation_network) {
            return CHAR1(SEND0(entry->target_name, "pathExtension"), "isEqualToString:", make_nsstring_ansi("otsimnet")) &&
                   !save_all_simulation_needs_name(plan, entry->target_name);
        }
        return entry->family == RB_SAVE_ALL_WORKSHEET ||
               !save_all_has_marker(plan, entry->family, entry->target_name, NULL);
    }

    if (!valid_sha256_text(sha) || !worksheet_file_suffix(entry->source, suffix) ||
        strcmp(sha, entry->prior_sha) ||
        (entry->simulation_network &&
         !CHAR1(SEND0(entry->name, "pathExtension"), "isEqualToString:", make_nsstring_ansi("otsimnet")))) return 0;
    if (entry->family == RB_SAVE_ALL_WORKSHEET) {
        RbDocSlot *slot = rb_policy_find_doc_by_ptr(&g_policy, entry->doc);
        if (slot && _wcsicmp(slot->source_path, entry->source)) return 0;
    }
    wcsncpy_s(entry->target, RB_MAX_PATH_LEN, entry->source, _TRUNCATE);
    return 1;
}

static int save_all_unique_targets(const RbSaveAllPlan *plan)
{
    unsigned i, j;
    for (i = 0; i < plan->count; ++i) {
        const RbSaveAllEntry *entry = &plan->entries[i];
        if (!entry->target[0]) continue;
        for (j = 0; j < plan->count; ++j) {
            const RbSaveAllEntry *other = &plan->entries[j];
            if (i != j && ((other->source[0] && !_wcsicmp(other->source, entry->target)) ||
                           (other->target[0] && !_wcsicmp(other->target, entry->target)))) return 0;
        }
    }
    return 1;
}

typedef struct {
    RbSaveAllPlan *plan;
    RbSaveAllEntry *entry;
    int succeeded;
} RbSaveAllNative;

static Id save_all_archive_bytes(Id root)
{
    Class archiver = g_lookup("NSArchiver");
    Id bytes;
    unsigned length;
    if (!root || !archiver || !CHAR1(archiver, "respondsToSelector:", SEL("archivedDataWithRootObject:"))) return NULL;
    bytes = SEND1(archiver, "archivedDataWithRootObject:", root);
    length = UINT0(bytes, "length");
    return length && length <= RB_LIVE_ARCHIVE_MAX ? bytes : NULL;
}

static int save_all_file_matches_bytes(HANDLE file, Id expected)
{
    BYTE buffer[8192];
    DWORD length = (DWORD)UINT0(expected, "length"), offset = 0;
    LARGE_INTEGER size;
    const BYTE *bytes = ((const BYTE *(__cdecl *)(Id, Sel))g_objc_send)(expected, SEL("bytes"));
    if (!bytes || !length || length > RB_LIVE_ARCHIVE_MAX ||
        !GetFileSizeEx(file, &size) || size.QuadPart != length) return 0;
    while (offset < length) {
        DWORD got = 0, remaining = length - offset;
        DWORD take = remaining < sizeof(buffer) ? remaining : (DWORD)sizeof(buffer);
        if (!ReadFile(file, buffer, take, &got, NULL) || got != take ||
            memcmp(buffer, bytes + offset, take)) return 0;
        offset += got;
    }
    return 1;
}

static int save_all_output_matches(RbSaveAllEntry *entry, Id expected)
{
    Id name = SEND0(entry->doc, "docFileName");
    char actual[RB_SAVE_ALL_TEXT], ansi[RB_MAX_PATH_LEN], error[80];
    WCHAR path[RB_MAX_PATH_LEN];
    HANDLE guard;
    int matches = 0;
    if (!expected || !save_all_read_path(name, actual, sizeof(actual)) ||
        !rb_policy_utf8_to_wide_and_ansi(actual, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        _wcsicmp(path, entry->target) || !live_plain_path(entry->target, 1)) return 0;
    guard = CreateFileW(entry->target, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                        FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (guard == INVALID_HANDLE_VALUE) return 0;
    __try {
        matches = save_all_existing_digest(entry->target, entry->final_sha) &&
                  save_all_file_matches_bytes(guard, expected);
    } __finally {
        CloseHandle(guard);
    }
    return matches;
}

static void save_all_native(void *raw)
{
    RbSaveAllNative *call = (RbSaveAllNative *)raw;
    RbSaveAllEntry *entry = call->entry;
    const RbSaveAllSpec *spec = &g_save_all_spec[entry->family];
    Id depot_bytes = NULL;
    int ok;
    if (entry->family == RB_SAVE_ALL_DEPOT) {
        Ivar *ivar = g_get_ivar(g_lookup("OTEngineDocument"), "anEngineList");
        Id root = NULL;
        if (ivar) memcpy(&root, (const BYTE *)entry->doc + ivar->offset, sizeof(root));
        /* fileSave: can return the document even when archiveRootObject fails.
         * Compare the bytes written by stock with stock's in-memory encoding
         * of the engine list, before its post-save interpolation refresh. */
        depot_bytes = save_all_archive_bytes(root);
        if (!depot_bytes) return;
    }
    if (entry->simulation_network) {
        if (!save_all_simulation_idle()) return;
        if (entry->target_name) VOID1(entry->doc, "setDocFileName:", entry->target_name);
        ok = CHAR0(entry->doc, "saveDoc") != 0;
        if (ok && !g_alert_triggered && save_all_entry_open(call->plan, entry) &&
            !save_all_dirty(entry) && save_all_existing_digest(entry->target, entry->final_sha)) {
            ok = save_all_output_matches(entry, save_all_archive_bytes(entry->doc));
        } else {
            ok = 0;
        }
        call->succeeded = ok && !g_alert_triggered;
        return;
    }
    if (entry->target_name) VOID1(entry->doc, spec->set_path, entry->target_name);
    if (entry->family == RB_SAVE_ALL_DEPOT) {
        ok = SEND1(entry->doc, spec->save, call->plan->controller) == entry->doc;
    } else {
        ok = ((signed char (__cdecl *)(Id, Sel, signed char, signed char))g_objc_send)(
            entry->doc, SEL(spec->save), 0, 0) != 0;
    }
    if (ok && !g_alert_triggered && depot_bytes) ok = save_all_output_matches(entry, depot_bytes);
    call->succeeded = ok && !g_alert_triggered;
}

static void save_all_check_after(RbSaveAllNative *call)
{
    RbSaveAllEntry *entry = call->entry;
    Id name;
    char actual[RB_SAVE_ALL_TEXT], ansi[RB_MAX_PATH_LEN], error[80], observed_sha[65];
    WCHAR path[RB_MAX_PATH_LEN];
    if (!save_all_entry_open(call->plan, entry) || SEND0(entry->doc, "docWindow") != entry->window) {
        call->succeeded = 0;
        return;
    }
    name = SEND0(entry->doc, "docFileName");
    entry->dirty_after = save_all_dirty(entry);
    entry->dirty_after_read = 1;
    if (!call->succeeded || entry->dirty_after ||
        !save_all_read_path(name, actual, sizeof(actual)) ||
        !rb_policy_utf8_to_wide_and_ansi(actual, path, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error)) ||
        _wcsicmp(path, entry->target) || !save_all_existing_digest(entry->target, observed_sha) ||
        (*entry->final_sha && strcmp(entry->final_sha, observed_sha))) {
        call->succeeded = 0;
        return;
    }
    strcpy_s(entry->final_sha, sizeof(entry->final_sha), observed_sha);
}

static int save_all_save_entry(RbSaveAllPlan *plan, RbSaveAllEntry *entry)
{
    RbSaveAllNative call;
    int invocation = -1;
    char current[65] = {0};
    if (!save_all_entry_match(plan, entry)) return 0;
    if (entry->needs_name) {
        if (!live_plain_path(entry->target, 0) || GetFileAttributesW(entry->target) != INVALID_FILE_ATTRIBUTES ||
            GetLastError() != ERROR_FILE_NOT_FOUND) return 0;
    } else if (!save_all_existing_digest(entry->target, current) || strcmp(current, entry->prior_sha)) {
        return 0;
    }
    call.plan = plan;
    call.entry = entry;
    call.succeeded = 0;
    __try {
        invocation = rb_exception_invoke(save_all_native, &call, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        invocation = -1;
    }
    if (g_alert_triggered) {
        strncpy_s(plan->alert, sizeof(plan->alert), g_alert_summary, _TRUNCATE);
        /* The fixed save action reports this alert along with earlier
         * successful writes. The bridge alert counter remains incremented. */
        g_alert_triggered = 0;
        call.succeeded = 0;
    }
    if (invocation != 1) call.succeeded = 0;
    save_all_check_after(&call);
    if (!call.succeeded) {
        (void)live_regular_digest(entry->target, entry->final_sha);
        /* A failed first-name simulation save can restore its name if the
         * approved target is absent. Keep any output for reconciliation. */
        if (entry->simulation_network && entry->target_name && entry->name && entry->dirty_after_read &&
            CHAR1(SEND0(entry->doc, "docFileName"), "isEqualToString:", entry->target_name) &&
            GetFileAttributesW(entry->target) == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) {
            VOID1(entry->doc, "setDocFileName:", entry->name);
        }
        /* Preserve edited data when a native return could not be verified. */
        if ((entry->family == RB_SAVE_ALL_DEPOT || entry->simulation_network) &&
            entry->dirty_after_read && entry->dirty && !entry->dirty_after) {
            VOID_CHAR(entry->doc, "setDirty:", 1);
            entry->dirty_after = save_all_dirty(entry);
        }
    }
    if (entry->family == RB_SAVE_ALL_WORKSHEET && entry->dirty_after_read && entry->target_name &&
        CHAR1(SEND0(entry->doc, "docFileName"), "isEqualToString:", entry->target_name)) {
        RbDocSlot *slot = rb_policy_find_doc_by_ptr(&g_policy, entry->doc);
        if (slot) wcsncpy_s(slot->source_path, RB_MAX_PATH_LEN, entry->target, _TRUNCATE);
    }
    return call.succeeded;
}

static void save_all_receipt(RbExecCtx *ctx, const RbSaveAllPlan *plan, int commit, int complete)
{
    unsigned i;
    RbJsonBuf *out = &ctx->response;
    begin_ok_json(out, ctx->id_val);
    rb_jbuf_key(out, "action", 0); rb_jbuf_str(out, commit ? "save" : "inspect");
    rb_jbuf_key(out, "complete", 1); rb_jbuf_bool(out, complete);
    rb_jbuf_key(out, "unsupported_corridor_entries", 1); rb_jbuf_uint(out, plan->unsupported_corridors);
    rb_jbuf_key(out, "simulation_network_entries", 1); rb_jbuf_uint(out, plan->simulation_networks);
    rb_jbuf_key(out, "native_alert", 1);
    if (*plan->alert) rb_jbuf_str(out, plan->alert); else rb_jbuf_null(out);
    rb_jbuf_key(out, "documents", 1); rb_jbuf_char(out, '[');
    for (i = 0; i < plan->count; ++i) {
        const RbSaveAllEntry *entry = &plan->entries[i];
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "family", 0); rb_jbuf_str(out, save_all_family_name(entry));
        if (entry->simulation_network) {
            rb_jbuf_key(out, "requires_individual_save", 1); rb_jbuf_bool(out, 1);
            rb_jbuf_key(out, "document_binding", 1);
            if (entry->document_binding) rb_jbuf_uint(out, entry->document_binding); else rb_jbuf_null(out);
        }
        rb_jbuf_key(out, "index", 1); rb_jbuf_uint(out, entry->index);
        rb_jbuf_key(out, "expected_title", 1); rb_jbuf_str(out, entry->title);
        rb_jbuf_key(out, "expected_path", 1); rb_jbuf_str(out, entry->path);
        rb_jbuf_key(out, "window_number", 1); rb_jbuf_int(out, entry->window_number);
        rb_jbuf_key(out, "expected_dirty", 1); rb_jbuf_bool(out, entry->dirty);
        rb_jbuf_key(out, "requires_name", 1); rb_jbuf_bool(out, entry->needs_name);
        rb_jbuf_key(out, "will_save", 1); rb_jbuf_bool(out, entry->will_save);
        rb_jbuf_key(out, "source_sha256", 1);
        if (*entry->prior_sha) rb_jbuf_str(out, entry->prior_sha); else rb_jbuf_null(out);
        if (commit) {
            char current[RB_SAVE_ALL_TEXT];
            rb_jbuf_key(out, "status", 1); rb_jbuf_str(out, entry->status);
            rb_jbuf_key(out, "current_path", 1);
            if (entry->dirty_after_read && save_all_read_path(SEND0(entry->doc, "docFileName"), current, sizeof(current))) {
                rb_jbuf_str(out, current);
            } else {
                rb_jbuf_null(out);
            }
            rb_jbuf_key(out, "output_sha256", 1);
            if (*entry->final_sha) rb_jbuf_str(out, entry->final_sha); else rb_jbuf_null(out);
            rb_jbuf_key(out, "dirty_after", 1);
            if (entry->dirty_after_read) rb_jbuf_bool(out, entry->dirty_after); else rb_jbuf_null(out);
        }
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
    end_ok_json(out);
}

static void save_all_run(RbExecCtx *ctx, RbSaveAllPlan *plan, int commit, const RbJsonValue *rows)
{
    unsigned i, row = 0;
    int complete = 1;
    if (!save_all_snapshot(plan)) {
        write_error_json(&ctx->response, ctx->id_val, "SAVE_ALL_UNAVAILABLE",
                         "The owned original editing session could not supply a bounded document inventory");
        return;
    }
    if (!commit) {
        save_all_issue_simulation_bindings(plan);
        save_all_receipt(ctx, plan, 0, plan->unsupported_corridors == 0);
        return;
    }
    if (plan->unsupported_corridors || !CHAR0(plan->controller, "versionAllowsSaving")) {
        write_error_json(&ctx->response, ctx->id_val, "SAVE_ALL_UNAVAILABLE",
                         "The original session cannot save or has unsupported corridor entries");
        return;
    }
    /* Validate every actionable entry and target before the first stock save. */
    for (i = 0; i < plan->count; ++i) {
        RbSaveAllEntry *entry = &plan->entries[i];
        if (!entry->will_save) continue;
        if (row >= rows->count || !save_all_validate_row(plan, entry, rows->items[row++])) goto stale;
    }
    if (row != rows->count || !save_all_unique_targets(plan)) goto stale;
    for (i = 0; i < plan->count; ++i) {
        RbSaveAllEntry *entry = &plan->entries[i];
        if (!complete && entry->will_save && !entry->cancel) {
            entry->status = "skipped_after_failure";
        } else if (!entry->will_save || entry->cancel) {
            if (save_all_entry_match(plan, entry)) {
                entry->status = entry->cancel ? "cancelled" : "clean";
                entry->dirty_after = entry->dirty;
                entry->dirty_after_read = 1;
            } else {
                entry->status = "state_changed";
                complete = 0;
            }
        } else if (save_all_save_entry(plan, entry)) {
            entry->status = "saved";
        } else {
            entry->status = "save_unverified";
            complete = 0;
        }
    }
    save_all_receipt(ctx, plan, 1, complete);
    save_all_clear_simulation_bindings();
    return;
stale:
    write_error_json(&ctx->response, ctx->id_val, "SAVE_ALL_PLAN_MISMATCH",
                     "Supply the complete inspected list of actionable documents in native order, with exact identities and approved save paths or digests");
}

typedef struct {
    RbExecCtx *ctx;
    RbSaveAllPlan *plan;
    int commit;
    const RbJsonValue *rows;
} RbSaveAllRun;

static void save_all_dispatch(void *raw)
{
    RbSaveAllRun *run = (RbSaveAllRun *)raw;
    save_all_run(run->ctx, run->plan, run->commit, run->rows);
}

static void handle_save_all_documents(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *rows = rb_json_get(ctx->params, "documents");
    int commit = action && !strcmp(action, "save");
    RbSaveAllRun run;
    int invocation = -1;
    if (!ctx->params || !action ||
        (commit ? (ctx->params->count != 2u || !rows || rows->type != RB_JSON_ARRAY ||
                   rows->count > RB_SAVE_ALL_ITEMS) :
                  (strcmp(action, "inspect") || ctx->params->count != 1u))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "Use inspect or save with an explicit ordered documents array");
        return;
    }
    run.ctx = ctx;
    run.commit = commit;
    run.rows = rows;
    run.plan = (RbSaveAllPlan *)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*run.plan));
    if (!run.plan) {
        write_error_json(&ctx->response, ctx->id_val, "SAVE_ALL_UNAVAILABLE", "Document inventory allocation failed");
        return;
    }
    __try {
        invocation = rb_exception_invoke(save_all_dispatch, &run, NULL);
    } __finally {
        HeapFree(GetProcessHeap(), 0, run.plan);
    }
    if (invocation != 1) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "SAVE_ALL_READBACK_FAILED",
                         "The original document inventory or save batch could not be verified; inspect before retrying");
    }
}
