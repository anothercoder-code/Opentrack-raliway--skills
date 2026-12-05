"""Compile normalized railway intent into a typed dependency plan."""

from hashlib import sha256
import json

from .capabilities import DEPENDENCY_ORDER, NATIVE_THROAT_TERMS, closure, query
from .models import (
    Assertion,
    CompilePlanRequest,
    CompiledPlan,
    PlanAction,
    PlanEdge,
)


def _canonical(value):
    return json.dumps(
        value, sort_keys=True, separators=(",", ":"), ensure_ascii=False
    ).encode("utf-8")


def _infer(requirement):
    selected = list(requirement.requested_capabilities)
    corpus = " ".join(
        [
            requirement.objective,
            *requirement.stations,
            *requirement.tracks,
            *requirement.movements,
            *requirement.facilities,
            *requirement.services,
            *requirement.assertions,
        ]
    ).casefold()
    if not selected:
        selected.append("railway.inspect_project")
        if any(word in corpus for word in ("platform", "platform face", "站台", "股道", "候车容量")):
            selected.append("railway.reality_station_plan")
        if any(word in corpus for word in ("initialize project", "empty project", "station documents", "multistation line", "three-station branch", "初始化", "新建项目", "空项目", "多站线路", "三站支线")):
            selected.append("railway.project_scaffold")
        if any(word in corpus for word in ("railml", "import timetable", "export timetable", "export geometry", "数据交换", "导入railml", "导出railml")):
            selected.append("railway.railml_data_exchange")
        if any(word in corpus for word in ("falko", "fbs", "protim", "simu vii", "ivt", "sbb zlr", "siemens", "banverket", "bvconsulting", "bentley", "rws", "gmodel", "treno", "trafit", "aeplan", "incident tsv", "merge archive", "外部格式", "存档合并")):
            selected.append("railway.external_data_exchange")
        if any(word in corpus for word in NATIVE_THROAT_TERMS):
            selected.append("railway.native_throat_build")
        elif any(word in corpus for word in ("turnout", "switch", "throat", "discover route", "exit path", "pathfinding", "道岔", "咽喉", "自动搜路", "自动寻径")):
            selected.append("railway.network_archive_build")
            selected.append("railway.route_interlocking_edit")
        if any(word in corpus for word in ("signal", "aspect", "lamp", "balise", "coasting", "信号", "灯位", "色灯", "应答器", "惰行")):
            selected.append("railway.signal_authoring")
        if any(word in corpus for word in ("reroute", "resize platform", "saved geometry", "cross-document platform", "power supply", "catenary", "改线", "站台改造", "跨文档站台", "牵引供电", "接触网")):
            selected.append("railway.station_geometry_edit")
        if any(word in corpus for word in ("plot", "rich label", "temporary label", "embed png", "embed picture", "resize picture", "page layout", "图表", "富文本标签", "贴图", "原始尺寸", "天然尺寸", "页面排版")):
            selected.append("railway.worksheet_presentation")
        if any(word in corpus for word in ("shunting", "overlap", "otd", "dispatching rule", "split", "join", "调车", "重叠", "调度规则", "解编", "联挂", "重联")):
            selected.append("railway.shunting_and_dispatching")
        if any(word in corpus for word in ("course", "timetable", "train", "service", "turnround", "occupied entry", "车次", "时刻", "折返", "车底周转", "接续", "占用接车")):
            selected.append("railway.operating_plan_write")
        if any(word in corpus for word in ("disturbance", "incident", "preferences", "runfile", "delay distribution", "扰动", "故障", "延误分布", "运行文件")):
            selected.append("railway.simulation_config_and_disturbances")
        if any(word in corpus for word in ("live simulation", "manual edge", "manual signal", "manual turnout", "signal lamp", "occupation table", "switch default", "step simulation", "signal stop breakpoint", "实时仿真", "手动控灯", "手动扳岔", "手动占用", "单步仿真", "灯色截图", "占用表", "道岔默认位置")):
            selected.append("railway.live_simulation_dispatch")
        if any(word in corpus for word in ("save all", "revert document", "close document", "window layout", "print document", "document set", "export all databases", "depot diagram", "live preferences", "全部保存", "还原文档", "关闭文档", "窗口排布", "打印文档", "文档集", "导出全部数据库", "机务段图", "偏好会话")):
            selected.append("railway.live_session_and_documents")
        if any(word in corpus for word in ("worksheet selection", "clipboard", "shift delete", "layer order", "kilometration", "font range", "font pasteboard", "export eps", "export tiff", "movement table", "框选", "剪贴板", "复制粘贴", "图层顺序", "shift删除", "里程标", "矢量导出", "字体样式", "进路表")):
            selected.append("railway.live_worksheet_operations")
        if any(word in corpus for word in ("corridor display", "corridor areas", "retire route", "retire path", "retire itinerary", "ott delay", "legend group", "timetable sync", "走廊显示", "走廊区域", "同步时刻表", "删除进路", "删除路径", "删除径路", "ott延误", "图例分组")):
            selected.append("railway.live_corridor_and_timetable")
        if any(word in corpus for word in ("opn attachment", "partner mode", "puls", "rtse", "opn附件", "伙伴模式", "外部伙伴")):
            selected.append("railway.live_partner_diagnostics")
        if any(word in corpus for word in ("actual run", "simulate", "开行", "实跑")):
            selected.extend(("railway.station_run_candidate", "railway.native_evidence"))
    return selected


def _assertions(requirement, capabilities=()):
    rows = []
    seen = set()
    explicit = requirement.assertions
    if not explicit:
        explicit = ["Complete the requested rail behavior without altering unspecified source state."]
    native_gui_words = (
        "native gui",
        "gui save",
        "gui reload",
        "inspector",
        "原版界面",
        "界面保存",
        "界面重载",
        "真实重载",
        "检查器",
    )
    native_simulation_words = (
        "actual run",
        "actual running",
        "simulate",
        "simulation",
        "实跑",
        "开行",
        "停车",
        "复开",
        "运行到达",
        "stops at",
        "departs",
        "arrives",
    )
    for index, claim in enumerate(explicit, 1):
        lowered = claim.casefold()
        matched = next(
            (
                capability
                for capability in capabilities
                if any(
                    term in lowered
                    for term in capability.objects + capability.effects
                )
            ),
            None,
        )
        capability_id = matched.capability_id if matched else None
        if any(word in lowered for word in native_simulation_words):
            required_evidence = "native_simulation"
        elif any(word in lowered for word in native_gui_words):
            required_evidence = "native_gui_observation"
        else:
            required_evidence = "static"
        row = Assertion(
            assertion_id=f"A{index:04}",
            subject=requirement.request_id,
            claim=claim,
            required_evidence=required_evidence,
            initially="not_run",
            capability_id=capability_id,
        )
        seen.add(row.assertion_id)
        rows.append(row)
    for index, assumption in enumerate(requirement.assumptions, 1):
        row = Assertion(
            assertion_id=f"AS{index:04}",
            subject=requirement.request_id,
            claim=f"Assumption remains explicit: {assumption.statement}",
            required_evidence="static",
            initially="verified",
        )
        if row.assertion_id not in seen:
            seen.add(row.assertion_id)
            rows.append(row)
    return rows


def compile_plan(args: CompilePlanRequest):
    requirement = args.requirement
    selected = _infer(requirement)
    if args.selected_capabilities:
        selected.extend(args.selected_capabilities)
    capabilities = closure(selected)
    supplied = set(args.supplied_results)
    actions = []
    for capability in capabilities:
        action_id = capability.capability_id.replace(".", "_")
        dependencies = []
        for dependency in capability.requires:
            dependency_action = dependency.replace(".", "_")
            if dependency_action not in supplied:
                dependencies.append(dependency_action)
        publication = (
            "explicit_publish"
            if "publish" in capability.effects
            and requirement.acceptance_wanted in ("offline_candidate", "native_gui_save_reload", "actual_train_run")
            else "preview"
        )
        actions.append(
            PlanAction(
                action_id=action_id,
                capability_id=capability.capability_id,
                purpose=capability.title,
                depends_on=dependencies,
                inputs={
                    "implementation_tools": list(capability.implementation_tools),
                    "requirement_id": requirement.request_id,
                },
                expected_outputs=[
                    "typed tool result",
                    "source and output hashes",
                    "scope limitations",
                ],
                evidence_wanted=(
                    "native_simulation"
                    if requirement.acceptance_wanted == "actual_train_run"
                    and "railway.native_evidence" in capability.capability_id
                    else "static"
                ),
                publication=publication,
            )
        )
    edges = [
        PlanEdge(
            source=dependency,
            target=action.action_id,
        )
        for action in actions
        for dependency in action.depends_on
    ]
    action_ids = {row.action_id for row in actions}
    edges = [row for row in edges if row.source in action_ids and row.target in action_ids]
    for action in actions:
        action.depends_on = [name for name in action.depends_on if name in action_ids]
    unsupported = list(requirement.unsupported_requirements)
    # A20: Generate alternative suggestions for unsupported requirements.
    alternatives = _generate_alternatives(unsupported, requirement)
    warnings = []
    if "railway.native_throat_build" in selected:
        warnings.append(
            "Run opentrack_build_native_throat separately with explicit native launch consent and a SHA-bound seed. Offline plan execution does not launch OpenTrack."
        )
    if any(cap.startswith("railway.live_") for cap in selected):
        warnings.append(
            "Invoke the direct native runtime tool(s) separately with allow_native_launch=true. Offline plan preview and publication do not launch OpenTrack."
        )
    if requirement.missing_facts:
        warnings.append(
            "Unresolved facts remain assumptions or questions; no design inference was promoted to observation."
        )
    if requirement.acceptance_wanted == "actual_train_run":
        warnings.append(
            "Actual running is planned as a final native evidence layer; this compile step does not execute it."
        )
    questions = [
        row.question
        for row in requirement.missing_facts
        if row.affects_design and row.accepted_default is None
    ]
    assertions = _assertions(requirement, capabilities)
    payload = {
        "requirement_id": requirement.request_id,
        "actions": [row.model_dump(mode="json") for row in actions],
        "edges": [row.model_dump(mode="json") for row in edges],
        "assertions": [row.model_dump(mode="json") for row in assertions],
        "grouped_questions": questions[:100],
        "unsupported": unsupported,
        "alternatives": alternatives,
        "warnings": warnings,
    }
    plan = CompiledPlan(
        plan_id=sha256(_canonical(payload)).hexdigest(),
        requirement_id=requirement.request_id,
        actions=actions,
        edges=edges,
        assertions=assertions,
        grouped_questions=questions[:100],
        unsupported=unsupported,
        alternatives=alternatives,
        warnings=warnings,
    )
    return plan.model_dump(mode="json")


def _generate_alternatives(unsupported, requirement):
    """Generate alternative suggestions for unsupported requirements."""
    suggestions = []
    for item in unsupported:
        suggestion = {
            "unsupported": item,
            "reason": "The requested geometry or operation is outside the current bounded capability set.",
            "alternatives": [],
        }
        # Compound throat / crossing alternatives
        if any(term in item for term in ("复式交分", "交叉渡线", "compound", "crossing", "diamond")):
            suggestion["alternatives"].append({
                "description": "Use simple turnouts instead of compound crossings",
                "capability": "railway.network_archive_build",
                "tradeoff": "Requires more track space and may not match the original station layout exactly.",
            })
            suggestion["alternatives"].append({
                "description": "Split the compound crossing into multiple simple turnout groups",
                "capability": "railway.route_interlocking_edit",
                "tradeoff": "Increases route count and requires explicit end-to-end connectivity specification.",
            })
        # Non-contiguous platform alternatives
        if any(term in item for term in ("非连续", "non-contiguous", "split platform")):
            suggestion["alternatives"].append({
                "description": "Use separate platform faces with explicit passenger paths",
                "capability": "railway.facilities_write",
                "tradeoff": "Requires additional platform face definitions and may increase walking distance.",
            })
        # Complex shunting alternatives
        if any(term in item for term in ("调车", "shunting", "转线")):
            suggestion["alternatives"].append({
                "description": "Use explicit shunting movements with bounded itineraries",
                "capability": "railway.shunting_and_dispatching",
                "tradeoff": "Requires manual specification of each shunting step rather than automated shunting generation.",
            })
        # Generic fallback
        if not suggestion["alternatives"]:
            suggestion["alternatives"].append({
                "description": "Consult the capability catalog for supported alternatives",
                "capability": "railway.inspect_project",
                "tradeoff": "May require manual redesign of the unsupported component.",
            })
        suggestions.append(suggestion)
    return suggestions


def inspect(args, *, inspector_results=None):
    requirement = args.requirement
    observations = []
    for result in args.tool_results:
        observations.append(
            {
                "source": "tool_output",
                "result": result,
                "status": "observed",
                "evidence_limitation": (
                    "A tool result is evidence only within its declared scope."
                ),
            }
        )
    if inspector_results:
        for entry in inspector_results:
            observations.append(
                {
                    "source": "reviewed_reader",
                    "tool": entry["tool"],
                    "result": entry["result"],
                    "status": "observed",
                    "evidence_limitation": (
                        "Read-only saved-data or supplied-output inspection only; "
                        "does not launch OpenTrack or establish native GUI acceptance."
                    ),
                }
            )
    payload = {
        "schema_version": 1,
        "requirement_id": requirement.request_id,
        "facts": [row.model_dump(mode="json") for row in requirement.facts],
        "tool_observations": observations,
        "missing_facts": [
            row.model_dump(mode="json") for row in requirement.missing_facts
        ],
        "suggested_capabilities": query(
            query=" ".join(requirement.requested_capabilities),
            objects=requirement.stations + requirement.tracks + requirement.facilities,
            include_unavailable=True,
        ),
        "unsupported": list(requirement.unsupported_requirements),
        "evidence_level": "requirement_and_supplied_tool_results",
        "native_application_started": False,
    }
    if inspector_results is not None:
        payload["inspector_results"] = inspector_results
    return payload

