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
        "Inspect selected native project, identities and basic topology",
        ("inspect", "validate"),
        ("project", "station", "track", "signal", "catalog"),
        (
            "opentrack_inspect_project",
            "opentrack_validate_project",
            "opentrack_get_worksheet",
            "opentrack_inspect_topology",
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
        ),
        ("railway.route_interlocking_edit",),
        ("static", "fresh_archive_reload"),
        (
            "Planned service binding does not prove physical fleet circulation.",
            "Default vehicle physics may be inherited proxy data.",
        ),
    ),
    Capability(
        "railway.formation_write",
        "Generate a bounded mixed Engine/Trailer consist with fresh TrainList save",
        ("prepare", "publish"),
        ("formation", "train", "engine", "trailer"),
        ("opentrack_preview_consist_workflow",),
        ("railway.operating_plan_write",),
        ("static", "fresh_archive_reload"),
        (
            "Static archive generation only; no native dynamics or runtime acceptance.",
            "Whole-train braking and resistance follow the explicitly accepted template model.",
            "Multi-engine and multi-trailer membership records do not prove native physical coupling.",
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
    "railway.platform_reference_build": 3,
    "railway.network_archive_build": 3,
    "railway.railml_station_build": 3,
    "railway.facilities_write": 4,
    "railway.route_interlocking_edit": 5,
    "railway.operating_plan_write": 6,
    "railway.formation_write": 7,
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
    signal_terms = ("signal", "信号", "联锁", "道岔", "interlocking", "switch", "turnout")
    shunting_terms = ("shunting", "调车", "转线", "调轨")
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
    if any(term in query_lower for term in signal_terms):
        expanded_groups.append(("signal", "interlocking", "route", "protection"))
    if any(term in query_lower for term in shunting_terms):
        expanded_groups.append(("shunting", "movement", "track"))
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
    chinese_terms = ("编组", "多机车", "拖车", "多人编组", "站台", "股道", "车站", "进路", "路径", "咽喉", "时刻", "车次", "运营", "实跑", "开行", "运行", "验收", "复刻", "搭建", "配置", "生成", "创建", "准备", "验证", "检查", "构建", "编译", "拓扑", "站场", "布局", "连接", "信号", "联锁", "道岔", "调车", "转线", "调轨", "车辆", "机车", "车厢", "发布", "预览", "回滚", "执行", "评测", "评估", "矩阵", "结果", "交叉渡线", "复式交分", "渡线", "交叉", "保护", "防护", "冲突", "重叠")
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

