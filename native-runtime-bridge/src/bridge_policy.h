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
    RB_OP_RELEASE_GROUP_DETECTORS,
    RB_OP_SET_EXCLUSION_LINK,
    RB_OP_DELETE_GRAPHIC,
    RB_OP_SEARCH_AND_FETCH_ROUTES,
    RB_OP_READ_SIMULATION_ELEMENTS,
    RB_OP_STEP_SIMULATION,
    RB_OP_SIGNAL_STOP_BREAKPOINT,
    RB_OP_MANUAL_EDGE_STATE,
    RB_OP_MANUAL_SIGNAL_STATE,
    RB_OP_MANUAL_TURNOUT_POSITION,
    RB_OP_MANUAL_COURSE_CONTROL,
    RB_OP_SIMULATION_OUTPUT_SETTINGS,
    RB_OP_CALCULATE_TRAIN_BRAKING,
    RB_OP_IMPORT_INFRAATLAS_ROUTES,
    RB_OP_ADJUST_ACTUAL_TIMETABLE,
    RB_OP_SIMULATION_TIME_RATIO,
    RB_OP_ADOPT_OPEN_WORKSHEET,
    RB_OP_CHECKPOINT_OPEN_WORKSHEET,
    RB_OP_LOCATE_WORKSHEET_GRAPHICS,
    RB_OP_DRIVE_SIM_COURSE,
    RB_OP_SWITCH_DEFAULTS_FROM_ACTUAL,
    RB_OP_SEARCH_COURSE_ITINERARIES,
    RB_OP_CONFIGURE_SIGNAL_DISPLAY,
    RB_OP_NATIVE_TIMETABLE_DISPLAY,
    RB_OP_FORMATION_CURVES,
    RB_OP_WORKSHEET_DIAGNOSTIC_MARKERS,
    RB_OP_NATIVE_OCCUPATION_TABLE,
    RB_OP_NATIVE_MESSAGES,
    RB_OP_WORKSHEET_CANVAS_METRICS,
    RB_OP_WORKSHEET_PROPERTY_LABELS,
    RB_OP_WORKSHEET_DOCUMENT_ACTION,
    RB_OP_WORKSHEET_SELECTION,
    RB_OP_NATIVE_POWER_PLOT,
    RB_OP_SAVE_ALL_DOCUMENTS,
    RB_OP_EXPORT_ALL_DATABASES,
    RB_OP_WORKSHEET_TRANSFORM,
    RB_OP_WORKSHEET_CONNECT_SELECTED_VERTICES,
    RB_OP_COURSE_ROUTE_DISPATCH,
    RB_OP_DEPOT_DIAGRAM_EXPORT,
    RB_OP_CLOSE_LIVE_DOCUMENT,
    RB_OP_CREATE_NATIVE_BALISE,
    RB_OP_NATIVE_DOCUMENT_SETS,
    RB_OP_NATIVE_DOCUMENT_PRINT,
    RB_OP_NATIVE_CORRIDOR_DISPLAY,
    RB_OP_NATIVE_COURSE_CORRIDOR,
    RB_OP_NATIVE_COURSE_UPDATE,
    RB_OP_NATIVE_ROUTE_RETIREMENT,
    RB_OP_NATIVE_ITINERARY_RETIREMENT,
    RB_OP_NATIVE_DELAY_DISTRIBUTION_EXPORT,
    RB_OP_NATIVE_TIMETABLE_MARKER,
    RB_OP_WORKSHEET_DISPLAY,
    RB_OP_WORKSHEET_REGION_SELECTION,
    RB_OP_NATIVE_WINDOW_LAYOUT,
    RB_OP_NATIVE_PLOT_DELAY_STATION_FILTER,
    RB_OP_NATIVE_OTT_DELAY_GROUPS,
    RB_OP_NATIVE_DOCUMENT_BATCH,
    RB_OP_MERGE_NATIVE_RWS_ROUTE,
    RB_OP_NATIVE_MOVEMENT_TABLE,
    RB_OP_EXPORT_NATIVE_WORKSHEET_SELECTION,
    RB_OP_WORKSHEET_LAYER_ORDER,
    RB_OP_NATIVE_TRENO_COURSES,
    RB_OP_LIVE_WORKSHEET_SESSION,
    RB_OP_NATIVE_OTML_EXPORT,
    RB_OP_NATIVE_NETVISIO_EXPORT,
    RB_OP_NATIVE_TRENO_COURSE_IMPORT,
    RB_OP_NATIVE_TRAFIT_COURSES_EXPORT,
    RB_OP_NATIVE_TRAFIT_NETWORK_EXPORT,
    RB_OP_NATIVE_TRENO_NETWORK_EXPORT,
    RB_OP_NATIVE_TRENO_BUNDLE_EXPORT,
    RB_OP_NATIVE_TRENO_NETWORK_IMPORT,
    RB_OP_NATIVE_TRAFIT_NETWORK_IMPORT,
    RB_OP_NATIVE_AEPLAN_MODE,
    RB_OP_NATIVE_PARTNER_MODE_STATUS,
    RB_OP_OPEN_GMODEL_DOCUMENT,
    RB_OP_NATIVE_ITINERARY_DOCUMENTS,
    RB_OP_NATIVE_CONFLICT_CATEGORIES,
    RB_OP_NATIVE_RTSE_OTD_EXPORT,
    RB_OP_NATIVE_OPN_ATTACHMENT_EXPORT,
    RB_OP_NATIVE_WORKSHEET_CLIPBOARD,
    RB_OP_NATIVE_PREFERENCES_SESSION,
    RB_OP_NATIVE_WORKSHEET_PLOT_SNAPSHOT,
    RB_OP_NATIVE_PLOT_LEGEND_GROUP,
    RB_OP_NATIVE_TIMETABLE_SYNC,
    RB_OP_NATIVE_TIMETABLE_ADD,
    RB_OP_NATIVE_PATH_RETIREMENT,
    RB_OP_NATIVE_TIMETABLE_FUNCTION,
    RB_OP_NATIVE_TIMETABLE_FUNCTION_CONNECTIONS,
    RB_OP_NATIVE_OTT_DELAY_PANEL,
    RB_OP_NATIVE_PROTIM_FILTER,
    RB_OP_NATIVE_PRIVATE_FONT_PASTEBOARD,
    RB_OP_NATIVE_GMODEL_DATABASE,
    RB_OP_NATIVE_LEGACY_INFRASTRUCTURE_PICKER_CANCEL,
    RB_OP_NATIVE_TRANSRAPID_STOCK_EXPORT,
    RB_OP_NATIVE_TRANSRAPID_STOCK_IMPORT,
    RB_OP_NATIVE_BANVERKET_STOCK_IMPORT,
    RB_OP_NATIVE_MVP_STOCK_IMPORT,
    RB_OP_NATIVE_SIMON_STOCK_IMPORT,
    RB_OP_NATIVE_WORKSHEET_FONT_RANGE,
    RB_OP_CAPTURE_FOCUSED_WORKSHEET,
    RB_OP_NATIVE_ETC_STOCK_IMPORT,
    RB_OP_NATIVE_PROTIM_ROUNDTRIP,
    RB_OP_NATIVE_PRIVATE_WORKSHEET_PASTEBOARD,
    RB_OP_NATIVE_AEPLAN_STOCK_IMPORT,
    RB_OP_NATIVE_AEPLAN_STOCK_SAVE,
    RB_OP_NATIVE_AEPLAN_STOCK_EXPORT,
    RB_OP_NATIVE_RECENT_DOCUMENTS_REOPEN_FIXTURE,
    RB_OP_NATIVE_PULS_PANELS,
    RB_OP_NATIVE_DELETE_WITH_SHIFT,
    RB_OP_NATIVE_LIVE_DOCUMENT_EDIT,
} RbOp;

typedef struct {
    unsigned handle_id;
    void *doc_ptr;
    unsigned doc_epoch;
    int retained_worksheet;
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
