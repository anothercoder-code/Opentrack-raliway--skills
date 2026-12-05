#include <windows.h>
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bridge_policy.h"
#include "json_lite.h"

static const char *kNonce = "0123456789abcdef0123456789abcdef";

static void test_allowlist_and_nonce(void)
{
    RbPolicyState st;
    static const char *allowed[] = {
        "health", "open_document", "close_document",
        "save_as", "snapshot_graph", "create_double_vertex",
        "create_edge", "set_edge_attrs", "set_end_attrs",
        "merge_elements", "reset_elements", "release_group_detectors", "set_exclusion_link",
        "delete_graphic", "search_and_fetch_routes", "read_simulation_elements",
        "step_simulation", "signal_stop_breakpoint", "manual_edge_state",
        "manual_signal_state", "manual_turnout_position", "manual_course_control",
        "simulation_output_settings", "calculate_train_braking", "import_infraatlas_routes",
        "adjust_actual_timetable", "simulation_time_ratio", "adopt_open_worksheet",
        "checkpoint_open_worksheet", "locate_worksheet_graphics", "drive_sim_course",
        "switch_defaults_from_actual", "search_course_itineraries", "configure_signal_display",
        "native_timetable_display", "formation_curves", "worksheet_diagnostic_markers",
        "native_occupation_table", "native_messages", "worksheet_canvas_metrics",
        "worksheet_property_labels", "worksheet_document_action", "worksheet_selection",
        "native_power_plot", "native_worksheet_plot_snapshot", "save_all_documents",
        "export_all_databases", "worksheet_transform", "course_route_dispatch",
        "worksheet_connect_selected_vertices",
        "depot_diagram_export", "close_live_document", "create_native_balise", "native_document_sets",
        "native_document_print", "native_corridor_display",
        "worksheet_display", "worksheet_region_selection", "native_window_layout",
        "native_plot_delay_station_filter", "native_ott_delay_groups",
        "native_plot_legend_group",
        "native_timetable_sync",
        "native_timetable_add", "native_path_retirement",
        "native_timetable_function",
        "native_timetable_function_connections",
        "native_ott_delay_panel",
        "native_protim_filter",
        "native_protim_roundtrip",
        "native_private_font_pasteboard",
        "native_private_worksheet_pasteboard",
        "native_gmodel_database",
        "native_legacy_infrastructure_picker_cancel",
        "native_transrapid_stock_export",
        "native_transrapid_stock_import",
        "native_banverket_stock_import",
        "native_etc_stock_import",
        "native_mvp_stock_import",
        "native_simon_stock_import",
        "native_worksheet_font_range",
        "capture_focused_worksheet",
        "native_document_batch", "native_recent_documents_reopen_fixture", "merge_native_rws_route",
        "native_movement_table", "native_preferences_session", "export_native_worksheet_selection",
        "worksheet_layer_order",
        "native_treno_courses", "live_worksheet_session", "native_otml_export", "native_worksheet_clipboard",
        "native_netvisio_export", "native_treno_course_import", "native_trafit_courses_export",
        "native_trafit_network_export",
        "native_treno_network_export",
        "native_treno_bundle_export",
        "native_treno_network_import",
        "native_trafit_network_import",
        "native_aeplan_mode",
        "native_aeplan_stock_import",
        "native_aeplan_stock_save",
        "native_aeplan_stock_export",
        "native_partner_mode_status",
        "native_puls_panels",
        "native_course_corridor", "native_course_update", "native_route_retirement",
        "native_itinerary_retirement", "native_delay_distribution_export",
        "native_timetable_marker",
        "open_gmodel_document",
        "native_itinerary_documents",
        "native_conflict_categories",
        "native_rtse_otd_export",
        "native_opn_attachment_export",
        "native_delete_with_shift",
        "native_live_document_edit",
    };
    size_t idx;
    assert(rb_policy_allowlist_count() == sizeof(allowed) / sizeof(allowed[0]));
    for (idx = 0; idx < sizeof(allowed) / sizeof(allowed[0]); ++idx) {
        RbOp op = rb_policy_parse_op(allowed[idx]);
        assert(op != RB_OP_INVALID);
        assert(strcmp(rb_policy_op_name(op), allowed[idx]) == 0);
    }
    assert(rb_policy_parse_op("objc_msgSend") == RB_OP_INVALID);
    assert(rb_policy_parse_op("invoke_selector") == RB_OP_INVALID);
    assert(rb_policy_parse_op("run_simulation") == RB_OP_INVALID);
    assert(rb_policy_parse_op("") == RB_OP_INVALID);
    assert(rb_policy_parse_op(NULL) == RB_OP_INVALID);

    rb_policy_init(&st, kNonce, 4242u);
    assert(st.ready == 1);
    assert(rb_policy_verify_nonce(&st, kNonce) == 1);
    assert(rb_policy_verify_nonce(&st, "0123456789abcdef0123456789abcdee") == 0);
    assert(rb_policy_verify_nonce(&st, "0123456789ABCDEF0123456789ABCDEF") == 0);
    assert(rb_policy_verify_nonce(&st, "short") == 0);
    assert(rb_policy_verify_nonce(&st, NULL) == 0);
    assert(rb_policy_on_ui_thread(&st, 4242u) == 1);
    assert(rb_policy_on_ui_thread(&st, 9999u) == 0);
}

static void test_handles_and_epochs(void)
{
    RbPolicyState st;
    unsigned h1, h1_dup, h2;
    int dummy1 = 1, dummy2 = 2;
    rb_policy_init(&st, kNonce, 100u);
    h1 = rb_policy_register_doc(&st, &dummy1, L"C:\\tmp\\a.opentrack");
    h1_dup = rb_policy_register_doc(&st, &dummy1, L"C:\\tmp\\a.opentrack");
    h2 = rb_policy_register_doc(&st, &dummy2, L"C:\\tmp\\b.opentrack");
    assert(h1 == 1u && h1_dup == h1 && h2 == 2u);
    assert(rb_policy_active_doc_count(&st) == 2u);
    assert(rb_policy_find_doc(&st, h1)->doc_ptr == &dummy1);
    assert(rb_policy_find_doc_by_ptr(&st, &dummy2)->handle_id == h2);
    assert(rb_policy_unregister_doc(&st, h1) == 1);
    assert(rb_policy_unregister_doc(&st, h1) == 0);
    assert(rb_policy_find_doc(&st, h1) == NULL);
    assert(rb_policy_active_doc_count(&st) == 1u);
    /* Handle IDs must never reuse closed IDs. */
    assert(rb_policy_register_doc(&st, &dummy1, L"C:\\tmp\\a.opentrack") == 3u);
}

static void test_paths_and_fresh_save(void)
{
    RbPolicyState st;
    WCHAR temp_dir[MAX_PATH];
    WCHAR existing_w[MAX_PATH];
    WCHAR fresh_w[MAX_PATH];
    WCHAR missing_parent_w[MAX_PATH];
    char existing_u8[MAX_PATH * 3];
    char fresh_u8[MAX_PATH * 3];
    char missing_parent_u8[MAX_PATH * 3];
    char dir_u8[MAX_PATH * 3];
    WCHAR out_w[RB_MAX_PATH_LEN];
    char out_a[RB_MAX_PATH_LEN];
    char err[192];
    HANDLE fh;
    int dummy = 1;

    rb_policy_init(&st, kNonce, 100u);
    assert(GetTempPathW(MAX_PATH, temp_dir) > 0);
    _snwprintf_s(existing_w, MAX_PATH, _TRUNCATE, L"%srb_policy_existing_%lu.opentrack", temp_dir, GetCurrentProcessId());
    _snwprintf_s(fresh_w, MAX_PATH, _TRUNCATE, L"%srb_policy_fresh_%lu.opentrack", temp_dir, GetCurrentProcessId());
    _snwprintf_s(missing_parent_w, MAX_PATH, _TRUNCATE, L"%srb_no_such_dir_%lu\\out.opentrack", temp_dir, GetCurrentProcessId());
    DeleteFileW(fresh_w);
    fh = CreateFileW(existing_w, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    assert(fh != INVALID_HANDLE_VALUE);
    CloseHandle(fh);

    WideCharToMultiByte(CP_UTF8, 0, existing_w, -1, existing_u8, sizeof(existing_u8), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, fresh_w, -1, fresh_u8, sizeof(fresh_u8), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, missing_parent_w, -1, missing_parent_u8, sizeof(missing_parent_u8), NULL, NULL);
    WideCharToMultiByte(CP_UTF8, 0, temp_dir, -1, dir_u8, sizeof(dir_u8), NULL, NULL);

    assert(rb_policy_validate_open_path(existing_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 1);
    assert(rb_policy_validate_open_path(fresh_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    assert(rb_policy_validate_open_path(dir_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    assert(rb_policy_validate_open_path("relative\\file.opentrack", out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    assert(rb_policy_validate_open_path("C:\\a\\..\\b.opentrack", out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    assert(rb_policy_validate_open_path("\\\\server\\share\\x.opentrack", out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    assert(rb_policy_validate_open_path("C:\\a.opentrack:ads", out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);

    assert(rb_policy_validate_fresh_save_path(&st, fresh_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 1);
    assert(rb_policy_validate_fresh_save_path(&st, existing_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    assert(rb_policy_validate_fresh_save_path(&st, missing_parent_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);
    /* Reject fresh path matching an already-registered open source path. */
    rb_policy_register_doc(&st, &dummy, fresh_w);
    assert(rb_policy_validate_fresh_save_path(&st, fresh_u8, out_w, RB_MAX_PATH_LEN, out_a, RB_MAX_PATH_LEN, err, sizeof(err)) == 0);

    DeleteFileW(existing_w);
}

static void test_param_validators(void)
{
    int is_vert = -1;
    double nan_v = strtod("nan", NULL);
    double inf_v = strtod("inf", NULL);
    assert(rb_policy_validate_orientation("horizontal", &is_vert) == 1 && is_vert == 0);
    assert(rb_policy_validate_orientation("vertical", &is_vert) == 1 && is_vert == 1);
    assert(rb_policy_validate_orientation("diagonal", &is_vert) == 0);
    assert(rb_policy_validate_station_end_type(1) == 1);
    assert(rb_policy_validate_station_end_type(2) == 1);
    assert(rb_policy_validate_station_end_type(3) == 0);
    assert(rb_policy_validate_switch_default_pos(1) == 1);
    assert(rb_policy_validate_switch_default_pos(2) == 1);
    assert(rb_policy_validate_switch_default_pos(0) == 0);
    assert(rb_policy_validate_finite_coord(120.5) == 1);
    assert(rb_policy_validate_finite_coord(nan_v) == 0);
    assert(rb_policy_validate_finite_coord(inf_v) == 0);
    assert(rb_policy_validate_finite_coord(2000000.0) == 0);
}

static void test_json_codec(void)
{
    char err[128];
    const char *sample = "{\"id\":7,\"ok\":true,\"f\":-12.5,\"s\":\"hi\\n\\\"\\u0041\\\"\",\"arr\":[1,null,false]}";
    RbJsonValue *v = rb_json_parse(sample, strlen(sample), err, sizeof(err));
    int iv = 0, bv = 0;
    double dv = 0.0;
    const RbJsonValue *arr;
    RbJsonBuf buf;
    char deep[64];
    size_t idx;

    assert(v != NULL);
    assert(rb_json_as_int(rb_json_get(v, "id"), &iv) && iv == 7);
    assert(rb_json_as_bool(rb_json_get(v, "ok"), &bv) && bv == 1);
    assert(rb_json_as_double(rb_json_get(v, "f"), &dv) && dv < -12.4 && dv > -12.6);
    assert(strcmp(rb_json_as_string(rb_json_get(v, "s")), "hi\n\"A\"") == 0);
    arr = rb_json_get(v, "arr");
    assert(arr && arr->type == RB_JSON_ARRAY && arr->count == 3);
    rb_json_free(v);

    /* Depth guard (> 16) */
    for (idx = 0; idx < 20; ++idx) deep[idx] = '[';
    for (idx = 0; idx < 20; ++idx) deep[20 + idx] = ']';
    deep[40] = 0;
    assert(rb_json_parse(deep, 40, err, sizeof(err)) == NULL);
    assert(rb_json_parse("{\"a\":1} trailing", 16, err, sizeof(err)) == NULL);

    rb_jbuf_init(&buf);
    rb_jbuf_char(&buf, '{');
    rb_jbuf_key(&buf, "msg", 0);
    rb_jbuf_str(&buf, "a\"b\\c\n");
    rb_jbuf_char(&buf, '}');
    assert(!buf.failed && strcmp(buf.data, "{\"msg\":\"a\\\"b\\\\c\\n\"}") == 0);
    rb_jbuf_free(&buf);
}

int main(void)
{
    test_allowlist_and_nonce();
    test_handles_and_epochs();
    test_paths_and_fresh_save();
    test_param_validators();
    test_json_codec();
    puts("{\"policy_tests\":5,\"passed\":5,\"original_pe_execution\":false,\"gui_acceptance\":false}");
    return 0;
}
