/* OpenTrack 1.7 Allowlisted Runtime Bridge (x86 OpenStep / Win32).
 * UI-thread-only execution, fixed allowlist, modal-alert guard,
 * OpenStep longjmp exception isolation, and nonce-authenticated local pipe. */
#include <winsock2.h>
#include <windows.h>
#include <aclapi.h>
#include <float.h>
#include <intrin.h>
#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "contract_types.h"
#include "contract.inc"
#include "fingerprint.h"
#include "ot_exception.h"
#include "json_lite.h"
#include "bridge_policy.h"

#define RB_BRIDGE_VERSION "0.1.0-alpha"
#define RB_MAX_REQ_BYTES (256u * 1024u)
#define RB_PIPE_BUF_BYTES 65536u
#define WM_RB_DISPATCH (WM_APP + 0x42)

typedef void *Id;
typedef void *Class;
typedef void *Sel;
typedef void *Imp;
typedef struct { Sel name; const char *types; Imp imp; } Method;
typedef struct { const char *name; const char *types; int offset; } Ivar;
typedef struct { float x; float y; } OtPoint;
typedef struct { int x; int y; } OtAlign;
typedef struct { OtPoint origin; OtAlign align; } OtLoc;

typedef char RbOtLocSizeIs16[(sizeof(OtLoc) == 16) ? 1 : -1];
typedef char RbOtLocAlignAt8[(offsetof(OtLoc, align) == 8) ? 1 : -1];

static HMODULE g_self_module = NULL;
static volatile int g_status = 0; /* 0 = pending, 1 = ready, 2 = waiting launch finish, -1 = failed */
static int g_fingerprinted = 0;
static int g_bound = 0;
static char g_last_error[256];
static RbPolicyState g_policy;
static WCHAR g_observe_root[RB_MAX_PATH_LEN];
static char g_gui_runfile[RB_MAX_PATH_LEN];
static int g_gui_ott_run;
static int g_puls_inspection;
static char g_expected_defaults_domain[64];
static int g_gui_imported = 0;
static int g_gui_started = 0;
static int g_otd_loopback_only = 0;
static volatile LONG g_otd_startup_refusal_seen = 0;
#ifndef RB_TEST_HARNESS
static DWORD g_otd_refusal_from = 0;
static DWORD g_otd_refusal_until = 0;
static char g_session_token[40];
static Id *g_nsapp_ptr = NULL;
#endif
static int (WSAAPI *g_stock_bind)(SOCKET, const struct sockaddr *, int) = NULL;
static int (WSAAPI *g_stock_connect)(SOCKET, const struct sockaddr *, int) = NULL;
static void (WSAAPI *g_set_wsa_error)(int) = NULL;

static Id (__cdecl *g_lookup)(const char *) = NULL;
static Sel (__cdecl *g_selector)(const char *) = NULL;
static Method *(__cdecl *g_get_method)(Class, Sel) = NULL;
static Method *(__cdecl *g_get_class_method)(Class, Sel) = NULL;
static Ivar *(__cdecl *g_get_ivar)(Class, const char *) = NULL;
static void (__cdecl *g_objc_send)(void) = NULL;

static HWND g_dispatch_hwnd = NULL;
static HANDLE g_pipe_thread = NULL;
static HANDLE g_stop_event = NULL;
static volatile LONG g_pipe_stopping = 0;
static WCHAR g_pipe_name[180];
static WCHAR g_wnd_class[96];

static volatile int g_in_rpc_call = 0;
static volatile int g_alert_triggered = 0;
static char g_alert_summary[256];
static void *g_orig_ns_run_alert_panel = NULL;

#define SEL(name) (g_selector(name))
#define SEND0(o, s) (((Id (__cdecl *)(Id, Sel))g_objc_send)((o), SEL(s)))
#define SEND1(o, s, a) (((Id (__cdecl *)(Id, Sel, Id))g_objc_send)((o), SEL(s), (Id)(a)))
#define SEND2(o, s, a, b) (((Id (__cdecl *)(Id, Sel, Id, Id))g_objc_send)((o), SEL(s), (Id)(a), (Id)(b)))
#define SEND3(o, s, a, b, c) (((Id (__cdecl *)(Id, Sel, Id, Id, Id))g_objc_send)((o), SEL(s), (Id)(a), (Id)(b), (Id)(c)))
#define SEND_LOC_VIEW(o, s, locp, dv) (((Id (__cdecl *)(Id, Sel, const OtLoc *, Id))g_objc_send)((o), SEL(s), (locp), (dv)))
#define SEND_OPEN(o, s, p, gm, ni) (((Id (__cdecl *)(Id, Sel, Id, signed char, signed char))g_objc_send)((o), SEL(s), (p), (gm), (ni)))
#define SEND_UINT(o, s, u) (((Id (__cdecl *)(Id, Sel, unsigned))g_objc_send)((o), SEL(s), (u)))
#define VOID0(o, s) (((void (__cdecl *)(Id, Sel))g_objc_send)((o), SEL(s)))
#define VOID1(o, s, a) (((void (__cdecl *)(Id, Sel, Id))g_objc_send)((o), SEL(s), (Id)(a)))
#define VOID_INT(o, s, v) (((void (__cdecl *)(Id, Sel, int))g_objc_send)((o), SEL(s), (v)))
#define VOID_FLOAT(o, s, v) (((void (__cdecl *)(Id, Sel, float))g_objc_send)((o), SEL(s), (v)))
#define VOID_CHAR(o, s, v) (((void (__cdecl *)(Id, Sel, signed char))g_objc_send)((o), SEL(s), (v)))
#define VOID_CHAR_ID(o, s, v, a) (((void (__cdecl *)(Id, Sel, signed char, Id))g_objc_send)((o), SEL(s), (v), (Id)(a)))
#define VOID_INT2(o, s, a, b) (((void (__cdecl *)(Id, Sel, int, int))g_objc_send)((o), SEL(s), (a), (b)))
#define VOID_LOC_OUT(o, s, locp) (((void (__cdecl *)(Id, Sel, OtLoc *))g_objc_send)((o), SEL(s), (locp)))
#define VOID_RESET(o, s, a1, a2, ask) (((void (__cdecl *)(Id, Sel, Id, Id, signed char))g_objc_send)((o), SEL(s), (a1), (a2), (ask)))
#define INT0(o, s) (((int (__cdecl *)(Id, Sel))g_objc_send)((o), SEL(s)))
#define INT_INT(o, s, a) (((int (__cdecl *)(Id, Sel, int))g_objc_send)((o), SEL(s), (a)))
#define UINT0(o, s) (((unsigned (__cdecl *)(Id, Sel))g_objc_send)((o), SEL(s)))
#define CHAR0(o, s) (((signed char (__cdecl *)(Id, Sel))g_objc_send)((o), SEL(s)))
#define CHAR1(o, s, a) (((signed char (__cdecl *)(Id, Sel, Id))g_objc_send)((o), SEL(s), (Id)(a)))
#define CHAR_CHAR(o, s, a) (((signed char (__cdecl *)(Id, Sel, signed char))g_objc_send)((o), SEL(s), (a)))
#define INT1(o, s, a) (((int (__cdecl *)(Id, Sel, Id))g_objc_send)((o), SEL(s), (Id)(a)))
#define FLOAT0(o, s) (((float (__cdecl *)(Id, Sel))g_objc_send)((o), SEL(s)))
#define BOOL_CLOSE(o, s, d, ask) (((signed char (__cdecl *)(Id, Sel, Id, signed char))g_objc_send)((o), SEL(s), (d), (ask)))
#define BOOL2(o, s, a, b) (((signed char (__cdecl *)(Id, Sel, Id, Id))g_objc_send)((o), SEL(s), (Id)(a), (Id)(b)))
#define AT(arr, idx) (((Id (__cdecl *)(Id, Sel, unsigned))g_objc_send)((arr), SEL("objectAtIndex:"), (idx)))
#define CSTR0(s) (((const char *(__cdecl *)(Id, Sel))g_objc_send)((s), SEL("cString")))

static Id make_nsstring_ansi(const char *ansi_str)
{
    Class ns_string = g_lookup("NSString");
    if (!ns_string) return NULL;
    return SEND1(ns_string, "stringWithCString:", ansi_str ? ansi_str : "");
}

static int utf8_to_ansi_text(const char *utf8, char *ansi_out, size_t ansi_cap)
{
    WCHAR wide[RB_MAX_NAME_LEN + 2];
    int wlen;
    int alen;
    BOOL used_default = FALSE;
    if (!utf8) {
        if (ansi_cap) ansi_out[0] = 0;
        return 1;
    }
    if (strlen(utf8) > RB_MAX_NAME_LEN) return 0;
    wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8, -1, wide, (int)(RB_MAX_NAME_LEN + 2));
    if (wlen <= 0) return 0;
    alen = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide, -1, ansi_out, (int)ansi_cap, NULL, &used_default);
    return alen > 0 && (size_t)alen < ansi_cap && !used_default;
}

static void ansi_to_utf8_safe(const char *ansi, char *utf8_out, size_t utf8_cap)
{
    WCHAR wide[1024];
    int wlen;
    int ulen;
    if (!utf8_cap) return;
    utf8_out[0] = 0;
    if (!ansi || !ansi[0]) return;
    wlen = MultiByteToWideChar(CP_ACP, 0, ansi, -1, wide, 1024);
    if (wlen <= 0) return;
    ulen = WideCharToMultiByte(CP_UTF8, 0, wide, -1, utf8_out, (int)utf8_cap, NULL, NULL);
    if (ulen <= 0) utf8_out[0] = 0;
}

static void read_nsstring_utf8(Id nsstr, char *utf8_out, size_t utf8_cap)
{
    const char *raw = NULL;
    if (!utf8_cap) return;
    utf8_out[0] = 0;
    if (!nsstr) return;
    __try {
        raw = CSTR0(nsstr);
        if (raw) ansi_to_utf8_safe(raw, utf8_out, utf8_cap);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        utf8_out[0] = 0;
    }
}

static void read_model_name_utf8(Id name, char *utf8_out, size_t utf8_cap)
{
    WCHAR characters[RB_MAX_NAME_LEN + 1];
    unsigned length;
    if (!utf8_cap) return;
    utf8_out[0] = 0;
    if (!name) return;
    __try {
        length = UINT0(name, "length");
        if (length >= _countof(characters) || !length) return;
        /* Classic Foundation's cString encoding can differ from the Windows ACP. */
        ((void (__cdecl *)(Id, Sel, WCHAR *))g_objc_send)(name, SEL("getCharacters:"), characters);
        characters[length] = 0;
        if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, characters, -1, utf8_out, (int)utf8_cap, NULL, NULL))
            utf8_out[0] = 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        utf8_out[0] = 0;
    }
}

static int native_course_update_alert(const void *caller, Id title, Id message,
                                      Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_route_retirement_alert(const void *caller, Id title, Id message,
                                          Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_timetable_sync_alert(const void *caller, Id title, Id message,
                                       Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_path_retirement_alert(const void *caller, Id title, Id message,
                                        Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_treno_course_import_alert(const void *caller, Id title, Id message,
                                             Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_gmodel_catalog_alert(const void *caller, Id title, Id message,
                                       Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_protim_roundtrip_alert(const void *caller, Id title, Id message,
                                         Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_treno_itinerary_alert(const void *caller, Id title, Id message,
                                        Id default_button, Id alternate_button, Id other_button, int *answer);
static int native_trafit_itinerary_alert(const void *caller, Id title, Id message,
                                         Id default_button, Id alternate_button, Id other_button, int *answer);

static int __cdecl intercept_ns_run_alert_panel(Id title, Id msg, Id def_btn, Id alt_btn, Id other_btn)
{
    char title_buf[96];
    char msg_buf[140];
    int answer;
    const void *caller = _ReturnAddress();
    if (native_treno_itinerary_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_trafit_itinerary_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_protim_roundtrip_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_gmodel_catalog_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_course_update_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_route_retirement_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_timetable_sync_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_path_retirement_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer) ||
        native_treno_course_import_alert(caller, title, msg, def_btn, alt_btn, other_btn, &answer))
        return answer;
    g_alert_triggered = 1;
    ++g_policy.alert_block_count;
    read_nsstring_utf8(title, title_buf, sizeof(title_buf));
    read_nsstring_utf8(msg, msg_buf, sizeof(msg_buf));
    _snprintf_s(g_alert_summary, sizeof(g_alert_summary), _TRUNCATE, "%s: %s",
                title_buf[0] ? title_buf : "Alert",
                msg_buf[0] ? msg_buf : "(blocked modal dialog)");
    return 0; /* NSAlertAlternateReturn / cancel */
}

#ifndef RB_TEST_HARNESS
__declspec(naked) static int __cdecl guarded_ns_run_alert_panel(void)
{
    __asm {
        cmp dword ptr [g_in_rpc_call], 0
        je pass_through
        jmp intercept_ns_run_alert_panel
    pass_through:
        cmp dword ptr [g_otd_refusal_from], 0
        je forward
        push eax
        mov eax, dword ptr [esp + 4]
        cmp eax, dword ptr [g_otd_refusal_from]
        jb no_refusal
        cmp eax, dword ptr [g_otd_refusal_until]
        jae no_refusal
        mov dword ptr [g_otd_startup_refusal_seen], 1
    no_refusal:
        pop eax
    forward:
        jmp dword ptr [g_orig_ns_run_alert_panel]
    }
}
#endif

static void signal_status(const WCHAR *kind)
{
    WCHAR token[40];
    WCHAR name[180];
    HANDLE ev;
    DWORD n;
    unsigned idx;
    n = GetEnvironmentVariableW(L"OTRB_SESSION", token, 40);
    if (n != RB_NONCE_LEN) return;
    for (idx = 0; idx < RB_NONCE_LEN; ++idx) {
        if (!((token[idx] >= L'0' && token[idx] <= L'9') ||
              (token[idx] >= L'a' && token[idx] <= L'f'))) {
            return;
        }
    }
    _snwprintf_s(name, 180, _TRUNCATE, L"Local\\OpenTrack.RuntimeBridge.%s.%lu.%s",
                 kind, GetCurrentProcessId(), token);
    ev = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
    if (ev) {
        SetEvent(ev);
        CloseHandle(ev);
    }
}

static void fail_bridge(const char *why)
{
    WCHAR token[40];
    WCHAR name[180];
    DWORD len;
    g_status = -1;
    strncpy_s(g_last_error, sizeof(g_last_error), why, _TRUNCATE);
    len = GetEnvironmentVariableW(L"OTRB_SESSION", token, 40);
    if (len == RB_NONCE_LEN) {
        HANDLE map;
        _snwprintf_s(name, 180, _TRUNCATE, L"Local\\OpenTrack.RuntimeBridge.Error.%lu.%s",
                     GetCurrentProcessId(), token);
        map = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
        if (map) {
            char *view = (char *)MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, 512);
            if (view) {
                strncpy_s(view, 512, g_last_error, _TRUNCATE);
                UnmapViewOfFile(view);
            }
            CloseHandle(map);
        }
    }
    OutputDebugStringA("OpenTrack Runtime Bridge refused activation: ");
    OutputDebugStringA(g_last_error);
    OutputDebugStringA("\n");
    signal_status(L"Failed");
}

static void write_error_json(RbJsonBuf *out, const RbJsonValue *id_val,
                             const char *code, const char *message)
{
    rb_jbuf_init(out);
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "id", 0);
    if (id_val && id_val->type == RB_JSON_NUMBER && id_val->is_int) {
        rb_jbuf_int(out, id_val->int_val);
    } else if (id_val && id_val->type == RB_JSON_STRING) {
        rb_jbuf_str(out, id_val->str_val);
    } else {
        rb_jbuf_null(out);
    }
    rb_jbuf_key(out, "ok", 1);
    rb_jbuf_bool(out, 0);
    rb_jbuf_key(out, "error", 1);
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "code", 0);
    rb_jbuf_str(out, code ? code : "INTERNAL_ERROR");
    rb_jbuf_key(out, "message", 1);
    rb_jbuf_str(out, message ? message : "unknown error");
    rb_jbuf_raw(out, "}}");
}

static void begin_ok_json(RbJsonBuf *out, const RbJsonValue *id_val)
{
    rb_jbuf_init(out);
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "id", 0);
    if (id_val && id_val->type == RB_JSON_NUMBER && id_val->is_int) {
        rb_jbuf_int(out, id_val->int_val);
    } else if (id_val && id_val->type == RB_JSON_STRING) {
        rb_jbuf_str(out, id_val->str_val);
    } else {
        rb_jbuf_null(out);
    }
    rb_jbuf_key(out, "ok", 1);
    rb_jbuf_bool(out, 1);
    rb_jbuf_key(out, "result", 1);
    rb_jbuf_char(out, '{');
}

static void end_ok_json(RbJsonBuf *out)
{
    rb_jbuf_raw(out, "}}");
}

static Id get_controller(void)
{
    Class ns_app = g_lookup("NSApplication");
    Id shared = ns_app ? SEND0(ns_app, "sharedApplication") : NULL;
    return shared ? SEND0(shared, "delegate") : NULL;
}

typedef struct {
    float x;
    float y;
} RbAppKitPoint;

static void ensure_appkit_active(void)
{
    Class app_cls = g_lookup("NSApplication");
    Class evt_cls = g_lookup("NSEvent");
    Id nsapp = app_cls ? SEND0(app_cls, "sharedApplication") : NULL;
    Sel other_sel = SEL("otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:");
    if (!nsapp || !evt_cls) return;
    if (!CHAR1(nsapp, "respondsToSelector:", SEL("isActive")) || CHAR0(nsapp, "isActive")) return;
    if (!CHAR1(nsapp, "respondsToSelector:", SEL("sendEvent:")) ||
        !CHAR1((Id)evt_cls, "respondsToSelector:", other_sel)) return;
    {
        RbAppKitPoint zero = {0.0f, 0.0f};
        Id evt = ((Id (__cdecl *)(Id, Sel, int, RbAppKitPoint, unsigned int, double, int, Id, short, int, int))g_objc_send)(
            (Id)evt_cls, other_sel, 13, zero, 0u, 0.0, 0, NULL, (short)1, 0, 0);
        if (evt) VOID1(nsapp, "sendEvent:", evt);
    }
}

static int doc_is_live(Id doc)
{
    Class doc_cls = g_lookup("OTDocument");
    Id doc_list;
    unsigned count;
    unsigned idx;
    if (!doc || !doc_cls) return 0;
    doc_list = SEND0(doc_cls, "documentList");
    if (!doc_list) return 0;
    count = UINT0(doc_list, "count");
    if (count > 256u) return 0;
    for (idx = 0; idx < count; ++idx) {
        if (AT(doc_list, idx) == doc) return 1;
    }
    return 0;
}

static Id observe_document(const WCHAR *path);
static int live_regular_digest(const WCHAR *path, char hash[65]);
static int live_session_worksheet_is_untitled(Id doc);

static RbDocSlot *resolve_live_doc(const RbJsonValue *params, char *err_code, size_t code_cap,
                                   char *err_msg, size_t msg_cap)
{
    int handle_int = 0;
    RbDocSlot *slot;
    if (!rb_json_as_int(rb_json_get(params, "doc_handle"), &handle_int) || handle_int <= 0) {
        _snprintf_s(err_code, code_cap, _TRUNCATE, "INVALID_PARAMS");
        _snprintf_s(err_msg, msg_cap, _TRUNCATE, "doc_handle must be a positive integer");
        return NULL;
    }
    slot = rb_policy_find_doc(&g_policy, (unsigned)handle_int);
    if (!slot || !slot->doc_ptr) {
        _snprintf_s(err_code, code_cap, _TRUNCATE, "INVALID_HANDLE");
        _snprintf_s(err_msg, msg_cap, _TRUNCATE, "unknown or closed doc_handle");
        return NULL;
    }
    if (!doc_is_live((Id)slot->doc_ptr)) {
        Id retained = slot->retained_worksheet ? (Id)slot->doc_ptr : NULL;
        rb_policy_unregister_doc(&g_policy, slot->handle_id);
        if (retained) VOID0(retained, "release");
        _snprintf_s(err_code, code_cap, _TRUNCATE, "INVALID_HANDLE");
        _snprintf_s(err_msg, msg_cap, _TRUNCATE, "document is no longer present in OTDocument documentList");
        return NULL;
    }
    if (slot->retained_worksheet &&
        (slot->source_path[0] ? observe_document(slot->source_path) != (Id)slot->doc_ptr :
                                !live_session_worksheet_is_untitled((Id)slot->doc_ptr))) {
        _snprintf_s(err_code, code_cap, _TRUNCATE, "LIVE_WORKSHEET_REBOUND");
        _snprintf_s(err_msg, msg_cap, _TRUNCATE, "The original worksheet changed path or now has an ambiguous identity");
        return NULL;
    }
    return slot;
}

static Id find_graphic_by_id(Id doc, int target_id)
{
    Id graphics = doc ? SEND0(doc, "graphicArray") : NULL;
    unsigned count;
    unsigned idx;
    if (!graphics || target_id < 0) return NULL;
    count = UINT0(graphics, "count");
    for (idx = 0; idx < count; ++idx) {
        Id obj = AT(graphics, idx);
        if (obj && INT0(obj, "identification") == target_id) return obj;
    }
    return NULL;
}

static Id find_end_by_id(Id doc, int target_id)
{
    Id obj = find_graphic_by_id(doc, target_id);
    return (obj && CHAR0(obj, "isEndModel")) ? obj : NULL;
}

static Id find_edge_by_id(Id doc, int target_id)
{
    Id obj = find_graphic_by_id(doc, target_id);
    return (obj && CHAR0(obj, "isEdgeModel")) ? obj : NULL;
}

static Id find_element_by_id(Id doc, int target_id)
{
    Id obj = find_graphic_by_id(doc, target_id);
    return (obj && CHAR0(obj, "isElement")) ? obj : NULL;
}

static int apply_edge_attrs(Id edge, const RbJsonValue *params, char *err_msg, size_t err_cap)
{
    const RbJsonValue *val;
    val = rb_json_get(params, "length");
    if (val) {
        int len_val = 0;
        if (!rb_json_as_int(val, &len_val) || len_val <= 0 || len_val > 10000000) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "length must be a positive integer <= 10000000");
            return 0;
        }
        VOID_INT(edge, "setLength:", len_val);
    }
    val = rb_json_get(params, "gradient");
    if (val) {
        double grad = 0.0;
        if (!rb_json_as_double(val, &grad) || grad < -500.0 || grad > 500.0) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "gradient must be finite in [-500, 500]");
            return 0;
        }
        VOID_FLOAT(edge, "setGradient:", (float)grad);
    }
    val = rb_json_get(params, "radius");
    if (val) {
        double radius = 0.0;
        if (!rb_json_as_double(val, &radius) || radius < -1000000.0 || radius > 1000000.0) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "radius must be finite in [-1000000, 1000000]");
            return 0;
        }
        VOID_FLOAT(edge, "setRadius:", (float)radius);
    }
    val = rb_json_get(params, "track_name");
    if (val) {
        const char *text = rb_json_as_string(val);
        char ansi[RB_MAX_NAME_LEN + 2];
        if (!text || !utf8_to_ansi_text(text, ansi, sizeof(ansi))) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "invalid track_name");
            return 0;
        }
        VOID1(edge, "setTrackName:", make_nsstring_ansi(ansi));
    }
    val = rb_json_get(params, "line_name");
    if (val) {
        const char *text = rb_json_as_string(val);
        char ansi[RB_MAX_NAME_LEN + 2];
        if (!text || !utf8_to_ansi_text(text, ansi, sizeof(ansi))) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "invalid line_name");
            return 0;
        }
        VOID1(edge, "setLineName:", make_nsstring_ansi(ansi));
    }
    val = rb_json_get(params, "equal_speed");
    if (val) {
        int eq = 0;
        if (!rb_json_as_bool(val, &eq)) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "equal_speed must be boolean");
            return 0;
        }
        VOID_CHAR(edge, "setEqualSpeed:", (signed char)(eq ? 1 : 0));
    }
    val = rb_json_get(params, "speeds");
    if (val) {
        Id speed_keys;
        unsigned key_count;
        size_t idx;
        if (val->type != RB_JSON_ARRAY || val->count > RB_MAX_SPEED_ENTRIES) {
            _snprintf_s(err_msg, err_cap, _TRUNCATE, "speeds must be an array of at most 64 entries");
            return 0;
        }
        speed_keys = SEND0(edge, "speedKeys");
        key_count = speed_keys ? UINT0(speed_keys, "count") : 0;
        for (idx = 0; idx < val->count; ++idx) {
            const RbJsonValue *entry = val->items[idx];
            int sp_idx = 0;
            int s12 = 0;
            int s21 = 0;
            const RbJsonValue *v12;
            const RbJsonValue *v21;
            if (!entry || entry->type != RB_JSON_OBJECT ||
                !rb_json_as_int(rb_json_get(entry, "index"), &sp_idx) ||
                sp_idx < 0 || (unsigned)sp_idx >= key_count) {
                _snprintf_s(err_msg, err_cap, _TRUNCATE, "invalid speed index");
                return 0;
            }
            v12 = rb_json_get(entry, "speed12");
            if (v12) {
                if (!rb_json_as_int(v12, &s12) || s12 < 0 || s12 > 1000) {
                    _snprintf_s(err_msg, err_cap, _TRUNCATE, "speed12 must be integer in [0, 1000]");
                    return 0;
                }
                VOID_INT2(edge, "setSpeed12:atIndex:", s12, sp_idx);
            }
            v21 = rb_json_get(entry, "speed21");
            if (v21) {
                if (!rb_json_as_int(v21, &s21) || s21 < 0 || s21 > 1000) {
                    _snprintf_s(err_msg, err_cap, _TRUNCATE, "speed21 must be integer in [0, 1000]");
                    return 0;
                }
                VOID_INT2(edge, "setSpeed21:atIndex:", s21, sp_idx);
            }
        }
    }
    return 1;
}

typedef struct {
    RbOp op;
    const RbJsonValue *id_val;
    const RbJsonValue *params;
    RbJsonBuf response;
    HANDLE infraatlas_file;
    HANDLE worksheet_revert_guard;
} RbExecCtx;

static int isolated_defaults_match(void)
{
    Id defaults = SEND0(g_lookup("NSUserDefaults"), "standardUserDefaults");
    Id search = SEND0(defaults, "searchList");
    char argument[64], application[64], global[64];
    if (!g_expected_defaults_domain[0] || !search || UINT0(search, "count") < 3u) return 0;
    /* Foundation writes to the application domain at search-list index 1. */
    read_nsstring_utf8(AT(search, 0), argument, sizeof(argument));
    read_nsstring_utf8(AT(search, 1), application, sizeof(application));
    read_nsstring_utf8(AT(search, 2), global, sizeof(global));
    return !strcmp(argument, "NSArgumentDomain") && !strcmp(application, g_expected_defaults_domain) &&
           !strcmp(global, "NSGlobalDomain");
}

static void handle_health(RbExecCtx *ctx)
{
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "bridge_version", 0);
    rb_jbuf_str(&ctx->response, RB_BRIDGE_VERSION);
    rb_jbuf_key(&ctx->response, "allowlisted_ops", 1);
    rb_jbuf_uint(&ctx->response, rb_policy_allowlist_count());
    rb_jbuf_key(&ctx->response, "observation_only", 1);
    rb_jbuf_raw(&ctx->response, g_observe_root[0] ? "true" : "false");
    if (g_gui_runfile[0]) {
        rb_jbuf_key(&ctx->response, "gui_runfile", 1);
        rb_jbuf_bool(&ctx->response, 1);
    }
    if (g_gui_ott_run) {
        rb_jbuf_key(&ctx->response, "gui_ott", 1);
        rb_jbuf_bool(&ctx->response, 1);
    }
    if (g_puls_inspection) {
        rb_jbuf_key(&ctx->response, "puls_inspection", 1);
        rb_jbuf_bool(&ctx->response, 1);
    }
    if (g_expected_defaults_domain[0]) {
        rb_jbuf_key(&ctx->response, "isolated_defaults_domain", 1);
        rb_jbuf_str(&ctx->response, isolated_defaults_match() ? g_expected_defaults_domain : "");
    }
    if (g_otd_loopback_only) {
        rb_jbuf_key(&ctx->response, "otd_loopback_only", 1);
        rb_jbuf_raw(&ctx->response, "true");
        rb_jbuf_key(&ctx->response, "otd_original_startup_refusal_seen", 1);
        rb_jbuf_raw(&ctx->response, g_otd_startup_refusal_seen ? "true" : "false");
    }
    rb_jbuf_key(&ctx->response, "class_contracts", 1);
    rb_jbuf_uint(&ctx->response, RB_CLASS_COUNT);
    rb_jbuf_key(&ctx->response, "ivar_contracts", 1);
    rb_jbuf_uint(&ctx->response, RB_IVAR_COUNT);
    rb_jbuf_key(&ctx->response, "method_contracts", 1);
    rb_jbuf_uint(&ctx->response, RB_METHOD_COUNT);
    rb_jbuf_key(&ctx->response, "ui_thread_id", 1);
    rb_jbuf_uint(&ctx->response, g_policy.ui_thread_id);
    rb_jbuf_key(&ctx->response, "world_epoch", 1);
    rb_jbuf_uint(&ctx->response, g_policy.world_epoch);
    rb_jbuf_key(&ctx->response, "active_documents", 1);
    rb_jbuf_uint(&ctx->response, rb_policy_active_doc_count(&g_policy));
    rb_jbuf_key(&ctx->response, "alert_block_count", 1);
    rb_jbuf_uint(&ctx->response, g_policy.alert_block_count);
    rb_jbuf_key(&ctx->response, "mock_mode", 1);
#ifdef RB_TEST_HARNESS
    rb_jbuf_bool(&ctx->response, 1);
#else
    rb_jbuf_bool(&ctx->response, 0);
#endif
    end_ok_json(&ctx->response);
}

static void handle_open_document(RbExecCtx *ctx)
{
    const char *path_utf8 = rb_json_as_string(rb_json_get(ctx->params, "file_path"));
    const RbJsonValue *no_img_val = rb_json_get(ctx->params, "open_without_images");
    int open_without_images = 1;
    WCHAR wide_path[RB_MAX_PATH_LEN];
    char ansi_path[RB_MAX_PATH_LEN];
    char err[192];
    Id controller;
    Id ns_path;
    Id doc;
    unsigned handle;
    RbDocSlot *slot;

    if (no_img_val && !rb_json_as_bool(no_img_val, &open_without_images)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "open_without_images must be boolean");
        return;
    }
    if (!rb_policy_validate_open_path(path_utf8, wide_path, RB_MAX_PATH_LEN,
                                      ansi_path, RB_MAX_PATH_LEN, err, sizeof(err))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PATH", err);
        return;
    }
    controller = get_controller();
    if (!controller) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "OTController delegate unavailable");
        return;
    }
    ns_path = make_nsstring_ansi(ansi_path);
    doc = SEND_OPEN(controller, "doOpen:asGModel:openWithoutImages:", ns_path, 0,
                    (signed char)(open_without_images ? 1 : 0));
    if (!doc) {
        write_error_json(&ctx->response, ctx->id_val, "OPEN_FAILED", "doOpen:asGModel:openWithoutImages: returned nil");
        return;
    }
    handle = rb_policy_register_doc(&g_policy, doc, wide_path);
    if (!handle) {
        write_error_json(&ctx->response, ctx->id_val, "DOC_LIMIT", "maximum tracked open documents exceeded");
        return;
    }
    slot = rb_policy_find_doc(&g_policy, handle);
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0);
    rb_jbuf_uint(&ctx->response, handle);
    rb_jbuf_key(&ctx->response, "doc_epoch", 1);
    rb_jbuf_uint(&ctx->response, slot ? slot->doc_epoch : g_policy.world_epoch);
    rb_jbuf_key(&ctx->response, "file_path", 1);
    rb_jbuf_str(&ctx->response, path_utf8);
    end_ok_json(&ctx->response);
}

static void handle_close_document(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    Id controller;
    unsigned handle;
    signed char closed;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    controller = get_controller();
    if (!controller) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "OTController delegate unavailable");
        return;
    }
    handle = slot->handle_id;
    if (slot->retained_worksheet) {
        write_error_json(&ctx->response, ctx->id_val, "LIVE_WORKSHEET_CLOSE_REQUIRES_GUI",
                         "Close a continued worksheet through the original GUI to keep its save confirmation");
        return;
    }
    closed = BOOL_CLOSE(controller, "docClose:ask:", (Id)slot->doc_ptr, 0);
    rb_policy_unregister_doc(&g_policy, handle);
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0);
    rb_jbuf_uint(&ctx->response, handle);
    rb_jbuf_key(&ctx->response, "closed", 1);
    rb_jbuf_bool(&ctx->response, closed != 0);
    rb_jbuf_key(&ctx->response, "world_epoch", 1);
    rb_jbuf_uint(&ctx->response, g_policy.world_epoch);
    end_ok_json(&ctx->response);
}

static void handle_save_as(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    const char *target_utf8 = rb_json_as_string(rb_json_get(ctx->params, "target_path"));
    WCHAR wide_target[RB_MAX_PATH_LEN];
    char ansi_target[RB_MAX_PATH_LEN];
    Class archiver_cls;
    Id ns_target;
    signed char ok;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!rb_policy_validate_fresh_save_path(&g_policy, target_utf8,
                                            wide_target, RB_MAX_PATH_LEN,
                                            ansi_target, RB_MAX_PATH_LEN,
                                            err_msg, sizeof(err_msg))) {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED", err_msg);
        return;
    }
    archiver_cls = g_lookup("NSArchiver");
    if (!archiver_cls) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "NSArchiver class unavailable");
        return;
    }
    ns_target = make_nsstring_ansi(ansi_target);
    ok = BOOL2(archiver_cls, "archiveRootObject:toFile:", (Id)slot->doc_ptr, ns_target);
    if (!ok) {
        write_error_json(&ctx->response, ctx->id_val, "SAVE_FAILED", "NSArchiver archiveRootObject:toFile: returned NO");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0);
    rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "saved", 1);
    rb_jbuf_bool(&ctx->response, 1);
    rb_jbuf_key(&ctx->response, "target_path", 1);
    rb_jbuf_str(&ctx->response, target_utf8);
    end_ok_json(&ctx->response);
}

static unsigned observe_float_bits(float value);

static void handle_snapshot_graph(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    Id doc;
    Id graphics;
    unsigned count;
    unsigned idx;
    int first_end = 1;
    int first_edge = 1;
    int first_elem = 1;
    int include_edge_name_presence = 0, include_edge_attributes = 0;
    const RbJsonValue *name_presence = rb_json_get(ctx->params, "include_edge_name_presence");
    const RbJsonValue *attributes = rb_json_get(ctx->params, "include_edge_attributes");
    char file_utf8[RB_MAX_PATH_LEN];
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    doc = (Id)slot->doc_ptr;
    if ((name_presence && !rb_json_as_bool(name_presence, &include_edge_name_presence)) ||
        (attributes && !rb_json_as_bool(attributes, &include_edge_attributes))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Edge snapshot options must be booleans");
        return;
    }
    graphics = SEND0(doc, "graphicArray");
    count = graphics ? UINT0(graphics, "count") : 0;
    read_nsstring_utf8(SEND0(doc, "docFileName"), file_utf8, sizeof(file_utf8));

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "doc_handle", 0);
    rb_jbuf_uint(&ctx->response, slot->handle_id);
    rb_jbuf_key(&ctx->response, "file_path", 1);
    rb_jbuf_str(&ctx->response, file_utf8);
    rb_jbuf_key(&ctx->response, "world_epoch", 1);
    rb_jbuf_uint(&ctx->response, g_policy.world_epoch);

    rb_jbuf_key(&ctx->response, "ends", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < count; ++idx) {
        Id obj = AT(graphics, idx);
        OtLoc loc;
        Id rel, e1, e2, elem, rlist;
        char vname[RB_MAX_NAME_LEN + 1];
        if (!obj || !CHAR0(obj, "isEndModel")) continue;
        memset(&loc, 0, sizeof(loc));
        VOID_LOC_OUT(obj, "loc:", &loc);
        rel = SEND0(obj, "related");
        e1 = SEND0(obj, "getFirstEdge");
        e2 = SEND0(obj, "getSecondEdge");
        elem = SEND0(obj, "element");
        rlist = SEND0(obj, "routeList");
        read_model_name_utf8(SEND0(obj, "vertexName"), vname, sizeof(vname));
        if (!first_end) rb_jbuf_char(&ctx->response, ',');
        first_end = 0;
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "id", 0); rb_jbuf_int(&ctx->response, INT0(obj, "identification"));
        rb_jbuf_key(&ctx->response, "related_id", 1); rb_jbuf_int(&ctx->response, rel ? INT0(rel, "identification") : 0);
        rb_jbuf_key(&ctx->response, "x", 1); rb_jbuf_double(&ctx->response, loc.origin.x);
        rb_jbuf_key(&ctx->response, "y", 1); rb_jbuf_double(&ctx->response, loc.origin.y);
        rb_jbuf_key(&ctx->response, "align_x", 1); rb_jbuf_int(&ctx->response, loc.align.x);
        rb_jbuf_key(&ctx->response, "align_y", 1); rb_jbuf_int(&ctx->response, loc.align.y);
        rb_jbuf_key(&ctx->response, "station_end_type", 1); rb_jbuf_int(&ctx->response, INT0(obj, "stationEndType"));
        rb_jbuf_key(&ctx->response, "vertex_name", 1); rb_jbuf_str(&ctx->response, vname);
        rb_jbuf_key(&ctx->response, "first_edge_id", 1); rb_jbuf_int(&ctx->response, e1 ? INT0(e1, "identification") : 0);
        rb_jbuf_key(&ctx->response, "second_edge_id", 1); rb_jbuf_int(&ctx->response, e2 ? INT0(e2, "identification") : 0);
        rb_jbuf_key(&ctx->response, "element_id", 1); rb_jbuf_int(&ctx->response, elem ? INT0(elem, "identification") : 0);
        rb_jbuf_key(&ctx->response, "is_switch", 1); rb_jbuf_bool(&ctx->response, CHAR0(obj, "isSwitch") != 0);
        rb_jbuf_key(&ctx->response, "switch_time_s", 1); rb_jbuf_double(&ctx->response, FLOAT0(obj, "switchTime_s"));
        rb_jbuf_key(&ctx->response, "switch_default_position", 1); rb_jbuf_int(&ctx->response, INT0(obj, "switchDefaultPosition"));
        rb_jbuf_key(&ctx->response, "has_insulated_joint", 1); rb_jbuf_bool(&ctx->response, CHAR0(obj, "hasInsulatedJoint") != 0);
        rb_jbuf_key(&ctx->response, "has_axle_counter", 1); rb_jbuf_bool(&ctx->response, CHAR0(obj, "hasAxleCounter") != 0);
        rb_jbuf_key(&ctx->response, "route_count", 1); rb_jbuf_uint(&ctx->response, rlist ? UINT0(rlist, "count") : 0);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');

    rb_jbuf_key(&ctx->response, "edges", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < count; ++idx) {
        Id obj = AT(graphics, idx);
        Id e1, e2, elem, xto, xfrom, skeys, track_name, line_name;
        unsigned skey_n;
        char tname[RB_MAX_NAME_LEN + 1];
        char lname[RB_MAX_NAME_LEN + 1];
        if (!obj || !CHAR0(obj, "isEdgeModel")) continue;
        e1 = SEND0(obj, "end1");
        e2 = SEND0(obj, "end2");
        elem = SEND0(obj, "element");
        xto = SEND0(obj, "xLinkTo");
        xfrom = SEND0(obj, "xLinkFrom");
        skeys = SEND0(obj, "speedKeys");
        skey_n = skeys ? UINT0(skeys, "count") : 0;
        track_name = SEND0(obj, "trackName");
        line_name = SEND0(obj, "lineName");
        read_model_name_utf8(track_name, tname, sizeof(tname));
        read_model_name_utf8(line_name, lname, sizeof(lname));
        if (!first_edge) rb_jbuf_char(&ctx->response, ',');
        first_edge = 0;
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "id", 0); rb_jbuf_int(&ctx->response, INT0(obj, "identification"));
        rb_jbuf_key(&ctx->response, "end1_id", 1); rb_jbuf_int(&ctx->response, e1 ? INT0(e1, "identification") : 0);
        rb_jbuf_key(&ctx->response, "end2_id", 1); rb_jbuf_int(&ctx->response, e2 ? INT0(e2, "identification") : 0);
        rb_jbuf_key(&ctx->response, "element_id", 1); rb_jbuf_int(&ctx->response, elem ? INT0(elem, "identification") : 0);
        rb_jbuf_key(&ctx->response, "length", 1); rb_jbuf_int(&ctx->response, INT0(obj, "length"));
        rb_jbuf_key(&ctx->response, "gradient", 1); rb_jbuf_double(&ctx->response, FLOAT0(obj, "gradient"));
        rb_jbuf_key(&ctx->response, "radius", 1); rb_jbuf_double(&ctx->response, FLOAT0(obj, "radius"));
        rb_jbuf_key(&ctx->response, "track_name", 1); rb_jbuf_str(&ctx->response, tname);
        rb_jbuf_key(&ctx->response, "line_name", 1); rb_jbuf_str(&ctx->response, lname);
        if (include_edge_name_presence) {
            rb_jbuf_key(&ctx->response, "track_name_is_nil", 1); rb_jbuf_bool(&ctx->response, track_name == NULL);
            rb_jbuf_key(&ctx->response, "line_name_is_nil", 1); rb_jbuf_bool(&ctx->response, line_name == NULL);
        }
        rb_jbuf_key(&ctx->response, "equal_speed", 1); rb_jbuf_bool(&ctx->response, CHAR0(obj, "equalSpeed") != 0);
        if (include_edge_attributes) {
            rb_jbuf_key(&ctx->response, "tunnel_type_raw", 1); rb_jbuf_int(&ctx->response, INT0(obj, "trackType"));
            rb_jbuf_key(&ctx->response, "loop_type_raw", 1); rb_jbuf_int(&ctx->response, INT0(obj, "loopType"));
            rb_jbuf_key(&ctx->response, "dlink_type_raw", 1); rb_jbuf_int(&ctx->response, INT0(obj, "dLinkType"));
            rb_jbuf_key(&ctx->response, "rack_rail", 1); rb_jbuf_bool(&ctx->response, CHAR0(obj, "rackRail") != 0);
            rb_jbuf_key(&ctx->response, "gradient_f32_bits", 1);
            rb_jbuf_uint(&ctx->response, observe_float_bits(FLOAT0(obj, "gradient")));
            rb_jbuf_key(&ctx->response, "radius_f32_bits", 1);
            rb_jbuf_uint(&ctx->response, observe_float_bits(FLOAT0(obj, "radius")));
        }
        rb_jbuf_key(&ctx->response, "xlink_to_id", 1); rb_jbuf_int(&ctx->response, xto ? INT0(xto, "identification") : 0);
        rb_jbuf_key(&ctx->response, "xlink_from_id", 1); rb_jbuf_int(&ctx->response, xfrom ? INT0(xfrom, "identification") : 0);
        rb_jbuf_key(&ctx->response, "speed_key_count", 1); rb_jbuf_uint(&ctx->response, skey_n);
        rb_jbuf_key(&ctx->response, "speed12_0", 1); rb_jbuf_int(&ctx->response, skey_n > 0 ? INT_INT(obj, "speed12AtIndex:", 0) : 0);
        rb_jbuf_key(&ctx->response, "speed21_0", 1); rb_jbuf_int(&ctx->response, skey_n > 0 ? INT_INT(obj, "speed21AtIndex:", 0) : 0);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');

    rb_jbuf_key(&ctx->response, "elements", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < count; ++idx) {
        Id obj = AT(graphics, idx);
        Id ends_arr;
        unsigned end_n;
        unsigned jdx;
        if (!obj || !CHAR0(obj, "isElement")) continue;
        ends_arr = SEND0(obj, "ends");
        end_n = ends_arr ? UINT0(ends_arr, "count") : 0;
        if (!first_elem) rb_jbuf_char(&ctx->response, ',');
        first_elem = 0;
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "id", 0); rb_jbuf_int(&ctx->response, INT0(obj, "identification"));
        rb_jbuf_key(&ctx->response, "end_ids", 1);
        rb_jbuf_char(&ctx->response, '[');
        for (jdx = 0; jdx < end_n; ++jdx) {
            Id member = AT(ends_arr, jdx);
            if (jdx > 0) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_int(&ctx->response, member ? INT0(member, "identification") : 0);
        }
        rb_jbuf_raw(&ctx->response, "]}");
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
}

static void handle_create_double_vertex(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    double coord_x = 0.0;
    double coord_y = 0.0;
    const char *orient_str = rb_json_as_string(rb_json_get(ctx->params, "orientation"));
    const RbJsonValue *type_val = rb_json_get(ctx->params, "station_end_type");
    const RbJsonValue *vname_val = rb_json_get(ctx->params, "vertex_name");
    int station_end_type = 1;
    int is_vertical = 0;
    char ansi_name[RB_MAX_NAME_LEN + 2];
    int has_name = 0;
    OtLoc loc1, loc2;
    Id doc, doc_view, end1, end2, elem1, elem2;
    Class end_cls, elem_cls;

    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!rb_json_as_double(rb_json_get(ctx->params, "x"), &coord_x) ||
        !rb_json_as_double(rb_json_get(ctx->params, "y"), &coord_y) ||
        !rb_policy_validate_finite_coord(coord_x) ||
        !rb_policy_validate_finite_coord(coord_y)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "x and y must be finite coordinates");
        return;
    }
    if (!rb_policy_validate_orientation(orient_str ? orient_str : "horizontal", &is_vertical)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "orientation must be horizontal or vertical");
        return;
    }
    if (type_val) {
        if (!rb_json_as_int(type_val, &station_end_type) || !rb_policy_validate_station_end_type(station_end_type)) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "station_end_type must be 1 or 2");
            return;
        }
    }
    if (vname_val && vname_val->type != RB_JSON_NULL) {
        const char *text = rb_json_as_string(vname_val);
        if (!text || !utf8_to_ansi_text(text, ansi_name, sizeof(ansi_name))) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "invalid vertex_name");
            return;
        }
        has_name = 1;
    }
    doc = (Id)slot->doc_ptr;
    doc_view = SEND0(doc, "documentView");
    end_cls = g_lookup("OTEndModel");
    elem_cls = g_lookup("OTElement");
    if (!doc_view || !end_cls || !elem_cls) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "documentView or OTEndModel/OTElement unavailable");
        return;
    }
    loc1.origin.x = (float)coord_x;
    loc1.origin.y = (float)coord_y;
    loc2.origin.x = (float)coord_x;
    loc2.origin.y = (float)coord_y;
    if (!is_vertical) {
        loc1.align.x = 1; loc1.align.y = 0;
        loc2.align.x = 2; loc2.align.y = 0;
    } else {
        loc1.align.x = 0; loc1.align.y = 4;
        loc2.align.x = 0; loc2.align.y = 3;
    }
    end1 = SEND_LOC_VIEW(SEND0(end_cls, "alloc"), "init::", &loc1, doc_view);
    end2 = SEND_LOC_VIEW(SEND0(end_cls, "alloc"), "init::", &loc2, doc_view);
    if (!end1 || !end2) {
        write_error_json(&ctx->response, ctx->id_val, "CREATE_FAILED", "OTEndModel init:: returned nil");
        return;
    }
    VOID_INT(end1, "setStationEndType:", station_end_type);
    VOID_INT(end2, "setStationEndType:", station_end_type);
    VOID1(end1, "setRelated:", end2);
    VOID1(end2, "setRelated:", end1);
    elem1 = SEND1(SEND0(elem_cls, "alloc"), "initWithEnd:", end1);
    elem2 = SEND1(SEND0(elem_cls, "alloc"), "initWithEnd:", end2);
    if (has_name) {
        Id ns_name = make_nsstring_ansi(ansi_name);
        VOID1(end1, "setVertexName:", ns_name);
        VOID1(end2, "setVertexName:", ns_name);
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "end1_id", 0); rb_jbuf_int(&ctx->response, INT0(end1, "identification"));
    rb_jbuf_key(&ctx->response, "end2_id", 1); rb_jbuf_int(&ctx->response, INT0(end2, "identification"));
    rb_jbuf_key(&ctx->response, "element1_id", 1); rb_jbuf_int(&ctx->response, elem1 ? INT0(elem1, "identification") : 0);
    rb_jbuf_key(&ctx->response, "element2_id", 1); rb_jbuf_int(&ctx->response, elem2 ? INT0(elem2, "identification") : 0);
    end_ok_json(&ctx->response);
}

static void handle_create_edge(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    int end1_id = 0;
    int end2_id = 0;
    Id doc, doc_view, end1, end2, edge, elem;
    Class edge_cls;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!rb_json_as_int(rb_json_get(ctx->params, "end1_id"), &end1_id) ||
        !rb_json_as_int(rb_json_get(ctx->params, "end2_id"), &end2_id) ||
        end1_id < 0 || end2_id < 0 || end1_id == end2_id) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "end1_id and end2_id must be distinct non-negative integers");
        return;
    }
    doc = (Id)slot->doc_ptr;
    doc_view = SEND0(doc, "documentView");
    end1 = find_end_by_id(doc, end1_id);
    end2 = find_end_by_id(doc, end2_id);
    if (!doc_view || !end1 || !end2) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "end1_id or end2_id not found in document");
        return;
    }
    if (SEND0(end1, "related") == end2) {
        write_error_json(&ctx->response, ctx->id_val, "TOPOLOGY_ERROR", "cannot connect an end directly to its paired related end");
        return;
    }
    if ((SEND0(end1, "getFirstEdge") && SEND0(end1, "getSecondEdge")) ||
        (SEND0(end2, "getFirstEdge") && SEND0(end2, "getSecondEdge"))) {
        write_error_json(&ctx->response, ctx->id_val, "TOPOLOGY_ERROR", "endpoint already has maximum 2 connected edges");
        return;
    }
    edge_cls = g_lookup("OTEdgeModel");
    if (!edge_cls) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "OTEdgeModel class unavailable");
        return;
    }
    edge = SEND3(SEND0(edge_cls, "alloc"), "initFromEnds:::", end1, end2, doc_view);
    if (!edge) {
        write_error_json(&ctx->response, ctx->id_val, "CREATE_FAILED", "OTEdgeModel initFromEnds::: returned nil");
        return;
    }
    if (!apply_edge_attrs(edge, ctx->params, err_msg, sizeof(err_msg))) {
        VOID0(edge, "delete");
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", err_msg);
        return;
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;
    elem = SEND0(edge, "element");

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "edge_id", 0); rb_jbuf_int(&ctx->response, INT0(edge, "identification"));
    rb_jbuf_key(&ctx->response, "end1_id", 1); rb_jbuf_int(&ctx->response, end1_id);
    rb_jbuf_key(&ctx->response, "end2_id", 1); rb_jbuf_int(&ctx->response, end2_id);
    rb_jbuf_key(&ctx->response, "element_id", 1); rb_jbuf_int(&ctx->response, elem ? INT0(elem, "identification") : 0);
    end_ok_json(&ctx->response);
}

static void handle_set_edge_attrs(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    int edge_id = 0;
    Id doc, edge;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!rb_json_as_int(rb_json_get(ctx->params, "edge_id"), &edge_id) || edge_id < 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "edge_id must be a non-negative integer");
        return;
    }
    doc = (Id)slot->doc_ptr;
    edge = find_edge_by_id(doc, edge_id);
    if (!edge) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "edge_id not found in document");
        return;
    }
    if (!apply_edge_attrs(edge, ctx->params, err_msg, sizeof(err_msg))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", err_msg);
        return;
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "edge_id", 0); rb_jbuf_int(&ctx->response, edge_id);
    rb_jbuf_key(&ctx->response, "updated", 1); rb_jbuf_bool(&ctx->response, 1);
    end_ok_json(&ctx->response);
}

static void handle_set_end_attrs(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    int end_id = 0;
    Id doc, end_obj;
    const RbJsonValue *val;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!rb_json_as_int(rb_json_get(ctx->params, "end_id"), &end_id) || end_id < 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "end_id must be a non-negative integer");
        return;
    }
    doc = (Id)slot->doc_ptr;
    end_obj = find_end_by_id(doc, end_id);
    if (!end_obj) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "end_id not found in document");
        return;
    }
    val = rb_json_get(ctx->params, "vertex_name");
    if (val) {
        const char *text = rb_json_as_string(val);
        char ansi[RB_MAX_NAME_LEN + 2];
        if (!text || !utf8_to_ansi_text(text, ansi, sizeof(ansi))) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "invalid vertex_name");
            return;
        }
        VOID1(end_obj, "setVertexName:", make_nsstring_ansi(ansi));
    }
    val = rb_json_get(ctx->params, "station_end_type");
    if (val) {
        int stype = 0;
        if (!rb_json_as_int(val, &stype) || !rb_policy_validate_station_end_type(stype)) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "station_end_type must be 1 or 2");
            return;
        }
        VOID_INT(end_obj, "setStationEndType:", stype);
    }
    val = rb_json_get(ctx->params, "switch_time_s");
    if (val) {
        double st = 0.0;
        if (!rb_json_as_double(val, &st) || st < 0.0 || st > 3600.0) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "switch_time_s must be in [0, 3600]");
            return;
        }
        VOID_FLOAT(end_obj, "setSwitchTime_s:", (float)st);
    }
    val = rb_json_get(ctx->params, "switch_default_position");
    if (val) {
        int pos = 0;
        if (!rb_json_as_int(val, &pos) || !rb_policy_validate_switch_default_pos(pos)) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "switch_default_position must be 1 or 2");
            return;
        }
        VOID_INT(end_obj, "setSwitchDefaultPosition:", pos);
    }
    val = rb_json_get(ctx->params, "has_insulated_joint");
    if (val) {
        int flag = 0;
        if (!rb_json_as_bool(val, &flag)) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "has_insulated_joint must be boolean");
            return;
        }
        VOID_CHAR(end_obj, "setHasInsulatedJoint:", (signed char)(flag ? 1 : 0));
    }
    val = rb_json_get(ctx->params, "has_axle_counter");
    if (val) {
        int flag = 0;
        if (!rb_json_as_bool(val, &flag)) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "has_axle_counter must be boolean");
            return;
        }
        VOID_CHAR(end_obj, "setHasAxleCounter:", (signed char)(flag ? 1 : 0));
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "end_id", 0); rb_jbuf_int(&ctx->response, end_id);
    rb_jbuf_key(&ctx->response, "updated", 1); rb_jbuf_bool(&ctx->response, 1);
    end_ok_json(&ctx->response);
}

static void handle_merge_elements(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    const RbJsonValue *ids_val = rb_json_get(ctx->params, "edge_ids");
    Id edges[RB_MAX_BATCH_IDS];
    int edge_ids[RB_MAX_BATCH_IDS];
    size_t idx, jdx;
    Id doc, anchor_elem, ends_arr;
    unsigned end_n;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!ids_val || ids_val->type != RB_JSON_ARRAY || ids_val->count < 2 || ids_val->count > RB_MAX_BATCH_IDS) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "edge_ids must contain 2..512 edge IDs");
        return;
    }
    doc = (Id)slot->doc_ptr;
    for (idx = 0; idx < ids_val->count; ++idx) {
        int eid = 0;
        Id edge;
        if (!rb_json_as_int(ids_val->items[idx], &eid) || eid < 0) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "edge_ids entries must be non-negative integers");
            return;
        }
        for (jdx = 0; jdx < idx; ++jdx) {
            if (edge_ids[jdx] == eid) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "duplicate edge_id in edge_ids");
                return;
            }
        }
        edge = find_edge_by_id(doc, eid);
        if (!edge || !SEND0(edge, "element")) {
            write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "edge_id not found or missing OTElement");
            return;
        }
        edge_ids[idx] = eid;
        edges[idx] = edge;
    }
    anchor_elem = SEND0(edges[0], "element");
    for (idx = 1; idx < ids_val->count; ++idx) {
        anchor_elem = SEND2(anchor_elem, "unionEdgeElements::", edges[0], edges[idx]);
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;

    ends_arr = anchor_elem ? SEND0(anchor_elem, "ends") : NULL;
    end_n = ends_arr ? UINT0(ends_arr, "count") : 0;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "merged_element_id", 0);
    rb_jbuf_int(&ctx->response, anchor_elem ? INT0(anchor_elem, "identification") : 0);
    rb_jbuf_key(&ctx->response, "edge_ids", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < ids_val->count; ++idx) {
        if (idx > 0) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, edge_ids[idx]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "end_ids", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (jdx = 0; jdx < end_n; ++jdx) {
        Id member = AT(ends_arr, (unsigned)jdx);
        if (jdx > 0) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, member ? INT0(member, "identification") : 0);
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
}

static void write_safety_element_json(RbJsonBuf *out, Id element)
{
    Id ends = SEND0(element, "ends");
    unsigned end_count = ends ? UINT0(ends, "count") : 0;
    unsigned end_idx;
    rb_jbuf_char(out, '{');
    rb_jbuf_key(out, "element_id", 0);
    rb_jbuf_int(out, INT0(element, "identification"));
    rb_jbuf_key(out, "end_ids", 1);
    rb_jbuf_char(out, '[');
    for (end_idx = 0; end_idx < end_count; ++end_idx) {
        Id end = AT(ends, end_idx);
        if (end_idx) rb_jbuf_char(out, ',');
        rb_jbuf_int(out, INT0(end, "identification"));
    }
    rb_jbuf_raw(out, "]}");
}

static void write_safety_elements_json(RbJsonBuf *out, Id doc)
{
    Id graphics = SEND0(doc, "graphicArray");
    unsigned graphic_count = graphics ? UINT0(graphics, "count") : 0;
    unsigned idx;
    int first_element = 1;
    rb_jbuf_char(out, '[');
    for (idx = 0; idx < graphic_count; ++idx) {
        Id element = AT(graphics, idx);
        if (!element || !CHAR0(element, "isElement")) continue;
        if (!first_element) rb_jbuf_char(out, ',');
        first_element = 0;
        write_safety_element_json(out, element);
    }
    rb_jbuf_char(out, ']');
}

static void write_selected_safety_elements_json(RbJsonBuf *out, const Id *elements, size_t count)
{
    size_t idx;
    rb_jbuf_char(out, '[');
    for (idx = 0; idx < count; ++idx) {
        if (idx) rb_jbuf_char(out, ',');
        write_safety_element_json(out, elements[idx]);
    }
    rb_jbuf_char(out, ']');
}

static void handle_reset_elements(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    const RbJsonValue *elem_ids_val = rb_json_get(ctx->params, "element_ids");
    const RbJsonValue *edge_ids_val = rb_json_get(ctx->params, "edge_ids");
    Id targets[RB_MAX_BATCH_IDS];
    Id orphans[RB_MAX_BATCH_IDS];
    int target_ids[RB_MAX_BATCH_IDS];
    int orphan_ids[RB_MAX_BATCH_IDS];
    size_t target_count = 0;
    size_t orphan_count = 0;
    size_t idx, jdx;
    Id doc, elem_array, orphan_array;
    RbJsonBuf before_json;
    RbJsonBuf selected_before_json;
    Class arr_cls;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    doc = (Id)slot->doc_ptr;
    if (elem_ids_val && elem_ids_val->type != RB_JSON_ARRAY && elem_ids_val->type != RB_JSON_NULL ||
        edge_ids_val && edge_ids_val->type != RB_JSON_ARRAY && edge_ids_val->type != RB_JSON_NULL) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "element_ids and edge_ids must be arrays");
        return;
    }
    if (elem_ids_val && elem_ids_val->type == RB_JSON_ARRAY) {
        for (idx = 0; idx < elem_ids_val->count; ++idx) {
            int el_id = 0;
            Id el_obj;
            int dup = 0;
            if (!rb_json_as_int(elem_ids_val->items[idx], &el_id) || el_id < 0) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "element_ids must contain non-negative integers");
                return;
            }
            el_obj = find_element_by_id(doc, el_id);
            if (!el_obj) {
                write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "element_id not found in document");
                return;
            }
            for (jdx = 0; jdx < target_count; ++jdx) if (targets[jdx] == el_obj) { dup = 1; break; }
            if (!dup) {
                if (target_count >= RB_MAX_BATCH_IDS) {
                    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "too many distinct Safety Elements");
                    return;
                }
                targets[target_count] = el_obj;
                target_ids[target_count++] = el_id;
            }
        }
    }
    if (edge_ids_val && edge_ids_val->type == RB_JSON_ARRAY) {
        for (idx = 0; idx < edge_ids_val->count; ++idx) {
            int eid = 0;
            Id edge_obj, el_obj;
            int dup = 0;
            if (!rb_json_as_int(edge_ids_val->items[idx], &eid) || eid < 0) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "edge_ids must contain non-negative integers");
                return;
            }
            edge_obj = find_edge_by_id(doc, eid);
            el_obj = edge_obj ? SEND0(edge_obj, "element") : NULL;
            if (!el_obj) {
                if (!edge_obj) {
                    write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "edge_id not found in document");
                    return;
                }
                if (orphan_count >= RB_MAX_BATCH_IDS) {
                    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "too many ungrouped edge IDs");
                    return;
                }
                for (jdx = 0; jdx < orphan_count; ++jdx) if (orphans[jdx] == edge_obj) { dup = 1; break; }
                if (!dup) {
                    orphans[orphan_count] = edge_obj;
                    orphan_ids[orphan_count++] = eid;
                }
                continue;
            }
            eid = INT0(el_obj, "identification");
            for (jdx = 0; jdx < target_count; ++jdx) if (targets[jdx] == el_obj) { dup = 1; break; }
            if (!dup) {
                if (target_count >= RB_MAX_BATCH_IDS) {
                    write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "too many distinct Safety Elements");
                    return;
                }
                targets[target_count] = el_obj;
                target_ids[target_count++] = eid;
            }
        }
    }
    if (target_count == 0 && orphan_count == 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "provide non-empty element_ids or edge_ids");
        return;
    }
    arr_cls = g_lookup("NSMutableArray");
    if (!arr_cls) {
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "NSMutableArray class unavailable");
        return;
    }
    rb_jbuf_init(&before_json);
    rb_jbuf_init(&selected_before_json);
    if (before_json.failed || selected_before_json.failed) {
        rb_jbuf_free(&before_json);
        rb_jbuf_free(&selected_before_json);
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "could not allocate before-state receipt");
        return;
    }
    write_safety_elements_json(&before_json, doc);
    write_selected_safety_elements_json(&selected_before_json, targets, target_count);
    if (before_json.failed || selected_before_json.failed) {
        rb_jbuf_free(&before_json);
        rb_jbuf_free(&selected_before_json);
        write_error_json(&ctx->response, ctx->id_val, "RUNTIME_UNAVAILABLE", "could not serialize reset before-state");
        return;
    }
    elem_array = SEND_UINT(SEND0(arr_cls, "alloc"), "initWithCapacity:", (unsigned)target_count);
    orphan_array = SEND_UINT(SEND0(arr_cls, "alloc"), "initWithCapacity:", (unsigned)orphan_count);
    for (idx = 0; idx < target_count; ++idx) {
        VOID1(elem_array, "addObject:", targets[idx]);
    }
    for (idx = 0; idx < orphan_count; ++idx) {
        VOID1(orphan_array, "addObject:", orphans[idx]);
    }
    VOID_RESET(doc, "resetElementsOfArray:andCreateElementsForArray:askToReset:", elem_array, orphan_array, 0);
    VOID0(elem_array, "release");
    VOID0(orphan_array, "release");
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;

    rb_jbuf_free(&ctx->response);
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "safety_elements_before", 0);
    rb_jbuf_raw(&ctx->response, before_json.data);
    rb_jbuf_key(&ctx->response, "selected_safety_elements_before", 1);
    rb_jbuf_raw(&ctx->response, selected_before_json.data);
    rb_jbuf_char(&ctx->response, ',');
    rb_jbuf_free(&before_json);
    rb_jbuf_free(&selected_before_json);
    rb_jbuf_key(&ctx->response, "reset_count", 0);
    rb_jbuf_uint(&ctx->response, target_count);
    rb_jbuf_key(&ctx->response, "orphan_count", 1);
    rb_jbuf_uint(&ctx->response, orphan_count);
    rb_jbuf_key(&ctx->response, "retired_element_ids", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < target_count; ++idx) {
        if (idx) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, target_ids[idx]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "ungrouped_edge_ids", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < orphan_count; ++idx) {
        if (idx) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, orphan_ids[idx]);
    }
    rb_jbuf_char(&ctx->response, ']');
    rb_jbuf_key(&ctx->response, "safety_elements_after", 1);
    write_safety_elements_json(&ctx->response, doc);
    end_ok_json(&ctx->response);
}

static void handle_release_group_detectors(RbExecCtx *ctx)
{
    char err_code[64], err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const RbJsonValue *selection = rb_json_get(ctx->params, "expected_selected_graphic_ids");
    const char *selector;
    Id doc, graphics;
    unsigned count, idx, remaining;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!action || !selection || selection->type != RB_JSON_ARRAY ||
        selection->count > RB_MAX_BATCH_IDS || ctx->params->count != 3u) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS",
                         "provide action, doc_handle, and the exact current selected_graphic_ids");
        return;
    }
    if (!strcmp(action, "place_insulated_joints"))
        selector = "placeInsulatedJointsForRouteReleaseGroups:";
    else if (!strcmp(action, "place_axle_counters"))
        selector = "placeAxleCountersForRouteReleaseGroups:";
    else if (!strcmp(action, "derive_from_detectors"))
        selector = "adjustRouteReleaseGroupsBasedOnInsulatedJointsAndAxleCounters:";
    else {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "unsupported release-group detector action");
        return;
    }
    doc = (Id)slot->doc_ptr;
    graphics = SEND0(doc, "graphicArray");
    count = graphics ? UINT0(graphics, "count") : 0;
    remaining = (unsigned)selection->count;
    for (idx = 0; idx < selection->count; ++idx) {
        int ident;
        Id graphic;
        if (!rb_json_as_int(selection->items[idx], &ident) || ident < 0 ||
            !(graphic = find_graphic_by_id(doc, ident)) ||
            !CHAR0(SEND0(graphic, "graphicView"), "isSelected")) {
            write_error_json(&ctx->response, ctx->id_val, "SELECTION_CHANGED",
                             "selected_graphic_ids must match the current native selection");
            return;
        }
    }
    for (idx = 0; idx < count; ++idx) {
        Id graphic = AT(graphics, idx);
        if (graphic && CHAR0(SEND0(graphic, "graphicView"), "isSelected")) {
            if (!remaining) {
                write_error_json(&ctx->response, ctx->id_val, "SELECTION_CHANGED",
                                 "the native selection has additional graphics");
                return;
            }
            --remaining;
        }
    }
    if (remaining) {
        write_error_json(&ctx->response, ctx->id_val, "SELECTION_CHANGED", "selected graphic IDs are duplicated");
        return;
    }
    VOID1(doc, selector, NULL);
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "action", 0);
    rb_jbuf_str(&ctx->response, action);
    rb_jbuf_key(&ctx->response, "native_selector", 1);
    rb_jbuf_str(&ctx->response, selector);
    rb_jbuf_key(&ctx->response, "selected_graphic_count", 1);
    rb_jbuf_uint(&ctx->response, selection->count);
    end_ok_json(&ctx->response);
}

static void handle_set_exclusion_link(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    int source_id = 0;
    int target_id = 0;
    const RbJsonValue *target_val;
    const RbJsonValue *clear_in_val;
    int clear_incoming = 0;
    Id doc, source_edge, target_edge, xto, xfrom;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (!rb_json_as_int(rb_json_get(ctx->params, "source_edge_id"), &source_id) || source_id < 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "source_edge_id must be a non-negative integer");
        return;
    }
    doc = (Id)slot->doc_ptr;
    source_edge = find_edge_by_id(doc, source_id);
    if (!source_edge) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "source_edge_id not found in document");
        return;
    }
    target_val = rb_json_get(ctx->params, "target_edge_id");
    clear_in_val = rb_json_get(ctx->params, "clear_incoming");
    if (clear_in_val && !rb_json_as_bool(clear_in_val, &clear_incoming)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "clear_incoming must be boolean");
        return;
    }
    if (!target_val || target_val->type == RB_JSON_NULL ||
        (rb_json_as_int(target_val, &target_id) && target_id == 0)) {
        VOID0(source_edge, "deleteXLink");
        if (clear_incoming) {
            Id incoming = SEND0(source_edge, "xLinkFrom");
            if (incoming) VOID0(incoming, "deleteXLink");
        }
    } else {
        Id old_to, old_from;
        if (!rb_json_as_int(target_val, &target_id) || target_id <= 0) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "target_edge_id must be null, 0, or a positive integer");
            return;
        }
        if (target_id == source_id) {
            write_error_json(&ctx->response, ctx->id_val, "TOPOLOGY_ERROR", "edge cannot exclude itself");
            return;
        }
        target_edge = find_edge_by_id(doc, target_id);
        if (!target_edge) {
            write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "target_edge_id not found in document");
            return;
        }
        if (SEND0(target_edge, "xLinkTo") == source_edge) {
            write_error_json(&ctx->response, ctx->id_val, "TOPOLOGY_ERROR", "reverse exclusion link cycle rejected (matches dragForXLink)");
            return;
        }
        old_to = SEND0(source_edge, "xLinkTo");
        if (old_to && old_to != target_edge) VOID0(source_edge, "deleteXLink");
        old_from = SEND0(target_edge, "xLinkFrom");
        if (old_from && old_from != source_edge) VOID0(old_from, "deleteXLink");
        VOID1(source_edge, "setXLinkTo:", target_edge);
        VOID1(target_edge, "setXLinkFrom:", source_edge);
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;
    xto = SEND0(source_edge, "xLinkTo");
    xfrom = SEND0(source_edge, "xLinkFrom");

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "source_edge_id", 0); rb_jbuf_int(&ctx->response, source_id);
    rb_jbuf_key(&ctx->response, "xlink_to_id", 1); rb_jbuf_int(&ctx->response, xto ? INT0(xto, "identification") : 0);
    rb_jbuf_key(&ctx->response, "xlink_from_id", 1); rb_jbuf_int(&ctx->response, xfrom ? INT0(xfrom, "identification") : 0);
    end_ok_json(&ctx->response);
}

static void handle_delete_graphic(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    const RbJsonValue *single_val = rb_json_get(ctx->params, "graphic_id");
    const RbJsonValue *list_val = rb_json_get(ctx->params, "graphic_ids");
    int req_ids[RB_MAX_BATCH_IDS];
    int edge_ids[RB_MAX_BATCH_IDS];
    size_t edge_n = 0;
    int end_ids[RB_MAX_BATCH_IDS];
    size_t end_n = 0;
    size_t req_n = 0;
    size_t idx, jdx;
    Id doc;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    if (single_val) {
        int gid = 0;
        if (!rb_json_as_int(single_val, &gid) || gid < 0) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "graphic_id must be a non-negative integer");
            return;
        }
        req_ids[req_n++] = gid;
    } else if (list_val && list_val->type == RB_JSON_ARRAY && list_val->count > 0 && list_val->count <= RB_MAX_BATCH_IDS) {
        for (idx = 0; idx < list_val->count; ++idx) {
            int gid = 0;
            int dup = 0;
            if (!rb_json_as_int(list_val->items[idx], &gid) || gid < 0) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "graphic_ids must contain non-negative integers");
                return;
            }
            for (jdx = 0; jdx < req_n; ++jdx) if (req_ids[jdx] == gid) { dup = 1; break; }
            if (!dup) req_ids[req_n++] = gid;
        }
    } else {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "provide graphic_id or non-empty graphic_ids");
        return;
    }
    doc = (Id)slot->doc_ptr;
    for (idx = 0; idx < req_n; ++idx) {
        Id obj = find_graphic_by_id(doc, req_ids[idx]);
        if (!obj) {
            write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "graphic_id not found in document");
            return;
        }
        if (CHAR0(obj, "isEdgeModel")) {
            edge_ids[edge_n++] = req_ids[idx];
        } else if (CHAR0(obj, "isEndModel")) {
            end_ids[end_n++] = req_ids[idx];
        } else {
            write_error_json(&ctx->response, ctx->id_val, "UNSUPPORTED_TYPE", "delete_graphic only permits OTEdgeModel and OTEndModel");
            return;
        }
    }
    for (idx = 0; idx < edge_n; ++idx) {
        Id live_edge = find_edge_by_id(doc, edge_ids[idx]);
        if (live_edge) VOID0(live_edge, "delete");
    }
    for (idx = 0; idx < end_n; ++idx) {
        Id live_end = find_end_by_id(doc, end_ids[idx]);
        if (live_end) VOID0(live_end, "delete");
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "deleted_ids", 0);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < edge_n; ++idx) {
        if (idx > 0) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, edge_ids[idx]);
    }
    for (idx = 0; idx < end_n; ++idx) {
        if (edge_n > 0 || idx > 0) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_int(&ctx->response, end_ids[idx]);
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
}

static void handle_search_and_fetch_routes(RbExecCtx *ctx)
{
    char err_code[64];
    char err_msg[192];
    RbDocSlot *slot = resolve_live_doc(ctx->params, err_code, sizeof(err_code), err_msg, sizeof(err_msg));
    const RbJsonValue *ids_val = rb_json_get(ctx->params, "end_ids");
    Id ends[RB_MAX_BATCH_IDS];
    size_t end_n = 0;
    size_t idx;
    Id doc;
    int first_route = 1;
    if (!slot) {
        write_error_json(&ctx->response, ctx->id_val, err_code, err_msg);
        return;
    }
    doc = (Id)slot->doc_ptr;
    if (ids_val && ids_val->type != RB_JSON_NULL) {
        if (ids_val->type != RB_JSON_ARRAY || ids_val->count == 0 || ids_val->count > RB_MAX_BATCH_IDS) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "end_ids must be a non-empty array of <= 512 IDs");
            return;
        }
        for (idx = 0; idx < ids_val->count; ++idx) {
            int eid = 0;
            Id end_obj;
            if (!rb_json_as_int(ids_val->items[idx], &eid) || eid < 0) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "end_ids must contain non-negative integers");
                return;
            }
            end_obj = find_end_by_id(doc, eid);
            if (!end_obj) {
                write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "end_id not found in document");
                return;
            }
            ends[end_n++] = end_obj;
        }
    } else {
        Id graphics = SEND0(doc, "graphicArray");
        unsigned count = graphics ? UINT0(graphics, "count") : 0;
        unsigned gidx;
        for (gidx = 0; gidx < count && end_n < RB_MAX_BATCH_IDS; ++gidx) {
            Id obj = AT(graphics, gidx);
            if (obj && CHAR0(obj, "isEndModel")) ends[end_n++] = obj;
        }
    }

    for (idx = 0; idx < end_n; ++idx) {
        VOID0(ends[idx], "searchRoutes");
        VOID0(ends[idx], "fetchRoutes");
    }
    VOID_CHAR(doc, "setDirty:", 1);
    ++g_policy.world_epoch;

    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "processed_ends", 0);
    rb_jbuf_uint(&ctx->response, end_n);
    rb_jbuf_key(&ctx->response, "routes", 1);
    rb_jbuf_char(&ctx->response, '[');
    for (idx = 0; idx < end_n; ++idx) {
        int start_id = INT0(ends[idx], "identification");
        Id rlist = SEND0(ends[idx], "routeList");
        unsigned rcount = rlist ? UINT0(rlist, "count") : 0;
        unsigned ridx;
        for (ridx = 0; ridx < rcount; ++ridx) {
            Id route = AT(rlist, ridx);
            Id fe, le;
            char rname[RB_MAX_NAME_LEN + 1];
            if (!route) continue;
            read_model_name_utf8(SEND0(route, "routeName"), rname, sizeof(rname));
            fe = SEND0(route, "firstEnd");
            le = SEND0(route, "lastEnd");
            if (!first_route) rb_jbuf_char(&ctx->response, ',');
            first_route = 0;
            rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "start_end_id", 0); rb_jbuf_int(&ctx->response, start_id);
            rb_jbuf_key(&ctx->response, "route_name", 1); rb_jbuf_str(&ctx->response, rname);
            rb_jbuf_key(&ctx->response, "first_end_id", 1); rb_jbuf_int(&ctx->response, fe ? INT0(fe, "identification") : 0);
            rb_jbuf_key(&ctx->response, "last_end_id", 1); rb_jbuf_int(&ctx->response, le ? INT0(le, "identification") : 0);
            rb_jbuf_key(&ctx->response, "object_count", 1); rb_jbuf_uint(&ctx->response, UINT0(route, "count"));
            rb_jbuf_char(&ctx->response, '}');
        }
    }
    rb_jbuf_char(&ctx->response, ']');
    end_ok_json(&ctx->response);
}

static Id active_simulation(void)
{
    Id controller = get_controller();
    return controller ? SEND0(controller, "simulation") : NULL;
}

static int observe_state(Id simulation)
{
    const Ivar *state = g_get_ivar(g_lookup("OTSim"), "simulationState");
    int value;
    memcpy(&value, (const BYTE *)simulation + state->offset, sizeof(value));
    return value;
}

static Id observe_document(const WCHAR *path)
{
    Id list = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned count = list ? UINT0(list, "count") : 0u;
    unsigned i;
    Id selected = NULL;
    if (count > 100u) return NULL;
    for (i = 0; i < count; ++i) {
        Id candidate = AT(list, i);
        char file[RB_MAX_PATH_LEN];
        char ansi[RB_MAX_PATH_LEN];
        char error[80];
        WCHAR wide[RB_MAX_PATH_LEN];
        read_nsstring_utf8(SEND0(candidate, "fileNameWithPathAndExtension"), file, sizeof(file));
        if (rb_policy_utf8_to_wide_and_ansi(file, wide, RB_MAX_PATH_LEN,
                                            ansi, RB_MAX_PATH_LEN, error, sizeof(error)) &&
            _wcsicmp(path, wide) == 0) {
            if (selected) return NULL;
            selected = candidate;
        }
    }
    return selected;
}

#define RB_OBSERVE_MAX_COURSES 8u
#define RB_OBSERVE_MAX_COURSE_ID 127u
#define RB_OBSERVE_MAX_QUEUE 4096u
#define RB_OBSERVE_MAX_MATCHES 64u

typedef struct {
    char name[RB_MAX_NAME_LEN + 1u];
    int start_end_id;
    int last_end_id;
    char last_document_path[RB_MAX_PATH_LEN];
} RbObserveHeadRoute;

typedef struct {
    const char *course_id;
    Id native_course;
    int present;
    int braking_for_routes;
    int stop_at_signals;
    float last_stop_s;
    int dispatching_priority;
    RbObserveHeadRoute head_route;
} RbObserveCourse;

typedef struct {
    const char *course_id;
    const char *kind;
    unsigned queue_index;
    int process_state;
    int course_state;
    float activation;
    int route_edge_index;
    int matches_edge;
    int first_end_id;
    char route_name[128];
} RbObserveQueueEvent;

typedef struct {
    unsigned size;
    float next_activation;
    unsigned matched;
    RbObserveQueueEvent events[RB_OBSERVE_MAX_MATCHES];
} RbObserveQueue;

static int valid_observe_course_id(const char *name)
{
    const unsigned char *byte = (const unsigned char *)name;
    if (!name || !name[0] || strlen(name) > RB_OBSERVE_MAX_COURSE_ID) return 0;
    for (; *byte; ++byte) {
        if (*byte < 0x20u || *byte > 0x7Eu) return 0;
    }
    return 1;
}

static int observe_course_ids(const RbJsonValue *ids, RbObserveCourse *courses)
{
    size_t i, j;
    if (!ids) return 1;
    if (ids->type != RB_JSON_ARRAY || !ids->count || ids->count > RB_OBSERVE_MAX_COURSES) return 0;
    for (i = 0; i < ids->count; ++i) {
        const char *name = rb_json_as_string(ids->items[i]);
        if (!valid_observe_course_id(name)) return 0;
        for (j = 0; j < i; ++j) {
            if (strcmp(name, courses[j].course_id) == 0) return 0;
        }
        courses[i].course_id = name;
    }
    return 1;
}

static unsigned observe_float_bits(float value)
{
    unsigned bits;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static void write_observe_time(RbJsonBuf *response, float time)
{
    char value[32];
    _snprintf_s(value, sizeof(value), _TRUNCATE, "%.9g", (double)time);
    rb_jbuf_raw(response, value);
}

static int observe_exact_class(Id obj, Class expected)
{
    Class actual;
    if (!obj || !expected) return 0;
    memcpy(&actual, obj, sizeof(actual));
    return actual == expected;
}

static void observe_course_head_route(Id course, Id doc, RbObserveHeadRoute *result)
{
    Id group = SEND0(course, "destGroup");
    Id position = SEND0(course, "headSimPosition");
    Id route, first, last;
    int start_end_id, last_end_id;
    if (!position || !observe_exact_class(group, g_lookup("OTDestGroup"))) return;
    route = SEND1(group, "routeForSimPos:", position);
    if (!observe_exact_class(route, g_lookup("OTRoute"))) return;
    first = SEND0(route, "firstEnd");
    last = SEND0(route, "lastEnd");
    if (!first || !last) return;
    start_end_id = INT0(first, "identification");
    last_end_id = INT0(last, "identification");
    if (find_end_by_id(doc, start_end_id) != first) return;
    if (find_end_by_id(doc, last_end_id) != last) {
        Id last_document = SEND0(last, "document");
        WCHAR wide[RB_MAX_PATH_LEN];
        char path[RB_MAX_PATH_LEN], ansi[RB_MAX_PATH_LEN], error[80];
        size_t root_length = wcslen(g_observe_root);
        if (!last_document || last_document == doc || find_end_by_id(last_document, last_end_id) != last) return;
        read_nsstring_utf8(SEND0(last_document, "fileNameWithPathAndExtension"), path, sizeof(path));
        if (!root_length ||
            !rb_policy_utf8_to_wide_and_ansi(path, wide, _countof(wide), ansi, sizeof(ansi), error, sizeof(error)) ||
            _wcsnicmp(wide, g_observe_root, root_length) || wide[root_length] != L'\\' ||
            observe_document(wide) != last_document) return;
        if (strcpy_s(result->last_document_path, sizeof(result->last_document_path), path)) return;
    }
    read_model_name_utf8(SEND0(route, "routeName"), result->name, sizeof(result->name));
    result->start_end_id = start_end_id;
    result->last_end_id = last_end_id;
}

static void write_observe_head_route(RbJsonBuf *response, const RbObserveHeadRoute *route)
{
    if (!route->name[0]) {
        rb_jbuf_null(response);
        return;
    }
    rb_jbuf_char(response, '{');
    rb_jbuf_key(response, "name", 0); rb_jbuf_str(response, route->name);
    rb_jbuf_key(response, "start_end_id", 1); rb_jbuf_int(response, route->start_end_id);
    rb_jbuf_key(response, "last_end_id", 1); rb_jbuf_int(response, route->last_end_id);
    if (route->last_document_path[0]) {
        rb_jbuf_key(response, "last_document_path", 1); rb_jbuf_str(response, route->last_document_path);
    }
    rb_jbuf_char(response, '}');
}

static void observe_pending_route(RbObserveQueueEvent *event, Id route, Id edge)
{
    Id start = route ? SEND0(route, "firstEnd") : NULL;
    event->first_end_id = start ? INT0(start, "identification") : -1;
    event->route_edge_index = route ? INT1(route, "indexOfEdge:", edge) : -1;
    if (route) read_model_name_utf8(SEND0(route, "routeName"), event->route_name, sizeof(event->route_name));
}

static int observe_pending_queue(Id simulation, Id edge, const RbObserveCourse *courses,
                                 size_t course_count, RbObserveQueue *result)
{
    Id queue = SEND0(simulation, "sequence");
    Class reserve_class = g_lookup("OTSimProcessReserveTry");
    const Ivar *course_state = g_get_ivar(g_lookup("OTSimCourse"), "courseState");
    const Ivar *reserve_dest = g_get_ivar(reserve_class, "destGroup");
    unsigned i;
    if (!observe_exact_class(queue, g_lookup("OTSimProcessList")) || !course_state || !reserve_dest) return 0;
    result->size = UINT0(queue, "count");
    if (result->size > RB_OBSERVE_MAX_QUEUE) return 0;
    result->next_activation = -1.0f;
    for (i = 0; i < result->size; ++i) {
        Id process = AT(queue, i);
        Id course, group = NULL, position = NULL, route = NULL;
        RbObserveQueueEvent *event;
        size_t j;
        int reserve_try;
        if (!process) return 0;
        if (!i) {
            result->next_activation = FLOAT0(process, "time");
            if (!isfinite(result->next_activation)) return 0;
        }
        reserve_try = observe_exact_class(process, reserve_class);
        course = reserve_try ? SEND0(process, "simCourse") : process;
        if (!course) continue;
        for (j = 0; j < course_count; ++j) {
            if (course == courses[j].native_course) break;
        }
        if (j == course_count) continue;
        if (result->matched == RB_OBSERVE_MAX_MATCHES) return 0;
        event = &result->events[result->matched++];
        event->course_id = courses[j].course_id;
        event->queue_index = i;
        event->activation = FLOAT0(process, "time");
        if (!isfinite(event->activation)) return 0;
        event->process_state = INT0(process, "processState");
        memcpy(&event->course_state, (const BYTE *)course + course_state->offset, sizeof(event->course_state));
        if (reserve_try) {
            event->kind = "reserve_try";
            event->matches_edge = CHAR1(process, "triesToReserveEdge:", edge) != 0;
            memcpy(&group, (const BYTE *)process + reserve_dest->offset, sizeof(group));
            position = SEND0(process, "simPosition");
        } else if (event->course_state == 0 || event->course_state == 12 || event->course_state == 15) {
            event->kind = event->course_state == 0 ? "course_start" :
                          (event->course_state == 12 ? "course_ready" : "course_creation");
            group = SEND0(course, "destGroup");
            position = SEND0(course, "headSimPosition");
        } else {
            event->kind = "course_step";
        }
        if (group && position) route = SEND1(group, "routeForSimPos:", position);
        observe_pending_route(event, route, edge);
        if (!reserve_try) event->matches_edge = event->route_edge_index >= 0;
    }
    return UINT0(queue, "count") == result->size;
}

static void write_observe_pending_queue(RbJsonBuf *response, const RbObserveQueue *queue,
                                        const char *path, int edge_id, int element_id, float clock)
{
    unsigned i;
    rb_jbuf_key(response, "pending_queue", 1); rb_jbuf_char(response, '{');
    rb_jbuf_key(response, "document_path", 0); rb_jbuf_str(response, path);
    rb_jbuf_key(response, "edge_id", 1); rb_jbuf_int(response, edge_id);
    rb_jbuf_key(response, "element_id", 1); rb_jbuf_int(response, element_id);
    rb_jbuf_key(response, "clock_f32_bits", 1); rb_jbuf_uint(response, observe_float_bits(clock));
    rb_jbuf_key(response, "size", 1); rb_jbuf_uint(response, queue->size);
    rb_jbuf_key(response, "next_activation_s", 1);
    if (queue->size) write_observe_time(response, queue->next_activation);
    else rb_jbuf_null(response);
    rb_jbuf_key(response, "next_activation_f32_bits", 1);
    if (queue->size) rb_jbuf_uint(response, observe_float_bits(queue->next_activation));
    else rb_jbuf_null(response);
    rb_jbuf_key(response, "events", 1); rb_jbuf_char(response, '[');
    for (i = 0; i < queue->matched; ++i) {
        const RbObserveQueueEvent *event = &queue->events[i];
        if (i) rb_jbuf_char(response, ',');
        rb_jbuf_char(response, '{');
        rb_jbuf_key(response, "course_id", 0); rb_jbuf_str(response, event->course_id);
        rb_jbuf_key(response, "kind", 1); rb_jbuf_str(response, event->kind);
        rb_jbuf_key(response, "queue_index", 1); rb_jbuf_uint(response, event->queue_index);
        rb_jbuf_key(response, "process_state", 1); rb_jbuf_int(response, event->process_state);
        rb_jbuf_key(response, "course_state", 1); rb_jbuf_int(response, event->course_state);
        rb_jbuf_key(response, "activation_s", 1); write_observe_time(response, event->activation);
        rb_jbuf_key(response, "activation_f32_bits", 1); rb_jbuf_uint(response, observe_float_bits(event->activation));
        rb_jbuf_key(response, "route_edge_index", 1); rb_jbuf_int(response, event->route_edge_index);
        rb_jbuf_key(response, "matches_requested_edge", 1); rb_jbuf_bool(response, event->matches_edge);
        rb_jbuf_key(response, "route_name", 1); rb_jbuf_str(response, event->route_name);
        rb_jbuf_key(response, "first_end_id", 1);
        if (event->first_end_id >= 0) rb_jbuf_int(response, event->first_end_id);
        else rb_jbuf_null(response);
        rb_jbuf_char(response, '}');
    }
    rb_jbuf_char(response, ']'); rb_jbuf_char(response, '}');
}

static void handle_read_simulation_elements(RbExecCtx *ctx)
{
    const RbJsonValue *ids = rb_json_get(ctx->params, "element_ids");
    const RbJsonValue *course_ids = rb_json_get(ctx->params, "course_ids");
    const RbJsonValue *pending_edge = rb_json_get(ctx->params, "pending_edge_id");
    const RbJsonValue *head_routes = rb_json_get(ctx->params, "include_head_routes");
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document_path"));
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN];
    char error[128] = {0};
    int keys[16];
    int occ[16];
    char owners[16][128];
    RbObserveCourse courses[RB_OBSERVE_MAX_COURSES] = {0};
    RbObserveQueue pending = {0};
    Id doc, simulation, edge = NULL, edge_element = NULL;
    int pending_edge_id = 0, pending_element_id = -1, include_head_routes = 0;
    int state;
    float clock, step;
    size_t i, j, root_len = wcslen(g_observe_root);
    if (!ids || ids->type != RB_JSON_ARRAY || !ids->count || ids->count > 16u) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "select 1 to 16 exact element IDs");
        return;
    }
    if (!observe_course_ids(course_ids, courses)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "select 1 to 8 unique printable ASCII Course IDs, at most 127 bytes each");
        return;
    }
    if (head_routes && (!course_ids || !rb_json_as_bool(head_routes, &include_head_routes))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "include_head_routes requires course_ids and a boolean");
        return;
    }
    if (pending_edge && (!course_ids || !rb_json_as_int(pending_edge, &pending_edge_id) || pending_edge_id < 0)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "pending_edge_id requires a nonnegative exact Edge ID and course_ids");
        return;
    }
    if (!rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, RB_MAX_PATH_LEN,
                                      error, sizeof(error)) ||
        _wcsnicmp(wide, g_observe_root, root_len) != 0 || wide[root_len] != L'\\') {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED", "worksheet must be in the owned observation project");
        return;
    }
    for (i = 0; i < ids->count; ++i) {
        if (!rb_json_as_int(ids->items[i], &keys[i]) || keys[i] < 0) {
            write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "invalid element ID");
            return;
        }
        for (j = 0; j < i; ++j) {
            if (keys[i] == keys[j]) {
                write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "duplicate element ID");
                return;
            }
        }
    }
    simulation = active_simulation();
    if (!simulation || observe_state(simulation) != 2) {
        write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NOT_PAUSED", "await the owned original breakpoint or Step");
        return;
    }
    state = observe_state(simulation);
    clock = FLOAT0(simulation, "simulationTime");
    step = FLOAT0(simulation, "simulationStep_s");
    doc = observe_document(wide);
    if (!doc) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "reviewed worksheet is not uniquely loaded");
        return;
    }
    if (pending_edge) {
        edge = find_edge_by_id(doc, pending_edge_id);
        edge_element = edge ? SEND0(edge, "element") : NULL;
        if (!edge_element) {
            write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "reviewed physical Edge and its Safety Element are required");
            return;
        }
    }
    for (i = 0; i < ids->count; ++i) {
        Id element = find_element_by_id(doc, keys[i]);
        Id owner;
        if (!element) {
            write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "reviewed Safety Element is not loaded");
            return;
        }
        if (element == edge_element) pending_element_id = keys[i];
        occ[i] = INT0(element, "occState");
        owner = SEND0(element, "reservedForSimCourse");
        owners[i][0] = 0;
        if (owner) {
            read_nsstring_utf8(SEND0(owner, "courseID"), owners[i], sizeof(owners[i]));
            if (!owners[i][0]) {
                write_error_json(&ctx->response, ctx->id_val, "OWNER_ID_UNAVAILABLE", "nonempty owner has no readable Course identity");
                return;
            }
        }
    }
    for (i = 0; course_ids && i < course_ids->count; ++i) {
        RbObserveCourse *entry = &courses[i];
        Id name = make_nsstring_ansi(entry->course_id);
        Id native_course;
        char actual[RB_OBSERVE_MAX_COURSE_ID + 2u];
        if (!name) {
            write_error_json(&ctx->response, ctx->id_val, "COURSE_ID_UNAVAILABLE", "could not encode the exact Course identity");
            return;
        }
        native_course = SEND1(simulation, "simCourseWithCourseID:", name);
        if (!native_course) continue;
        read_nsstring_utf8(SEND0(native_course, "courseID"), actual, sizeof(actual));
        if (strcmp(entry->course_id, actual) != 0) continue;
        entry->present = 1;
        entry->native_course = native_course;
        entry->braking_for_routes = INT0(native_course, "numberOfBrakingForRoutes");
        entry->stop_at_signals = INT0(native_course, "numberOfStopAtSignals");
        entry->last_stop_s = FLOAT0(native_course, "lastStopAtSignalTime_s");
        entry->dispatching_priority = INT0(native_course, "dispatchingPriority");
        if (include_head_routes) observe_course_head_route(native_course, doc, &entry->head_route);
    }
    if (pending_edge && pending_element_id < 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "include the exact Safety Element of the physical Edge in element_ids");
        return;
    }
    if (pending_edge && !observe_pending_queue(simulation, edge, courses, course_ids->count, &pending)) {
        write_error_json(&ctx->response, ctx->id_val, "PENDING_QUEUE_UNAVAILABLE", "the paused native queue could not be verified within the observation bounds");
        return;
    }
    if (!isfinite(clock) || !isfinite(step) || step <= 0.0f || state != observe_state(simulation) ||
        clock != FLOAT0(simulation, "simulationTime")) {
        write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NOT_PAUSED", "clock or state changed during the sample");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "time_s", 0); write_observe_time(&ctx->response, clock);
    rb_jbuf_key(&ctx->response, "state", 1); rb_jbuf_int(&ctx->response, state);
    rb_jbuf_key(&ctx->response, "step_s", 1); rb_jbuf_double(&ctx->response, step);
    rb_jbuf_key(&ctx->response, "elements", 1); rb_jbuf_char(&ctx->response, '[');
    for (i = 0; i < ids->count; ++i) {
        if (i) rb_jbuf_char(&ctx->response, ',');
        rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "element_id", 0); rb_jbuf_int(&ctx->response, keys[i]);
        rb_jbuf_key(&ctx->response, "owner_course", 1);
        if (owners[i][0]) rb_jbuf_str(&ctx->response, owners[i]);
        else rb_jbuf_raw(&ctx->response, "null");
        rb_jbuf_key(&ctx->response, "occ_state", 1); rb_jbuf_int(&ctx->response, occ[i]);
        rb_jbuf_char(&ctx->response, '}');
    }
    rb_jbuf_char(&ctx->response, ']');
    if (course_ids) {
        rb_jbuf_key(&ctx->response, "courses", 1); rb_jbuf_char(&ctx->response, '[');
        for (i = 0; i < course_ids->count; ++i) {
            const RbObserveCourse *entry = &courses[i];
            if (i) rb_jbuf_char(&ctx->response, ',');
            rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, entry->course_id);
            rb_jbuf_key(&ctx->response, "present", 1); rb_jbuf_bool(&ctx->response, entry->present);
            rb_jbuf_key(&ctx->response, "braking_for_routes", 1);
            if (entry->present) rb_jbuf_int(&ctx->response, entry->braking_for_routes);
            else rb_jbuf_null(&ctx->response);
            rb_jbuf_key(&ctx->response, "stop_at_signals", 1);
            if (entry->present) rb_jbuf_int(&ctx->response, entry->stop_at_signals);
            else rb_jbuf_null(&ctx->response);
            rb_jbuf_key(&ctx->response, "last_stop_s", 1);
            if (entry->present && isfinite(entry->last_stop_s) && entry->last_stop_s >= 0.0f)
                write_observe_time(&ctx->response, entry->last_stop_s);
            else rb_jbuf_null(&ctx->response);
            rb_jbuf_key(&ctx->response, "dispatching_priority", 1);
            if (entry->present) rb_jbuf_int(&ctx->response, entry->dispatching_priority);
            else rb_jbuf_null(&ctx->response);
            if (include_head_routes) {
                rb_jbuf_key(&ctx->response, "route_at_head", 1);
                write_observe_head_route(&ctx->response, &entry->head_route);
            }
            rb_jbuf_char(&ctx->response, '}');
        }
        rb_jbuf_char(&ctx->response, ']');
    }
    if (pending_edge) {
        write_observe_pending_queue(&ctx->response, &pending, path, pending_edge_id, pending_element_id, clock);
    }
    end_ok_json(&ctx->response);
}

static void handle_step_simulation(RbExecCtx *ctx)
{
    Id simulation = active_simulation();
    float clock;
    if ((ctx->params && ctx->params->count) || !simulation || observe_state(simulation) != 2) {
        write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NOT_PAUSED", "Step requires a paused owned simulation and no arguments");
        return;
    }
    clock = FLOAT0(simulation, "simulationTime");
    VOID_CHAR(simulation, "setPauseRequested:", 0);
    VOID0(simulation, "step");
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "step_requested_at_s", 0); write_observe_time(&ctx->response, clock);
    end_ok_json(&ctx->response);
}

static void dismiss_startup_empty_untitled_docs(Id controller);

#define RB_GUI_IMPORTED_DOCUMENT_LIMIT 100u

typedef struct {
    Id document;
    WCHAR path[RB_MAX_PATH_LEN];
    char source_sha256[65];
} RbGuiImportedWorksheet;

static RbGuiImportedWorksheet g_gui_imported_worksheets[RB_GUI_IMPORTED_DOCUMENT_LIMIT];
static unsigned g_gui_imported_worksheet_count;

#include "owned_gui_run_import.inc"

static int ensure_owned_gui_run_imported(Id controller, Id sim_controller)
{
    if (g_gui_imported > 0) return 1;
    if (g_gui_imported < 0) return 0;
    g_gui_imported = -1;
    if (!import_owned_gui_run(controller, sim_controller)) return 0;
    g_gui_imported = 1;
    return 1;
}

static Id read_sim_controller_outlet(Id sim_controller, const char *name)
{
    const Ivar *ivar = g_get_ivar(g_lookup("OTSimController"), name);
    Id cell = NULL;
    if (ivar) memcpy(&cell, (const BYTE *)sim_controller + ivar->offset, sizeof(cell));
    return cell;
}

static void handle_signal_stop_breakpoint(RbExecCtx *ctx)
{
    const RbJsonValue *threshold = rb_json_get(ctx->params, "threshold_s");
    const RbJsonValue *start_field = rb_json_get(ctx->params, "start");
    int start_requested = 0, state, enabled;
    double seconds = 0.0;
    float actual, clock;
    Id controller, sim_controller, simulation;
    if (!g_gui_runfile[0]) {
        write_error_json(&ctx->response, ctx->id_val, "OP_NOT_ALLOWED", "A native stop breakpoint requires an owned GUI run");
        return;
    }
    enabled = threshold && threshold->type != RB_JSON_NULL;
    if ((enabled && (!rb_json_as_double(threshold, &seconds) || !isfinite(seconds) ||
                     seconds < 0.0 || seconds > 16777216.0)) ||
        (start_field && (!threshold || !rb_json_as_bool(start_field, &start_requested))) ||
        (ctx->params && ctx->params->count != (unsigned)((threshold != NULL) + (start_field != NULL)))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use an explicit threshold_s (nonnegative seconds or null) and optional start");
        return;
    }
    controller = get_controller();
    simulation = controller ? SEND0(controller, "simulation") : NULL;
    sim_controller = controller ? SEND0(controller, "simController") : NULL;
    if (!simulation || !sim_controller || CHAR0(controller, "scriptInitOrScriptMode") || g_gui_imported < 0) {
        write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE", "The original non-script simulation controller is unavailable");
        return;
    }
    state = observe_state(simulation);
    if (threshold) {
        Id cell;
        if (!(state == 0 && !g_gui_started) && state != 2) {
            write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NOT_PAUSED", "Configure before the first start or during a pause");
            return;
        }
        if (!ensure_owned_gui_run_imported(controller, sim_controller)) {
            write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_IMPORT_FAILED",
                             g_owned_gui_run_import_stage ? g_owned_gui_run_import_stage :
                             "The original did not open the isolated worksheet set");
            return;
        }
        cell = read_sim_controller_outlet(sim_controller, "maximumStopTimeToPauseCell");
        if (!cell) {
            write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE", "The original threshold field is unavailable");
            return;
        }
        VOID_CHAR(sim_controller, "setUseMaximumStopTimeToPause:", (signed char)enabled);
        if (enabled) VOID_FLOAT(cell, "setFloatValue:", (float)seconds);
        if (state == 2) VOID0(sim_controller, "prepareForSimulationAfterBreak");
        if ((CHAR0(sim_controller, "useMaximumStopTimeToPause") != 0) != enabled ||
            (enabled && FLOAT0(sim_controller, "maximumStopTimeToPause_s") != (float)seconds)) {
            write_error_json(&ctx->response, ctx->id_val, "GUI_SETTING_MISMATCH", "The original threshold readback did not match");
            return;
        }
    }
    clock = FLOAT0(simulation, "simulationTime");
    enabled = g_gui_imported > 0 && CHAR0(sim_controller, "useMaximumStopTimeToPause") != 0;
    actual = enabled ? FLOAT0(sim_controller, "maximumStopTimeToPause_s") : 0.0f;
    if (start_requested) {
        g_gui_started = 1;
        if (state == 2) {
            VOID_CHAR(simulation, "setPauseRequested:", 0);
            VOID0(simulation, "start");
        } else {
            VOID1(sim_controller, "goPressed:", NULL);
        }
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "threshold_s", 0);
    if (enabled) rb_jbuf_double(&ctx->response, actual);
    else rb_jbuf_null(&ctx->response);
    rb_jbuf_key(&ctx->response, "simulation_state", 1);
    rb_jbuf_str(&ctx->response, state == 2 ? "paused" : state == 1 ? "running" :
                 state == 3 ? "stopping" : (g_gui_started && !start_requested) ? "stopped" : "ready");
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, clock);
    rb_jbuf_key(&ctx->response, "start_requested", 1); rb_jbuf_bool(&ctx->response, start_requested);
    end_ok_json(&ctx->response);
}

typedef struct {
    Id simulation;
    float clock;
} RbPausedIntervention;

static int get_paused_intervention(RbExecCtx *ctx, RbPausedIntervention *sample)
{
    sample->simulation = active_simulation();
    if (!sample->simulation || observe_state(sample->simulation) != 2) {
        write_error_json(&ctx->response, ctx->id_val, "SIMULATION_NOT_PAUSED", "Intervention requires a paused owned original simulation");
        return 0;
    }
    sample->clock = FLOAT0(sample->simulation, "simulationTime");
    if (!isfinite(sample->clock)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original simulation clock is not readable");
        return 0;
    }
    return 1;
}

static Id paused_intervention_document(RbExecCtx *ctx, const char *path, RbPausedIntervention *sample)
{
    WCHAR wide[RB_MAX_PATH_LEN];
    char ansi[RB_MAX_PATH_LEN], error[80];
    size_t root_len = wcslen(g_observe_root);
    Id doc;
    if (!rb_policy_validate_open_path(path, wide, RB_MAX_PATH_LEN, ansi, RB_MAX_PATH_LEN, error, sizeof(error)) ||
        _wcsnicmp(wide, g_observe_root, root_len) != 0 || wide[root_len] != L'\\') {
        write_error_json(&ctx->response, ctx->id_val, "PATH_POLICY_REJECTED", "Select a worksheet within the owned observation project");
        return NULL;
    }
    if (!get_paused_intervention(ctx, sample)) return NULL;
    doc = observe_document(wide);
    if (!doc) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "The worksheet must be uniquely loaded in the paused session");
        return NULL;
    }
    return doc;
}

static int same_intervention_step(const RbPausedIntervention *sample)
{
    return observe_state(sample->simulation) == 2 &&
        observe_float_bits(FLOAT0(sample->simulation, "simulationTime")) == observe_float_bits(sample->clock);
}

static int track_element_is_clear(Id element)
{
    return element && INT0(element, "occState") == 0 &&
        !SEND0(element, "reservedForSimCourse") && !CHAR0(element, "isPrereserved");
}

static int track_edge_is_clear(Id edge)
{
    return edge && CHAR0(edge, "isEdgeModel") && !CHAR0(edge, "isOccupied") &&
        track_element_is_clear(SEND0(edge, "element"));
}

static int exclusion_edges_are_clear(Id edge, Id element)
{
    Id peers[2] = { SEND0(edge, "xLinkTo"), SEND0(edge, "xLinkFrom") };
    unsigned i;
    for (i = 0; i < 2; ++i) {
        if (peers[i] && (!CHAR0(peers[i], "isEdgeModel") || CHAR0(peers[i], "isOccupied") ||
            (SEND0(peers[i], "element") != element && !track_edge_is_clear(peers[i])))) return 0;
    }
    return 1;
}

static int other_element_edges_are_unoccupied(Id element, Id selected)
{
    Id ends = SEND0(element, "ends");
    unsigned count = ends ? UINT0(ends, "count") : 0;
    unsigned i;
    if (!count || count > 8192u) return 0;
    for (i = 0; i < count; ++i) {
        Id end = AT(ends, i);
        Id first, second;
        if (!end || !CHAR0(end, "isEndModel")) return 0;
        first = SEND0(end, "getFirstEdge");
        second = SEND0(end, "getSecondEdge");
        if ((first && first != selected && SEND0(first, "element") == element && CHAR0(first, "isOccupied")) ||
            (second && second != selected && SEND0(second, "element") == element && CHAR0(second, "isOccupied"))) return 0;
    }
    return 1;
}

typedef struct {
    Id owner;
    int occupation_state;
    int prereserved;
    int edge_occupied;
    unsigned phase;
} RbManualEdgeState;

static const char *const manual_edge_phases[] = {
    "free", "user_prereserved", "user_reserved", "user_occupied", "locked"
};

static RbManualEdgeState read_manual_edge_state(Id edge, Id element, Id user)
{
    RbManualEdgeState row;
    row.owner = SEND0(element, "reservedForSimCourse");
    row.occupation_state = INT0(element, "occState");
    row.prereserved = CHAR0(element, "isPrereserved") != 0;
    row.edge_occupied = CHAR0(edge, "isOccupied") != 0;
    row.phase = 4;
    if (!row.owner && row.occupation_state == 0 && !row.prereserved && !row.edge_occupied) row.phase = 0;
    if (row.owner == user && row.occupation_state == 1) {
        if (row.edge_occupied && !row.prereserved) row.phase = 3;
        if (!row.edge_occupied) row.phase = row.prereserved ? 1u : 2u;
    }
    return row;
}

static void write_manual_edge_state(RbJsonBuf *response, const RbManualEdgeState *row, Id user)
{
    char owner_name[128] = {0};
    rb_jbuf_char(response, '{');
    rb_jbuf_key(response, "state", 0); rb_jbuf_str(response, manual_edge_phases[row->phase]);
    rb_jbuf_key(response, "native_element_state", 1); rb_jbuf_int(response, row->occupation_state);
    rb_jbuf_key(response, "prereserved", 1); rb_jbuf_bool(response, row->prereserved);
    rb_jbuf_key(response, "edge_occupied", 1); rb_jbuf_bool(response, row->edge_occupied);
    rb_jbuf_key(response, "owner_is_user", 1); rb_jbuf_bool(response, row->owner == user);
    if (row->owner) read_nsstring_utf8(SEND0(row->owner, "courseID"), owner_name, sizeof(owner_name));
    rb_jbuf_key(response, "owner_course_id", 1);
    if (row->owner) rb_jbuf_str(response, owner_name);
    else rb_jbuf_null(response);
    rb_jbuf_char(response, '}');
}

static void handle_manual_edge_state(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document_path"));
    const char *action = rb_json_as_string(rb_json_get(ctx->params, "action"));
    const char *expected = rb_json_as_string(rb_json_get(ctx->params, "expected_state"));
    RbPausedIntervention sample;
    RbManualEdgeState before, after;
    Id doc, edge, element, user, view;
    int edge_id, element_id, changing, native_ok = 1;
    unsigned wanted;
    if (!action || !rb_json_as_int(rb_json_get(ctx->params, "edge_id"), &edge_id) || edge_id < 0 ||
        !rb_json_as_int(rb_json_get(ctx->params, "element_id"), &element_id) || element_id < 0) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select a physical Edge, its Safety Element and an explicit action");
        return;
    }
    changing = strcmp(action, "inspect") != 0;
    if (!ctx->params || ctx->params->count != (changing ? 5u : 4u) || (changing && !expected) ||
        (changing && strcmp(action, "advance") != 0 && strcmp(action, "occupy") != 0 &&
                     strcmp(action, "release") != 0)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use inspect or choose advance, occupy or release with expected_state");
        return;
    }
    doc = paused_intervention_document(ctx, path, &sample);
    if (!doc) return;
    edge = find_edge_by_id(doc, edge_id);
    element = find_element_by_id(doc, element_id);
    user = SEND0(sample.simulation, "userSimCourse");
    if (!edge || !element || !user || SEND0(edge, "element") != element) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "The selected physical Edge, its bound Safety Element and stock User must match");
        return;
    }
    before = read_manual_edge_state(edge, element, user);
    wanted = before.phase;
    if (changing) {
        int release = strcmp(action, "release") == 0;
        int occupy = strcmp(action, "occupy") == 0;
        if (strcmp(expected, manual_edge_phases[before.phase]) != 0) {
            write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The native Edge state differs from expected_state. Inspect before retrying");
            return;
        }
        if (before.phase == 4 || (release && before.phase == 0) || (occupy && before.phase != 0) ||
            !other_element_edges_are_unoccupied(element, edge) ||
            (!release && before.phase != 3 && !exclusion_edges_are_clear(edge, element))) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRACK_LOCKED", "The requested transition needs a matching User or free Edge with clear conflicting resources");
            return;
        }
        if (release) {
            wanted = 0u;
            native_ok = CHAR0(edge, "tryToFreeManually") != 0;
        } else if (occupy) {
            wanted = 3u;
            native_ok = CHAR0(edge, "tryToOccupyManually") != 0;
        } else {
            wanted = (before.phase + 1u) % 4u;
            VOID0(edge, "changeStateManually");
        }
        view = SEND0(edge, "graphicView");
        if (view) VOID0(view, "updateView");
    }
    after = read_manual_edge_state(edge, element, user);
    if (!native_ok || after.phase != wanted || !same_intervention_step(&sample)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original did not confirm the requested Edge transition in the same step. Inspect the native state");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "edge_id", 0); rb_jbuf_int(&ctx->response, edge_id);
    rb_jbuf_key(&ctx->response, "element_id", 1); rb_jbuf_int(&ctx->response, element_id);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    rb_jbuf_key(&ctx->response, "before", 1); write_manual_edge_state(&ctx->response, &before, user);
    rb_jbuf_key(&ctx->response, "after", 1); write_manual_edge_state(&ctx->response, &after, user);
    end_ok_json(&ctx->response);
}

static void handle_manual_signal_state(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document_path"));
    const RbJsonValue *expected_field = rb_json_get(ctx->params, "expected_allows_passing");
    RbPausedIntervention sample;
    int signal_id, expected = 0, before, after;
    Id doc, signal, end, view;
    if (!ctx->params || ctx->params->count != (expected_field ? 3u : 2u) ||
        !rb_json_as_int(rb_json_get(ctx->params, "signal_id"), &signal_id) || signal_id < 0 ||
        (expected_field && !rb_json_as_bool(expected_field, &expected))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select a main signal and provide expected_allows_passing only to toggle its native manual restriction");
        return;
    }
    doc = paused_intervention_document(ctx, path, &sample);
    if (!doc) return;
    signal = find_graphic_by_id(doc, signal_id);
    end = signal && CHAR0(signal, "isSignalModel") ? SEND0(signal, "end") : NULL;
    if (!end || !CHAR0(signal, "isMainSignal") || SEND0(end, "document") != doc) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "Select a native main signal attached in the specified worksheet");
        return;
    }
    before = CHAR0(signal, "allowsPassing") != 0;
    if (expected_field) {
        if (before != expected) {
            write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The original signal permission differs from expected_allows_passing");
            return;
        }
        VOID0(signal, "changeAllowsPassing");
        view = SEND0(signal, "graphicView");
        if (view) {
            VOID0(view, "updateView");
            VOID0(view, "updateSignalImage");
            VOID0(view, "display");
        }
    }
    after = CHAR0(signal, "allowsPassing") != 0;
    if (after != (expected_field ? !before : before) || !same_intervention_step(&sample)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original did not confirm the requested signal permission in the same step. Inspect the native state");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "signal_id", 0); rb_jbuf_int(&ctx->response, signal_id);
    rb_jbuf_key(&ctx->response, "end_id", 1); rb_jbuf_int(&ctx->response, INT0(end, "identification"));
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    rb_jbuf_key(&ctx->response, "allows_passing_before", 1); rb_jbuf_bool(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "allows_passing_after", 1); rb_jbuf_bool(&ctx->response, after);
    end_ok_json(&ctx->response);
}

static void handle_manual_turnout_position(RbExecCtx *ctx)
{
    const char *path = rb_json_as_string(rb_json_get(ctx->params, "document_path"));
    const RbJsonValue *expected_field = rb_json_get(ctx->params, "expected_position");
    RbPausedIntervention sample;
    int end_id, expected = 0, before, after, default_before, native_ok = 1;
    Id doc, toe, heel, edges[3];
    const Ivar *position = g_get_ivar(g_lookup("OTEndModel"), "switchPosition");
    unsigned i;
    if (!ctx->params || ctx->params->count != (expected_field ? 3u : 2u) ||
        !rb_json_as_int(rb_json_get(ctx->params, "end_id"), &end_id) || end_id < 0 ||
        (expected_field && (!rb_json_as_int(expected_field, &expected) || expected < 0 || expected > 2))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select the facing turnout End and provide expected_position only to switch it");
        return;
    }
    doc = paused_intervention_document(ctx, path, &sample);
    if (!doc) return;
    toe = find_end_by_id(doc, end_id);
    heel = toe ? SEND0(toe, "related") : NULL;
    if (!heel || !CHAR0(toe, "isSwitch") || !CHAR0(heel, "isSwitchForRelated") ||
        SEND0(heel, "document") != doc || SEND0(heel, "related") != toe ||
        SEND0(toe, "getSecondEdge") || !position) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "Select the facing End of a normal local three-leg turnout");
        return;
    }
    edges[0] = SEND0(toe, "getFirstEdge");
    edges[1] = SEND0(heel, "getFirstEdge");
    edges[2] = SEND0(heel, "getSecondEdge");
    if (!edges[0] || !edges[1] || !edges[2] || edges[0] == edges[1] || edges[0] == edges[2] || edges[1] == edges[2]) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "The turnout does not identify three different physical Edges");
        return;
    }
    memcpy(&before, (const BYTE *)heel + position->offset, sizeof(before));
    default_before = INT0(heel, "switchDefaultPosition");
    if (before < 0 || before > 2 || default_before < 1 || default_before > 2) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original turnout position cannot be interpreted");
        return;
    }
    if (expected_field) {
        if (before != expected) {
            write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The original turnout position differs from expected_position");
            return;
        }
        if (!track_element_is_clear(SEND0(toe, "element")) || !track_element_is_clear(SEND0(heel, "element"))) {
            write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRACK_LOCKED", "The original turnout has an active reservation or occupation");
            return;
        }
        for (i = 0; i < 3; ++i) {
            Id edge = edges[i];
            if (!track_edge_is_clear(edge) || !exclusion_edges_are_clear(edge, SEND0(edge, "element"))) {
                write_error_json(&ctx->response, ctx->id_val, "NATIVE_TRACK_LOCKED", "A turnout leg or exclusion-linked resource is in use");
                return;
            }
        }
        native_ok = CHAR_CHAR(heel, "changeSwitchWithRedraw:", 1) != 0;
    }
    memcpy(&after, (const BYTE *)heel + position->offset, sizeof(after));
    if (!native_ok || after != (expected_field ? (before == 1 ? 2 : 1) : before) ||
        INT0(heel, "switchDefaultPosition") != default_before || !same_intervention_step(&sample)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original did not confirm switching with the same default and simulation step. Inspect the native state");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "end_id", 0); rb_jbuf_int(&ctx->response, end_id);
    rb_jbuf_key(&ctx->response, "branch_end_id", 1); rb_jbuf_int(&ctx->response, INT0(heel, "identification"));
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    rb_jbuf_key(&ctx->response, "position_before", 1); rb_jbuf_int(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "position_after", 1); rb_jbuf_int(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "default_position", 1); rb_jbuf_int(&ctx->response, default_before);
    rb_jbuf_key(&ctx->response, "selected_branch_edge_id", 1);
    if (after) rb_jbuf_int(&ctx->response, INT0(edges[after], "identification"));
    else rb_jbuf_null(&ctx->response);
    end_ok_json(&ctx->response);
}

static void handle_manual_course_control(RbExecCtx *ctx)
{
    const char *course_id = rb_json_as_string(rb_json_get(ctx->params, "course_id"));
    const RbJsonValue *dispatch = rb_json_get(ctx->params, "expected_external_dispatch");
    const RbJsonValue *engine = rb_json_get(ctx->params, "expected_engine_on");
    RbPausedIntervention sample;
    char actual_id[RB_OBSERVE_MAX_COURSE_ID + 2u];
    int expected = 0, process_state, dispatch_before, dispatch_after, engine_before, engine_after;
    Id native_name, course, controller;
    if (!valid_observe_course_id(course_id) || !ctx->params || (dispatch && engine) ||
        ctx->params->count != (dispatch || engine ? 2u : 1u) ||
        ((dispatch || engine) && !rb_json_as_bool(dispatch ? dispatch : engine, &expected))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Select an exact Course ID and at most one expected boolean to toggle");
        return;
    }
    if (!get_paused_intervention(ctx, &sample)) return;
    controller = get_controller();
    native_name = make_nsstring_ansi(course_id);
    course = native_name ? SEND1(sample.simulation, "simCourseWithCourseID:", native_name) : NULL;
    if (!course || !controller || course == SEND0(sample.simulation, "userSimCourse")) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "The requested running Course is not present in the owned simulation");
        return;
    }
    read_nsstring_utf8(SEND0(course, "courseID"), actual_id, sizeof(actual_id));
    if (strcmp(course_id, actual_id) != 0) {
        write_error_json(&ctx->response, ctx->id_val, "NOT_FOUND", "The original Course identity did not exactly match");
        return;
    }
    dispatch_before = CHAR1(sample.simulation, "otd_externalDispatchingActiveForCourseID:", native_name) != 0;
    engine_before = CHAR0(course, "useEngine") != 0;
    process_state = INT0(course, "processState");
    if (dispatch) {
        if (g_otd_loopback_only || CHAR0(controller, "isOTDVersion")) {
            write_error_json(&ctx->response, ctx->id_val, "OTD_MODE_MANAGED", "The original OTD edition manages dispatch globally, not through this Course control");
            return;
        }
        if (dispatch_before != expected) {
            write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The original per-Course dispatch mode differs from the expected value");
            return;
        }
        VOID_CHAR_ID(sample.simulation, "otd_setExternalDispatchingActive:forCourseID:",
                     (signed char)!dispatch_before, native_name);
    } else if (engine) {
        if (engine_before != expected) {
            write_error_json(&ctx->response, ctx->id_val, "STATE_CHANGED", "The original traction switch differs from the expected value");
            return;
        }
        if ((process_state != 0 && process_state != 1) || !SEND0(course, "headSimPosition")) {
            write_error_json(&ctx->response, ctx->id_val, "COURSE_NOT_ACTIVE", "Traction intervention requires an active original train with a known head position");
            return;
        }
        VOID1(course, "contextMenuChangeEngineSwitch:", NULL);
    }
    dispatch_after = CHAR1(sample.simulation, "otd_externalDispatchingActiveForCourseID:", native_name) != 0;
    engine_after = CHAR0(course, "useEngine") != 0;
    if (dispatch_after != (dispatch ? !dispatch_before : dispatch_before) ||
        engine_after != (engine ? !engine_before : engine_before) || !same_intervention_step(&sample)) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_STATE_MISMATCH", "The original did not confirm the Course toggle in the same step. Inspect the native state");
        return;
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "course_id", 0); rb_jbuf_str(&ctx->response, actual_id);
    rb_jbuf_key(&ctx->response, "native_process_state", 1); rb_jbuf_int(&ctx->response, process_state);
    rb_jbuf_key(&ctx->response, "simulation_time_s", 1); write_observe_time(&ctx->response, sample.clock);
    rb_jbuf_key(&ctx->response, "external_dispatch_before", 1); rb_jbuf_bool(&ctx->response, dispatch_before);
    rb_jbuf_key(&ctx->response, "external_dispatch_after", 1); rb_jbuf_bool(&ctx->response, dispatch_after);
    rb_jbuf_key(&ctx->response, "engine_on_before", 1); rb_jbuf_bool(&ctx->response, engine_before);
    rb_jbuf_key(&ctx->response, "engine_on_after", 1); rb_jbuf_bool(&ctx->response, engine_after);
    end_ok_json(&ctx->response);
}

/* Stock OTSimController.nib menu item tags, in tag order. */
static const char *const output_sampling_names[] = {"continuous", "changes_only"};
static const char *const output_units_names[] = {"metric", "uk_imperial", "us"};
static const char *const occupation_display_names[] = {
    "none", "average_train_count", "maximum_train_count", "average_occupation_percent",
    "maximum_occupation_percent", "train_count_in_slot", "occupation_percent_in_slot"
};

static int occupation_display_uses_percentage(int display)
{
    return display == 3 || display == 4 || display == 6;
}

typedef struct {
    int day_offset;
    const char *clock;
    float seconds;
} RbOccupationTime;

typedef struct {
    int sampling;
    int units;
    int has_occupation;
    int display;
    int has_slot;
    int has_thresholds;
    float low;
    float medium;
    float high;
    RbOccupationTime start;
    RbOccupationTime end;
} RbOutputSettings;

static int output_menu_tag(const RbJsonValue *field, const char *const *names, size_t count, int *tag)
{
    size_t i;
    const char *name;
    *tag = -1;
    if (!field) return 1;
    name = rb_json_as_string(field);
    if (!name) return 0;
    for (i = 0; i < count; ++i) {
        if (strcmp(name, names[i]) == 0) {
            *tag = (int)i;
            return 1;
        }
    }
    return 0;
}

static int read_occupation_time(const RbJsonValue *value, RbOccupationTime *time)
{
    const RbJsonValue *day;
    const char *clock;
    int hour, minute, i;
    if (!value || value->type != RB_JSON_OBJECT) return 0;
    day = rb_json_get(value, "day_offset");
    clock = rb_json_as_string(rb_json_get(value, "clock"));
    if (!clock || strlen(clock) != 5u || clock[2] != ':' ||
        value->count != (day ? 2u : 1u)) return 0;
    for (i = 0; i < 5; ++i) {
        if (i != 2 && (clock[i] < '0' || clock[i] > '9')) return 0;
    }
    hour = (clock[0] - '0') * 10 + clock[1] - '0';
    minute = (clock[3] - '0') * 10 + clock[4] - '0';
    time->day_offset = 0;
    if (hour > 23 || minute > 59 ||
        (day && (!rb_json_as_int(day, &time->day_offset) || time->day_offset < 0 || time->day_offset > 24854))) return 0;
    time->clock = clock;
    time->seconds = (float)(86400.0 * time->day_offset + 3600.0 * hour + 60.0 * minute);
    return 1;
}

static int read_occupation_threshold(const RbJsonValue *obj, const char *key, float *result)
{
    double value;
    if (!rb_json_as_double(rb_json_get(obj, key), &value) || !isfinite(value) ||
        value < 0.0 || value > FLT_MAX) return 0;
    *result = (float)value;
    return 1;
}

static int read_output_settings(const RbJsonValue *params, RbOutputSettings *settings)
{
    const RbJsonValue *sampling, *units, *occupation, *display, *slot, *thresholds;
    if (!params || !params->count) return 0;
    sampling = rb_json_get(params, "sampling");
    units = rb_json_get(params, "units");
    occupation = rb_json_get(params, "occupation");
    if (params->count != (unsigned)((sampling != NULL) + (units != NULL) + (occupation != NULL)) ||
        !output_menu_tag(sampling, output_sampling_names, sizeof(output_sampling_names) / sizeof(output_sampling_names[0]), &settings->sampling) ||
        !output_menu_tag(units, output_units_names, sizeof(output_units_names) / sizeof(output_units_names[0]), &settings->units)) return 0;
    settings->has_occupation = occupation != NULL;
    if (!occupation) return 1;
    if (occupation->type != RB_JSON_OBJECT || !occupation->count) return 0;
    display = rb_json_get(occupation, "display");
    slot = rb_json_get(occupation, "slot");
    thresholds = rb_json_get(occupation, "thresholds");
    if (occupation->count != (unsigned)((display != NULL) + (slot != NULL) + (thresholds != NULL)) ||
        !output_menu_tag(display, occupation_display_names,
                         sizeof(occupation_display_names) / sizeof(occupation_display_names[0]), &settings->display)) return 0;
    settings->has_slot = slot != NULL;
    if (slot && (slot->type != RB_JSON_OBJECT || slot->count != 2u ||
        !read_occupation_time(rb_json_get(slot, "start"), &settings->start) ||
        !read_occupation_time(rb_json_get(slot, "end"), &settings->end) ||
        settings->start.seconds >= settings->end.seconds)) return 0;
    if ((settings->display == 5 || settings->display == 6) && !settings->has_slot) return 0;
    settings->has_thresholds = thresholds != NULL;
    if (thresholds && (thresholds->type != RB_JSON_OBJECT || thresholds->count != 3u ||
        !read_occupation_threshold(thresholds, "low", &settings->low) ||
        !read_occupation_threshold(thresholds, "medium", &settings->medium) ||
        !read_occupation_threshold(thresholds, "high", &settings->high) ||
        settings->low > settings->medium || settings->medium > settings->high)) return 0;
    return 1;
}

static void write_occupation_time(Id day_cell, Id clock_cell, const RbOccupationTime *time, Id clock_string, Id blank)
{
    if (time->day_offset) VOID_INT(day_cell, "setIntValue:", time->day_offset);
    else VOID1(day_cell, "setStringValue:", blank);
    VOID1(clock_cell, "setStringValue:", clock_string);
}

static int apply_output_settings(Id sim_controller, const RbOutputSettings *requested)
{
    Id from_day = NULL, from_time = NULL, to_day = NULL, to_time = NULL;
    Id start_clock = NULL, end_clock = NULL, blank = NULL;
    if (requested->has_slot) {
        from_day = read_sim_controller_outlet(sim_controller, "occFromDayCell");
        from_time = read_sim_controller_outlet(sim_controller, "occFromTimeCell");
        to_day = read_sim_controller_outlet(sim_controller, "occToDayCell");
        to_time = read_sim_controller_outlet(sim_controller, "occToTimeCell");
        start_clock = make_nsstring_ansi(requested->start.clock);
        end_clock = make_nsstring_ansi(requested->end.clock);
        blank = make_nsstring_ansi("");
        if (!from_day || !from_time || !to_day || !to_time || !start_clock || !end_clock || !blank) return 0;
    }
    if (requested->sampling >= 0) VOID_INT(sim_controller, "setDataType:", requested->sampling);
    if (requested->units >= 0) VOID_INT(sim_controller, "setUnitType:", requested->units);
    if (requested->has_occupation) {
        VOID_CHAR(sim_controller, "setLogRouteOccupations:", 1);
        if (requested->has_slot) {
            write_occupation_time(from_day, from_time, &requested->start, start_clock, blank);
            write_occupation_time(to_day, to_time, &requested->end, end_clock, blank);
        }
        if (requested->display >= 0) VOID_INT(sim_controller, "setShowOccupationValue:", requested->display);
        if (requested->has_thresholds) {
            int eff_display = requested->display >= 0 ? requested->display : INT0(sim_controller, "showOccupationValue");
            if (occupation_display_uses_percentage(eff_display)) {
                VOID_FLOAT(sim_controller, "setLowPercentage:", requested->low);
                VOID_FLOAT(sim_controller, "setMediumPercentage:", requested->medium);
                VOID_FLOAT(sim_controller, "setHighPercentage:", requested->high);
            } else {
                VOID_FLOAT(sim_controller, "setLowOccupation:", requested->low);
                VOID_FLOAT(sim_controller, "setMediumOccupation:", requested->medium);
                VOID_FLOAT(sim_controller, "setHighOccupation:", requested->high);
            }
        }
        VOID1(sim_controller, "showOccupationChanged:", NULL);
    }
    return 1;
}

static void handle_simulation_output_settings(RbExecCtx *ctx)
{
    RbOutputSettings requested = {0};
    Id controller, sim_controller, simulation;
    int sampling, units, display = -1;
    float low = 0.0f, medium = 0.0f, high = 0.0f, start = 0.0f, end = 0.0f;
    char occasion[80] = {0};
    if (!g_gui_runfile[0]) {
        write_error_json(&ctx->response, ctx->id_val, "OP_NOT_ALLOWED", "Output settings require an owned GUI run");
        return;
    }
    if (!read_output_settings(ctx->params, &requested)) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_PARAMS", "Use named native output settings, a strictly increasing interval and ordered nonnegative thresholds");
        return;
    }
    controller = get_controller();
    simulation = controller ? SEND0(controller, "simulation") : NULL;
    sim_controller = controller ? SEND0(controller, "simController") : NULL;
    if (!simulation || !sim_controller || CHAR0(controller, "scriptInitOrScriptMode") ||
        g_gui_started || observe_state(simulation) != 0) {
        write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE", "Configure original output before the first stock GUI start");
        return;
    }
    if (!ensure_owned_gui_run_imported(controller, sim_controller) || !apply_output_settings(sim_controller, &requested)) {
        write_error_json(&ctx->response, ctx->id_val, "GUI_SETTING_UNAVAILABLE", "The bound original preferences or output controls are unavailable");
        return;
    }
    sampling = INT0(sim_controller, "outputDataType");
    units = INT0(sim_controller, "outputUnitType");
    if (sampling < 0 || sampling >= (int)(sizeof(output_sampling_names) / sizeof(output_sampling_names[0])) ||
        units < 0 || units >= (int)(sizeof(output_units_names) / sizeof(output_units_names[0])) ||
        (requested.sampling >= 0 && sampling != requested.sampling) ||
        (requested.units >= 0 && units != requested.units)) goto mismatch;
    if (requested.has_occupation) {
        int use_pct;
        display = INT0(sim_controller, "showOccupationValue");
        use_pct = occupation_display_uses_percentage(display);
        low = FLOAT0(sim_controller, use_pct ? "lowPercentage" : "lowOccupation");
        medium = FLOAT0(sim_controller, use_pct ? "mediumPercentage" : "mediumOccupation");
        high = FLOAT0(sim_controller, use_pct ? "highPercentage" : "highOccupation");
        if (!CHAR0(sim_controller, "logRouteOccupations") || display < 0 ||
            display >= (int)(sizeof(occupation_display_names) / sizeof(occupation_display_names[0])) ||
            (requested.display >= 0 && display != requested.display) ||
            (requested.has_thresholds && (low != requested.low || medium != requested.medium || high != requested.high))) goto mismatch;
        if (requested.has_slot) {
            start = FLOAT0(sim_controller, "occTimeSlotStartTime_s");
            end = FLOAT0(sim_controller, "occTimeSlotEndTime_s");
            read_nsstring_utf8(SEND0(sim_controller, "occTimeSlotString"), occasion, sizeof(occasion));
            if (start != requested.start.seconds || end != requested.end.seconds || !occasion[0]) goto mismatch;
        }
    }
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "sampling", 0); rb_jbuf_str(&ctx->response, output_sampling_names[sampling]);
    rb_jbuf_key(&ctx->response, "units", 1); rb_jbuf_str(&ctx->response, output_units_names[units]);
    if (requested.has_occupation) {
        rb_jbuf_key(&ctx->response, "occupation", 1); rb_jbuf_char(&ctx->response, '{');
        rb_jbuf_key(&ctx->response, "route_occupations_enabled", 0); rb_jbuf_bool(&ctx->response, 1);
        rb_jbuf_key(&ctx->response, "display", 1); rb_jbuf_str(&ctx->response, occupation_display_names[display]);
        if (requested.has_thresholds) {
            rb_jbuf_key(&ctx->response, "thresholds", 1); rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "low", 0); rb_jbuf_double(&ctx->response, low);
            rb_jbuf_key(&ctx->response, "medium", 1); rb_jbuf_double(&ctx->response, medium);
            rb_jbuf_key(&ctx->response, "high", 1); rb_jbuf_double(&ctx->response, high);
            rb_jbuf_char(&ctx->response, '}');
        }
        if (requested.has_slot) {
            rb_jbuf_key(&ctx->response, "slot", 1); rb_jbuf_char(&ctx->response, '{');
            rb_jbuf_key(&ctx->response, "start_s", 0); write_observe_time(&ctx->response, start);
            rb_jbuf_key(&ctx->response, "end_s", 1); write_observe_time(&ctx->response, end);
            rb_jbuf_key(&ctx->response, "native_label", 1); rb_jbuf_str(&ctx->response, occasion);
            rb_jbuf_char(&ctx->response, '}');
        }
        rb_jbuf_char(&ctx->response, '}');
    }
    end_ok_json(&ctx->response);
    return;

mismatch:
    write_error_json(&ctx->response, ctx->id_val, "GUI_SETTING_MISMATCH", "The original output settings differed from the requested values");
}


/* The original menu action sets the tag and wakes a throttled event loop with
 * its own dummy event. Do not change the time step or the event queue directly. */
static int supported_playback_ratio(int tag)
{
    switch (tag) {
    case 0: case 1: case 2: case 5: case 10: case 20: case 30:
    case 60: case 120: case 300: case 600:
        return 1;
    default:
        return 0;
    }
}

static void handle_simulation_time_ratio(RbExecCtx *ctx)
{
    const RbJsonValue *tag_value = rb_json_get(ctx->params, "ratio_tag");
    int tag = 0, before, after, state;
    Id controller = get_controller(), sim = active_simulation(), control, menu;
    float clock_before, clock_after, factor;
    if (!ctx->params || ctx->params->count > 1u || (ctx->params->count && !tag_value) ||
        (tag_value && (!rb_json_as_int(tag_value, &tag) || !supported_playback_ratio(tag)))) {
        write_error_json(&ctx->response, ctx->id_val, "INVALID_ARGS", "Use a stock playback ratio tag or query without arguments");
        return;
    }
    if (!controller || !sim || !g_gui_started || !g_gui_runfile[0]) goto unavailable;
    state = observe_state(sim);
    control = SEND0(controller, "simController");
    if ((state != 1 && state != 2) || !control) goto unavailable;
    menu = read_sim_controller_outlet(control, "timeRatioMenu");
    if (!menu) goto unavailable;
    before = INT0(control, "timeRatioTag");
    clock_before = FLOAT0(sim, "simulationTime");
    if (!supported_playback_ratio(before) || !isfinite(clock_before)) goto mismatch;
    if (tag_value && tag != before) {
        VOID_INT(control, "setTimeRatio:", tag);
        if (INT0(control, "timeRatioTag") != tag) goto mismatch;
        VOID1(control, "timeRatioFactorChanged:", menu);
    }
    after = INT0(control, "timeRatioTag");
    factor = FLOAT0(control, "timeRatioFactor");
    clock_after = FLOAT0(sim, "simulationTime");
    if (after != (tag_value ? tag : before) || factor != (float)after || !isfinite(clock_after)) goto mismatch;
    begin_ok_json(&ctx->response, ctx->id_val);
    rb_jbuf_key(&ctx->response, "before_ratio_tag", 0); rb_jbuf_int(&ctx->response, before);
    rb_jbuf_key(&ctx->response, "ratio_tag", 1); rb_jbuf_int(&ctx->response, after);
    rb_jbuf_key(&ctx->response, "factor", 1); rb_jbuf_double(&ctx->response, factor);
    rb_jbuf_key(&ctx->response, "changed", 1); rb_jbuf_bool(&ctx->response, before != after);
    rb_jbuf_key(&ctx->response, "clock_before_s", 1); write_observe_time(&ctx->response, clock_before);
    rb_jbuf_key(&ctx->response, "clock_after_s", 1); write_observe_time(&ctx->response, clock_after);
    rb_jbuf_key(&ctx->response, "simulation_state", 1);
    rb_jbuf_str(&ctx->response, state == 2 ? "paused" : "running");
    end_ok_json(&ctx->response);
    return;

unavailable:
    write_error_json(&ctx->response, ctx->id_val, "GUI_RUN_UNAVAILABLE", "Playback ratio is only available during the owned original GUI run");
    return;
mismatch:
    write_error_json(&ctx->response, ctx->id_val, "GUI_SETTING_MISMATCH", "Original playback ratio or clock did not match");
}

#include "train_braking.inc"
#include "infraatlas_import.inc"
#include "actual_timetable.inc"
#include "live_worksheet.inc"
#include "save_all_documents.inc"
#include "close_live_document.inc"
#include "native_document_sets.inc"
#include "native_document_batch.inc"
#include "native_document_print.inc"
#include "export_all_databases.inc"
#include "native_itinerary_documents.inc"
#include "live_worksheet_session.inc"
#include "native_otml_export.inc"
#include "native_rtse_otd_export.inc"
#include "native_netvisio_export.inc"
#include "native_treno_courses.inc"
#include "native_treno_course_import.inc"
#include "native_trafit_courses_export.inc"
#include "native_treno_network_export.inc"
#include "native_trafit_network_export.inc"
#include "native_treno_bundle_export.inc"
#include "native_preferences_save_panel.inc"
#include "native_preferences_session.inc"
#include "native_conflict_categories.inc"
#include "native_treno_network_import.inc"
#include "native_trafit_network_import.inc"
#include "native_aeplan_mode.inc"
#include "native_partner_mode_status.inc"
#include "depot_diagram_export.inc"
#include "native_live_document_edit.inc"
#include "drive_sim_course.inc"
#include "course_route_dispatch.inc"
#include "switch_defaults.inc"
#include "course_itinerary_search.inc"
#include "signal_display.inc"
#include "native_balise.inc"
#include "native_rws_merge.inc"
#include "timetable_display.inc"
#include "native_timetable_marker.inc"
#include "native_timetable_add.inc"
#include "native_timetable_function.inc"
#include "native_timetable_function_connections.inc"
#include "worksheet_diagnostic_markers.inc"
#include "worksheet_property_labels.inc"
#include "worksheet_document_action.inc"

static void dismiss_startup_empty_untitled_docs(Id controller)
{
    Id list = SEND0(g_lookup("OTDocument"), "documentList");
    unsigned count = list ? UINT0(list, "count") : 0u;
    unsigned i;
    if (!controller || !list || !count || count > 16u) return;
    for (i = count; i > 0u; --i) {
        Id doc = AT(list, i - 1u);
        Id graphics, window;
        if (!doc || rb_policy_find_doc_by_ptr(&g_policy, doc)) continue;
        if (!live_session_worksheet_is_untitled(doc)) continue;
        if (CHAR0(doc, "isDirty")) continue;
        graphics = SEND0(doc, "graphicArray");
        if (!graphics || UINT0(graphics, "count") != 0u) continue;
        window = SEND0(doc, "docWindow");
        if (window) (void)worksheet_action_close(doc, window, controller);
    }
}

#include "worksheet_canvas.inc"
#include "occupation_table.inc"
#include "native_messages.inc"
#include "worksheet_selection.inc"
#include "worksheet_selection_transfer.inc"
#include "worksheet_focused_capture.inc"
#include "worksheet_layer_order.inc"
#include "worksheet_clipboard.inc"
#include "native_private_font_pasteboard.inc"
#include "native_private_worksheet_pasteboard.inc"
#include "native_worksheet_font_range.inc"
#include "native_movement_table.inc"
#include "worksheet_transform.inc"
#include "worksheet_kilometration.inc"
#include "worksheet_connect_selected_vertices.inc"
#include "native_delete_with_shift.inc"
#include "native_power_plot.inc"
#include "native_worksheet_plot_snapshot.inc"
#include "native_corridor_display.inc"
#include "worksheet_display.inc"
#include "worksheet_region_selection.inc"
#include "native_window_layout.inc"
#include "native_plot_delay_station_filter.inc"
#include "native_plot_legend_group.inc"
#include "native_ott_delay.inc"
#include "native_ott_delay_panel.inc"
#include "native_protim_filter.inc"
#include "native_opn_attachment_export.inc"
#include "native_protim_roundtrip.inc"
#include "native_legacy_infrastructure_picker_cancel.inc"
#include "native_recent_documents_reopen.inc"
#include "native_document_set_open_fixture.inc"
#include "native_document_set_persistence_store.inc"
#include "native_document_set_persist_fixture.inc"
#include "native_aeplan_stock_import.inc"
#include "native_transrapid_stock_export.inc"
#include "native_transrapid_stock_import.inc"
#include "native_etc_stock_import.inc"
#include "native_mvp_stock_import.inc"
#include "native_simon_stock_import.inc"
#include "native_aeplan_stock_save.inc"
#include "native_rws_open_picker.inc"
#include "native_rws_export_picker.inc"
#include "native_gmodel_database.inc"
#include "native_course_corridor.inc"
#include "native_course_update.inc"
#include "native_timetable_sync.inc"
#include "native_route_retirement.inc"
#include "native_itinerary_retirement.inc"
#include "native_path_retirement.inc"
#include "native_delay_distribution_export.inc"
#include "native_puls_panels.inc"

static void dispatch_op_body(void *raw_ctx)
{
    RbExecCtx *ctx = (RbExecCtx *)raw_ctx;
    int observation = ctx->op == RB_OP_READ_SIMULATION_ELEMENTS || ctx->op == RB_OP_STEP_SIMULATION ||
                      ctx->op == RB_OP_SIGNAL_STOP_BREAKPOINT || ctx->op == RB_OP_MANUAL_EDGE_STATE ||
                      ctx->op == RB_OP_MANUAL_SIGNAL_STATE || ctx->op == RB_OP_MANUAL_TURNOUT_POSITION ||
                      ctx->op == RB_OP_MANUAL_COURSE_CONTROL || ctx->op == RB_OP_SIMULATION_OUTPUT_SETTINGS ||
                      ctx->op == RB_OP_ADJUST_ACTUAL_TIMETABLE || ctx->op == RB_OP_SIMULATION_TIME_RATIO ||
                      ctx->op == RB_OP_DRIVE_SIM_COURSE || ctx->op == RB_OP_NATIVE_TIMETABLE_DISPLAY ||
                      ctx->op == RB_OP_NATIVE_OCCUPATION_TABLE || ctx->op == RB_OP_NATIVE_MESSAGES ||
                      ctx->op == RB_OP_NATIVE_POWER_PLOT || ctx->op == RB_OP_COURSE_ROUTE_DISPATCH ||
                      ctx->op == RB_OP_NATIVE_WORKSHEET_PLOT_SNAPSHOT ||
                      ((ctx->op == RB_OP_NATIVE_OTT_DELAY_GROUPS || ctx->op == RB_OP_NATIVE_OTT_DELAY_PANEL) &&
                       g_gui_ott_run);
    if ((g_puls_inspection && ctx->op != RB_OP_HEALTH && ctx->op != RB_OP_NATIVE_PULS_PANELS &&
         (ctx->op != RB_OP_NATIVE_PARTNER_MODE_STATUS || !ctx->params || ctx->params->count != 0u)) ||
        (!g_puls_inspection && ctx->op == RB_OP_NATIVE_PULS_PANELS)) {
        write_error_json(&ctx->response, ctx->id_val, "OP_NOT_ALLOWED", "Operation is outside the owned PULS inspection session mode");
        return;
    }
    if (ctx->op != RB_OP_HEALTH && ctx->op != RB_OP_SWITCH_DEFAULTS_FROM_ACTUAL &&
        ctx->op != RB_OP_NATIVE_CORRIDOR_DISPLAY && ctx->op != RB_OP_NATIVE_PLOT_DELAY_STATION_FILTER &&
        ctx->op != RB_OP_NATIVE_PARTNER_MODE_STATUS && observation != (g_observe_root[0] != 0)) {
        write_error_json(&ctx->response, ctx->id_val, "OP_NOT_ALLOWED", "operation is outside the owned session mode");
        return;
    }
    if (ctx->op != RB_OP_HEALTH &&
        ((ctx->op != RB_OP_NATIVE_OTML_EXPORT && native_otml_export_pending()) ||
         (ctx->op != RB_OP_NATIVE_NETVISIO_EXPORT && native_netvisio_export_pending()) ||
         (ctx->op != RB_OP_NATIVE_COURSE_CORRIDOR && native_course_corridor_pending()) ||
         (ctx->op != RB_OP_NATIVE_RTSE_OTD_EXPORT && native_rtse_otd_export_pending()) ||
         (ctx->op != RB_OP_NATIVE_TRENO_COURSE_IMPORT && native_treno_course_import_pending()) ||
         (ctx->op != RB_OP_NATIVE_TRAFIT_COURSES_EXPORT && native_trafit_courses_export_pending()) ||
         (ctx->op != RB_OP_NATIVE_TRAFIT_NETWORK_EXPORT && native_trafit_network_export_pending()) ||
         (ctx->op != RB_OP_NATIVE_TRENO_BUNDLE_EXPORT && native_treno_bundle_export_pending()) ||
         (ctx->op != RB_OP_NATIVE_WORKSHEET_CLIPBOARD && worksheet_clip_route_cut_pending()) ||
         (ctx->op != RB_OP_NATIVE_PREFERENCES_SESSION && (g_pref_export.state == 1 || g_pref_export.state == 2)))) {
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_SAVE_PANEL_PENDING",
                         "Complete the open original import, export, or Cut confirmation before another editing operation");
        return;
    }
    if ((g_train_braking_used || g_course_itinerary_search_used) && ctx->op != RB_OP_HEALTH) {
        write_error_json(&ctx->response, ctx->id_val, "OP_NOT_ALLOWED", "Close the dedicated one-shot native session");
        return;
    }
    switch (ctx->op) {
    case RB_OP_HEALTH: handle_health(ctx); break;
    case RB_OP_OPEN_DOCUMENT: handle_open_document(ctx); break;
    case RB_OP_CLOSE_DOCUMENT: handle_close_document(ctx); break;
    case RB_OP_SAVE_AS: handle_save_as(ctx); break;
    case RB_OP_SNAPSHOT_GRAPH: handle_snapshot_graph(ctx); break;
    case RB_OP_CREATE_DOUBLE_VERTEX: handle_create_double_vertex(ctx); break;
    case RB_OP_CREATE_EDGE: handle_create_edge(ctx); break;
    case RB_OP_SET_EDGE_ATTRS: handle_set_edge_attrs(ctx); break;
    case RB_OP_SET_END_ATTRS: handle_set_end_attrs(ctx); break;
    case RB_OP_MERGE_ELEMENTS: handle_merge_elements(ctx); break;
    case RB_OP_RESET_ELEMENTS: handle_reset_elements(ctx); break;
    case RB_OP_RELEASE_GROUP_DETECTORS: handle_release_group_detectors(ctx); break;
    case RB_OP_SET_EXCLUSION_LINK: handle_set_exclusion_link(ctx); break;
    case RB_OP_DELETE_GRAPHIC: handle_delete_graphic(ctx); break;
    case RB_OP_SEARCH_AND_FETCH_ROUTES: handle_search_and_fetch_routes(ctx); break;
    case RB_OP_READ_SIMULATION_ELEMENTS: handle_read_simulation_elements(ctx); break;
    case RB_OP_STEP_SIMULATION: handle_step_simulation(ctx); break;
    case RB_OP_SIGNAL_STOP_BREAKPOINT: handle_signal_stop_breakpoint(ctx); break;
    case RB_OP_MANUAL_EDGE_STATE: handle_manual_edge_state(ctx); break;
    case RB_OP_MANUAL_SIGNAL_STATE: handle_manual_signal_state(ctx); break;
    case RB_OP_MANUAL_TURNOUT_POSITION: handle_manual_turnout_position(ctx); break;
    case RB_OP_MANUAL_COURSE_CONTROL: handle_manual_course_control(ctx); break;
    case RB_OP_SIMULATION_OUTPUT_SETTINGS: handle_simulation_output_settings(ctx); break;
    case RB_OP_CALCULATE_TRAIN_BRAKING: handle_calculate_train_braking(ctx); break;
    case RB_OP_IMPORT_INFRAATLAS_ROUTES: handle_import_infraatlas_routes(ctx); break;
    case RB_OP_ADJUST_ACTUAL_TIMETABLE: handle_adjust_actual_timetable(ctx); break;
    case RB_OP_SIMULATION_TIME_RATIO: handle_simulation_time_ratio(ctx); break;
    case RB_OP_ADOPT_OPEN_WORKSHEET: handle_adopt_open_worksheet(ctx); break;
    case RB_OP_CHECKPOINT_OPEN_WORKSHEET: handle_checkpoint_open_worksheet(ctx); break;
    case RB_OP_LOCATE_WORKSHEET_GRAPHICS: handle_locate_worksheet_graphics(ctx); break;
    case RB_OP_DRIVE_SIM_COURSE: handle_drive_sim_course(ctx); break;
    case RB_OP_SWITCH_DEFAULTS_FROM_ACTUAL: handle_switch_defaults_from_actual(ctx); break;
    case RB_OP_SEARCH_COURSE_ITINERARIES: handle_search_course_itineraries(ctx); break;
    case RB_OP_CONFIGURE_SIGNAL_DISPLAY: handle_configure_signal_display(ctx); break;
    case RB_OP_NATIVE_TIMETABLE_DISPLAY: handle_native_timetable_display(ctx); break;
    case RB_OP_FORMATION_CURVES: handle_formation_curves(ctx); break;
    case RB_OP_WORKSHEET_DIAGNOSTIC_MARKERS: handle_worksheet_diagnostic_markers(ctx); break;
    case RB_OP_NATIVE_OCCUPATION_TABLE: handle_native_occupation_table(ctx); break;
    case RB_OP_NATIVE_MESSAGES: handle_native_messages(ctx); break;
    case RB_OP_WORKSHEET_CANVAS_METRICS: handle_worksheet_canvas_metrics(ctx); break;
    case RB_OP_WORKSHEET_PROPERTY_LABELS: handle_worksheet_property_labels(ctx); break;
    case RB_OP_WORKSHEET_DOCUMENT_ACTION: handle_worksheet_document_action(ctx); break;
    case RB_OP_WORKSHEET_SELECTION: handle_worksheet_selection(ctx); break;
    case RB_OP_NATIVE_POWER_PLOT: handle_native_power_plot(ctx); break;
    case RB_OP_NATIVE_WORKSHEET_PLOT_SNAPSHOT: handle_native_worksheet_plot_snapshot(ctx); break;
    case RB_OP_SAVE_ALL_DOCUMENTS: handle_save_all_documents(ctx); break;
    case RB_OP_EXPORT_ALL_DATABASES: handle_export_all_databases(ctx); break;
    case RB_OP_WORKSHEET_TRANSFORM: handle_worksheet_transform(ctx); break;
    case RB_OP_WORKSHEET_CONNECT_SELECTED_VERTICES: handle_worksheet_connect_selected_vertices(ctx); break;
    case RB_OP_COURSE_ROUTE_DISPATCH: handle_course_route_dispatch(ctx); break;
    case RB_OP_DEPOT_DIAGRAM_EXPORT: handle_depot_diagram_export(ctx); break;
    case RB_OP_CLOSE_LIVE_DOCUMENT: handle_close_live_document(ctx); break;
    case RB_OP_CREATE_NATIVE_BALISE: handle_create_native_balise(ctx); break;
    case RB_OP_NATIVE_DOCUMENT_SETS: handle_native_document_sets(ctx); break;
    case RB_OP_NATIVE_DOCUMENT_PRINT: handle_native_document_print(ctx); break;
    case RB_OP_NATIVE_CORRIDOR_DISPLAY: handle_native_corridor_display(ctx); break;
    case RB_OP_NATIVE_COURSE_CORRIDOR: handle_native_course_corridor(ctx); break;
    case RB_OP_NATIVE_COURSE_UPDATE: handle_native_course_update(ctx); break;
    case RB_OP_NATIVE_TIMETABLE_SYNC: handle_native_timetable_sync(ctx); break;
    case RB_OP_NATIVE_TIMETABLE_ADD: handle_native_timetable_add(ctx); break;
    case RB_OP_NATIVE_TIMETABLE_FUNCTION: handle_native_timetable_function(ctx); break;
    case RB_OP_NATIVE_TIMETABLE_FUNCTION_CONNECTIONS: handle_native_timetable_function_connections(ctx); break;
    case RB_OP_NATIVE_PATH_RETIREMENT: handle_native_path_retirement(ctx); break;
    case RB_OP_NATIVE_ROUTE_RETIREMENT: handle_native_route_retirement(ctx); break;
    case RB_OP_NATIVE_ITINERARY_RETIREMENT: handle_native_itinerary_retirement(ctx); break;
    case RB_OP_NATIVE_DELAY_DISTRIBUTION_EXPORT: handle_native_delay_distribution_export(ctx); break;
    case RB_OP_NATIVE_TIMETABLE_MARKER: handle_native_timetable_marker(ctx); break;
    case RB_OP_WORKSHEET_DISPLAY: handle_worksheet_display(ctx); break;
    case RB_OP_WORKSHEET_REGION_SELECTION: handle_worksheet_region_selection(ctx); break;
    case RB_OP_NATIVE_WINDOW_LAYOUT: handle_native_window_layout(ctx); break;
    case RB_OP_NATIVE_PLOT_DELAY_STATION_FILTER: handle_native_plot_delay_station_filter(ctx); break;
    case RB_OP_NATIVE_PLOT_LEGEND_GROUP: handle_native_plot_legend_group(ctx); break;
    case RB_OP_NATIVE_OTT_DELAY_GROUPS: handle_native_ott_delay_groups(ctx); break;
    case RB_OP_NATIVE_OTT_DELAY_PANEL: handle_native_ott_delay_panel(ctx); break;
    case RB_OP_NATIVE_PROTIM_FILTER: handle_native_protim_filter(ctx); break;
    case RB_OP_NATIVE_PROTIM_ROUNDTRIP: handle_native_protim_roundtrip(ctx); break;
    case RB_OP_NATIVE_PRIVATE_FONT_PASTEBOARD: handle_native_private_font_pasteboard(ctx); break;
    case RB_OP_NATIVE_PRIVATE_WORKSHEET_PASTEBOARD: handle_native_private_worksheet_pasteboard(ctx); break;
    case RB_OP_NATIVE_GMODEL_DATABASE: handle_native_gmodel_database(ctx); break;
    case RB_OP_NATIVE_LEGACY_INFRASTRUCTURE_PICKER_CANCEL: handle_native_legacy_infrastructure_picker_cancel(ctx); break;
    case RB_OP_NATIVE_TRANSRAPID_STOCK_EXPORT: handle_native_transrapid_stock_export(ctx); break;
    case RB_OP_NATIVE_TRANSRAPID_STOCK_IMPORT: handle_native_transrapid_stock_import(ctx); break;
    case RB_OP_NATIVE_BANVERKET_STOCK_IMPORT: handle_native_banverket_stock_import(ctx); break;
    case RB_OP_NATIVE_ETC_STOCK_IMPORT: handle_native_etc_stock_import(ctx); break;
    case RB_OP_NATIVE_MVP_STOCK_IMPORT: handle_native_mvp_stock_import(ctx); break;
    case RB_OP_NATIVE_SIMON_STOCK_IMPORT: handle_native_simon_stock_import(ctx); break;
    case RB_OP_NATIVE_WORKSHEET_FONT_RANGE: handle_native_worksheet_font_range(ctx); break;
    case RB_OP_NATIVE_DOCUMENT_BATCH: handle_native_document_batch(ctx); break;
    case RB_OP_NATIVE_RECENT_DOCUMENTS_REOPEN_FIXTURE: handle_native_recent_documents_reopen_fixture(ctx); break;
    case RB_OP_MERGE_NATIVE_RWS_ROUTE: handle_merge_native_rws_route(ctx); break;
    case RB_OP_NATIVE_MOVEMENT_TABLE: handle_native_movement_table(ctx); break;
    case RB_OP_EXPORT_NATIVE_WORKSHEET_SELECTION: handle_export_native_worksheet_selection(ctx); break;
    case RB_OP_CAPTURE_FOCUSED_WORKSHEET: handle_capture_focused_worksheet(ctx); break;
    case RB_OP_WORKSHEET_LAYER_ORDER: handle_worksheet_layer_order(ctx); break;
    case RB_OP_NATIVE_TRENO_COURSES: handle_native_treno_courses(ctx); break;
    case RB_OP_LIVE_WORKSHEET_SESSION: handle_live_worksheet_session(ctx); break;
    case RB_OP_NATIVE_OTML_EXPORT: handle_native_otml_export(ctx); break;
    case RB_OP_NATIVE_NETVISIO_EXPORT: handle_native_netvisio_export(ctx); break;
    case RB_OP_NATIVE_TRENO_COURSE_IMPORT: handle_native_treno_course_import(ctx); break;
    case RB_OP_NATIVE_TRAFIT_COURSES_EXPORT: handle_native_trafit_courses_export(ctx); break;
    case RB_OP_NATIVE_TRAFIT_NETWORK_EXPORT: handle_native_trafit_network_export(ctx); break;
    case RB_OP_NATIVE_TRENO_NETWORK_EXPORT: handle_native_treno_network_export(ctx); break;
    case RB_OP_NATIVE_TRENO_BUNDLE_EXPORT: handle_native_treno_bundle_export(ctx); break;
    case RB_OP_NATIVE_TRENO_NETWORK_IMPORT: handle_native_treno_network_import(ctx); break;
    case RB_OP_NATIVE_TRAFIT_NETWORK_IMPORT: handle_native_trafit_network_import(ctx); break;
    case RB_OP_NATIVE_AEPLAN_MODE: handle_native_aeplan_mode(ctx); break;
    case RB_OP_NATIVE_AEPLAN_STOCK_IMPORT: handle_native_aeplan_stock_import(ctx); break;
    case RB_OP_NATIVE_AEPLAN_STOCK_SAVE: handle_native_aeplan_stock_save(ctx); break;
    case RB_OP_NATIVE_AEPLAN_STOCK_EXPORT: handle_native_aeplan_stock_export(ctx); break;
    case RB_OP_NATIVE_PARTNER_MODE_STATUS: handle_native_partner_mode_status(ctx); break;
    case RB_OP_NATIVE_PULS_PANELS: handle_native_puls_panels(ctx); break;
    case RB_OP_NATIVE_DELETE_WITH_SHIFT: handle_native_delete_with_shift(ctx); break;
    case RB_OP_NATIVE_LIVE_DOCUMENT_EDIT: handle_native_live_document_edit(ctx); break;
    case RB_OP_OPEN_GMODEL_DOCUMENT: handle_open_gmodel_document(ctx); break;
    case RB_OP_NATIVE_ITINERARY_DOCUMENTS: handle_native_itinerary_documents(ctx); break;
    case RB_OP_NATIVE_CONFLICT_CATEGORIES: handle_native_conflict_categories(ctx); break;
    case RB_OP_NATIVE_RTSE_OTD_EXPORT: handle_native_rtse_otd_export(ctx); break;
    case RB_OP_NATIVE_OPN_ATTACHMENT_EXPORT: handle_native_opn_attachment_export(ctx); break;
    case RB_OP_NATIVE_WORKSHEET_CLIPBOARD: handle_native_worksheet_clipboard(ctx); break;
    case RB_OP_NATIVE_PREFERENCES_SESSION: handle_native_preferences_session(ctx); break;
    default:
        write_error_json(&ctx->response, ctx->id_val, "OP_NOT_ALLOWED", "operation is not in the fixed runtime allowlist");
        break;
    }
}

static int rb_seh_filter(EXCEPTION_POINTERS *ep, DWORD *out_code, void **out_addr,
                         void **out_frames, unsigned *out_frame_count)
{
    unsigned count = 0;
    if (ep && ep->ExceptionRecord) {
        *out_code = ep->ExceptionRecord->ExceptionCode;
        *out_addr = ep->ExceptionRecord->ExceptionAddress;
    }
#if defined(_M_IX86)
    if (ep && ep->ContextRecord && out_frames && out_frame_count) {
        DWORD ebp = ep->ContextRecord->Ebp;
        DWORD prev = 0;
        __try {
            while (count < 16u && ebp >= 0x10000u && (ebp & 3u) == 0u && ebp > prev &&
                   (prev == 0u || ebp - prev < 0x100000u)) {
                DWORD next_ebp = *(const DWORD *)(uintptr_t)ebp;
                DWORD ret_addr = *(const DWORD *)(uintptr_t)(ebp + 4u);
                if (!ret_addr) break;
                out_frames[count++] = (void *)(uintptr_t)ret_addr;
                prev = ebp;
                ebp = next_ebp;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        *out_frame_count = count;
    }
#endif
    return EXCEPTION_EXECUTE_HANDLER;
}

static void format_addr_mod(void *addr, char *out, size_t cap)
{
    HMODULE mod = NULL;
    WCHAR mod_path[MAX_PATH];
    char mod_name[96];
    if (addr &&
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCWSTR)addr, &mod) &&
        mod && GetModuleFileNameW(mod, mod_path, MAX_PATH) > 0) {
        const WCHAR *base_name = wcsrchr(mod_path, L'\\');
        unsigned long rva = (unsigned long)((const BYTE *)addr - (const BYTE *)mod);
        base_name = base_name ? base_name + 1 : mod_path;
        if (!WideCharToMultiByte(CP_UTF8, 0, base_name, -1, mod_name, (int)sizeof(mod_name), NULL, NULL)) {
            _snprintf_s(mod_name, sizeof(mod_name), _TRUNCATE, "module");
        }
        _snprintf_s(out, cap, _TRUNCATE, "%s+0x%lX", mod_name, rva);
        return;
    }
    _snprintf_s(out, cap, _TRUNCATE, "0x%p", addr);
}

static void format_seh_detail(DWORD code, void *addr, void *const *frames, unsigned frame_count,
                              char *out, size_t cap)
{
    char loc[128];
    size_t used = 0;
    unsigned i;
    format_addr_mod(addr, loc, sizeof(loc));
    used = (size_t)_snprintf_s(out, cap, _TRUNCATE, "native execution raised Win32 SEH 0x%08lX at %s",
                               (unsigned long)code, loc);
    for (i = 0; i < frame_count && used + 8u < cap; ++i) {
        int added;
        format_addr_mod(frames[i], loc, sizeof(loc));
        added = _snprintf_s(out + used, cap - used, _TRUNCATE, " <- %s", loc);
        if (added <= 0) break;
        used += (size_t)added;
    }
}

static void execute_on_ui_thread(RbExecCtx *ctx)
{
    Id pool = NULL;
    Class pool_cls;
    RbException ot_err;
    int invoked = -1;
    int seh_caught = 0;
    DWORD seh_code = 0;
    void *seh_addr = NULL;
    void *seh_frames[16];
    unsigned seh_frame_count = 0;
    char ex_name_utf8[96];
    char ex_reason_utf8[200];

    ex_name_utf8[0] = 0;
    ex_reason_utf8[0] = 0;
    if (!rb_policy_on_ui_thread(&g_policy, GetCurrentThreadId())) {
        fail_bridge("Non-UI thread invocation attempted");
        TerminateProcess(GetCurrentProcess(), 92);
        return;
    }
    memset(&ot_err, 0, sizeof(ot_err));
    g_alert_triggered = 0;
    g_alert_summary[0] = 0;

    pool_cls = g_lookup("NSAutoreleasePool");
    if (pool_cls) pool = SEND0(SEND0(pool_cls, "alloc"), "init");
    g_in_rpc_call = 1;
    __try {
        invoked = rb_exception_invoke(dispatch_op_body, ctx, &ot_err);
    } __except (rb_seh_filter(GetExceptionInformation(), &seh_code, &seh_addr, seh_frames, &seh_frame_count)) {
        seh_caught = 1;
    }
    g_in_rpc_call = 0;
    if (ctx->infraatlas_file && ctx->infraatlas_file != INVALID_HANDLE_VALUE) CloseHandle(ctx->infraatlas_file);
    ctx->infraatlas_file = NULL;
    if (ctx->worksheet_revert_guard && ctx->worksheet_revert_guard != INVALID_HANDLE_VALUE) {
        CloseHandle(ctx->worksheet_revert_guard);
    }
    ctx->worksheet_revert_guard = NULL;
    if (!seh_caught && invoked == 0 && ot_err.exception) {
        __try {
            read_nsstring_utf8(SEND0(ot_err.exception, "name"), ex_name_utf8, sizeof(ex_name_utf8));
            read_nsstring_utf8(SEND0(ot_err.exception, "reason"), ex_reason_utf8, sizeof(ex_reason_utf8));
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ex_name_utf8[0] = 0;
            ex_reason_utf8[0] = 0;
        }
    }
    if (pool) {
        __try { VOID0(pool, "release"); }
        __except (EXCEPTION_EXECUTE_HANDLER) { }
    }

    if (seh_caught) {
        char seh_msg[768];
        format_seh_detail(seh_code, seh_addr, seh_frames, seh_frame_count, seh_msg, sizeof(seh_msg));
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "NATIVE_SEH_FAULT", seh_msg);
    } else if (invoked == 0) {
        char ex_msg[320];
        if (ex_name_utf8[0] && ex_reason_utf8[0]) {
            _snprintf_s(ex_msg, sizeof(ex_msg), _TRUNCATE, "OpenStep exception code=%u %s: %s",
                        ot_err.code, ex_name_utf8, ex_reason_utf8);
        } else if (ex_reason_utf8[0] || ex_name_utf8[0]) {
            _snprintf_s(ex_msg, sizeof(ex_msg), _TRUNCATE, "OpenStep exception code=%u %s",
                        ot_err.code, ex_reason_utf8[0] ? ex_reason_utf8 : ex_name_utf8);
        } else {
            _snprintf_s(ex_msg, sizeof(ex_msg), _TRUNCATE, "OpenStep exception code=%u",
                        ot_err.code);
        }
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "OBJC_EXCEPTION", ex_msg);
    } else if (invoked < 0) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "EXCEPTION_BRIDGE_UNAVAILABLE",
                         "OpenStep exception handler could not be initialized");
    } else if (g_alert_triggered) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "MODAL_ALERT_BLOCKED",
                         g_alert_summary[0] ? g_alert_summary : "modal alert intercepted");
    } else if (!ctx->response.data || ctx->response.failed) {
        rb_jbuf_free(&ctx->response);
        write_error_json(&ctx->response, ctx->id_val, "RESPONSE_OVERFLOW", "failed to serialize JSON response");
    }
}

static LRESULT CALLBACK dispatch_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_RB_DISPATCH && lp) {
        RbExecCtx *ctx = (RbExecCtx *)lp;
        execute_on_ui_thread(ctx);
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int write_all_pipe(HANDLE pipe, const char *data, size_t len)
{
    size_t sent = 0;
    HANDLE io_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!io_ev) return 0;
    while (sent < len) {
        DWORD chunk = (DWORD)((len - sent) > 65536u ? 65536u : (len - sent));
        DWORD wrote = 0;
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ResetEvent(io_ev);
        ov.hEvent = io_ev;
        if (!WriteFile(pipe, data + sent, chunk, &wrote, &ov)) {
            DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                CloseHandle(io_ev);
                return 0;
            }
            {
                HANDLE waits[2];
                waits[0] = g_stop_event;
                waits[1] = io_ev;
                if (WaitForMultipleObjects(2, waits, FALSE, 30000) != WAIT_OBJECT_0 + 1) {
                    CancelIo(pipe);
                    CloseHandle(io_ev);
                    return 0;
                }
                if (!GetOverlappedResult(pipe, &ov, &wrote, FALSE) || wrote == 0) {
                    CloseHandle(io_ev);
                    return 0;
                }
            }
        }
        if (wrote == 0) {
            CloseHandle(io_ev);
            return 0;
        }
        sent += wrote;
    }
    CloseHandle(io_ev);
    return 1;
}

static int read_line_pipe(HANDLE pipe, char *buf, size_t cap, size_t *out_len)
{
    size_t used = 0;
    HANDLE io_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
    *out_len = 0;
    if (!io_ev) return 0;
    while (used + 1 < cap) {
        char ch = 0;
        DWORD got = 0;
        OVERLAPPED ov;
        memset(&ov, 0, sizeof(ov));
        ResetEvent(io_ev);
        ov.hEvent = io_ev;
        if (!ReadFile(pipe, &ch, 1, &got, &ov)) {
            DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                CloseHandle(io_ev);
                return 0;
            }
            {
                HANDLE waits[2];
                waits[0] = g_stop_event;
                waits[1] = io_ev;
                if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
                    CancelIo(pipe);
                    CloseHandle(io_ev);
                    return 0;
                }
                if (!GetOverlappedResult(pipe, &ov, &got, FALSE) || got == 0) {
                    CloseHandle(io_ev);
                    return 0;
                }
            }
        }
        if (got == 0) {
            CloseHandle(io_ev);
            return 0;
        }
        if (ch == '\n') {
            buf[used] = 0;
            *out_len = used;
            CloseHandle(io_ev);
            return 1;
        }
        if (ch != '\r') buf[used++] = ch;
    }
    CloseHandle(io_ev);
    return -1;
}

static void process_request_line(HANDLE pipe, const char *line, size_t len)
{
    char parse_err[192];
    RbJsonValue *root = NULL;
    const RbJsonValue *id_val = NULL;
    const RbJsonValue *params_val = NULL;
    const char *nonce_str = NULL;
    const char *op_str = NULL;
    RbOp op = RB_OP_INVALID;
    RbJsonBuf err_buf;
    RbExecCtx ctx;
    DWORD_PTR dispatch_res = 0;

    memset(&err_buf, 0, sizeof(err_buf));
    memset(&ctx, 0, sizeof(ctx));

    root = rb_json_parse(line, len, parse_err, sizeof(parse_err));
    if (!root || root->type != RB_JSON_OBJECT) {
        write_error_json(&err_buf, NULL, "INVALID_JSON", parse_err[0] ? parse_err : "request must be a JSON object");
        goto send_err;
    }
    id_val = rb_json_get(root, "id");
    nonce_str = rb_json_as_string(rb_json_get(root, "nonce"));
    if (!rb_policy_verify_nonce(&g_policy, nonce_str)) {
        write_error_json(&err_buf, id_val, "UNAUTHORIZED", "missing or invalid session nonce");
        goto send_err;
    }
    op_str = rb_json_as_string(rb_json_get(root, "op"));
    op = rb_policy_parse_op(op_str);
    if (op == RB_OP_INVALID) {
        write_error_json(&err_buf, id_val, "OP_NOT_ALLOWED", "operation is not in the fixed allowlist");
        goto send_err;
    }
    params_val = rb_json_get(root, "params");
    if (params_val && params_val->type != RB_JSON_OBJECT && params_val->type != RB_JSON_NULL) {
        write_error_json(&err_buf, id_val, "INVALID_PARAMS", "params must be a JSON object");
        goto send_err;
    }

    ctx.op = op;
    ctx.id_val = id_val;
    ctx.params = (params_val && params_val->type == RB_JSON_OBJECT) ? params_val : NULL;
    if (!SendMessageTimeoutW(g_dispatch_hwnd, WM_RB_DISPATCH, 0, (LPARAM)&ctx,
                             SMTO_NORMAL, 30000, &dispatch_res) || dispatch_res != 1) {
        rb_jbuf_free(&ctx.response);
        write_error_json(&err_buf, id_val, "UI_DISPATCH_TIMEOUT", "UI thread did not process request within 30s");
        goto send_err;
    }
    rb_jbuf_char(&ctx.response, '\n');
    write_all_pipe(pipe, ctx.response.data, ctx.response.len);
    FlushFileBuffers(pipe);
    rb_jbuf_free(&ctx.response);
    rb_json_free(root);
    return;

send_err:
    if (err_buf.data && !err_buf.failed) {
        rb_jbuf_char(&err_buf, '\n');
        write_all_pipe(pipe, err_buf.data, err_buf.len);
        FlushFileBuffers(pipe);
    }
    rb_jbuf_free(&err_buf);
    rb_json_free(root);
}

static int build_current_user_sd(SECURITY_DESCRIPTOR *sd, PACL *out_dacl, BYTE **out_user_buf)
{
    HANDLE token = NULL;
    DWORD needed = 0;
    PTOKEN_USER token_user = NULL;
    EXPLICIT_ACCESSW ea;
    PACL dacl = NULL;

    *out_dacl = NULL;
    *out_user_buf = NULL;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return 0;
    GetTokenInformation(token, TokenUser, NULL, 0, &needed);
    if (!needed) { CloseHandle(token); return 0; }
    token_user = (PTOKEN_USER)calloc(1, needed);
    if (!token_user) { CloseHandle(token); return 0; }
    if (!GetTokenInformation(token, TokenUser, token_user, needed, &needed)) {
        free(token_user);
        CloseHandle(token);
        return 0;
    }
    CloseHandle(token);
    memset(&ea, 0, sizeof(ea));
    ea.grfAccessPermissions = GENERIC_READ | GENERIC_WRITE;
    ea.grfAccessMode = SET_ACCESS;
    ea.grfInheritance = NO_INHERITANCE;
    ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
    ea.Trustee.ptstrName = (LPWSTR)token_user->User.Sid;
    if (SetEntriesInAclW(1, &ea, NULL, &dacl) != ERROR_SUCCESS ||
        !InitializeSecurityDescriptor(sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(sd, TRUE, dacl, FALSE)) {
        if (dacl) LocalFree(dacl);
        free(token_user);
        return 0;
    }
    *out_dacl = dacl;
    *out_user_buf = (BYTE *)token_user;
    return 1;
}

static DWORD WINAPI pipe_worker_thread(LPVOID unused)
{
    SECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa;
    PACL dacl = NULL;
    BYTE *user_buf = NULL;
    char *req_buf = (char *)malloc(RB_MAX_REQ_BYTES + 2);
    (void)unused;
    if (!req_buf) return 1;

    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    if (build_current_user_sd(&sd, &dacl, &user_buf)) {
        sa.lpSecurityDescriptor = &sd;
    }

    while (!InterlockedCompareExchange(&g_pipe_stopping, 0, 0)) {
        HANDLE pipe = CreateNamedPipeW(
            g_pipe_name,
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1,
            RB_PIPE_BUF_BYTES,
            RB_PIPE_BUF_BYTES,
            5000,
            sa.lpSecurityDescriptor ? &sa : NULL);
        OVERLAPPED ov;
        HANDLE conn_ev = NULL;
        int connected = 0;

        if (pipe == INVALID_HANDLE_VALUE) {
            Sleep(100);
            continue;
        }
        conn_ev = CreateEventW(NULL, TRUE, FALSE, NULL);
        memset(&ov, 0, sizeof(ov));
        ov.hEvent = conn_ev;
        if (ConnectNamedPipe(pipe, &ov)) {
            connected = 1;
        } else {
            DWORD err = GetLastError();
            if (err == ERROR_PIPE_CONNECTED) {
                connected = 1;
            } else if (err == ERROR_IO_PENDING && conn_ev) {
                HANDLE waits[2];
                waits[0] = g_stop_event;
                waits[1] = conn_ev;
                if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0 + 1) {
                    DWORD ignored = 0;
                    connected = GetOverlappedResult(pipe, &ov, &ignored, FALSE) != 0;
                } else {
                    CancelIo(pipe);
                }
            }
        }
        if (conn_ev) CloseHandle(conn_ev);
        if (connected && !InterlockedCompareExchange(&g_pipe_stopping, 0, 0)) {
            for (;;) {
                size_t line_len = 0;
                int rc = read_line_pipe(pipe, req_buf, RB_MAX_REQ_BYTES, &line_len);
                if (rc == 0) break;
                if (rc < 0) {
                    RbJsonBuf err_buf;
                    write_error_json(&err_buf, NULL, "REQUEST_TOO_LARGE", "request exceeds 256 KB limit");
                    rb_jbuf_char(&err_buf, '\n');
                    write_all_pipe(pipe, err_buf.data, err_buf.len);
                    FlushFileBuffers(pipe);
                    rb_jbuf_free(&err_buf);
                    break;
                }
                if (line_len > 0) process_request_line(pipe, req_buf, line_len);
                if (InterlockedCompareExchange(&g_pipe_stopping, 0, 0)) break;
            }
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    }

    free(req_buf);
    if (dacl) LocalFree(dacl);
    free(user_buf);
    return 0;
}

static int start_dispatch_and_pipe(const char *nonce_ascii)
{
    WNDCLASSEXW wc;
    WCHAR nonce_w[RB_NONCE_LEN + 2];
    DWORD pid = GetCurrentProcessId();

    MultiByteToWideChar(CP_ACP, 0, nonce_ascii, -1, nonce_w, RB_NONCE_LEN + 2);
    _snwprintf_s(g_pipe_name, 180, _TRUNCATE, L"\\\\.\\pipe\\OpenTrack.RuntimeBridge.%lu.%s", pid, nonce_w);
    _snwprintf_s(g_wnd_class, 96, _TRUNCATE, L"OTRuntimeBridgeDispatch_%lu_%s", pid, nonce_w);

    memset(&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = dispatch_wndproc;
    wc.hInstance = g_self_module ? g_self_module : GetModuleHandleW(NULL);
    wc.lpszClassName = g_wnd_class;
    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return 0;

    g_dispatch_hwnd = CreateWindowExW(0, g_wnd_class, L"", 0, 0, 0, 0, 0,
                                      HWND_MESSAGE, NULL, wc.hInstance, NULL);
    if (!g_dispatch_hwnd) return 0;

    InterlockedExchange(&g_pipe_stopping, 0);
    g_stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_stop_event) {
        DestroyWindow(g_dispatch_hwnd);
        g_dispatch_hwnd = NULL;
        return 0;
    }
    g_pipe_thread = CreateThread(NULL, 0, pipe_worker_thread, NULL, 0, NULL);
    if (!g_pipe_thread) {
        CloseHandle(g_stop_event);
        g_stop_event = NULL;
        DestroyWindow(g_dispatch_hwnd);
        g_dispatch_hwnd = NULL;
        return 0;
    }
    return 1;
}

#ifndef RB_TEST_HARNESS
static int class_ready(Class cls)
{
    unsigned depth = 0;
    __try {
        while (cls && depth++ < 128) {
            const char *name = *(const char **)((BYTE *)cls + 8);
            unsigned info = *(unsigned *)((BYTE *)cls + 16);
            Class registered;
            if (!(info & 0x100u) || !(info & 3u) || !name || !*(void **)((BYTE *)cls + 28)) return 0;
            registered = g_lookup(name);
            if (info & 2u) registered = registered ? *(Class *)registered : NULL;
            if (registered != cls) return 0;
            cls = *(Class *)((BYTE *)cls + 4);
        }
        return cls == NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

static int install_modal_alert_guard(BYTE *base, HMODULE appkit)
{
    void **iat_slot = (void **)(base + RB_IAT_NSRUNALERTPANEL_RVA);
    void *real_alert = (void *)GetProcAddress(appkit, "NSRunAlertPanel");
    DWORD old_prot = 0;
    DWORD ignored = 0;
    if (!real_alert) return 0;
    if (*iat_slot != real_alert) return 0;
    g_orig_ns_run_alert_panel = real_alert;
    if (!VirtualProtect(iat_slot, sizeof(void *), PAGE_READWRITE, &old_prot)) return 0;
    InterlockedExchangePointer((PVOID volatile *)iat_slot, (PVOID)(void *)guarded_ns_run_alert_panel);
    VirtualProtect(iat_slot, sizeof(void *), old_prot, &ignored);
    return 1;
}
#endif

static int loopback_address(const struct sockaddr_in *address)
{
    const unsigned char *bytes = (const unsigned char *)&address->sin_addr;
    return bytes[0] == 127 && bytes[1] == 0 && bytes[2] == 0 && bytes[3] == 1;
}

static int WSAAPI otd_bind_loopback(SOCKET socket, const struct sockaddr *address, int length)
{
    struct sockaddr_in local;
    unsigned char *bytes = (unsigned char *)&local.sin_addr;
    if (!address || length != (int)sizeof(local) || address->sa_family != AF_INET) {
        g_set_wsa_error(WSAEACCES);
        return SOCKET_ERROR;
    }
    memcpy(&local, address, sizeof(local));
    if (local.sin_addr.s_addr == INADDR_ANY) {
        bytes[0] = 127;
        bytes[3] = 1;
    }
    if (!loopback_address(&local)) {
        g_set_wsa_error(WSAEACCES);
        return SOCKET_ERROR;
    }
    return g_stock_bind(socket, (const struct sockaddr *)&local, length);
}

static int WSAAPI otd_connect_loopback(SOCKET socket, const struct sockaddr *address, int length)
{
    struct sockaddr_in local;
    if (address && length == (int)sizeof(local) && address->sa_family == AF_INET) {
        memcpy(&local, address, sizeof(local));
        if (loopback_address(&local)) return g_stock_connect(socket, address, length);
    }
    g_set_wsa_error(WSAEACCES);
    return SOCKET_ERROR;
}

#ifndef RB_TEST_HARNESS
static int install_otd_loopback_guard(BYTE *base)
{
    /* Verified only after matching the stock PE fingerprint. WSOCK32 ordinals 2 and 4
       are the original IPv4 bind/connect used by OpenTrack's SOAP transport. */
    HMODULE winsock = GetModuleHandleW(L"WSOCK32.dll");
    void **bind_slot = (void **)(base + 0x004d397cu);
    void **connect_slot = (void **)(base + 0x004d3974u);
    DWORD old_protection, ignored;
    if (!winsock) return 0;
    g_stock_bind = (int (WSAAPI *)(SOCKET, const struct sockaddr *, int))
        GetProcAddress(winsock, MAKEINTRESOURCEA(2));
    g_stock_connect = (int (WSAAPI *)(SOCKET, const struct sockaddr *, int))
        GetProcAddress(winsock, MAKEINTRESOURCEA(4));
    g_set_wsa_error = (void (WSAAPI *)(int))GetProcAddress(winsock, MAKEINTRESOURCEA(112));
    if (!g_stock_bind || !g_stock_connect || !g_set_wsa_error ||
        *bind_slot != (void *)g_stock_bind || *connect_slot != (void *)g_stock_connect) return 0;
    if (!VirtualProtect(connect_slot, (BYTE *)(bind_slot + 1) - (BYTE *)connect_slot,
                        PAGE_READWRITE, &old_protection)) return 0;
    InterlockedExchangePointer((PVOID volatile *)bind_slot, (PVOID)(void *)otd_bind_loopback);
    InterlockedExchangePointer((PVOID volatile *)connect_slot, (PVOID)(void *)otd_connect_loopback);
    return VirtualProtect(connect_slot, (BYTE *)(bind_slot + 1) - (BYTE *)connect_slot,
                          old_protection, &ignored) != 0;
}

static int prepare(void)
{
    HMODULE runtime = GetModuleHandleW(L"nextpdo.dll");
    HMODULE foundation = GetModuleHandleW(L"Foundation.dll");
    HMODULE appkit = GetModuleHandleW(L"AppKit.dll");
    BYTE *base = (BYTE *)GetModuleHandleW(NULL);
    WCHAR token_w[40];
    char token_a[40];
    DWORD token_len;
    unsigned idx;

    if (!runtime || !foundation || !appkit) return 0;
    if (!g_fingerprinted) {
        WCHAR exe_path[32768];
        char hash[65];
        char err[192];
        DWORD exe_len = GetModuleFileNameW(NULL, exe_path, 32768);
        if (!exe_len || exe_len >= 32768 ||
            !rb_check_stock_exe(exe_path, hash, err, sizeof(err)) ||
            !rb_check_module_hash(runtime, RB_NEXTPDO_SHA256) ||
            !rb_check_module_hash(foundation, RB_FOUNDATION_SHA256) ||
            !rb_check_module_hash(appkit, RB_APPKIT_SHA256)) {
            fail_bridge("Stock OpenTrack.exe or OpenStep runtime DLL SHA-256 mismatch");
            return -1;
        }
        g_fingerprinted = 1;
    }
    if (!g_bound) {
#define RB_BIND(var, sym, typ) var = (typ)GetProcAddress(runtime, sym); if (!var) { fail_bridge("Missing classic ObjC export"); return -1; }
        RB_BIND(g_lookup, "objc_lookUpClass", Id (__cdecl *)(const char *))
        RB_BIND(g_selector, "sel_registerName", Sel (__cdecl *)(const char *))
        RB_BIND(g_get_method, "class_getInstanceMethod", Method *(__cdecl *)(Class, Sel))
        RB_BIND(g_get_class_method, "class_getClassMethod", Method *(__cdecl *)(Class, Sel))
        RB_BIND(g_get_ivar, "class_getInstanceVariable", Ivar *(__cdecl *)(Class, const char *))
        RB_BIND(g_objc_send, "objc_msgSend", void (__cdecl *)(void))
#undef RB_BIND
        g_nsapp_ptr = (Id *)GetProcAddress(appkit, "NSApp");
        if (!g_nsapp_ptr) {
            fail_bridge("Missing AppKit NSApp export");
            return -1;
        }
        g_bound = 1;
    }
    for (idx = 0; idx < RB_CLASS_COUNT; ++idx) {
        if (!class_ready(g_lookup(rb_classes[idx].name))) return 0;
    }
    if (!class_ready(g_lookup("NSObject")) ||
        !class_ready(g_lookup("NSApplication")) ||
        !class_ready(g_lookup("NSString")) ||
        !class_ready(g_lookup("NSMutableArray")) ||
        !class_ready(g_lookup("NSArchiver")) ||
        !class_ready(g_lookup("NSAutoreleasePool"))) {
        return 0;
    }

    __try {
        IMAGE_NT_HEADERS32 *nt = (IMAGE_NT_HEADERS32 *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
        if (nt->OptionalHeader.ImageBase != RB_IMAGE_BASE ||
            nt->OptionalHeader.SizeOfImage != RB_IMAGE_SIZE) {
            goto mismatch;
        }
        for (idx = 0; idx < RB_CLASS_COUNT; ++idx) {
            Class cls = g_lookup(rb_classes[idx].name);
            if (cls != base + rb_classes[idx].rva ||
                *(unsigned *)((BYTE *)cls + 20) != rb_classes[idx].size) {
                goto mismatch;
            }
        }
        for (idx = 0; idx < RB_IVAR_COUNT; ++idx) {
            const RbIvarContract *c = &rb_ivars[idx];
            Ivar *iv = g_get_ivar(g_lookup(c->cls), c->name);
            if (!iv || !iv->types || strcmp(iv->types, c->types) != 0 || iv->offset != c->offset) {
                goto mismatch;
            }
        }
        for (idx = 0; idx < RB_METHOD_COUNT; ++idx) {
            const RbMethodContract *c = &rb_methods[idx];
            Method *method = c->is_class
                ? g_get_class_method(g_lookup(c->cls), SEL(c->selector))
                : g_get_method(g_lookup(c->cls), SEL(c->selector));
            if (!method || !method->types || strcmp(method->types, c->types) != 0 ||
                (BYTE *)method->imp != base + c->rva ||
                memcmp((BYTE *)method->imp, c->prefix, 16) != 0) {
                goto mismatch;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        goto mismatch;
    }

    if (!rb_exception_init()) {
        fail_bridge("OpenStep _NXAddHandler / _setjmp unavailable");
        return -1;
    }
    token_len = GetEnvironmentVariableW(L"OTRB_SESSION", token_w, 40);
    if (token_len != RB_NONCE_LEN) {
        fail_bridge("Missing or invalid OTRB_SESSION nonce");
        return -1;
    }
    WideCharToMultiByte(CP_ACP, 0, token_w, -1, token_a, sizeof(token_a), NULL, NULL);
    if (!rb_policy_is_valid_nonce_format(token_a)) {
        fail_bridge("OTRB_SESSION nonce format rejected");
        return -1;
    }
    if (!install_modal_alert_guard(base, appkit)) {
        fail_bridge("NSRunAlertPanel IAT slot mismatch");
        return -1;
    }
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            (LPCWSTR)(const void *)&prepare, &g_self_module)) {
        fail_bridge("Runtime bridge DLL could not be pinned");
        return -1;
    }
    rb_policy_init(&g_policy, token_a, GetCurrentThreadId());
    {
        DWORD len = GetEnvironmentVariableW(L"OTRB_OBSERVE", g_observe_root, RB_MAX_PATH_LEN);
        WCHAR gui_mode[2];
        DWORD gui_len = GetEnvironmentVariableW(L"OTRB_GUI_RUNFILE", gui_mode, 2);
        WCHAR *slash;
        DWORD i;
        if (len >= RB_MAX_PATH_LEN) {
            fail_bridge("Observation run path is too long");
            return -1;
        }
        if (gui_len && (gui_len != 1 || (gui_mode[0] != L'1' && gui_mode[0] != L'2') || !len ||
                        !WideCharToMultiByte(CP_ACP, 0, g_observe_root, -1, g_gui_runfile, RB_MAX_PATH_LEN, NULL, NULL))) {
            fail_bridge("Owned GUI run path is invalid");
            return -1;
        }
        g_gui_ott_run = gui_len == 1 && gui_mode[0] == L'2';
        if (len) {
            for (i = 0; i < len; ++i) if (g_observe_root[i] == L'/') g_observe_root[i] = L'\\';
            slash = wcsrchr(g_observe_root, L'\\');
            if (!slash || slash <= g_observe_root + 2 || wcslen(slash + 1) <= 4u ||
                _wcsicmp(slash + wcslen(slash) - 4, L".run") != 0) {
                fail_bridge("Observation run path is invalid");
                return -1;
            }
            *slash = 0;
        }
    }
    {
        WCHAR otd_mode[2];
        DWORD len = GetEnvironmentVariableW(L"OTRB_OTD", otd_mode, 2);
        if (len) {
            if (len != 1 || otd_mode[0] != L'1' || !g_observe_root[0] || g_gui_runfile[0] ||
                !install_otd_loopback_guard(base)) {
                fail_bridge("Owned OTD IPv4 loopback guard could not be installed");
                return -1;
            }
            g_otd_loopback_only = 1;
            /* Read-only witness for the stock startup-denial panel. The guard
               forwards the original call and does not change its result. */
            g_otd_refusal_from = (DWORD)(base + (0x00427970u - RB_IMAGE_BASE));
            g_otd_refusal_until = g_otd_refusal_from + 674u;
        }
    }
    {
        WCHAR puls_mode[2];
        DWORD length = GetEnvironmentVariableW(L"OTRB_PULS_INSPECT", puls_mode, _countof(puls_mode));
        if (length && (length != 1 || puls_mode[0] != L'1' || g_observe_root[0])) {
            fail_bridge("Owned PULS inspection session is invalid");
            return -1;
        }
        g_puls_inspection = length != 0;
    }
    {
        WCHAR domain[_countof(g_expected_defaults_domain)];
        DWORD length = GetEnvironmentVariableW(L"OTRB_EXPECTED_DEFAULTS_DOMAIN", domain, _countof(domain)), i;
        if (length >= _countof(domain) || (g_gui_ott_run && !length) ||
            (length && (length <= 4u || wcsncmp(domain, L"OTAI", 4u)))) {
            fail_bridge("A unique verified isolated OpenTrack defaults domain is required");
            return -1;
        }
        for (i = 0; i < length; ++i) {
            WCHAR ch = domain[i];
            if (!((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                  (ch >= L'0' && ch <= L'9') || ch == L'-')) {
                fail_bridge("Isolated OpenTrack defaults domain must be ASCII");
                return -1;
            }
            g_expected_defaults_domain[i] = (char)ch;
        }
    }
    _snprintf_s(g_session_token, sizeof(g_session_token), _TRUNCATE, "%s", token_a);
    g_status = 2;
    return 0;

mismatch:
    fail_bridge("Objective-C class, ivar, method RVA/type/prefix contract mismatch");
    return -1;
}

static int complete_startup_if_ready(void)
{
    if (!g_otd_startup_refusal_seen) {
        Class ns_app_cls = g_lookup("NSApplication");
        Ivar *flags_ivar = ns_app_cls ? g_get_ivar(ns_app_cls, "_appFlags") : NULL;
        Ivar *delegate_ivar = ns_app_cls ? g_get_ivar(ns_app_cls, "_delegate") : NULL;
        int ready = 0;
        if (!g_nsapp_ptr || !flags_ivar || !delegate_ivar) return 0;
        __try {
            Id nsapp = *g_nsapp_ptr;
            if (nsapp) {
                BYTE flags = *((const BYTE *)nsapp + flags_ivar->offset);
                if (flags & 0x08u) {
                    Id controller = *(const Id *)((const BYTE *)nsapp + delegate_ivar->offset);
                    if (controller &&
                        SEND0(controller, "preferencesController") &&
                        SEND0(controller, "simController") &&
                        SEND0(controller, "simulation")) {
                        ready = 1;
                    }
                }
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            ready = 0;
        }
        if (!ready) return 0;
    }
    if (g_expected_defaults_domain[0] && !isolated_defaults_match()) {
        fail_bridge("Original Foundation did not select the expected isolated defaults domain");
        return -1;
    }
    if (!start_dispatch_and_pipe(g_session_token)) {
        fail_bridge("Failed to initialize UI dispatch window or named pipe server");
        return -1;
    }
    g_status = 1;
    signal_status(L"Ready");
    return 1;
}

__declspec(dllexport) LRESULT CALLBACK BridgeMessageHook(int code, WPARAM wp, LPARAM lp)
{
    if (code >= 0 && wp == PM_REMOVE) {
        MSG *message = (MSG *)lp;
        if (g_status == 0) (void)prepare();
        if (g_status == 2) (void)complete_startup_if_ready();
        if (g_status != 1 && message &&
            ((message->message >= WM_KEYFIRST && message->message <= WM_KEYLAST) ||
             (message->message >= WM_MOUSEFIRST && message->message <= WM_MOUSELAST) ||
             message->message == WM_CLOSE)) {
            message->message = WM_NULL;
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_self_module = instance;
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}
#else
/* Test harness hooks for offline synthetic ObjC + real Named Pipe verification. */
static void rb_test_stop_pipe(void)
{
    InterlockedExchange(&g_pipe_stopping, 1);
    if (g_stop_event) SetEvent(g_stop_event);
    if (g_pipe_thread) {
        WaitForSingleObject(g_pipe_thread, 5000);
        CloseHandle(g_pipe_thread);
        g_pipe_thread = NULL;
    }
    if (g_stop_event) {
        CloseHandle(g_stop_event);
        g_stop_event = NULL;
    }
    if (g_dispatch_hwnd) {
        DestroyWindow(g_dispatch_hwnd);
        g_dispatch_hwnd = NULL;
    }
    if (g_wnd_class[0]) {
        UnregisterClassW(g_wnd_class, GetModuleHandleW(NULL));
        g_wnd_class[0] = 0;
    }
}

static int rb_test_trigger_modal_alert(Id title, Id msg)
{
    return intercept_ns_run_alert_panel(title, msg, NULL, NULL, NULL);
}
#endif
