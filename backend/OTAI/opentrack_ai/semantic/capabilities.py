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
CAPABILITIES = (
    Capability(
        "railway.unsupported_compound_turnout",
        "Explicitly unsupported compound turnout, diamond crossing and ladder track geometry",
        ("inspect",),
        ("compound_turnout", "diamond_crossing", "ladder_track", "crossover"),
        (),
        (),
        ("static",),
        (
            "Compound turnouts, slips, diamond crossings and ladder tracks fail closed with UNSUPPORTED_COMPOUND_TURNOUT.",
            "Use simple turnouts or split the crossing into multiple simple turnout groups instead.",
        ),
        status="unavailable",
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
        "Initialize empty, station-document, multistation line and three-station branch candidate projects",
        ("prepare", "publish"),
        ("project", "scaffold", "corridor", "branch", "station_documents"),
        (
            "opentrack_initialize_empty_current_project",
            "opentrack_initialize_station_documents_project",
            "opentrack_preview_multistation_line_project",
            "opentrack_preview_three_station_branch_project",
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
        "Import, convert and export bounded RailML infrastructure, facilities and timetable archives",
        ("prepare", "publish"),
        ("railml", "exchange", "import", "export", "xml"),
        (
            "opentrack_import_railml_timetable",
            "opentrack_convert_native_railml_infrastructure",
            "opentrack_export_native_railml_220_timetable",
            "opentrack_export_native_railml_geometry",
            "opentrack_export_native_railml_facilities",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Covers bounded reviewed RailML 2.2 timetable import/export and infrastructure/facility conversion.",
            "Unsupported custom extensions and full native GUI import/export parity remain outside offline writes.",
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
        ("prepare", "publish"),
        ("geometry", "track", "vertex", "edge", "platform", "station", "halt", "crossing", "reroute", "signal", "power"),
        (
            "opentrack_edit_saved_geometry",
            "opentrack_apply_native_railml_cross_document_platform",
            "opentrack_rebuild_native_railml_corridor",
            "opentrack_edit_native_station_catalog",
            "opentrack_relocate_native_station_reference",
            "opentrack_edit_current_edge",
            "opentrack_edit_power_and_measurement",
        ),
        ("railway.inspect_project",),
        ("static", "fresh_archive_reload"),
        (
            "Operates on audited single- and multi-document saved graphs with exact SHA and ID bindings.",
            "Compound turnouts, slips, diamond crossings and non-contiguous platform inference remain unsupported.",
        ),
    ),
    Capability(
        "railway.signal_authoring",
        "Create and configure bounded native signals, aspects, category signals and saved signal parameters",
        ("inspect", "prepare", "publish"),
        ("signal", "aspect", "lamp", "distant", "stop_post", "balise", "coasting", "performance"),
        (
            "opentrack_preview_signal_type_configuration",
            "opentrack_append_all_route_signal_aspects",
            "opentrack_edit_train_category_signals",
            "opentrack_preview_signal_saved_parameters",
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
        "Create and edit bounded Routes, Paths, Itineraries and protection",
        ("prepare", "publish"),
        ("route", "path", "itinerary", "signal", "interlocking", "protection", "conflict", "overlap", "deadlock", "clearance"),
        (
            "opentrack_create_current_route",
            "opentrack_edit_current_route",
            "opentrack_edit_current_path",
            "opentrack_create_current_itinerary",
            "opentrack_edit_current_route_protection",
            "opentrack_preview_signal_protection",
            "opentrack_edit_current_route_lifecycle",
            "opentrack_edit_current_path_lifecycle",
            "opentrack_edit_current_itinerary_lifecycle",
            "opentrack_replace_current_route_movement",
            "opentrack_replace_current_cross_document_route_movement",
            "opentrack_create_multi_document_paths_itineraries",
            "opentrack_edit_occupation_groups",
        ),
        (
            "railway.inspect_project",
            "railway.plan_information_only",
            "railway.facilities_write",
        ),
        ("static", "fresh_archive_reload"),
        (
            "Supported saved-data domains only.",
            "Static resources do not prove deadlock freedom or continuous clearance.",
        ),
    ),
    Capability(
        "railway.operating_plan_write",
        "Create or edit vehicle, Course, timetable and connection records",
        ("prepare", "publish"),
        ("formation", "service", "timetable", "connection"),
        (
            "opentrack_generate_current_operating_archives",
            "opentrack_generate_current_course",
            "opentrack_edit_current_timetable",
            "opentrack_apply_current_connections",
            "opentrack_generate_existing_network_operating_plan",
            "opentrack_edit_current_operating_plan",
            "opentrack_rebind_native_course_platforms",
            "opentrack_edit_native_join_entry_mode",
            "opentrack_edit_current_category_dwell",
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
        "Configure bounded local shunting, route overlaps, segmented shunting itineraries, split/join connections and OTD dispatching rules",
        ("prepare", "publish"),
        ("shunting", "overlap", "dispatching", "otd", "conflict", "protection", "join", "split", "route", "itinerary"),
        (
            "opentrack_edit_current_shunting",
            "opentrack_edit_current_shunting_structure",
            "opentrack_compose_current_route_overlap",
            "opentrack_edit_segmented_shunting_itinerary",
            "opentrack_preview_shunting_connections",
            "opentrack_write_dispatching_rules_otd",
            "opentrack_rebind_dispatching_rules_otd",
        ),
        ("railway.inspect_project", "railway.route_interlocking_edit"),
        ("static", "fresh_archive_reload"),
        (
            "Covers audited local shunting, single-hop overlaps, segmented shunting itineraries and saved OTD rule XML.",
            "Cross-document shunting synthesis, recursive overlaps and native physical coupling/deadlock proof remain outside offline writes.",
        ),
    ),
    Capability(
        "railway.formation_write",
        "Generate a bounded mixed Engine/Trailer consist with fresh TrainList save",
        ("prepare", "publish"),
        ("formation", "train", "engine", "trailer"),
        (
            "opentrack_preview_consist_workflow",
            "opentrack_edit_current_formation",
            "opentrack_edit_current_engine_physics",
            "opentrack_edit_current_engine_curve",
        ),
        ("railway.operating_plan_write",),
        ("static", "fresh_archive_reload"),
        (
            "Static archive generation only; no native dynamics or runtime acceptance.",
            "Whole-train braking and resistance follow the explicitly accepted template model.",
            "Multi-engine and multi-trailer membership records do not prove native physical coupling.",
        ),
    ),
    Capability(
        "railway.simulation_config_and_disturbances",
        "Configure native runfile parameters, simulation preferences, delay distributions and disturbance/incident scenarios",
        ("prepare", "publish"),
        ("runfile", "preferences", "simulation", "incident", "disturbance", "delay", "distribution", "run"),
        (
            "opentrack_edit_runfile_parameters",
            "opentrack_edit_native_preferences",
            "opentrack_edit_named_distributions",
            "opentrack_preview_disturbance_scenario",
            "opentrack_preview_incident_sets",
            "opentrack_preview_infrastructure_incidents",
            "opentrack_create_current_train_incident",
            "opentrack_edit_current_train_incident",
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
        ("prepare", "publish"),
        ("project", "run", "service", "timetable"),
        ("opentrack_prepare_station_run_candidate",),
        ("railway.operating_plan_write", "railway.route_interlocking_edit", "railway.formation_write"),
        ("static", "fresh_archive_reload"),
        ("This prepares a candidate and does not start OpenTrack.",),
    ),
    Capability(
        "railway.native_evidence",
        "Evaluate isolated original-run outputs and frozen launch evidence",
        ("inspect", "validate"),
        ("native_output", "timetable", "protocol", "occupation", "signal"),
        (
            "opentrack_evaluate_native_run",
            "opentrack_verify_native_timetable_visits",
            "opentrack_verify_native_throat_passage",
            "opentrack_verify_native_route_protection",
            "opentrack_verify_native_turnround_chain",
        ),
        ("railway.station_run_candidate",),
        ("native_simulation",),
        (
            "Only bound original outputs are evidence of native simulation.",
            "Graphical observation remains a separate verification layer.",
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
    "railway.railml_station_build": 3,
    "railway.railml_data_exchange": 3,
    "railway.facilities_write": 4,
    "railway.station_geometry_edit": 4,
    "railway.signal_authoring": 4,
    "railway.route_interlocking_edit": 5,
    "railway.operating_plan_write": 6,
    "railway.shunting_and_dispatching": 6,
    "railway.formation_write": 7,
    "railway.simulation_config_and_disturbances": 7,
    "railway.station_run_candidate": 8,
    "railway.native_evidence": 9,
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
    station_terms = ("station", "platform", "站台", "股道", "车站")
    route_terms = ("route", "path", "itinerary", "进路", "路径", "咽喉")
    timetable_terms = ("timetable", "course", "schedule", "时刻", "车次", "运营")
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
    exchange_terms = ("railml", "exchange", "import", "export", "xml", "导入", "导出", "数据交换")
    power_terms = ("power", "供电", "牵引供电", "接触网", "变电所", "能耗测量")
    vehicle_terms = ("vehicle", "车辆", "机车", "rolling", "stock", "车厢")
    publication_terms = ("publish", "发布", "preview", "预览", "rollback", "回滚", "execute", "执行")
    evaluation_terms = ("evaluate", "评测", "评估", "matrix", "矩阵", "outcome", "结果")
    compound_terms = ("compound", "diamond", "ladder", "交叉渡线", "复式交分", "渡线", "交叉")
    protection_terms = ("protection", "保护", "防护", "冲突", "conflict", "overlap", "重叠", "deadlock", "clearance", "deadlock freedom", "continuous clearance")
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
    if any(term in query_lower for term in power_terms):
        expanded_groups.append(("power", "geometry"))
    if any(term in query_lower for term in vehicle_terms):
        expanded_groups.append(("vehicle", "engine", "formation", "stock"))
    if any(term in query_lower for term in publication_terms):
        expanded_groups.append(("publish", "preview", "rollback", "execute", "candidate", "project"))
    if any(term in query_lower for term in evaluation_terms):
        expanded_groups.append(("evaluate", "outcome", "evidence", "verify"))
    if any(term in query_lower for term in compound_terms):
        expanded_groups.append(("compound_turnout", "diamond_crossing", "ladder_track"))
    if any(term in query_lower for term in protection_terms):
        expanded_groups.append(("protection", "interlocking", "route"))
    # Chinese action verbs expand to generic prepare/validate effects.
    if any(term in query_lower for term in action_terms):
        expanded_groups.append(("prepare", "validate"))
    # Chinese terms expand to English equivalents; the original Chinese
    # characters are not required to match capability text.
    raw_terms = tuple(x.casefold() for x in expanded.split() if x)
    chinese_terms = ("编组", "多机车", "拖车", "多人编组", "站台", "股道", "车站", "进路", "路径", "咽喉", "时刻", "车次", "运营", "实跑", "开行", "运行", "验收", "复刻", "搭建", "配置", "生成", "创建", "准备", "验证", "检查", "构建", "编译", "拓扑", "站场", "布局", "连接", "几何", "改线", "站场改造", "站台改造", "跨文档站台", "移岔", "割接", "信号", "联锁", "道岔", "灯位", "色灯", "主信号", "预告", "停车标", "显示", "应答器", "惰行", "调车", "转线", "调轨", "解编", "联挂", "重联", "调度规则", "扰动", "故障", "事件", "延误", "分布", "偏好", "运行文件", "仿真参数", "初始化", "新建项目", "空项目", "脚手架", "多站线路", "三站支线", "导入", "导出", "数据交换", "供电", "牵引供电", "接触网", "变电所", "能耗测量", "车辆", "机车", "车厢", "发布", "预览", "回滚", "执行", "评测", "评估", "矩阵", "结果", "交叉渡线", "复式交分", "渡线", "交叉", "保护", "防护", "冲突", "重叠", "候选")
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

