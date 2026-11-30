#ifndef RB_BRIDGE_POLICY_H
#define RB_BRIDGE_POLICY_H

#include <windows.h>
#include <stddef.h>

#define RB_MAX_DOCS 64u
#define RB_MAX_BATCH_IDS 512u
#define RB_MAX_SPEED_ENTRIES 64u
#define RB_MAX_NAME_LEN 256u
#define RB_MAX_PATH_LEN 1024u
#define RB_NONCE_LEN 32u

typedef enum {
    RB_OP_INVALID = 0,
    RB_OP_HEALTH,
    RB_OP_OPEN_DOCUMENT,
    RB_OP_CLOSE_DOCUMENT,
    RB_OP_SAVE_AS,
    RB_OP_SNAPSHOT_GRAPH,
    RB_OP_CREATE_DOUBLE_VERTEX,
    RB_OP_CREATE_EDGE,
    RB_OP_SET_EDGE_ATTRS,
    RB_OP_SET_END_ATTRS,
    RB_OP_MERGE_ELEMENTS,
    RB_OP_RESET_ELEMENTS,
    RB_OP_SET_EXCLUSION_LINK,
    RB_OP_DELETE_GRAPHIC,
    RB_OP_SEARCH_AND_FETCH_ROUTES,
    RB_OP_READ_SIMULATION_ELEMENTS,
    RB_OP_STEP_SIMULATION
} RbOp;

typedef struct {
    unsigned handle_id;
    void *doc_ptr;
    unsigned doc_epoch;
    WCHAR source_path[RB_MAX_PATH_LEN];
} RbDocSlot;

typedef struct {
    int ready;
    DWORD ui_thread_id;
    unsigned world_epoch;
    unsigned next_handle;
    char session_nonce[RB_NONCE_LEN + 1];
    RbDocSlot docs[RB_MAX_DOCS];
    unsigned alert_block_count;
} RbPolicyState;

void rb_policy_init(RbPolicyState *state, const char *nonce_hex, DWORD ui_thread_id);
RbOp rb_policy_parse_op(const char *op_name);
const char *rb_policy_op_name(RbOp op);
unsigned rb_policy_allowlist_count(void);

int rb_policy_is_valid_nonce_format(const char *nonce_hex);
int rb_policy_verify_nonce(const RbPolicyState *state, const char *provided_nonce);
int rb_policy_on_ui_thread(const RbPolicyState *state, DWORD thread_id);

int rb_policy_utf8_to_wide_and_ansi(const char *utf8_path,
                                    WCHAR *wide_out, size_t wide_cap,
                                    char *ansi_out, size_t ansi_cap,
                                    char *error, size_t error_cap);
int rb_policy_validate_open_path(const char *utf8_path,
                                 WCHAR *wide_out, size_t wide_cap,
                                 char *ansi_out, size_t ansi_cap,
                                 char *error, size_t error_cap);
int rb_policy_validate_fresh_save_path(const RbPolicyState *state,
                                       const char *utf8_path,
                                       WCHAR *wide_out, size_t wide_cap,
                                       char *ansi_out, size_t ansi_cap,
                                       char *error, size_t error_cap);

unsigned rb_policy_register_doc(RbPolicyState *state, void *doc_ptr, const WCHAR *source_path);
RbDocSlot *rb_policy_find_doc(RbPolicyState *state, unsigned handle_id);
RbDocSlot *rb_policy_find_doc_by_ptr(RbPolicyState *state, void *doc_ptr);
int rb_policy_unregister_doc(RbPolicyState *state, unsigned handle_id);
unsigned rb_policy_active_doc_count(const RbPolicyState *state);

int rb_policy_validate_orientation(const char *orientation, int *is_vertical);
int rb_policy_validate_station_end_type(int station_end_type);
int rb_policy_validate_switch_default_pos(int position);
int rb_policy_validate_finite_coord(double value);

#endif
