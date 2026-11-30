#include "bridge_policy.h"
#include <ctype.h>
#include <float.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef struct {
    RbOp op;
    const char *name;
} RbAllowEntry;

static const RbAllowEntry g_allowlist[] = {
    {RB_OP_HEALTH, "health"},
    {RB_OP_OPEN_DOCUMENT, "open_document"},
    {RB_OP_CLOSE_DOCUMENT, "close_document"},
    {RB_OP_SAVE_AS, "save_as"},
    {RB_OP_SNAPSHOT_GRAPH, "snapshot_graph"},
    {RB_OP_CREATE_DOUBLE_VERTEX, "create_double_vertex"},
    {RB_OP_CREATE_EDGE, "create_edge"},
    {RB_OP_SET_EDGE_ATTRS, "set_edge_attrs"},
    {RB_OP_SET_END_ATTRS, "set_end_attrs"},
    {RB_OP_MERGE_ELEMENTS, "merge_elements"},
    {RB_OP_RESET_ELEMENTS, "reset_elements"},
    {RB_OP_SET_EXCLUSION_LINK, "set_exclusion_link"},
    {RB_OP_DELETE_GRAPHIC, "delete_graphic"},
    {RB_OP_SEARCH_AND_FETCH_ROUTES, "search_and_fetch_routes"},
    {RB_OP_READ_SIMULATION_ELEMENTS, "read_simulation_elements"},
    {RB_OP_STEP_SIMULATION, "step_simulation"},
};

static void set_policy_err(char *error, size_t cap, const char *msg)
{
    if (error && cap) _snprintf_s(error, cap, _TRUNCATE, "%s", msg);
}

void rb_policy_init(RbPolicyState *state, const char *nonce_hex, DWORD ui_thread_id)
{
    memset(state, 0, sizeof(*state));
    state->ui_thread_id = ui_thread_id;
    state->world_epoch = 1;
    state->next_handle = 1;
    if (nonce_hex && rb_policy_is_valid_nonce_format(nonce_hex)) {
        memcpy(state->session_nonce, nonce_hex, RB_NONCE_LEN);
        state->session_nonce[RB_NONCE_LEN] = 0;
        state->ready = 1;
    }
}

RbOp rb_policy_parse_op(const char *op_name)
{
    size_t idx;
    if (!op_name || !op_name[0]) return RB_OP_INVALID;
    for (idx = 0; idx < sizeof(g_allowlist) / sizeof(g_allowlist[0]); ++idx) {
        if (strcmp(g_allowlist[idx].name, op_name) == 0) return g_allowlist[idx].op;
    }
    return RB_OP_INVALID;
}

const char *rb_policy_op_name(RbOp op)
{
    size_t idx;
    for (idx = 0; idx < sizeof(g_allowlist) / sizeof(g_allowlist[0]); ++idx) {
        if (g_allowlist[idx].op == op) return g_allowlist[idx].name;
    }
    return "invalid";
}

unsigned rb_policy_allowlist_count(void)
{
    return (unsigned)(sizeof(g_allowlist) / sizeof(g_allowlist[0]));
}

int rb_policy_is_valid_nonce_format(const char *nonce_hex)
{
    size_t idx;
    if (!nonce_hex || strlen(nonce_hex) != RB_NONCE_LEN) return 0;
    for (idx = 0; idx < RB_NONCE_LEN; ++idx) {
        char ch = nonce_hex[idx];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f'))) return 0;
    }
    return 1;
}

int rb_policy_verify_nonce(const RbPolicyState *state, const char *provided_nonce)
{
    unsigned char diff = 0;
    size_t idx;
    if (!state || !state->ready || !rb_policy_is_valid_nonce_format(provided_nonce)) return 0;
    for (idx = 0; idx < RB_NONCE_LEN; ++idx) {
        diff |= (unsigned char)(state->session_nonce[idx] ^ provided_nonce[idx]);
    }
    return diff == 0;
}

int rb_policy_on_ui_thread(const RbPolicyState *state, DWORD thread_id)
{
    return state && state->ready && state->ui_thread_id != 0 && state->ui_thread_id == thread_id;
}

static int has_parent_traversal_segment(const WCHAR *path)
{
    const WCHAR *cursor = path;
    while (*cursor) {
        const WCHAR *seg_start = cursor;
        size_t seg_len = 0;
        while (*cursor && *cursor != L'\\' && *cursor != L'/') {
            ++cursor;
            ++seg_len;
        }
        if (seg_len == 2 && seg_start[0] == L'.' && seg_start[1] == L'.') return 1;
        if (*cursor) ++cursor;
    }
    return 0;
}

static int validate_common_abs_path(const WCHAR *wide_path, char *error, size_t error_cap)
{
    size_t len = wcslen(wide_path);
    size_t idx;
    WCHAR drive;
    if (len < 4 || len >= RB_MAX_PATH_LEN) {
        set_policy_err(error, error_cap, "path length out of bounds");
        return 0;
    }
    drive = wide_path[0];
    if (!((drive >= L'A' && drive <= L'Z') || (drive >= L'a' && drive <= L'z')) ||
        wide_path[1] != L':' ||
        (wide_path[2] != L'\\' && wide_path[2] != L'/')) {
        set_policy_err(error, error_cap, "path must be an absolute local drive path (X:\\...)");
        return 0;
    }
    if (wide_path[len - 1] == L'\\' || wide_path[len - 1] == L'/' ||
        wide_path[len - 1] == L' ' || wide_path[len - 1] == L'.') {
        set_policy_err(error, error_cap, "path must reference a concrete file name");
        return 0;
    }
    for (idx = 0; idx < len; ++idx) {
        WCHAR ch = wide_path[idx];
        if (ch < 0x20u || ch == L'*' || ch == L'?' || ch == L'"' || ch == L'<' || ch == L'>' || ch == L'|') {
            set_policy_err(error, error_cap, "path contains forbidden character");
            return 0;
        }
        if (idx >= 2 && ch == L':') {
            set_policy_err(error, error_cap, "alternate data stream or extra colon rejected");
            return 0;
        }
    }
    if (has_parent_traversal_segment(wide_path + 3)) {
        set_policy_err(error, error_cap, "parent traversal '..' segment is not allowed");
        return 0;
    }
    return 1;
}

int rb_policy_utf8_to_wide_and_ansi(const char *utf8_path,
                                    WCHAR *wide_out, size_t wide_cap,
                                    char *ansi_out, size_t ansi_cap,
                                    char *error, size_t error_cap)
{
    int wlen;
    int alen;
    BOOL used_default = FALSE;
    size_t idx;

    if (!utf8_path || !utf8_path[0]) {
        set_policy_err(error, error_cap, "empty path");
        return 0;
    }
    wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_path, -1, wide_out, (int)wide_cap);
    if (wlen <= 0 || (size_t)wlen >= wide_cap) {
        set_policy_err(error, error_cap, "invalid UTF-8 or path too long");
        return 0;
    }
    for (idx = 0; wide_out[idx]; ++idx) {
        if (wide_out[idx] == L'/') wide_out[idx] = L'\\';
    }
    if (!validate_common_abs_path(wide_out, error, error_cap)) return 0;
    alen = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide_out, -1, ansi_out, (int)ansi_cap, NULL, &used_default);
    if (alen <= 0 || (size_t)alen >= ansi_cap || used_default) {
        set_policy_err(error, error_cap, "path is not losslessly representable in Windows ANSI for OpenStep");
        return 0;
    }
    return 1;
}

int rb_policy_validate_open_path(const char *utf8_path,
                                 WCHAR *wide_out, size_t wide_cap,
                                 char *ansi_out, size_t ansi_cap,
                                 char *error, size_t error_cap)
{
    DWORD attrs;
    if (!rb_policy_utf8_to_wide_and_ansi(utf8_path, wide_out, wide_cap, ansi_out, ansi_cap, error, error_cap)) {
        return 0;
    }
    attrs = GetFileAttributesW(wide_out);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        set_policy_err(error, error_cap, "source document file does not exist");
        return 0;
    }
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        set_policy_err(error, error_cap, "source document path is a directory");
        return 0;
    }
    return 1;
}

int rb_policy_validate_fresh_save_path(const RbPolicyState *state,
                                       const char *utf8_path,
                                       WCHAR *wide_out, size_t wide_cap,
                                       char *ansi_out, size_t ansi_cap,
                                       char *error, size_t error_cap)
{
    WCHAR parent[RB_MAX_PATH_LEN];
    WCHAR *last_slash;
    DWORD attrs;
    DWORD parent_attrs;
    unsigned idx;

    if (!rb_policy_utf8_to_wide_and_ansi(utf8_path, wide_out, wide_cap, ansi_out, ansi_cap, error, error_cap)) {
        return 0;
    }
    wcsncpy_s(parent, RB_MAX_PATH_LEN, wide_out, _TRUNCATE);
    last_slash = wcsrchr(parent, L'\\');
    if (!last_slash || last_slash == parent + 2) {
        if (last_slash == parent + 2) {
            parent[3] = 0;
        } else {
            set_policy_err(error, error_cap, "target save path has no parent directory");
            return 0;
        }
    } else {
        *last_slash = 0;
    }
    parent_attrs = GetFileAttributesW(parent);
    if (parent_attrs == INVALID_FILE_ATTRIBUTES || !(parent_attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        set_policy_err(error, error_cap, "target save parent directory does not exist");
        return 0;
    }
    attrs = GetFileAttributesW(wide_out);
    if (attrs != INVALID_FILE_ATTRIBUTES) {
        set_policy_err(error, error_cap, "save_as refuses to overwrite an existing file; choose a fresh target path");
        return 0;
    }
    if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        set_policy_err(error, error_cap, "target save path could not be verified as absent");
        return 0;
    }
    if (state) {
        for (idx = 0; idx < RB_MAX_DOCS; ++idx) {
            if (state->docs[idx].doc_ptr && state->docs[idx].source_path[0] &&
                _wcsicmp(state->docs[idx].source_path, wide_out) == 0) {
                set_policy_err(error, error_cap, "save_as target matches an open source document path");
                return 0;
            }
        }
    }
    return 1;
}

unsigned rb_policy_register_doc(RbPolicyState *state, void *doc_ptr, const WCHAR *source_path)
{
    unsigned idx;
    if (!state || !doc_ptr) return 0;
    for (idx = 0; idx < RB_MAX_DOCS; ++idx) {
        if (state->docs[idx].doc_ptr == doc_ptr) {
            return state->docs[idx].handle_id;
        }
    }
    for (idx = 0; idx < RB_MAX_DOCS; ++idx) {
        if (!state->docs[idx].doc_ptr) {
            unsigned handle = state->next_handle++;
            if (handle == 0) handle = state->next_handle++;
            state->docs[idx].handle_id = handle;
            state->docs[idx].doc_ptr = doc_ptr;
            state->docs[idx].doc_epoch = ++state->world_epoch;
            if (source_path) {
                wcsncpy_s(state->docs[idx].source_path, RB_MAX_PATH_LEN, source_path, _TRUNCATE);
            } else {
                state->docs[idx].source_path[0] = 0;
            }
            return handle;
        }
    }
    return 0;
}

RbDocSlot *rb_policy_find_doc(RbPolicyState *state, unsigned handle_id)
{
    unsigned idx;
    if (!state || handle_id == 0) return NULL;
    for (idx = 0; idx < RB_MAX_DOCS; ++idx) {
        if (state->docs[idx].doc_ptr && state->docs[idx].handle_id == handle_id) {
            return &state->docs[idx];
        }
    }
    return NULL;
}

RbDocSlot *rb_policy_find_doc_by_ptr(RbPolicyState *state, void *doc_ptr)
{
    unsigned idx;
    if (!state || !doc_ptr) return NULL;
    for (idx = 0; idx < RB_MAX_DOCS; ++idx) {
        if (state->docs[idx].doc_ptr == doc_ptr) {
            return &state->docs[idx];
        }
    }
    return NULL;
}

int rb_policy_unregister_doc(RbPolicyState *state, unsigned handle_id)
{
    RbDocSlot *slot = rb_policy_find_doc(state, handle_id);
    if (!slot) return 0;
    memset(slot, 0, sizeof(*slot));
    ++state->world_epoch;
    return 1;
}

unsigned rb_policy_active_doc_count(const RbPolicyState *state)
{
    unsigned idx;
    unsigned count = 0;
    if (!state) return 0;
    for (idx = 0; idx < RB_MAX_DOCS; ++idx) {
        if (state->docs[idx].doc_ptr) ++count;
    }
    return count;
}

int rb_policy_validate_orientation(const char *orientation, int *is_vertical)
{
    if (!orientation || !is_vertical) return 0;
    if (strcmp(orientation, "horizontal") == 0) {
        *is_vertical = 0;
        return 1;
    }
    if (strcmp(orientation, "vertical") == 0) {
        *is_vertical = 1;
        return 1;
    }
    return 0;
}

int rb_policy_validate_station_end_type(int station_end_type)
{
    return station_end_type == 1 || station_end_type == 2;
}

int rb_policy_validate_switch_default_pos(int position)
{
    return position == 1 || position == 2;
}

int rb_policy_validate_finite_coord(double value)
{
    return _finite(value) && value >= -1000000.0 && value <= 1000000.0;
}
