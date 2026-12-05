"""Controlled publication gateway for reviewed native archive writers.

The gateway composes already registered tools. It never implements archive
semantics, accepts arbitrary tool names, delegates to quarantined entries or
launches the original application.
"""

from __future__ import annotations

from typing import Any, Callable, Mapping

from ..errors import APIError
from .models import InvokeRailwayWriterRequest
from .outcomes import _verify_plan_hash


# These are deliberately coarse, reusable writer boundaries. Their Pydantic
# models still enforce every native field, source hash and scope restriction.
REVIEWED_WRITERS = frozenset(
    {
        "opentrack_build_reference_platform_corridor",
        "opentrack_initialize_empty_current_project",
        "opentrack_initialize_station_documents_project",
        "opentrack_preview_multistation_line_project",
        "opentrack_preview_three_station_branch_project",
        "opentrack_initialize_project",
        "opentrack_preview_initialize_project",
        "opentrack_generate_multi_document_topology",
        "opentrack_preview_finite_explicit_topology",
        "opentrack_preview_full_multidocument_grid",
        "opentrack_preview_infrastructure_chain",
        "opentrack_preview_operating_chain",
        "opentrack_preview_final_stop_chain",
        "opentrack_preview_multistation_operating_plan",
        "opentrack_preview_multistation_timetable",
        "opentrack_preview_relocated_project",
        "opentrack_rename_native_worksheet",
        "opentrack_generate_existing_network_operating_plan",
        "opentrack_generate_current_network_archives",
        "opentrack_generate_current_operating_archives",
        "opentrack_rebuild_native_railml_station",
        "opentrack_import_railml_timetable",
        "opentrack_convert_native_railml_infrastructure",
        "opentrack_export_native_railml_220_timetable",
        "opentrack_export_native_railml_geometry",
        "opentrack_export_native_railml_facilities",
        "opentrack_import_current_rolling_stock_railml",
        "opentrack_export_native_railml_100_timetable",
        "opentrack_export_native_railml_cross_document_platform",
        "opentrack_import_current_timetable_exchange",
        "opentrack_import_native_falko_timetable",
        "opentrack_import_native_fbs_timetable",
        "opentrack_import_native_protim_pif_timetable",
        "opentrack_filter_native_protim_pif",
        "opentrack_import_native_simu_vii_timetable",
        "opentrack_import_native_ivt_infrastructure",
        "opentrack_import_native_etc_format4_infrastructure",
        "opentrack_exchange_treno_distributions",
        "opentrack_convert_bentley_railtrack_to_ivt",
        "opentrack_import_native_sbb_zlr_infrastructure",
        "opentrack_import_native_siemens_infrastructure",
        "opentrack_import_native_banverket_infrastructure",
        "opentrack_materialize_native_gmodel_worksheet",
        "opentrack_import_native_station_catalog",
        "opentrack_export_native_station_catalog",
        "opentrack_import_native_station_catalog_archive",
        "opentrack_import_native_rolling_stock_archives",
        "opentrack_import_native_timetable_archive",
        "opentrack_import_native_itinerary_archive",
        "opentrack_import_native_service_archives",
        "opentrack_import_native_incident_text",
        "opentrack_export_native_incident_text",
        "opentrack_export_native_movement_descriptions",
        "opentrack_export_native_worksheet_description",
        "opentrack_apply_native_railml_facilities",
        "opentrack_edit_saved_geometry",
        "opentrack_edit_saved_station_graphic",
        "opentrack_copy_saved_track_subgraph",
        "opentrack_apply_native_railml_cross_document_platform",
        "opentrack_rebuild_native_railml_corridor",
        "opentrack_edit_native_station_catalog",
        "opentrack_edit_station_identity",
        "opentrack_relocate_native_station_reference",
        "opentrack_edit_current_edge",
        "opentrack_edit_current_edge_speed_rows",
        "opentrack_publish_captured_switch_defaults",
        "opentrack_edit_current_station",
        "opentrack_prepare_geometry_edit_candidate",
        "opentrack_edit_power_and_measurement",
        "opentrack_create_saved_plot",
        "opentrack_plot_native_monitoring",
        "opentrack_edit_saved_plot_settings",
        "opentrack_edit_saved_plot_station_markers",
        "opentrack_edit_saved_plot_series",
        "opentrack_edit_native_corridor_areas",
        "opentrack_export_category_initial_delay_plot",
        "opentrack_edit_saved_temporary_labels",
        "opentrack_edit_saved_worksheet_rich_label",
        "opentrack_import_saved_worksheet_rich_label",
        "opentrack_embed_saved_worksheet_picture",
        "opentrack_resize_saved_worksheet_picture",
        "opentrack_embed_saved_worksheet_png",
        "opentrack_edit_saved_page_layout",
        "opentrack_preview_signal_type_configuration",
        "opentrack_append_all_route_signal_aspects",
        "opentrack_edit_train_category_signals",
        "opentrack_preview_signal_saved_parameters",
        "opentrack_create_current_route",
        "opentrack_edit_current_route",
        "opentrack_edit_current_path",
        "opentrack_edit_current_route_protection",
        "opentrack_edit_release_group_detectors",
        "opentrack_preview_signal_protection",
        "opentrack_edit_current_route_lifecycle",
        "opentrack_edit_current_path_lifecycle",
        "opentrack_edit_current_itinerary_lifecycle",
        "opentrack_replace_current_route_movement",
        "opentrack_replace_current_cross_document_route_movement",
        "opentrack_create_multi_document_paths_itineraries",
        "opentrack_edit_occupation_groups",
        "opentrack_edit_current_route_approach_batch",
        "opentrack_create_current_itinerary",
        "opentrack_fetch_discovered_routes",
        "opentrack_find_and_save_exit_paths",
        "opentrack_append_current_path",
        "opentrack_preview_finite_explicit_itinerary",
        "opentrack_prepare_reviewed_movement_application",
        "opentrack_edit_current_timetable",
        "opentrack_apply_current_connections",
        "opentrack_generate_current_course",
        "opentrack_edit_current_operating_plan",
        "opentrack_sync_saved_timetable",
        "opentrack_rebind_native_course_platforms",
        "opentrack_edit_native_join_entry_mode",
        "opentrack_edit_current_category_dwell",
        "opentrack_edit_saved_conflict_categories",
        "opentrack_batch_current_catalogs",
        "opentrack_transform_current_archive",
        "opentrack_edit_current_shunting",
        "opentrack_edit_current_shunting_structure",
        "opentrack_compose_current_route_overlap",
        "opentrack_edit_segmented_shunting_itinerary",
        "opentrack_preview_shunting_connections",
        "opentrack_write_dispatching_rules_otd",
        "opentrack_rebind_dispatching_rules_otd",
        "opentrack_rebind_single_boundary_shunting_project",
        "opentrack_rebind_multi_boundary_shunting_project",
        "opentrack_rename_current_shunting",
        "opentrack_replace_current_linked_shunting_movement",
        "opentrack_preview_spatial_shunting",
        "opentrack_prepare_station_run_candidate",
        "opentrack_preview_consist_workflow",
        "opentrack_edit_current_formation",
        "opentrack_edit_current_engine_physics",
        "opentrack_edit_current_engine_curve",
        "opentrack_clone_current_train",
        "opentrack_preview_rename_train_references",
        "opentrack_edit_current_stock_fields",
        "opentrack_patch_current_engine",
        "opentrack_edit_runfile_parameters",
        "opentrack_edit_native_preferences",
        "opentrack_edit_named_distributions",
        "opentrack_edit_named_distribution_lifecycle",
        "opentrack_preview_disturbance_scenario",
        "opentrack_preview_incident_sets",
        "opentrack_preview_infrastructure_incidents",
        "opentrack_create_current_train_incident",
        "opentrack_edit_current_train_incident",
    }
)

# Zero-legacy-dependency standalone read-only inspectors and simulation result
# analyzers callable through opentrack_inspect_railway and read-only steps.
REVIEWED_READERS = frozenset(
    {
        "opentrack_get_function_coverage",
        "opentrack_inspect_external_worksheet_windows",
        "opentrack_prepare_external_worksheet_handoff",
        "opentrack_verify_external_worksheet_handoff",
        "opentrack_inspect_current_edge",
        "opentrack_inspect_current_station",
        "opentrack_inspect_saved_vertex",
        "opentrack_inspect_power_and_measurement",
        "opentrack_inspect_saved_plot_settings",
        "opentrack_inspect_native_corridor_areas",
        "opentrack_inspect_saved_page_layout",
        "opentrack_inspect_saved_station_graphic",
        "opentrack_inspect_infraatlas_exchange",
        "opentrack_inspect_native_rws",
        "opentrack_inspect_treno_courses",
        "opentrack_inspect_treno_network",
        "opentrack_inspect_treno_bundle",
        "opentrack_preflight_native_treno_bundle_import",
        "opentrack_preflight_treno_network_import",
        "opentrack_verify_treno_network_import",
        "opentrack_preflight_native_treno_cross_document_import",
        "opentrack_verify_native_treno_cross_document_import",
        "opentrack_preflight_native_trafit_cross_document_import",
        "opentrack_verify_native_trafit_cross_document_import",
        "opentrack_plan_native_itinerary_document_open",
        "opentrack_verify_native_otml_export",
        "opentrack_verify_native_rtse_otd_export",
        "opentrack_preflight_native_trafit_network_import",
        "opentrack_verify_native_trafit_network_import",
        "opentrack_verify_native_trafit_network_export",
        "opentrack_verify_native_netvisio_export",
        "opentrack_inspect_native_etc_format4",
        "opentrack_verify_treno_course_import",
        "opentrack_verify_treno_course_distribution_import",
        "opentrack_inspect_current_edge_speed_rows",
        "opentrack_inspect_saved_worksheet_bitmap",
        "opentrack_inspect_saved_worksheet_rich_label",
        "opentrack_inspect_signal_protection",
        "opentrack_inspect_signal_saved_parameters",
        "opentrack_inspect_saved_signal_removal",
        "opentrack_discover_network_routes",
        "opentrack_inspect_native_buffer_routes",
        "opentrack_inspect_occupation_groups",
        "opentrack_inspect_current_formation",
        "opentrack_inspect_current_stock_fields",
        "opentrack_get_engine_diagram",
        "opentrack_get_itinerary_margins",
        "opentrack_inspect_railml_timetable",
        "opentrack_parse_engine_curve_text",
        "opentrack_render_engine_curve_text",
        "opentrack_inspect_current_category_dwell",
        "opentrack_inspect_saved_conflict_categories",
        "opentrack_inspect_connection_records",
        "opentrack_verify_circulation_preflight",
        "opentrack_decode_timetable_text",
        "opentrack_encode_timetable_text",
        "opentrack_inspect_dispatching_rule_bindings",
        "opentrack_preview_current_shunting",
        "opentrack_inspect_runfile_parameters",
        "opentrack_inspect_native_preferences",
        "opentrack_inspect_named_distributions",
        "opentrack_audit_distribution_references",
        "opentrack_inspect_current_train_incidents",
        "opentrack_inspect_saved_span_incidents",
        "opentrack_preflight_simulation_prepare",
        "opentrack_preview_simulation_run_plan",
        "opentrack_simulation_capabilities",
        "opentrack_inspect_simulation_evidence",
        "opentrack_preview_native_results",
        "opentrack_read_native_evaluation_file",
        "opentrack_compare_native_edge_exclusion",
        "opentrack_compare_native_headway_runs",
        "opentrack_compare_native_incident_effect",
        "opentrack_compare_native_occupied_entry",
        "opentrack_compare_native_otd_reservation_effect",
        "opentrack_evaluate_native_headway_sweep",
        "opentrack_measure_native_headway_trace",
        "opentrack_measure_native_station_throughput",
        "opentrack_summarize_native_delay_batch",
        "opentrack_verify_native_interlocking",
        "opentrack_verify_native_platform_choice",
        "opentrack_verify_native_platform_join",
    }
)


def _secure_arguments(
    arguments: Mapping[str, Any],
    *,
    target_fields: tuple[str, ...],
) -> dict[str, Any]:
    """Reject attempts to smuggle another execution policy."""

    values = dict(arguments)
    for key in values:
        folded = key.casefold()
        if (
            "preview" in folded
            or "dry_run" in folded
            or folded in {"apply", "commit", "force", "overwrite", "replace"}
        ) and key not in {"preview_only"}:
            raise APIError(
                "PUBLICATION_ARGUMENT_REFUSED",
                "Publication arguments contain an unsupported preview, execute or overwrite flag.",
                {"argument": key},
            )
        if (
            "allow_" in folded
            and folded != "preview_only"
            and values[key] is not False
        ):
            raise APIError(
                "PUBLICATION_ARGUMENT_REFUSED",
                "Publication arguments cannot elevate a writer's permissions.",
                {"argument": key},
            )

    targets = [
        key for key in target_fields if key in values and values[key] is not None
    ]
    if not targets:
        raise APIError(
            "PUBLICATION_TARGET_REQUIRED",
            "A publication needs one explicit fresh target described by the selected writer.",
            {"accepted_fields": list(target_fields)},
        )
    return values


def _publication_arguments(
    arguments: Mapping[str, Any],
    *,
    target_fields: tuple[str, ...],
    has_preview_flag: bool,
) -> dict[str, Any]:
    values = _secure_arguments(arguments, target_fields=target_fields)
    if has_preview_flag:
        values["preview_only"] = False
    return values


def _publication_receipt(result: Any) -> dict[str, Any]:
    if not isinstance(result, dict):
        raise APIError(
            "PUBLICATION_RESULT_INVALID",
            "The reviewed writer did not return a JSON object.",
        )
    publication = result.get("publication")
    saved = result.get("saved") is True
    atomic_copy_completed = (
        result.get("saved") is True
        and result.get("atomic_no_replace") is True
        and result.get("source_unchanged") is True
    )
    completed = (
        result.get("commit_completed") is True
        or atomic_copy_completed
        or (
            isinstance(publication, dict)
            and publication.get("saved") is True
            and publication.get("commit_completed") is True
        )
    )
    if not saved or not completed:
        raise APIError(
            "PUBLICATION_UNCONFIRMED",
            "The writer returned without a saved publication receipt.",
            {
                "saved": result.get("saved"),
                "commit_completed": result.get("commit_completed"),
                "atomic_no_replace": result.get("atomic_no_replace"),
                "source_unchanged": result.get("source_unchanged"),
            },
        )
    return {
        "valid": True,
        "saved": True,
        "commit_completed": True,
        "target_path": result.get("target_path"),
        "target_directory": result.get("target_directory"),
        "member_sha256": result.get("member_sha256"),
        "publication": result.get("publication"),
        "fresh_archive_reload_verified": result.get(
            "fresh_archive_reload_verified"
        ),
        "source_unchanged": result.get("source_unchanged"),
        "atomic_no_replace": result.get("atomic_no_replace"),
    }


def publish(
    request: InvokeRailwayWriterRequest,
    *,
    registered_tools: Mapping[str, Any],
    dispatch: Callable[[str, dict[str, Any]], Any],
) -> dict[str, Any]:
    if request.expected_plan_id != request.plan.plan_id:
        raise APIError(
            "RAILWAY_PLAN_MISMATCH",
            "Expected plan hash differs from the compiled plan.",
        )
    try:
        _verify_plan_hash(request.plan)
    except ValueError as exc:
        raise APIError("RAILWAY_PLAN_MISMATCH", str(exc)) from exc
    actions = [
        action
        for action in request.plan.actions
        if action.action_id == request.action_id
    ]
    if len(actions) != 1:
        raise APIError(
            "RAILWAY_PLAN_ACTION",
            "Select exactly one action from the compiled plan.",
            {"action_id": request.action_id},
        )
    action = actions[0]
    if request.tool_name not in REVIEWED_WRITERS:
        raise APIError(
            "PUBLICATION_TOOL_REFUSED",
            "The selected tool is not an approved native publication boundary.",
            {"tool": request.tool_name, "allowed_tools": sorted(REVIEWED_WRITERS)},
        )
    implementation_tools = action.inputs.get("implementation_tools", [])
    if not isinstance(implementation_tools, list) or request.tool_name not in implementation_tools:
        raise APIError(
            "PUBLICATION_TOOL_NOT_IN_ACTION",
            "The selected writer is not named by the compiled plan action.",
            {
                "action_id": request.action_id,
                "tool": request.tool_name,
            },
        )
    if action.publication != "explicit_publish":
        raise APIError(
            "PUBLICATION_ACTION_NOT_BOUND",
            "The selected plan action is not an explicit publication action.",
            {
                "action_id": request.action_id,
                "publication": action.publication,
            },
        )
    if request.allow_explicit_publish is not True:
        raise APIError(
            "PUBLICATION_AUTHORIZATION_REQUIRED",
            "Set allow_explicit_publish=true for a plan action that requests publication.",
            {"action_id": request.action_id},
        )
    tool = registered_tools.get(request.tool_name)
    if tool is None:
        raise APIError(
            "PUBLICATION_TOOL_NOT_REGISTERED",
            "The approved writer is not present in this installation.",
            {"tool": request.tool_name},
        )
    if getattr(tool, "read_only", True):
        raise APIError(
            "PUBLICATION_TOOL_REFUSED",
            "A read-only tool cannot be used as a publication boundary.",
            {"tool": request.tool_name},
        )

    target_fields = tuple(
        name
        for name in ("target_path", "target_directory")
        if name in tool.model.model_fields
    )
    values = _secure_arguments(request.arguments, target_fields=target_fields)
    try:
        # Validate the caller's effective arguments first. The next validation
        # forces the writer's publication switch while preserving its schema.
        validated = tool.model.model_validate(values)
        validated = tool.model.model_validate(
            _publication_arguments(
                values,
                target_fields=target_fields,
                has_preview_flag="preview_only" in tool.model.model_fields,
            )
        )
    except Exception as exc:
        raise APIError(
            "PUBLICATION_ARGUMENTS_INVALID",
            "Publication arguments failed the writer's original schema.",
            str(exc)[:1000],
        ) from exc

    result = dispatch(
        request.tool_name,
        validated.model_dump(mode="json", exclude_unset=True),
    )
    return {
        "schema_version": 1,
        "action_id": request.action_id,
        "tool": request.tool_name,
        "expected_plan_id": request.expected_plan_id,
        "result": result,
        "publication": _publication_receipt(result),
        "execution_engine": "registered_reviewed_writer",
        "arbitrary_tool_names": False,
        "arbitrary_shell": False,
        "arbitrary_internal_imports": False,
        "nested_tool_dispatch": False,
        "native_application_started": False,
    }

