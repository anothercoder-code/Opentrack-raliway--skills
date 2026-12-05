/* Scope only the stock Document Sets writer and reader's individual message sends.
 * Include after the native Document Sets, preferences helpers and ordinary editor checks. */
#define RB_DOCSET_STORE_MAX_BYTES (64u * 1024u)

static const WCHAR g_document_set_store_root[] =
    L"D:\\opentrack\\OTAI\\workspaces\\batch3-live-bridge-20261202\\evidence\\document-set-56-persistence-";
static const BYTE g_document_set_writer_code[] = {
    0x68, 0x74, 0xa5, 0x84, 0x00, 0x57, 0xff, 0x35, 0x60, 0x37, 0x85, 0x00,
    0xff, 0x75, 0xfc, 0xe8, 0x76, 0xed, 0x30, 0x00, 0xff, 0x35, 0x64, 0x37,
    0x85, 0x00, 0xff, 0x75, 0xfc, 0xe8, 0x68, 0xed, 0x30, 0x00,
};
static const BYTE g_document_set_reader_code[] = {
    0xff, 0x35, 0xb8, 0x36, 0x85, 0x00, 0x68, 0x74, 0xa5, 0x84, 0x00, 0xff,
    0x35, 0x48, 0x37, 0x85, 0x00, 0x50, 0xe8, 0xef, 0xef, 0x30, 0x00, 0x83,
    0xc4, 0x0c, 0x50, 0xe8, 0xe6, 0xef, 0x30, 0x00, 0x89, 0x45, 0xfc,
};

typedef struct {
    const RbDocSetSession *session;
    Id group, expected_items, private_rows;
    Sel selector;
    BYTE *block, *site;
    const BYTE *original_code;
    size_t code_size;
    ULONG original_displacement, hook_displacement;
    DWORD thread, protection;
    WCHAR path[RB_MAX_PATH_LEN];
    char sha256[65];
    const char *stage;
    int patched, saw_write, saw_read, verified, restored;
} RbDocumentSetStore;

static RbDocumentSetStore *g_document_set_store_active;

static int document_set_store_path(const WCHAR *path, int exists)
{
    const WCHAR *token, *separator;
    if (!path || _wcsnicmp(path, g_document_set_store_root, _countof(g_document_set_store_root) - 1u) ||
        !live_plain_path(path, exists)) return 0;
    token = path + _countof(g_document_set_store_root) - 1u;
    separator = wcschr(token, L'\\');
    if (!separator || separator - token != 8 ||
        (wcscmp(separator + 1, L"CreatedSet.plist") && wcscmp(separator + 1, L"DeletedSet.plist"))) return 0;
    for (; token < separator; ++token) if (!wcschr(L"abcdefghijklmnopqrstuvwxyz0123456789_", *token)) return 0;
    return 1;
}

static int document_set_store_expected(const RbDocumentSetStore *store)
{
    const WCHAR *leaf = wcsrchr(store->path, L'\\');
    const char *name = store->group ? CSTR0(store->group) : NULL;
    WCHAR wide[RB_MAX_PATH_LEN];
    size_t directory_length = (size_t)(leaf - store->path);
    unsigned i, count;
    if (!name || strncmp(name, "OTAI56", 6u) || !name[6] ||
        !CHAR1(store->expected_items, "isKindOfClass:", g_lookup("NSArray"))) return 0;
    count = UINT0(store->expected_items, "count");
    if (count > RB_DOCSET_MAX_MEMBERS || (count != 0u) != !wcscmp(leaf + 1, L"CreatedSet.plist")) return 0;
    for (i = 0; i < count; ++i) {
        Id item = AT(store->expected_items, i);
        if (!observe_exact_class(item, store->session->item_class) || !document_set_named(item, store->group) ||
            !document_set_wide_path(SEND0(item, "documentName"), wide) ||
            _wcsnicmp(wide, store->path, directory_length) || wide[directory_length] != L'\\' ||
            !document_set_path_type(wide) || !live_plain_path(wide, 1)) return 0;
    }
    return 1;
}

static Id document_set_store_filter(const RbDocumentSetStore *store, Id rows, int include_original_groups)
{
    const size_t delimiter_length = sizeof(RB_DOCSET_DELIMITER) - 1u;
    const char *name = CSTR0(store->group);
    const size_t name_length = strlen(name);
    unsigned char seen[RB_DOCSET_MAX_MEMBERS] = {0};
    unsigned i, candidate, matched = 0, count, expected = UINT0(store->expected_items, "count");
    Id result = SEND_UINT(g_lookup("NSMutableArray"), "arrayWithCapacity:", expected + 1u);
    if (expected > _countof(seen) || !result || !rows || !CHAR1(rows, "isKindOfClass:", g_lookup("NSArray"))) return NULL;
    count = UINT0(rows, "count");
    if (count > RB_DOCSET_MAX_ROWS) return NULL;
    for (i = 0; i < count; ++i) {
        Id row = AT(rows, i);
        const char *text;
        if (!CHAR1(row, "isKindOfClass:", g_lookup("NSString")) || !(text = CSTR0(row))) return NULL;
        if (strncmp(text, name, name_length) || strncmp(text + name_length, RB_DOCSET_DELIMITER, delimiter_length)) {
            if (!include_original_groups) return NULL;
            continue;
        }
        for (candidate = 0; candidate < expected; ++candidate) {
            if (!seen[candidate] && document_set_serialized_row_matches(AT(store->expected_items, candidate), row)) break;
        }
        if (candidate == expected) return NULL;
        seen[candidate] = 1;
        VOID1(result, "addObject:", row);
        ++matched;
    }
    return matched == expected ? result : NULL;
}

static int document_set_store_publish(RbDocumentSetStore *store, Id rows)
{
    Id text = SEND0(rows, "description"), data;
    const void *bytes;
    unsigned size;
    WCHAR final_path[RB_MAX_PATH_LEN + 4u];
    FILE_DISPOSITION_INFO discard = {TRUE};
    DWORD written, length;
    HANDLE file;
    int valid;
    if (!text || !CHAR1(rows, "isEqual:", SEND0(text, "propertyList")) ||
        !(data = SEND_UINT(text, "dataUsingEncoding:", 1u))) return 0;
    size = UINT0(data, "length");
    bytes = SEND0(data, "bytes");
    if (!bytes || !size || size > RB_DOCSET_STORE_MAX_BYTES || !document_set_store_path(store->path, 0)) return 0;
    file = CreateFileW(store->path, GENERIC_WRITE | DELETE, 0, NULL, CREATE_NEW,
                       FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    length = GetFinalPathNameByHandleW(file, final_path, _countof(final_path), FILE_NAME_NORMALIZED);
    valid = length >= 4u && length < _countof(final_path) && !wcsncmp(final_path, L"\\\\?\\", 4u) &&
        !_wcsicmp(final_path + 4, store->path) && WriteFile(file, bytes, size, &written, NULL) &&
        written == size && FlushFileBuffers(file);
    if (!valid) (void)SetFileInformationByHandle(file, FileDispositionInfo, &discard, sizeof(discard));
    CloseHandle(file);
    return valid && live_regular_digest(store->path, store->sha256);
}

static RbDocumentSetStore *document_set_store_dispatch(Id defaults, Sel selector, Id key, const void *caller)
{
    RbDocumentSetStore *store;
    if (!rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId())) return NULL;
    store = g_document_set_store_active;
    if (!store || caller != store->site + 5u || GetCurrentThreadId() != store->thread ||
        defaults != store->session->defaults || selector != store->selector ||
        get_controller() != store->session->app || !legacy_infrastructure_ordinary_editor(store->session->app) ||
        key != (Id)(ULONG_PTR)0x84a574u || !CHAR1(key, "isEqualToString:", store->session->key)) return NULL;
    return store;
}

static void __declspec(noinline) __cdecl document_set_store_write(Id defaults, Sel selector, Id rows, Id key)
{
    RbDocumentSetStore *store = document_set_store_dispatch(defaults, selector, key, _ReturnAddress());
    Id selected;
    /* A rejected call never reaches the standard user defaults setter. */
    if (!store) return;
    if (store->saw_write) {
        store->verified = 0;
        return;
    }
    store->saw_write = 1;
    store->stage = "checking_original_serialized_test_group";
    selected = document_set_store_filter(store, rows, 1);
    if (!selected) return;
    store->stage = "writing_private_document_set_plist";
    store->verified = document_set_store_publish(store, selected);
}

static Id __declspec(noinline) __cdecl document_set_store_read_value(Id defaults, Sel selector, Id key)
{
    RbDocumentSetStore *store = document_set_store_dispatch(defaults, selector, key, _ReturnAddress());
    if (!store) return NULL;
    if (store->saw_read) {
        store->verified = 0;
        return NULL;
    }
    store->saw_read = 1;
    store->verified = 1;
    return store->private_rows;
}

static int document_set_store_finish(RbDocumentSetStore *store)
{
    ULONG displacement;
    DWORD protection;
    int flushed = 1, protected = 1;
    if (g_document_set_store_active != store || GetCurrentThreadId() != store->thread) return 0;
    if (store->patched) {
        memcpy(&displacement, store->site + 1, sizeof(displacement));
        if (displacement == store->hook_displacement &&
            VirtualProtect(store->site, 5u, PAGE_EXECUTE_READWRITE, &protection)) {
            memcpy(store->site + 1, &store->original_displacement, sizeof(displacement));
            flushed = FlushInstructionCache(GetCurrentProcess(), store->site, 5u) != 0;
            protected = VirtualProtect(store->site, 5u, store->protection, &protection) != 0;
        } else {
            flushed = 0;
        }
    }
    store->restored = flushed && protected && !memcmp(store->block, store->original_code, store->code_size);
    g_document_set_store_active = NULL;
    return store->restored && store->verified;
}

static int document_set_store_arm(RbDocumentSetStore *store, ULONG_PTR callback)
{
    DWORD old;
    int flushed, protected;
    if (g_document_set_store_active || memcmp(store->block, store->original_code, store->code_size)) return 0;
    memcpy(&store->original_displacement, store->site + 1, sizeof(store->original_displacement));
    store->hook_displacement = (ULONG)(callback - (ULONG_PTR)(store->site + 5u));
    g_document_set_store_active = store;
    if (!VirtualProtect(store->site, 5u, PAGE_EXECUTE_READWRITE, &store->protection)) {
        g_document_set_store_active = NULL;
        return 0;
    }
    memcpy(store->site + 1, &store->hook_displacement, sizeof(store->hook_displacement));
    store->patched = 1;
    flushed = FlushInstructionCache(GetCurrentProcess(), store->site, 5u) != 0;
    protected = VirtualProtect(store->site, 5u, store->protection, &old) != 0;
    if (flushed && protected) return 1;
    (void)document_set_store_finish(store);
    return 0;
}

static int document_set_store_bind(RbDocumentSetStore *store, const RbDocSetSession *session,
                                   Id group, Id expected_items, const WCHAR *path, int read)
{
    Class cls = g_lookup("OTController");
    const char *key;
    if (!store || g_document_set_store_active || !g_fingerprinted || !g_bound || g_observe_root[0] ||
        (ULONG_PTR)GetModuleHandleW(NULL) != RB_IMAGE_BASE || !rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId()) ||
        !session || get_controller() != session->app || !legacy_infrastructure_ordinary_editor(session->app) ||
        !session->key || !(key = CSTR0(session->key)) || strcmp(key, "OT_DocumentSetArray") ||
        session->defaults != SEND0(g_lookup("NSUserDefaults"), "standardUserDefaults") ||
        !document_set_store_path(path, read)) return 0;
    memset(store, 0, sizeof(*store));
    store->session = session;
    store->group = group;
    store->expected_items = expected_items;
    store->thread = GetCurrentThreadId();
    store->stage = "binding_original_document_set_storage";
    if (wcscpy_s(store->path, _countof(store->path), path) || !document_set_store_expected(store)) return 0;
    if (read) {
        if (!protim_method(cls, "readDocumentSetItemsFromDefaultsIntoArray:", "v12@0:4@8", 0x412134u)) return 0;
        store->block = (BYTE *)0x412156u;
        store->site = store->block + 18u;
        store->original_code = g_document_set_reader_code;
        store->code_size = sizeof(g_document_set_reader_code);
        store->selector = SEL("objectForKey:");
    } else {
        if (!protim_method(cls, "writeDocumentSetItemsFromDefaultsFromArray:", "v12@0:4@8", 0x4122a4u)) return 0;
        store->block = (BYTE *)0x4123d2u;
        store->site = store->block + 15u;
        store->original_code = g_document_set_writer_code;
        store->code_size = sizeof(g_document_set_writer_code);
        store->selector = SEL("setObject:forKey:");
    }
    return store->selector != NULL;
}

static int document_set_store_begin_write(RbDocumentSetStore *store, const RbDocSetSession *session,
                                          Id group, Id expected_items, const WCHAR *path)
{
    if (!document_set_store_bind(store, session, group, expected_items, path, 0) ||
        GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES || GetLastError() != ERROR_FILE_NOT_FOUND) return 0;
    return document_set_store_arm(store, (ULONG_PTR)document_set_store_write);
}

typedef struct { Id app, output_rows; } RbDocumentSetReadAction;

static void document_set_store_call_reader(void *raw)
{
    RbDocumentSetReadAction *action = raw;
    VOID1(action->app, "readDocumentSetItemsFromDefaultsIntoArray:", action->output_rows);
}

/* Cold-process diagnostic read into a scratch mutable array, leaving the stock menus and catalog alone. */
static int document_set_store_read(RbDocumentSetStore *store, const RbDocSetSession *session,
                                   Id group, Id expected_items, const WCHAR *path, const char *sha256, Id output_rows)
{
    HANDLE file = INVALID_HANDLE_VALUE;
    LARGE_INTEGER size;
    char ansi[RB_MAX_PATH_LEN];
    int read = 0, invoked = 0;
    RbDocumentSetReadAction action;
    if (!document_set_store_bind(store, session, group, expected_items, path, 1) || !valid_sha256_text(sha256) ||
        !output_rows || output_rows == session->rows || !CHAR1(output_rows, "isKindOfClass:", g_lookup("NSMutableArray")) ||
        UINT0(output_rows, "count") || !WideCharToMultiByte(CP_ACP, 0, path, -1, ansi, _countof(ansi), NULL, NULL)) return 0;
    action.app = session->app;
    action.output_rows = output_rows;
    __try {
        Class array_class = g_lookup("NSArray");
        const Method *loader = array_class ? g_get_class_method(array_class, SEL("arrayWithContentsOfFile:")) : NULL;
        BYTE *foundation = (BYTE *)GetModuleHandleW(L"Foundation.dll");
        if (!foundation || !loader || !loader->types || strcmp(loader->types, "@12@0:4@8") ||
            loader->imp != foundation + 0x41c8u || !pref_session_file(path, &file, store->sha256) ||
            strcmp(store->sha256, sha256) || !GetFileSizeEx(file, &size) ||
            size.QuadPart <= 0 || size.QuadPart > RB_DOCSET_STORE_MAX_BYTES) __leave;
        store->private_rows = document_set_store_filter(store,
            SEND1(array_class, "arrayWithContentsOfFile:", make_nsstring_ansi(ansi)), 0);
        if (!store->private_rows || !document_set_store_arm(store, (ULONG_PTR)document_set_store_read_value)) __leave;
        __try {
            invoked = rb_exception_invoke(document_set_store_call_reader, &action, NULL);
        } __finally {
            read = document_set_store_finish(store);
        }
        if (read && invoked == 1) {
            unsigned i, count = UINT0(expected_items, "count");
            if (UINT0(output_rows, "count") != count) __leave;
            for (i = 0; i < count; ++i)
                if (!observe_exact_class(AT(output_rows, i), session->item_class) ||
                    !document_set_serialized_row_matches(AT(output_rows, i), AT(store->private_rows, i))) __leave;
            read = 2;
        }
    } __finally {
        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    }
    return read == 2;
}
