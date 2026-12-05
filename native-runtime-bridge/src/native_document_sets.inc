/* Windows original Document > Document Sets in the owned editing session. */
#define RB_DOCSET_MAX_ROWS 1024u
#define RB_DOCSET_MAX_WINDOWS (2u * RB_MAX_DOCS)
#define RB_DOCSET_MAX_MEMBERS RB_MAX_DOCS
#define RB_DOCSET_DELIMITER "_$#$_"

static void handle_document_set_open_fixture(RbExecCtx *ctx);
static void handle_document_set_persist_fixture(RbExecCtx *ctx, int read_only);

typedef enum {
    RB_DOCSET_INFRASTRUCTURE = 1,
    RB_DOCSET_CORRIDOR,
    RB_DOCSET_SIMULATION
} RbDocSetFileType;

typedef struct {
    Id doc;
    Id window;
    Id path;
    int dirty;
    int minimized;
    int type;
} RbDocSetWindow;

typedef struct {
    unsigned count;
    RbDocSetWindow rows[RB_DOCSET_MAX_WINDOWS];
} RbDocSetWindows;

typedef struct {
    Id app;
    Id timetable;
    Id rows;
    Id open_menu;
    Id delete_menu;
    Id defaults;
    Id key;
    Id blank;
    Class item_class;
    const Ivar *last_name;
} RbDocSetSession;

typedef struct {
    Id item;
    Id reused;
    const char *sha256;
    int type;
} RbDocSetMember;

static Id document_set_outlet(Id app, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTController"), name);
    Id result = NULL;
    if (ivar) memcpy(&result, (BYTE *)app + ivar->offset, sizeof(result));
    return result;
}

static int document_set_session(RbDocSetSession *session)
{
    session->app = get_controller();
    /* Stock awakeFromNib creates both Document Sets submenus only after its
     * registration check succeeds, even when the saved array is empty. */
    if (!observe_exact_class(session->app, g_lookup("OTController")) ||
        !CHAR0(session->app, "isLicensed")) return 0;
    session->timetable = SEND0(session->app, "oTTTimeTableController");
    session->rows = document_set_outlet(session->app, "arrayOfDocumentsSetItems");
    session->open_menu = document_set_outlet(session->app, "documentSetOpenMenu");
    session->delete_menu = document_set_outlet(session->app, "documentSetDeleteMenu");
    session->last_name = g_get_ivar(g_lookup("OTController"), "lastOpenedDocumentSetName");
    session->item_class = g_lookup("OTDocumentSetItem");
    session->defaults = SEND0(g_lookup("NSUserDefaults"), "standardUserDefaults");
    session->key = make_nsstring_ansi("OT_DocumentSetArray");
    session->blank = make_nsstring_ansi("");
    return session->timetable && session->rows && session->open_menu && session->delete_menu &&
           session->last_name && session->item_class && session->defaults && session->key &&
           session->blank && UINT0(session->rows, "count") <= RB_DOCSET_MAX_ROWS;
}

static int document_set_name_ansi(const char *name, char result[RB_MAX_NAME_LEN + 1])
{
    const unsigned char *byte;
    if (!utf8_to_ansi_text(name, result, RB_MAX_NAME_LEN + 1) || !result[0] ||
        strstr(result, RB_DOCSET_DELIMITER)) return 0;
    for (byte = (const unsigned char *)result; *byte; ++byte)
        if (*byte < 0x20u || *byte == 0x7fu) return 0;
    return 1;
}

static int document_set_last_name(const RbDocSetSession *session, Id name)
{
    Id copy = SEND0(name, "copy");
    if (!copy) return 0;
    /* The original confirmation and named Open callbacks store a copy here. */
    memcpy((BYTE *)session->app + session->last_name->offset, &copy, sizeof(copy));
    return 1;
}

static int document_set_serialized_row_matches(Id item, Id raw)
{
    const char *name = CSTR0(SEND0(item, "name")), *path = CSTR0(SEND0(item, "documentName"));
    const char *value = CSTR0(raw);
    const size_t delimiter = sizeof(RB_DOCSET_DELIMITER) - 1u;
    size_t name_size, path_size;
    if (!name || !*name || !path || !*path || !value ||
        strstr(name, RB_DOCSET_DELIMITER) || strstr(path, RB_DOCSET_DELIMITER)) return 0;
    name_size = strlen(name);
    path_size = strlen(path);
    if (strlen(value) != name_size + path_size + 2u * delimiter + 1u) return 0;
    if (memcmp(value, name, name_size)) return 0;
    value += name_size;
    if (memcmp(value, RB_DOCSET_DELIMITER, delimiter)) return 0;
    value += delimiter;
    if (memcmp(value, path, path_size)) return 0;
    value += path_size;
    return !memcmp(value, RB_DOCSET_DELIMITER, delimiter) &&
           value[delimiter] == (CHAR0(item, "open") ? '1' : '0');
}

static int document_set_catalog_matches_defaults(const RbDocSetSession *session)
{
    Id raw = SEND1(session->defaults, "objectForKey:", session->key);
    Class string_class = g_lookup("NSString");
    unsigned char seen[RB_DOCSET_MAX_ROWS] = {0};
    unsigned i, j, count = UINT0(session->rows, "count");
    if (!string_class || count > RB_DOCSET_MAX_ROWS ||
        (raw && !CHAR1(raw, "isKindOfClass:", g_lookup("NSArray"))) ||
        (raw ? UINT0(raw, "count") : 0u) != count)
        return 0;
    for (i = 0; i < count; ++i) {
        Id value = AT(raw, i);
        if (!value || !CHAR1(value, "isKindOfClass:", string_class) ||
            !observe_exact_class(AT(session->rows, i), session->item_class)) return 0;
    }
    /* Startup sorts the in-memory items by name. Compare the persisted
     * population and multiplicities without forcing the startup order. */
    for (i = 0; i < count; ++i) {
        Id item = AT(session->rows, i);
        for (j = 0; j < count; ++j) {
            if (!seen[j] && document_set_serialized_row_matches(item, AT(raw, j))) break;
        }
        if (j == count) return 0;
        seen[j] = 1;
    }
    return 1;
}

static int document_set_named(Id item, Id name)
{
    return CHAR1(SEND0(item, "name"), "isEqualToString:", name) != 0;
}

static unsigned document_set_group_count(Id rows, Id name)
{
    unsigned i, count = 0;
    for (i = 0; i < UINT0(rows, "count"); ++i)
        if (document_set_named(AT(rows, i), name)) ++count;
    return count;
}

static int document_set_menus_match(const RbDocSetSession *session, Id name, int present)
{
    return (SEND1(session->open_menu, "itemWithTitle:", name) != NULL) == present &&
           (SEND1(session->delete_menu, "itemWithTitle:", name) != NULL) == present;
}

static int document_set_untouched_rows_match(Id before, Id after, Id changed)
{
    unsigned i, j = 0, after_count = UINT0(after, "count");
    for (i = 0; i < UINT0(before, "count"); ++i) {
        Id item = AT(before, i);
        if (changed && document_set_named(item, changed)) continue;
        while (changed && j < after_count && document_set_named(AT(after, j), changed)) ++j;
        if (j == after_count || item != AT(after, j++)) return 0;
    }
    while (changed && j < after_count && document_set_named(AT(after, j), changed)) ++j;
    return j == after_count;
}

static void document_set_remove_menu_items(const RbDocSetSession *session, Id name)
{
    Id item = SEND1(session->open_menu, "itemWithTitle:", name);
    if (item) VOID1(session->open_menu, "removeItem:", item);
    item = SEND1(session->delete_menu, "itemWithTitle:", name);
    if (item) VOID1(session->delete_menu, "removeItem:", item);
}

static void document_set_add_menu_item(Id menu, Id name, const char *selector, Id blank)
{
    ((Id (__cdecl *)(Id, Sel, Id, Sel, Id))g_objc_send)(
        menu, SEL("addItemWithTitle:action:keyEquivalent:"), name, SEL(selector), blank);
}

static int document_set_collect_array(Id array, RbDocSetWindows *windows, int infrastructure)
{
    Class doc_class = g_lookup("OTDocument");
    Class corridor_class = g_lookup("OTCorridorDocument"), simulation_class = g_lookup("OTSimDocument");
    unsigned i, count = array ? UINT0(array, "count") : 0u;
    if (count > RB_DOCSET_MAX_WINDOWS - windows->count) return 0;
    for (i = 0; i < count; ++i) {
        RbDocSetWindow *row = &windows->rows[windows->count];
        row->doc = AT(array, i);
        if (infrastructure && observe_exact_class(row->doc, doc_class)) {
            row->type = RB_DOCSET_INFRASTRUCTURE;
        } else if (!infrastructure && observe_exact_class(row->doc, corridor_class)) {
            row->type = RB_DOCSET_CORRIDOR;
        } else if (!infrastructure && observe_exact_class(row->doc, simulation_class)) {
            row->type = RB_DOCSET_SIMULATION;
        } else {
            return 0;
        }
        row->path = SEND0(SEND0(SEND0(row->doc, "docFileName"), "retain"), "autorelease");
        row->window = SEND0(row->doc, "docWindow");
        row->dirty = CHAR0(row->doc, "isDirty") != 0;
        row->minimized = row->window && CHAR0(row->window, "isMiniaturized") != 0;
        ++windows->count;
    }
    return 1;
}

static int document_set_collect_windows(const RbDocSetSession *session, RbDocSetWindows *windows)
{
    windows->count = 0;
    return document_set_collect_array(SEND0(g_lookup("OTDocument"), "documentList"), windows, 1) &&
           document_set_collect_array(SEND0(session->timetable, "documents"), windows, 0);
}

static int document_set_wide_path(Id path, WCHAR wide[RB_MAX_PATH_LEN])
{
    char utf8[RB_MAX_PATH_LEN], ansi[RB_MAX_PATH_LEN], error[160];
    read_nsstring_utf8(path, utf8, sizeof(utf8));
    return rb_policy_utf8_to_wide_and_ansi(utf8, wide, RB_MAX_PATH_LEN, ansi, sizeof(ansi), error, sizeof(error));
}

static int document_set_path_type(const WCHAR *path)
{
    const WCHAR *suffix = wcsrchr(path, L'.');
    if (!suffix) return 0;
    /* The stock controller compares exact, case-sensitive extensions. */
    if (!wcscmp(suffix, L".opentrack")) return RB_DOCSET_INFRASTRUCTURE;
    if (!wcscmp(suffix, L".otsimcor") || !wcscmp(suffix, L".otsimcorgmodel")) return RB_DOCSET_CORRIDOR;
    if (!wcscmp(suffix, L".otsimnet") || !wcscmp(suffix, L".otsimnetgmodel")) return RB_DOCSET_SIMULATION;
    return 0;
}

static int document_set_same_stem(const WCHAR *left, const WCHAR *right)
{
    const WCHAR *lf = wcsrchr(left, L'\\'), *rf = wcsrchr(right, L'\\');
    const WCHAR *le, *re;
    if (!lf || !rf) return 0;
    ++lf;
    ++rf;
    le = wcsrchr(lf, L'.');
    re = wcsrchr(rf, L'.');
    if (!le) le = lf + wcslen(lf);
    if (!re) re = rf + wcslen(rf);
    return le - lf == re - rf && !_wcsnicmp(lf, rf, (size_t)(le - lf));
}

static int document_set_same_path(Id one, Id two)
{
    WCHAR first[RB_MAX_PATH_LEN], second[RB_MAX_PATH_LEN];
    if (!one || !two) return one == two;
    if (CHAR1(one, "isEqualToString:", two)) return 1;
    return document_set_wide_path(one, first) && document_set_wide_path(two, second) &&
           !_wcsicmp(first, second);
}

static const RbDocSetWindow *document_set_window_for_doc(const RbDocSetWindows *windows, Id doc)
{
    unsigned i;
    for (i = 0; i < windows->count; ++i)
        if (windows->rows[i].doc == doc) return &windows->rows[i];
    return NULL;
}

static int document_set_windows_preserved(const RbDocSetWindows *before, const RbDocSetWindows *after)
{
    unsigned i;
    for (i = 0; i < before->count; ++i) {
        const RbDocSetWindow *old = &before->rows[i];
        const RbDocSetWindow *now = document_set_window_for_doc(after, old->doc);
        if (!now || now->dirty != old->dirty || now->minimized != old->minimized ||
            now->window != old->window || !document_set_same_path(old->path, now->path))
            return 0;
    }
    return 1;
}

static Id document_set_capture_items(const RbDocSetSession *session, const RbDocSetWindows *windows, Id name)
{
    Id result = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", windows->count);
    unsigned i;
    if (!result) return NULL;
    for (i = 0; i < windows->count; ++i) {
        const RbDocSetWindow *row = &windows->rows[i];
        const char *path = row->path ? CSTR0(row->path) : NULL;
        WCHAR wide[RB_MAX_PATH_LEN];
        Id item;
        if (!path || !*path) continue;
        if (!row->window || strstr(path, RB_DOCSET_DELIMITER) ||
            !document_set_wide_path(row->path, wide) || document_set_path_type(wide) != row->type)
            return NULL;
        if (UINT0(result, "count") >= RB_DOCSET_MAX_MEMBERS) return NULL;
        item = SEND0(SEND0(session->item_class, "alloc"), "init");
        if (!item) return NULL;
        VOID1(item, "setName:", name);
        VOID1(item, "setDocumentName:", row->path);
        VOID_CHAR(item, "setOpen:", (signed char)!row->minimized);
        VOID1(result, "addObject:", item);
        VOID0(item, "release");
    }
    return result;
}

static void document_set_write_string(RbJsonBuf *out, Id ns)
{
    char value[RB_MAX_PATH_LEN];
    read_nsstring_utf8(ns, value, sizeof(value));
    rb_jbuf_str(out, value);
}

static int document_set_prepare_open(const RbDocSetSession *session, Id name,
                                     const RbJsonValue *manifest, const RbDocSetWindows *windows,
                                     int keep_open, RbDocSetMember members[RB_DOCSET_MAX_MEMBERS],
                                     unsigned *member_count, unsigned *reuse_count,
                                     const char **error)
{
    unsigned i, j, count = 0;
    *member_count = document_set_group_count(session->rows, name);
    *reuse_count = 0;
    if (!*member_count || *member_count > RB_DOCSET_MAX_MEMBERS ||
        !manifest || manifest->type != RB_JSON_ARRAY || manifest->count != *member_count) {
        *error = "The reviewed ordered file list must cover exactly one existing named set";
        return 0;
    }
    for (i = 0; i < UINT0(session->rows, "count"); ++i) {
        Id item = AT(session->rows, i), file;
        const RbJsonValue *entry;
        const char *path, *sha;
        WCHAR target[RB_MAX_PATH_LEN], approved[RB_MAX_PATH_LEN];
        char ansi[RB_MAX_PATH_LEN], reason[160], digest[65];
        int type;
        if (!document_set_named(item, name)) continue;
        file = SEND0(item, "documentName");
        entry = manifest->items[count];
        path = rb_json_as_string(rb_json_get(entry, "path"));
        sha = rb_json_as_string(rb_json_get(entry, "sha256"));
        if (!entry || entry->type != RB_JSON_OBJECT || entry->count != 2u ||
            !valid_sha256_text(sha) || !document_set_wide_path(file, target) ||
            !(type = document_set_path_type(target)) ||
            !rb_policy_utf8_to_wide_and_ansi(path, approved, RB_MAX_PATH_LEN, ansi, sizeof(ansi), reason, sizeof(reason)) ||
            _wcsicmp(target, approved) || !live_regular_digest(target, digest) || strcmp(sha, digest)) {
            *error = "A set member differed from its exact expected path, supported extension, or SHA-256";
            return 0;
        }
        for (j = 0; j < count; ++j) {
            WCHAR other[RB_MAX_PATH_LEN];
            if (!document_set_wide_path(SEND0(members[j].item, "documentName"), other) ||
                document_set_same_stem(target, other)) {
                *error = "Two set members use the same document basename or path";
                return 0;
            }
        }
        members[count].item = item;
        members[count].sha256 = sha;
        members[count].type = type;
        members[count].reused = NULL;
        for (j = 0; j < windows->count; ++j) {
            const RbDocSetWindow *window = &windows->rows[j];
            WCHAR existing[RB_MAX_PATH_LEN];
            if (!document_set_wide_path(window->path, existing)) continue;
            if (!_wcsicmp(target, existing)) {
                if (!keep_open || window->type != type || !window->window || members[count].reused) {
                    *error = "A set member is already open; choose keep_open to reuse its exact path";
                    return 0;
                }
                members[count].reused = window->doc;
            } else if (document_set_same_stem(target, existing)) {
                *error = "A different path with the same document basename is already open";
                return 0;
            }
        }
        {
            Id stem = SEND0(SEND0(file, "lastPathComponent"), "stringByDeletingPathExtension");
            Id native_match = stem ? SEND1(g_lookup("OTDocument"), "docWithName:", stem) : NULL;
            if (!stem || (native_match && native_match != members[count].reused)) {
                *error = "The original document-name lookup found a different open document";
                return 0;
            }
        }
        if (members[count].reused) ++*reuse_count;
        ++count;
    }
    return count == *member_count;
}

static int document_set_open_members(const RbDocSetSession *session, Id name,
                                     const RbDocSetMember *members, unsigned count, unsigned reused)
{
    unsigned i;
    if (!reused) {
        VOID1(session->app, "tryToOpenDocumentSetWithName:", name);
        return 1;
    }
    /* Explicit keep-open is the non-modal continue choice. Do not run the
     * original duplicate modal or change any reused window's state. */
    if (!document_set_last_name(session, name)) return 0;
    for (i = 0; i < count; ++i) {
        Id file = SEND0(members[i].item, "documentName");
        if (!members[i].reused) {
            if (!CHAR1(session->app, "tryToOpenDocumentWithName:", file)) return 0;
            if (!CHAR0(members[i].item, "open")) {
                if (members[i].type == RB_DOCSET_INFRASTRUCTURE) {
                    Id stem = SEND0(SEND0(file, "lastPathComponent"), "stringByDeletingPathExtension");
                    Id doc = SEND1(g_lookup("OTDocument"), "docWithName:", stem);
                    if (!doc || !document_set_same_path(file, SEND0(doc, "docFileName"))) return 0;
                    VOID1(session->app, "miniaturizeTheWindow:", SEND0(doc, "docWindow"));
                } else {
                    VOID1(session->timetable, "miniaturizeDocumentWithName:", file);
                }
            }
        }
        VOID1(session->app, "setLastOpenDirectory:", SEND0(file, "stringByDeletingLastPathComponent"));
    }
    VOID0(SEND0(session->app, "simController"), "update");
    VOID0(SEND0(session->app, "courseController"), "update");
    VOID0(document_set_outlet(session->app, "rwsController"), "update");
    VOID_CHAR(document_set_outlet(session->app, "theDestInspector"), "updateWhenInvisible:", 1);
    return 1;
}

static int document_set_match_open_results(const RbDocSetWindows *windows,
                                           const RbDocSetMember *members, unsigned count,
                                           const RbDocSetWindow **resolved)
{
    unsigned i, j;
    for (i = 0; i < count; ++i) {
        Id path = SEND0(members[i].item, "documentName");
        WCHAR wide[RB_MAX_PATH_LEN];
        char digest[65];
        resolved[i] = NULL;
        for (j = 0; j < windows->count; ++j) {
            const RbDocSetWindow *row = &windows->rows[j];
            if (!document_set_same_path(row->path, path)) continue;
            if (resolved[i]) return 0;
            resolved[i] = row;
        }
        if (!resolved[i] || !resolved[i]->window || resolved[i]->type != members[i].type ||
            (members[i].reused && members[i].reused != resolved[i]->doc) ||
            (!members[i].reused && members[i].type != RB_DOCSET_SIMULATION &&
             resolved[i]->minimized == (CHAR0(members[i].item, "open") != 0)) ||
            !document_set_wide_path(path, wide) || !live_regular_digest(wide, digest) ||
            strcmp(digest, members[i].sha256)) return 0;
    }
    return 1;
}

static void document_set_write_catalog(RbJsonBuf *out, Id rows)
{
    unsigned i, count = UINT0(rows, "count");
    rb_jbuf_char(out, '[');
    for (i = 0; i < count; ++i) {
        Id item = AT(rows, i);
        if (i) rb_jbuf_char(out, ',');
        rb_jbuf_char(out, '{');
        rb_jbuf_key(out, "name", 0); document_set_write_string(out, SEND0(item, "name"));
        rb_jbuf_key(out, "path", 1); document_set_write_string(out, SEND0(item, "documentName"));
        rb_jbuf_key(out, "was_open", 1); rb_jbuf_bool(out, CHAR0(item, "open") != 0);
        rb_jbuf_char(out, '}');
    }
    rb_jbuf_char(out, ']');
}

static void document_set_write_window(RbJsonBuf *out, const RbDocSetWindow *row, int reused)
{
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "path", 0); document_set_write_string(out, row->path);
    rb_jbuf_key(out, "kind", 1);
    rb_jbuf_str(out, row->type == RB_DOCSET_INFRASTRUCTURE ? "worksheet" :
        row->type == RB_DOCSET_CORRIDOR ? "train_diagram" : "simulation_document");
    rb_jbuf_key(out, "dirty", 1); rb_jbuf_bool(out, row->dirty);
    rb_jbuf_key(out, "minimized", 1); rb_jbuf_bool(out, row->minimized);
    rb_jbuf_key(out, "has_window", 1); rb_jbuf_bool(out, row->window != NULL);
    if (reused >= 0) {
        rb_jbuf_key(out, "reused", 1); rb_jbuf_bool(out, reused);
    }
    rb_jbuf_char(out, '}');
}

static void handle_native_document_sets(RbExecCtx *ctx)
{
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *name_value = rb_json_get(ctx->params, "name");
    const RbJsonValue *replace_value = rb_json_get(ctx->params, "replace_existing");
    const RbJsonValue *confirm_value = rb_json_get(ctx->params, "confirm_delete_all");
    const RbJsonValue *policy_value = rb_json_get(ctx->params, "conflict_policy");
    const RbJsonValue *manifest = rb_json_get(ctx->params, "members");
    const char *policy = rb_json_as_string(policy_value), *error = NULL;
    const RbDocSetWindow *resolved[RB_DOCSET_MAX_MEMBERS] = {0};
    RbDocSetMember members[RB_DOCSET_MAX_MEMBERS] = {0};
    RbDocSetWindows before = {0}, after = {0};
    RbDocSetSession session = {0};
    Id name = NULL, captured = NULL, names = NULL, original_rows;
    char ansi[RB_MAX_NAME_LEN + 1];
    int list, capture, save, open_group, delete_group, remove_all, replace = 0, confirm = 0, named, keep_open;
    unsigned i, before_rows, group, member_count = 0, reused = 0, expected_rows;

    if (!ctx->params || !action) goto invalid;
    if (!strcmp(action, "open_fixture")) {
        handle_document_set_open_fixture(ctx);
        return;
    }
    if (!strcmp(action, "persist_menu_fixture") || !strcmp(action, "read_persisted_fixture")) {
        handle_document_set_persist_fixture(ctx, !strcmp(action, "read_persisted_fixture"));
        return;
    }
    list = !strcmp(action, "list");
    capture = !strcmp(action, "capture");
    save = !strcmp(action, "save");
    open_group = !strcmp(action, "open");
    delete_group = !strcmp(action, "delete");
    remove_all = !strcmp(action, "delete_all");
    named = save || open_group || delete_group;
    if (!(list || capture || named || remove_all) || named != (name_value != NULL) ||
        (replace_value && (!save || !rb_json_as_bool(replace_value, &replace))) ||
        (confirm_value && (!remove_all || !rb_json_as_bool(confirm_value, &confirm))) ||
        (remove_all && !confirm) || open_group != (manifest != NULL) ||
        (policy_value && (!open_group || !policy || (strcmp(policy, "error") && strcmp(policy, "keep_open")))) ||
        ctx->params->count != 1u + (name_value != NULL) + (replace_value != NULL) +
            (confirm_value != NULL) + (policy_value != NULL) + (manifest != NULL))
        goto invalid;
    if (named) {
        const char *label = rb_json_as_string(name_value);
        if (!label || !document_set_name_ansi(label, ansi) || !(name = make_nsstring_ansi(ansi))) goto invalid;
    }
    if (g_expected_defaults_domain[0] && !isolated_defaults_match()) {
        write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_STATE_UNAVAILABLE",
                         "The original process is no longer using its attested isolated defaults domain");
        return;
    }
    if (!document_set_session(&session)) {
        if (observe_exact_class(session.app, g_lookup("OTController")) && !CHAR0(session.app, "isLicensed")) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_OPERATION_UNLICENSED",
                             "The original process has no active registration for Document Sets");
        } else {
            write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_STATE_UNAVAILABLE",
                             "The original Document Sets controller, menus or in-memory catalog are unavailable");
        }
        return;
    }
    if (!document_set_catalog_matches_defaults(&session)) {
        error = "The original in-memory Document Sets catalog disagrees with its defaults";
    } else if (!document_set_collect_windows(&session, &before)) {
        error = "The original Document Sets window inventory is unavailable";
    }
    if (error) {
        write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_STATE_UNAVAILABLE", error);
        return;
    }
    original_rows = SEND0(SEND0(session.rows, "copy"), "autorelease");
    if (!original_rows) goto mismatch;
    before_rows = UINT0(original_rows, "count");
    expected_rows = before_rows;
    group = named ? document_set_group_count(session.rows, name) : 0u;
    if (named && !document_set_menus_match(&session, name, group != 0u)) goto mismatch;

    if (save) {
        if (group && !replace) {
            write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_NAME_EXISTS",
                             "Set replace_existing explicitly to replace this exact name");
            return;
        }
        captured = document_set_capture_items(&session, &before, name);
        if (!captured || !UINT0(captured, "count") ||
            UINT0(captured, "count") > RB_DOCSET_MAX_ROWS - before_rows + group) {
            write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_CAPTURE_UNAVAILABLE",
                             "No complete compatible set of open named original windows could be captured");
            return;
        }
        if (!document_set_last_name(&session, name)) goto mismatch;
        if (group) {
            for (i = before_rows; i > 0u; --i) {
                if (document_set_named(AT(session.rows, i - 1u), name))
                    VOID_INT(session.rows, "removeObjectAtIndex:", (int)(i - 1u));
            }
            document_set_remove_menu_items(&session, name);
        }
        for (i = 0; i < UINT0(captured, "count"); ++i) VOID1(session.rows, "addObject:", AT(captured, i));
        document_set_add_menu_item(session.open_menu, name, "documentSetOpen:", session.blank);
        document_set_add_menu_item(session.delete_menu, name, "documentSetDelete:", session.blank);
        VOID1(session.app, "writeDocumentSetItemsFromDefaultsFromArray:", session.rows);
        expected_rows = before_rows - group + UINT0(captured, "count");
        if (document_set_group_count(session.rows, name) != UINT0(captured, "count") ||
            !document_set_menus_match(&session, name, 1)) goto mismatch;
    } else if (delete_group) {
        if (!group) goto missing;
        VOID1(session.app, "deleteDocumentSetWithName:", name);
        expected_rows = before_rows - group;
        if (document_set_group_count(session.rows, name) || !document_set_menus_match(&session, name, 0))
            goto mismatch;
    } else if (remove_all && before_rows) {
        names = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", before_rows);
        if (!names) goto mismatch;
        for (i = 0; i < before_rows; ++i) {
            Id old_name = SEND0(AT(session.rows, i), "name");
            if (!document_set_menus_match(&session, old_name, 1)) goto mismatch;
            if (!CHAR1(names, "containsObject:", old_name)) VOID1(names, "addObject:", old_name);
        }
        for (i = 0; i < UINT0(names, "count"); ++i)
            document_set_remove_menu_items(&session, AT(names, i));
        VOID0(session.rows, "removeAllObjects");
        VOID1(session.app, "writeDocumentSetItemsFromDefaultsFromArray:", session.rows);
        expected_rows = 0u;
        for (i = 0; i < UINT0(names, "count"); ++i)
            if (!document_set_menus_match(&session, AT(names, i), 0)) goto mismatch;
    } else if (open_group) {
        if (!group) goto missing;
        keep_open = policy && !strcmp(policy, "keep_open");
        if (!document_set_prepare_open(&session, name, manifest, &before, keep_open, members,
                                       &member_count, &reused, &error)) {
            write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_OPEN_PREFLIGHT", error);
            return;
        }
        if (member_count - reused > RB_DOCSET_MAX_WINDOWS - before.count ||
            !document_set_open_members(&session, name, members, member_count, reused)) goto mismatch;
    }

    if (UINT0(session.rows, "count") != expected_rows || !document_set_catalog_matches_defaults(&session) ||
        (!remove_all && !document_set_untouched_rows_match(original_rows, session.rows,
                                                          (save || delete_group) ? name : NULL)) ||
        ((save || open_group) && !CHAR1(document_set_outlet(session.app, "lastOpenedDocumentSetName"),
                                       "isEqualToString:", name)) ||
        !document_set_collect_windows(&session, &after) ||
        after.count != before.count + member_count - reused ||
        !document_set_windows_preserved(&before, &after) ||
        (open_group && !document_set_match_open_results(&after, members, member_count, resolved)))
        goto mismatch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0); rb_jbuf_str(&ctx->response, action);
    if (name) {
        rb_jbuf_key(&ctx->response, "name", 1); document_set_write_string(&ctx->response, name);
    }
    rb_jbuf_key(&ctx->response, "rows_before", 1); rb_jbuf_uint(&ctx->response, before_rows);
    rb_jbuf_key(&ctx->response, "rows_after", 1); rb_jbuf_uint(&ctx->response, expected_rows);
    rb_jbuf_key(&ctx->response, "existing_windows_preserved", 1); rb_jbuf_uint(&ctx->response, before.count);
    rb_jbuf_key(&ctx->response, "catalog", 1); document_set_write_catalog(&ctx->response, session.rows);
    if (capture || open_group) {
        int first = 1;
        rb_jbuf_key(&ctx->response, open_group ? "opened_members" : "capturable_windows", 1);
        rb_jbuf_char(&ctx->response, '[');
        for (i = 0; i < (open_group ? member_count : after.count); ++i) {
            const RbDocSetWindow *row = open_group ? resolved[i] : &after.rows[i];
            if (!row->path || !UINT0(row->path, "length")) continue;
            if (!first) rb_jbuf_char(&ctx->response, ',');
            document_set_write_window(&ctx->response, row, open_group ? (members[i].reused != NULL) : -1);
            first = 0;
        }
        rb_jbuf_char(&ctx->response, ']');
    }
    end_ok_json(&ctx->response);
    return;

missing:
    write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_NOT_FOUND", "No original set has that exact name");
    return;
invalid:
    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                     "Use list, capture, save, open, delete or explicitly confirmed delete_all");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "DOCUMENT_SET_READBACK_MISMATCH",
                     "The original catalog or window state differed; refresh list and capture before retrying");
}
