"""Semantic capability catalog over the existing audited tool families."""

from dataclasses import asdict, dataclass
import re


def _word_match(term: str, text: str) -> bool:
    """Check if term appears as a whole word in text."""
    return bool(re.search(r"\b" + re.escape(term) + r"\b", text))


@dataclass(frozen=True)
class Capability:
    capability_id: str
    title: str
    effects: tuple[str, ...]
    objects: tuple[str, ...]
    implementation_tools: tuple[str, ...]
    requires: tuple[str, ...]
    evidence: tuple[str, ...]
    limits: tuple[str, ...]
    status: str = "available"

    def as_dict(self):
        return asdict(self)


# This is an intent-to-implementation map, intentionally coarser than the MCP
# tool inventory. Models select outcomes and compose implementations instead
# of treating every original function as a separate end-user command.
NATIVE_THROAT_TERMS = (
    "diamond_crossing", "diamond crossing", "菱形交叉",
    "single_slip_switch", "single slip", "单交分",
    "double_slip_switch", "double slip", "双交分", "复式交分",
    "scissors_crossover", "scissors crossover", "交叉渡线",
    "ladder_track", "ladder track", "梯线",
)


CAPABILITIES = (
    Capability(
        "railway.unsupported_compound_turnout",
        "Unsupported arbitrary compound turnout geometry outside the reviewed runtime templates",
        ("inspect",),
        ("compound_turnout", "crossover"),
        (),
        (),
        ("static",),
        (
            "Arbitrary compound geometry remains unsupported by the offline archive writers.",
            "Select a reviewed native runtime template only if it matches the sourced geometry.",
        ),
        status="unavailable",
    ),
    Capability(
        "railway.native_throat_build",
        "Build a reviewed compound throat template through stock OpenTrack",
        ("build", "publish"),
        ("diamond_crossing", "single_slip_switch", "double_slip_switch", "scissors_crossover", "ladder_track"),
        ("opentrack_build_native_throat",),
        ("railway.inspect_project",),
        ("fresh_archive_reload",),
        (
            "Explicit direct native action. The offline plan preview and publication gateway do not launch OpenTrack.",
            "Requires a SHA-bound non-empty seed, the reviewed Windows OpenTrack 1.7 build and a fresh target.",
            "Adds one template with fixed reviewed geometry defaults. Explicit attachments accept only reviewed unused single-worksheet End pairs.",
        ),
    ),
    Capability(
        "railway.inspect_project",
        "Inspect selected native project, catalogs, current archives, routes and topology",
        ("inspect", "validate"),
        ("project", "station", "track", "signal", "catalog", "archive", "route"),
        (
            "opentrack_inspect_project",
            "opentrack_validate_project",
            "opentrack_get_worksheet",
            "opentrack_inspect_topology",
            "opentrack_inspect_multi_document_project",
            "opentrack_inspect_current_archive",
            "opentrack_list_current_route_objects",
            "opentrack_query_native_worksheet",
            "opentrack_get_function_coverage",
            "opentrack_inspect_external_worksheet_windows",
            "opentrack_prepare_external_worksheet_handoff",
            "opentrack_verify_external_worksheet_handoff",
            "opentrack_audit_project_references",
        ),
        (),
        ("static",),
        ("Does not launch the original application or prove native acceptance.",),
    ),
    Capability(
        "railway.plan_information_only",
        "Normalize definitions, references and timetable chronology without writing",
        ("prepare", "validate"),
        ("route", "path", "itinerary", "service", "timetable"),
        ("opentrack_prepare_operations", "opentrack_compile_route_bundle"),
        ("railway.inspect_project",),
        ("static",),
        (
            "Caller-supplied topology and catalog identities are assertions.",
            "Route compiler returns definitions and no native apply batch.",
        ),
    ),
    Capability(
        "railway.reality_station_plan",
        "Validate a sourced real-station semantic plan before native composition",
        ("inspect", "validate", "prepare"),
        ("station", "platform", "track", "throat", "movement", "timetable"),
        (
            "opentrack_validate_reality_station_plan",
            "opentrack_inspect_railway",
        ),
        ("railway.inspect_project",),
        ("static",),
        (
            "Proximity never establishes connectivity.",
            "Unsupported complex crossings remain explicit.",
        ),
    ),
    Capability(
        "railway.project_scaffold",
        "Initialize empty, station-document, corridor, branch, finite-topology, grid and relocated candidate projects",
        ("prepare", "publish"),
        ("project", "scaffold", "corridor", "branch", "station_documents", "grid", "relocate"),
        (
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
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Requires authorized donor template archives and writes only to a fresh target directory.",
            "Scaffolded corridors are bounded schematic templates and do not replace native runtime acceptance.",
        ),
    ),
    Capability(
        "railway.platform_reference_build",
        "Build a bounded single through-platform corridor and planned stop",
        ("prepare", "publish"),
        ("station", "platform", "track", "service", "timetable", "run"),
        ("opentrack_build_reference_platform_corridor",),
        ("railway.reality_station_plan",),
        ("static", "fresh_archive_reload"),
        (
            "Single platform face, one linear chain and one direction.",
            "Does not establish a complex throat, GUI save or actual train run.",
        ),
    ),
    Capability(
        "railway.network_archive_build",
        "Write explicit Vertex, Edge, signal, Route, Path and Itinerary objects",
        ("prepare", "publish"),
        ("track", "switch", "signal", "route", "path", "itinerary"),
        ("opentrack_generate_current_network_archives",),
        ("railway.plan_information_only",),
        ("static", "fresh_archive_reload"),
        (
            "Inputs must state exact paired Ends and directed connectivity.",
            "No unproved compound turnout or crossing inference.",
        ),
    ),
    Capability(
        "railway.railml_station_build",
        "Rebuild supported multi-track RailML station geometry and platforms",
        ("prepare", "publish"),
        ("track", "switch", "platform", "signal", "railml"),
        ("opentrack_rebuild_native_railml_station",),
        ("railway.reality_station_plan",),
        ("static", "fresh_archive_reload"),
        (
            "Bounded reviewed RailML partitions and supported turnout profiles only.",
            "No general compound crossing, ladder or arbitrary station compiler.",
        ),
    ),
    Capability(
        "railway.railml_data_exchange",
        "Import, convert and export bounded RailML 1.00 and 2.2 infrastructure, facilities, rolling-stock and timetable archives",
        ("prepare", "publish"),
        ("railml", "exchange", "import", "export", "xml"),
        (
            "opentrack_import_railml_timetable",
            "opentrack_convert_native_railml_infrastructure",
            "opentrack_export_native_railml_220_timetable",
            "opentrack_export_native_railml_geometry",
            "opentrack_export_native_railml_facilities",
            "opentrack_import_current_rolling_stock_railml",
            "opentrack_export_native_railml_100_timetable",
            "opentrack_export_native_railml_cross_document_platform",
            "opentrack_compare_railml_roundtrip",
            "opentrack_inspect_railml_timetable",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Covers bounded reviewed RailML 2.2 timetable import/export and infrastructure/facility conversion.",
            "Unsupported custom extensions and full native GUI import/export parity remain outside offline writes.",
        ),
    ),
    Capability(
        "railway.external_data_exchange",
        "Import, merge and export external timetable, infrastructure, station, incident and description formats",
        ("prepare", "publish"),
        ("exchange", "import", "export", "falko", "fbs", "protim", "simu", "ivt", "zlr", "siemens", "banverket", "bvconsulting", "gmodel", "treno", "trafit", "aeplan", "tsv", "xml"),
        (
            "opentrack_import_current_timetable_exchange",
            "opentrack_import_native_falko_timetable",
            "opentrack_import_native_fbs_timetable",
            "opentrack_import_native_protim_pif_timetable",
            "opentrack_filter_native_protim_pif",
            "opentrack_import_native_simu_vii_timetable",
            "opentrack_import_native_ivt_infrastructure",
            "opentrack_import_native_etc_format4_infrastructure",
            "opentrack_inspect_infraatlas_exchange",
            "opentrack_import_infraatlas_routes",
            "opentrack_inspect_native_rws",
            "opentrack_merge_native_rws_route",
            "opentrack_exchange_treno_distributions",
            "opentrack_inspect_treno_courses",
            "opentrack_inspect_treno_network",
            "opentrack_inspect_treno_bundle",
            "opentrack_preflight_native_treno_bundle_import",
            "opentrack_import_native_treno_bundle",
            "opentrack_preflight_treno_network_import",
            "opentrack_verify_treno_network_import",
            "opentrack_import_native_treno_network",
            "opentrack_preflight_native_treno_cross_document_import",
            "opentrack_verify_native_treno_cross_document_import",
            "opentrack_import_native_treno_cross_document",
            "opentrack_preflight_native_trafit_cross_document_import",
            "opentrack_verify_native_trafit_cross_document_import",
            "opentrack_import_native_trafit_cross_document",
            "opentrack_preflight_native_trafit_network_import",
            "opentrack_verify_native_trafit_network_import",
            "opentrack_import_native_trafit_network",
            "opentrack_verify_native_trafit_network_export",
            "opentrack_import_native_aeplan_worksheet",
            "opentrack_export_native_aeplan_worksheet",
            "opentrack_prepare_native_aeplan_save",
            "opentrack_apply_native_aeplan_save",
            "opentrack_prepare_native_otml_source_set",
            "opentrack_prepare_native_otml_strict_consumer",
            "opentrack_verify_native_otml_export",
            "opentrack_verify_native_rtse_otd_export",
            "opentrack_verify_native_netvisio_export",
            "opentrack_inspect_native_etc_format4",
            "opentrack_verify_treno_course_import",
            "opentrack_verify_treno_course_distribution_import",
            "opentrack_convert_bentley_railtrack_to_ivt",
            "opentrack_import_native_sbb_zlr_infrastructure",
            "opentrack_import_native_siemens_infrastructure",
            "opentrack_import_native_banverket_infrastructure",
            "opentrack_materialize_native_gmodel_worksheet",
            "opentrack_export_native_gmodel_worksheet",
            "opentrack_import_native_gmodel_worksheet",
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
            "opentrack_export_native_specialized_network",
            "opentrack_import_native_legacy_infrastructure",
            "opentrack_exchange_native_gmodel_database",
            "opentrack_run_native_protim_exchange",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Covers audited Falko, FBS, Protim/PIF, SIMU VII, IVT, SBB ZLR, Siemens, Banverket, Bentley, GModel, TSV/XML and archive-merge exchange paths.",
            "Always writes to a fresh target path or directory and requires exact source SHA bindings.",
        ),
    ),
    Capability(
        "railway.facilities_write",
        "Apply mapped stations, platform spans, stop posts and exit signals",
        ("prepare", "publish"),
        ("station", "platform", "signal", "track"),
        ("opentrack_apply_native_railml_facilities",),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Requires exact existing End, Edge and signal identities.",
            "Contiguous directed spans and exit-signal bindings are mandatory.",
        ),
    ),
    Capability(
        "railway.station_geometry_edit",
        "Edit saved track geometry, station areas, platforms, halts, crossings, power/measurement monitors and main/block signal placements",
        ("inspect", "prepare", "publish"),
        ("geometry", "track", "vertex", "edge", "platform", "station", "halt", "crossing", "reroute", "signal", "power"),
        (
            "opentrack_edit_saved_geometry",
            "opentrack_edit_saved_station_graphic",
            "opentrack_copy_saved_track_subgraph",
            "opentrack_inspect_saved_station_graphic",
            "opentrack_apply_native_railml_cross_document_platform",
            "opentrack_rebuild_native_railml_corridor",
            "opentrack_edit_native_station_catalog",
            "opentrack_edit_station_identity",
            "opentrack_relocate_native_station_reference",
            "opentrack_edit_current_edge",
            "opentrack_inspect_current_edge_speed_rows",
            "opentrack_edit_current_edge_speed_rows",
            "opentrack_publish_captured_switch_defaults",
            "opentrack_edit_current_station",
            "opentrack_prepare_geometry_edit_candidate",
            "opentrack_edit_power_and_measurement",
            "opentrack_inspect_current_edge",
            "opentrack_inspect_current_station",
            "opentrack_inspect_saved_vertex",
            "opentrack_inspect_power_and_measurement",
            "opentrack_prepare_native_track_property_save",
            "opentrack_compare_native_track_property_save",
            "opentrack_attach_cross_worksheet_throat",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Operates on audited single- and multi-document saved graphs with exact SHA and ID bindings.",
            "Compound turnouts, slips, diamond crossings and non-contiguous platform inference remain unsupported.",
        ),
    ),
    Capability(
        "railway.worksheet_presentation",
        "Inspect and edit saved worksheet plots, temporary and rich-text labels, embedded pictures and page layout",
        ("inspect", "prepare", "publish"),
        ("plot", "label", "picture", "page_layout", "annotation", "presentation"),
        (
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
            "opentrack_inspect_saved_plot_settings",
            "opentrack_inspect_native_corridor_areas",
            "opentrack_inspect_saved_page_layout",
            "opentrack_inspect_saved_worksheet_bitmap",
            "opentrack_inspect_saved_worksheet_rich_label",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Edits saved non-topology presentation objects only; interactive GUI rendering and printing remain outside offline writes.",
        ),
    ),
    Capability(
        "railway.signal_authoring",
        "Create, configure or remove reviewed native signals, aspects and saved signal parameters",
        ("inspect", "prepare", "publish"),
        ("signal", "aspect", "lamp", "distant", "stop_post", "balise", "coasting", "performance"),
        (
            "opentrack_preview_signal_type_configuration",
            "opentrack_configure_native_signal_display",
            "opentrack_migrate_native_signal_family",
            "opentrack_create_native_balise",
            "opentrack_create_native_specialty_signal",
            "opentrack_edit_native_balise",
            "opentrack_append_all_route_signal_aspects",
            "opentrack_edit_train_category_signals",
            "opentrack_preview_signal_saved_parameters",
            "opentrack_inspect_signal_protection",
            "opentrack_inspect_signal_saved_parameters",
            "opentrack_inspect_saved_signal_removal",
            "opentrack_edit_saved_geometry",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Covers 32 named Signal11 types, Route/metric speed aspects, Performance/Coasting signals and four saved boolean flags.",
            "Visual GUI lamp rendering, interlocking safety certification and native graphic setter refresh remain outside offline writes.",
        ),
    ),
    Capability(
        "railway.route_interlocking_edit",
        "Discover, create and edit bounded Routes, Paths, Itineraries and protection",
        ("inspect", "prepare", "publish"),
        ("route", "path", "itinerary", "signal", "interlocking", "protection", "conflict", "overlap", "deadlock", "clearance", "pathfinding"),
        (
            "opentrack_create_current_route",
            "opentrack_edit_current_route",
            "opentrack_edit_current_route_approach_batch",
            "opentrack_edit_current_path",
            "opentrack_create_current_itinerary",
            "opentrack_edit_current_itinerary",
            "opentrack_get_itinerary_margins",
            "opentrack_export_itinerary_margins",
            "opentrack_edit_current_route_protection",
            "opentrack_edit_release_group_detectors",
            "opentrack_preview_signal_protection",
            "opentrack_edit_current_route_lifecycle",
            "opentrack_edit_current_path_lifecycle",
            "opentrack_edit_current_itinerary_lifecycle",
            "opentrack_plan_native_itinerary_document_open",
            "opentrack_replace_current_route_movement",
            "opentrack_replace_current_cross_document_route_movement",
            "opentrack_create_multi_document_paths_itineraries",
            "opentrack_edit_occupation_groups",
            "opentrack_fetch_discovered_routes",
            "opentrack_find_and_save_exit_paths",
            "opentrack_append_current_path",
            "opentrack_preview_finite_explicit_itinerary",
            "opentrack_prepare_reviewed_movement_application",
            "opentrack_discover_network_routes",
            "opentrack_inspect_native_buffer_routes",
            "opentrack_inspect_occupation_groups",
            "opentrack_transform_current_archive",
            "opentrack_search_native_routes",
            "opentrack_search_native_course_itineraries",
            "opentrack_prepare_native_diamond_priority",
            "opentrack_compare_native_diamond_priority",
            "opentrack_prepare_native_directed_passage",
            "opentrack_verify_native_directed_passage",
        ),
        (
            "railway.inspect_project",
            "railway.plan_information_only",
            "railway.facilities_write",
        ),
        ("static", "fresh_archive_reload"),
        (
            "Supported saved-data domains only.",
            "Native search is invoked separately; its hash and saved Route selectors feed the offline Path/Itinerary writers.",
            "Static resources do not prove deadlock freedom or continuous clearance.",
        ),
    ),
    Capability(
        "railway.operating_plan_write",
        "Create or edit vehicle, Course, timetable and connection records",
        ("inspect", "prepare", "publish"),
        ("formation", "service", "timetable", "connection"),
        (
            "opentrack_generate_current_operating_archives",
            "opentrack_generate_current_course",
            "opentrack_edit_current_timetable",
            "opentrack_apply_current_connections",
            "opentrack_generate_existing_network_operating_plan",
            "opentrack_edit_current_operating_plan",
            "opentrack_sync_saved_timetable",
            "opentrack_rebind_native_course_platforms",
            "opentrack_edit_native_join_entry_mode",
            "opentrack_edit_current_category_dwell",
            "opentrack_edit_saved_conflict_categories",
            "opentrack_batch_current_catalogs",
            "opentrack_transform_current_archive",
            "opentrack_inspect_current_category_dwell",
            "opentrack_inspect_saved_conflict_categories",
            "opentrack_inspect_connection_records",
            "opentrack_decode_timetable_text",
            "opentrack_encode_timetable_text",
            "opentrack_verify_circulation_preflight",
        ),
        ("railway.route_interlocking_edit",),
        ("static", "fresh_archive_reload"),
        (
            "Planned service binding does not prove physical fleet circulation.",
            "Default vehicle physics may be inherited proxy data.",
        ),
    ),
    Capability(
        "railway.shunting_and_dispatching",
        "Configure bounded local and cross-boundary shunting, route overlaps, segmented shunting itineraries, split/join connections and OTD dispatching rules",
        ("inspect", "prepare", "publish"),
        ("shunting", "overlap", "dispatching", "otd", "conflict", "protection", "join", "split", "route", "itinerary"),
        (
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
            "opentrack_inspect_dispatching_rule_bindings",
            "opentrack_preview_current_shunting",
        ),
        ("railway.inspect_project", "railway.route_interlocking_edit"),
        ("static", "fresh_archive_reload"),
        (
            "Covers audited local and cross-boundary shunting rebinds, single-hop overlaps, segmented shunting itineraries and saved OTD rule XML.",
            "Recursive overlaps and native physical coupling/deadlock proof remain outside offline writes.",
        ),
    ),
    Capability(
        "railway.formation_write",
        "Generate a bounded mixed Engine/Trailer consist with fresh TrainList save",
        ("inspect", "prepare", "publish"),
        ("formation", "train", "engine", "trailer"),
        (
            "opentrack_preview_consist_workflow",
            "opentrack_edit_current_formation",
            "opentrack_edit_current_engine_physics",
            "opentrack_edit_current_engine_curve",
            "opentrack_clone_current_train",
            "opentrack_preview_rename_train_references",
            "opentrack_edit_current_stock_fields",
            "opentrack_patch_current_engine",
            "opentrack_inspect_current_formation",
            "opentrack_inspect_current_stock_fields",
            "opentrack_get_engine_diagram",
            "opentrack_parse_engine_curve_text",
            "opentrack_render_engine_curve_text",
            "opentrack_export_native_train_curves",
        ),
        ("railway.operating_plan_write",),
        ("static", "fresh_archive_reload"),
        (
            "Archive generation is static. Whole-train curve export invokes native calculations with explicit launch authorization.",
            "Whole-train braking and resistance follow the explicitly accepted template model.",
            "Multi-engine and multi-trailer membership records do not prove native physical coupling.",
        ),
    ),
    Capability(
        "railway.simulation_config_and_disturbances",
        "Configure native runfile parameters, simulation preferences, delay distributions and disturbance/incident scenarios",
        ("inspect", "prepare", "publish"),
        ("runfile", "preferences", "simulation", "incident", "disturbance", "delay", "distribution", "run"),
        (
            "opentrack_edit_runfile_parameters",
            "opentrack_edit_native_preferences",
            "opentrack_edit_named_distributions",
            "opentrack_edit_named_distribution_lifecycle",
            "opentrack_preview_disturbance_scenario",
            "opentrack_preview_incident_sets",
            "opentrack_preview_infrastructure_incidents",
            "opentrack_compare_native_disturbance_propagation",
            "opentrack_create_current_train_incident",
            "opentrack_edit_current_train_incident",
            "opentrack_inspect_runfile_parameters",
            "opentrack_inspect_native_preferences",
            "opentrack_inspect_named_distributions",
            "opentrack_audit_distribution_references",
            "opentrack_inspect_current_train_incidents",
            "opentrack_inspect_saved_span_incidents",
            "opentrack_prepare_native_experiment",
            "opentrack_compare_native_defined_delay",
        ),
        ("railway.inspect_project", "railway.operating_plan_write"),
        ("static", "fresh_archive_reload"),
        (
            "Writes bounded .run, Preferences import, Distribution and Incident12 archives.",
            "Does not execute OpenTrack simulation or calibrate physical stochastic behavior.",
        ),
    ),
    Capability(
        "railway.station_run_candidate",
        "Prepare a fresh complete station project and launch input",
        ("inspect", "prepare", "publish"),
        ("project", "run", "service", "timetable"),
        (
            "opentrack_prepare_station_run_candidate",
            "opentrack_preflight_simulation_prepare",
            "opentrack_preview_simulation_run_plan",
            "opentrack_simulation_capabilities",
            "opentrack_prepare_native_platform_journey",
        ),
        ("railway.operating_plan_write", "railway.route_interlocking_edit", "railway.formation_write"),
        ("static", "fresh_archive_reload"),
        ("This prepares a candidate and does not start OpenTrack.",),
    ),
    Capability(
        "railway.native_evidence",
        "Evaluate isolated original-run outputs and frozen launch evidence",
        ("inspect", "validate"),
        ("native_output", "timetable", "protocol", "occupation", "signal", "headway", "throughput"),
        (
            "opentrack_evaluate_native_run",
            "opentrack_verify_native_timetable_visits",
            "opentrack_verify_native_throat_passage",
            "opentrack_verify_native_route_protection",
            "opentrack_verify_native_turnround_chain",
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
            "opentrack_prepare_native_experiment",
            "opentrack_compare_native_defined_delay",
            "opentrack_read_native_experiment_progress",
            "opentrack_verify_native_platform_journey",
            "opentrack_read_native_signal_speed",
            "opentrack_prepare_native_turnround_trials",
            "opentrack_verify_prepared_native_turnround_trials",
            "opentrack_prepare_native_platform_join_trial",
            "opentrack_prepare_native_double_track_join",
            "opentrack_verify_native_double_track_join",
            "opentrack_prepare_native_double_track_split",
            "opentrack_verify_native_double_track_split",
            "opentrack_verify_native_segmented_shunting",
        ),
        ("railway.station_run_candidate",),
        ("native_simulation",),
        (
            "Only bound original outputs are evidence of native simulation.",
            "Graphical observation remains a separate verification layer.",
        ),
    ),
    Capability(
        "railway.live_simulation_dispatch",
        "Run owned live OpenTrack simulations with manual signal/turnout/edge control, stepping, breakpoints, lamp capture and occupation tables",
        ("inspect", "prepare", "validate"),
        ("simulation", "dispatch", "signal", "turnout", "course", "breakpoint", "occupation", "messages", "lamps", "live", "native"),
        (
            "opentrack_simulation_control",
            "opentrack_run_native_live_simulation_session",
            "opentrack_manage_native_occupation_table",
            "opentrack_apply_native_switch_defaults",
        ),
        ("railway.inspect_project", "railway.station_run_candidate"),
        ("native_simulation", "fresh_archive_reload"),
        (
            "Explicit direct native runtime action requiring allow_native_launch=true (or explicit isolated simulation control).",
            "Always stages isolated working copies and keeps bound source files unchanged.",
            "Graphical lamp capture requires visible unobscured stock OpenTrack windows.",
        ),
    ),
    Capability(
        "railway.live_session_and_documents",
        "Manage live OpenTrack document sessions, Save All, revert/close, document sets, batch open, printing, database/depot exports and isolated preferences",
        ("inspect", "prepare", "export"),
        ("document", "worksheet", "session", "preferences", "print", "database", "depot", "window", "batch", "live", "native"),
        (
            "opentrack_manage_native_live_documents",
            "opentrack_export_native_all_databases",
            "opentrack_export_native_depot_diagram",
            "opentrack_manage_native_document_sets",
            "opentrack_open_native_document_batch",
            "opentrack_print_native_document",
            "opentrack_manage_native_preferences",
        ),
        ("railway.inspect_project",),
        ("fresh_archive_reload",),
        (
            "Explicit direct native runtime action requiring allow_native_launch=true.",
            "In-place Save All/live edits operate only inside a caller-chosen fresh staging_directory; original sources stay untouched.",
            "Preferences operations run in an isolated defaults domain and never mutate the user's daily OpenTrack preferences.",
        ),
    ),
    Capability(
        "railway.live_worksheet_operations",
        "Operate live OpenTrack worksheet selection, Shift+Delete, transforms, kilometration, layer order, display/labels, clipboard, EPS/TIFF export, movement tables and font styling",
        ("inspect", "prepare", "export"),
        ("worksheet", "selection", "clipboard", "transform", "kilometration", "layer", "display", "label", "font", "movement", "eps", "tiff", "live", "native"),
        (
            "opentrack_edit_native_worksheet_session",
            "opentrack_export_native_worksheet_graphics",
            "opentrack_edit_native_movement_table",
            "opentrack_operate_native_worksheet_clipboard",
            "opentrack_edit_native_worksheet_font_style",
        ),
        ("railway.inspect_project",),
        ("fresh_archive_reload",),
        (
            "Explicit direct native runtime action requiring allow_native_launch=true.",
            "Writes only to fresh output_archive or target_path outputs and verifies source SHA-256 unchanged.",
        ),
    ),
    Capability(
        "railway.live_corridor_and_timetable",
        "Operate live OpenTrack corridor display/areas/courses, interactive timetable functions/markers/sync, route/path/itinerary retirement and OTT delay/plot tools",
        ("inspect", "prepare", "export"),
        ("corridor", "timetable", "course", "route", "path", "itinerary", "retirement", "plot", "delay", "ott", "live", "native"),
        (
            "opentrack_manage_native_corridor",
            "opentrack_operate_native_timetable",
            "opentrack_retire_native_movements",
            "opentrack_manage_native_plot_and_delays",
        ),
        ("railway.inspect_project",),
        ("fresh_archive_reload",),
        (
            "Explicit direct native runtime action requiring allow_native_launch=true.",
            "Uses an isolated preferences domain when binding catalogs or launching OTT delay panels.",
        ),
    ),
    Capability(
        "railway.live_partner_diagnostics",
        "Export OPN input attachments and inspect stock OpenTrack partner/diagnostic modes (OTD/RTSE/AePlan/PULS)",
        ("inspect", "prepare", "export"),
        ("opn", "puls", "partner", "rtse", "otd", "diagnostic", "attachment", "live", "native"),
        (
            "opentrack_export_native_opn_attachments",
            "opentrack_inspect_native_partner_modes",
        ),
        ("railway.inspect_project",),
        ("static",),
        (
            "Explicit direct native runtime action requiring allow_native_launch=true.",
            "Partner inspection reflects local stock OpenTrack state and does not claim external vendor acceptance without partner systems.",
        ),
    ),
)

BY_ID = {row.capability_id: row for row in CAPABILITIES}
DEPENDENCY_ORDER = {
    "railway.unsupported_compound_turnout": 0,
    "railway.inspect_project": 0,
    "railway.plan_information_only": 1,
    "railway.reality_station_plan": 2,
    "railway.project_scaffold": 3,
    "railway.platform_reference_build": 3,
    "railway.network_archive_build": 3,
    "railway.native_throat_build": 3,
    "railway.railml_station_build": 3,
    "railway.railml_data_exchange": 3,
    "railway.external_data_exchange": 3,
    "railway.facilities_write": 4,
    "railway.station_geometry_edit": 4,
    "railway.signal_authoring": 4,
    "railway.worksheet_presentation": 4,
    "railway.live_session_and_documents": 4,
    "railway.live_worksheet_operations": 4,
    "railway.route_interlocking_edit": 5,
    "railway.operating_plan_write": 6,
    "railway.shunting_and_dispatching": 6,
    "railway.live_corridor_and_timetable": 6,
    "railway.formation_write": 7,
    "railway.simulation_config_and_disturbances": 7,
    "railway.live_partner_diagnostics": 7,
    "railway.station_run_candidate": 8,
    "railway.native_evidence": 9,
    "railway.live_simulation_dispatch": 9,
}
EVIDENCE_RANK = {
    "static": 1,
    "fresh_archive_reload": 2,
    "native_gui_observation": 3,
    "native_simulation": 4,
    "plan_only": 0,
}


def query(query="", objects=(), effects=(), include_unavailable=False, limit=100):
    expanded = query
    # Chinese railway term expansions for AI orchestration queries.
    formation_terms = ("consist", "编组", "多机车", "拖车", "多人编组", "mixed_consist")
    station_terms = ("station", "platform", "站台", "股道", "车站", "候车容量", "站台面积")
    route_terms = ("route", "path", "itinerary", "pathfinding", "进路", "路径", "咽喉", "自动搜路", "寻径")
    timetable_terms = ("timetable", "course", "schedule", "时刻", "车次", "运营", "turnround", "折返", "车底周转", "接续", "占用接车")
    native_terms = ("native", "simulation", "run", "实跑", "开行", "运行", "验收")
    candidate_terms = ("candidate", "候选")
    action_terms = ("复刻", "搭建", "配置", "生成", "创建", "准备", "验证", "检查", "构建", "编译")
    topology_terms = ("topology", "拓扑", "站场", "布局", "连接")
    geometry_terms = ("geometry", "几何", "改线", "站场改造", "站台改造", "跨文档站台", "移岔", "割接", "reroute", "resize")
    signal_terms = ("signal", "信号", "联锁", "道岔", "interlocking", "switch", "turnout")
    signal_authoring_terms = ("灯位", "色灯", "主信号", "预告", "停车标", "显示", "应答器", "惰行", "aspect", "lamp", "balise", "coasting")
    shunting_terms = ("shunting", "调车", "转线", "调轨", "解编", "联挂", "重联", "调度规则", "otd")
    disturbance_terms = ("disturbance", "incident", "distribution", "preferences", "runfile", "扰动", "故障", "事件", "延误", "分布", "偏好", "运行文件", "仿真参数")
    scaffold_terms = ("scaffold", "initialize", "初始化", "新建项目", "空项目", "脚手架", "多站线路", "三站支线")
    exchange_terms = ("railml", "exchange", "import", "export", "xml", "falko", "fbs", "protim", "simu", "ivt", "zlr", "siemens", "banverket", "bvconsulting", "gmodel", "treno", "trafit", "aeplan", "导入", "导出", "数据交换", "外部格式", "存档合并")
    presentation_terms = ("plot", "label", "picture", "page_layout", "annotation", "presentation", "图表", "曲线图", "标签", "临时标签", "富文本", "贴图", "图片", "排版", "页边距", "版面")
    power_terms = ("power", "供电", "牵引供电", "接触网", "变电所", "能耗测量")
    vehicle_terms = ("vehicle", "车辆", "机车", "rolling", "stock", "车厢")
    publication_terms = ("publish", "发布", "preview", "预览", "rollback", "回滚", "execute", "执行")
    evaluation_terms = ("evaluate", "headway", "throughput", "评测", "评估", "矩阵", "结果", "间隔", "吞吐")
    compound_terms = ("compound", "diamond", "ladder", "渡线", "交叉", *NATIVE_THROAT_TERMS)
    protection_terms = ("protection", "保护", "防护", "冲突", "conflict", "overlap", "重叠", "deadlock", "clearance", "deadlock freedom", "continuous clearance")
    live_sim_terms = ("实时仿真", "手动控灯", "手动扳岔", "手动占用", "单步仿真", "断点", "占用表", "灯色截图", "道岔默认位置", "breakpoint", "occupation", "messages", "lamps", "dispatch")
    live_doc_terms = ("全部保存", "还原文档", "关闭文档", "窗口排布", "打印文档", "文档集", "导出全部数据库", "机务段图", "偏好会话", "print", "database", "depot", "window", "batch", "session")
    live_ws_terms = ("框选", "剪贴板", "复制粘贴", "图层顺序", "shift删除", "里程标", "几何变换", "矢量导出", "字体样式", "进路表", "selection", "clipboard", "transform", "kilometration", "layer", "font", "eps", "tiff")
    live_corridor_terms = ("走廊显示", "走廊区域", "同步时刻表", "时刻表操作", "删除进路", "删除路径", "删除径路", "ott延误", "图例分组", "corridor", "retirement", "ott")
    partner_terms = ("opn附件", "伙伴模式", "外部伙伴", "puls", "rtse", "opn", "partner", "attachment")
    expanded_groups = []
    # Check for Chinese terms in the query and expand to English equivalents.
    query_lower = expanded.casefold()
    if any(term in query_lower for term in formation_terms):
        expanded_groups.append(("engine", "trailer", "consist"))
    if any(term in query_lower for term in station_terms):
        expanded_groups.append(("station", "platform", "track"))
    if any(term in query_lower for term in route_terms):
        expanded_groups.append(("route", "path", "itinerary"))
    if any(term in query_lower for term in timetable_terms):
        expanded_groups.append(("timetable", "course", "service"))
    if any(term in query_lower for term in native_terms):
        expanded_groups.append(("native", "run", "evaluate", "evidence", "output"))
    if any(term in query_lower for term in candidate_terms):
        expanded_groups.append(("candidate", "project", "run"))
    if any(term in query_lower for term in topology_terms):
        expanded_groups.append(("topology", "track", "edge", "vertex", "connectivity"))
    if any(term in query_lower for term in geometry_terms):
        expanded_groups.append(("geometry", "reroute", "edge", "vertex", "halt"))
    if any(term in query_lower for term in signal_terms):
        expanded_groups.append(("signal", "interlocking", "route", "protection"))
    if any(term in query_lower for term in signal_authoring_terms):
        expanded_groups.append(("signal", "aspect", "lamp", "balise", "coasting"))
    if any(term in query_lower for term in shunting_terms):
        expanded_groups.append(("shunting", "overlap", "dispatching", "otd"))
    if any(term in query_lower for term in disturbance_terms):
        expanded_groups.append(("disturbance", "incident", "distribution", "preferences", "runfile"))
    if any(term in query_lower for term in scaffold_terms):
        expanded_groups.append(("scaffold", "corridor", "branch", "station_documents", "initialize"))
    if any(term in query_lower for term in exchange_terms):
        expanded_groups.append(("railml", "exchange", "import", "export", "xml"))
    if any(term in query_lower for term in presentation_terms):
        expanded_groups.append(("plot", "label", "picture", "page_layout", "presentation"))
    if any(term in query_lower for term in power_terms):
        expanded_groups.append(("power", "geometry"))
    if any(term in query_lower for term in vehicle_terms):
        expanded_groups.append(("vehicle", "engine", "formation", "stock"))
    if any(term in query_lower for term in publication_terms):
        expanded_groups.append(("publish", "preview", "rollback", "execute", "candidate", "project"))
    if any(term in query_lower for term in evaluation_terms):
        expanded_groups.append(("evaluate", "outcome", "evidence", "verify", "headway", "throughput"))
    if any(term in query_lower for term in compound_terms):
        expanded_groups.append(("compound_turnout", "diamond_crossing", "single_slip_switch", "double_slip_switch", "scissors_crossover", "ladder_track"))
    if any(term in query_lower for term in protection_terms):
        expanded_groups.append(("protection", "interlocking", "route"))
    if any(term in query_lower for term in live_sim_terms):
        expanded_groups.append(("simulation", "dispatch", "breakpoint", "occupation", "messages", "lamps"))
    if any(term in query_lower for term in live_doc_terms):
        expanded_groups.append(("document", "session", "print", "database", "depot", "window", "batch"))
    if any(term in query_lower for term in live_ws_terms):
        expanded_groups.append(("selection", "clipboard", "transform", "kilometration", "layer", "font", "eps", "tiff"))
    if any(term in query_lower for term in live_corridor_terms):
        expanded_groups.append(("corridor", "retirement", "ott", "timetable"))
    if any(term in query_lower for term in partner_terms):
        expanded_groups.append(("opn", "puls", "partner", "rtse", "attachment"))
    # Chinese action verbs expand to generic prepare/validate effects.
    if any(term in query_lower for term in action_terms):
        expanded_groups.append(("prepare", "validate"))
    # Chinese terms expand to English equivalents; the original Chinese
    # characters are not required to match capability text.
    raw_terms = tuple(x.casefold() for x in expanded.split() if x)
    chinese_terms = ("编组", "多机车", "拖车", "多人编组", "站台", "股道", "车站", "进路", "路径", "咽喉", "自动搜路", "寻径", "时刻", "车次", "运营", "实跑", "开行", "运行", "验收", "复刻", "搭建", "配置", "生成", "创建", "准备", "验证", "检查", "构建", "编译", "拓扑", "站场", "布局", "连接", "几何", "改线", "站场改造", "站台改造", "跨文档站台", "移岔", "割接", "信号", "联锁", "道岔", "灯位", "色灯", "主信号", "预告", "停车标", "显示", "应答器", "惰行", "调车", "转线", "调轨", "解编", "联挂", "重联", "调度规则", "扰动", "故障", "事件", "延误", "分布", "偏好", "运行文件", "仿真参数", "初始化", "新建项目", "空项目", "脚手架", "多站线路", "三站支线", "导入", "导出", "数据交换", "外部格式", "存档合并", "图表", "曲线图", "标签", "临时标签", "富文本", "贴图", "图片", "排版", "页边距", "版面", "供电", "牵引供电", "接触网", "变电所", "能耗测量", "车辆", "机车", "车厢", "发布", "预览", "回滚", "执行", "评测", "评估", "矩阵", "结果", "间隔", "吞吐", "交叉渡线", "复式交分", "渡线", "交叉", "保护", "防护", "冲突", "重叠", "候选", "实时仿真", "手动控灯", "手动扳岔", "手动占用", "单步仿真", "断点", "占用表", "灯色截图", "道岔默认位置", "全部保存", "还原文档", "关闭文档", "窗口排布", "打印文档", "文档集", "导出全部数据库", "机务段图", "偏好会话", "框选", "剪贴板", "复制粘贴", "图层顺序", "shift删除", "里程标", "几何变换", "矢量导出", "字体样式", "进路表", "走廊显示", "走廊区域", "同步时刻表", "时刻表操作", "删除进路", "删除路径", "删除径路", "ott延误", "图例分组", "opn附件", "伙伴模式", "外部伙伴")
    chinese_terms += tuple(term for term in NATIVE_THROAT_TERMS if not term.isascii())
    has_chinese = any(t in query_lower for t in chinese_terms)
    if has_chinese:
        terms = tuple(t for t in raw_terms if t not in chinese_terms)
    else:
        terms = raw_terms
    # If Chinese terms were expanded, use OR logic within each group
    # and require at least one group to match.
    use_group_or = bool(expanded_groups) and has_chinese
    wanted_objects = {x.casefold() for x in objects}
    wanted_effects = set(effects)
    rows = []
    for capability in CAPABILITIES:
        if not include_unavailable and capability.status != "available":
            continue
        text = " ".join(
            (capability.capability_id, capability.title, *capability.objects)
        ).casefold()
        if use_group_or:
            # At least one term from each expanded group must match.
            group_match = any(
                any(_word_match(term, text) for term in group) for group in expanded_groups
            )
            if not group_match:
                continue
        elif terms and not all(term in text for term in terms):
            continue
        if wanted_objects and not wanted_objects.intersection(capability.objects):
            continue
        if wanted_effects and not wanted_effects.intersection(capability.effects):
            continue
        rows.append(capability.as_dict())
    rows.sort(key=lambda row: (DEPENDENCY_ORDER[row["capability_id"]], row["capability_id"]))
    return rows[:limit]


def require(ids):
    unknown = [value for value in ids if value not in BY_ID]
    if unknown:
        raise ValueError("Unknown semantic capabilities: " + ", ".join(unknown))
    return [BY_ID[value] for value in sorted(set(ids), key=DEPENDENCY_ORDER.get)]


def closure(ids):
    selected = set(ids)
    queue = list(ids)
    while queue:
        capability = BY_ID[queue.pop()]
        for dependency in capability.requires:
            if dependency not in selected:
                selected.add(dependency)
                queue.append(dependency)
    return require(selected)

