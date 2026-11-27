"""AI behavior evaluation tests; verify AI orchestration decisions."""

import pytest

from opentrack_ai.errors import APIError
from opentrack_ai.semantic.capabilities import query, BY_ID
from opentrack_ai.semantic.compiler import compile_plan
from opentrack_ai.semantic.models import (
    CompilePlanRequest,
    CompiledPlan,
    InvokeRailwayWriterRequest,
    RequirementNormalForm,
)


class TestAICapabilitySelection:
    """A19: AI selects correct capabilities for railway tasks."""

    @pytest.mark.parametrize("query_text,expected_capability", [
        ("编组", "railway.formation_write"),
        ("多机车 拖车", "railway.formation_write"),
        ("站台 股道", "railway.reality_station_plan"),
        ("进路 路径", "railway.route_interlocking_edit"),
        ("时刻 车次", "railway.operating_plan_write"),
        ("开行 验收", "railway.native_evidence"),
        ("复刻一个真实车站", "railway.reality_station_plan"),
        ("创建混合编组列车", "railway.formation_write"),
        ("准备开行候选", "railway.station_run_candidate"),
        ("色灯 信号机 灯位", "railway.signal_authoring"),
        ("站台改造 改线", "railway.station_geometry_edit"),
        ("调车 调度规则", "railway.shunting_and_dispatching"),
        ("扰动 延误 偏好", "railway.simulation_config_and_disturbances"),
        ("signal aspect balise", "railway.signal_authoring"),
        ("shunting overlap otd", "railway.shunting_and_dispatching"),
        ("disturbance preferences runfile", "railway.simulation_config_and_disturbances"),
        ("初始化 新建项目 多站线路", "railway.project_scaffold"),
        ("导出 railml 数据交换", "railway.railml_data_exchange"),
        ("牵引供电 接触网", "railway.station_geometry_edit"),
    ])
    def test_chinese_query_matches_capability(self, query_text, expected_capability):
        results = query(query=query_text)
        assert any(expected_capability in r["capability_id"] for r in results), \
            f"Query '{query_text}' should match {expected_capability}"

    def test_capability_dependencies_are_ordered(self):
        results = query(query="编组")
        assert len(results) == 1
        cap = BY_ID[results[0]["capability_id"]]
        assert "railway.operating_plan_write" in cap.requires


class TestAIPlanCompilation:
    """A19: AI compiles valid dependency plans."""

    def test_mixed_formation_plan_includes_formation_write(self):
        req = RequirementNormalForm(
            request_id="test-formation-plan",
            objective="Create a mixed formation train",
            acceptance_wanted="offline_candidate",
            stations=["Station A"],
            tracks=["Track 1"],
            facts=[{"fact_id": "F1", "statement": "Mixed formation required", "source_type": "user_statement", "source": "test"}],
            requested_capabilities=["railway.formation_write"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_formation_write" in action_ids

    def test_plan_has_correct_dependency_order(self):
        req = RequirementNormalForm(
            request_id="test-dependency-order",
            objective="Build station with formation",
            acceptance_wanted="offline_candidate",
            stations=["Station A"],
            tracks=["Track 1"],
            facts=[{"fact_id": "F1", "statement": "Test", "source_type": "user_statement", "source": "test"}],
            requested_capabilities=["railway.reality_station_plan", "railway.formation_write"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        actions = {a["action_id"]: a for a in result["actions"]}
        # formation_write depends on operating_plan_write
        assert "railway_operating_plan_write" in actions["railway_formation_write"]["depends_on"]

    def test_infer_signal_authoring_from_chinese_objective(self):
        req = RequirementNormalForm(
            request_id="test-infer-signal",
            objective="在现有站场新增三显示色灯信号机并配置灯位与应答器",
            acceptance_wanted="offline_candidate",
            stations=["信号站"],
            tracks=["1道"],
            facts=[{"fact_id": "F1", "statement": "已有站场底图", "source_type": "user_statement", "source": "test"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_signal_authoring" in actions
        assert "railway_inspect_project" in actions["railway_signal_authoring"]["depends_on"]

    def test_infer_saved_geometry_edit_from_objective(self):
        req = RequirementNormalForm(
            request_id="test-infer-geometry",
            objective="对现有站场执行跨文档站台与站台改造",
            acceptance_wanted="offline_candidate",
            stations=["改造站"],
            tracks=["1道", "2道"],
            facts=[{"fact_id": "F1", "statement": "已有底图", "source_type": "user_statement", "source": "test"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_station_geometry_edit" in actions
        assert "railway_inspect_project" in actions["railway_station_geometry_edit"]["depends_on"]

    def test_infer_shunting_and_dispatching_dependency_order(self):
        req = RequirementNormalForm(
            request_id="test-infer-shunting",
            objective="配置车站调车进路重叠区段与OTD调度规则",
            acceptance_wanted="offline_candidate",
            stations=["调车站"],
            tracks=["牵出线", "到发线1"],
            facts=[{"fact_id": "F1", "statement": "存在既有进路", "source_type": "user_statement", "source": "test"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_shunting_and_dispatching" in actions
        assert "railway_route_interlocking_edit" in actions["railway_shunting_and_dispatching"]["depends_on"]

    def test_infer_simulation_config_and_disturbances_dependency_order(self):
        req = RequirementNormalForm(
            request_id="test-infer-disturbance",
            objective="修改运行文件仿真步长并配置延误分布与扰动场景",
            acceptance_wanted="offline_candidate",
            stations=["干线站"],
            tracks=["正线"],
            facts=[{"fact_id": "F1", "statement": "已有开行方案", "source_type": "user_statement", "source": "test"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_simulation_config_and_disturbances" in actions
        assert "railway_operating_plan_write" in actions["railway_simulation_config_and_disturbances"]["depends_on"]

    def test_infer_project_scaffold_and_railml_exchange_from_objective(self):
        req = RequirementNormalForm(
            request_id="test-infer-scaffold-railml",
            objective="初始化多站线路新建项目并导入RailML时刻表数据交换",
            acceptance_wanted="offline_candidate",
            stations=["甲站", "乙站"],
            tracks=["正线1"],
            facts=[{"fact_id": "F1", "statement": "有授权模板文件", "source_type": "user_statement", "source": "test"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_project_scaffold" in actions
        assert "railway_railml_data_exchange" in actions
        assert "railway_inspect_project" in actions["railway_project_scaffold"]["depends_on"]
        assert "railway_inspect_project" in actions["railway_railml_data_exchange"]["depends_on"]


class TestAIGapHandling:
    """A20: AI handles missing facts and ambiguity."""

    def test_missing_facts_generate_grouped_questions(self):
        req = RequirementNormalForm(
            request_id="test-missing-facts",
            objective="Build station with unclear configuration",
            acceptance_wanted="offline_candidate",
            stations=["Station A"],
            tracks=["Track 1"],
            missing_facts=[
                {"fact_id": "Q1", "question": "How many platform faces?", "affects_design": True, "accepted_default": None},
            ],
            facts=[{"fact_id": "F1", "statement": "Station exists", "source_type": "user_statement", "source": "test"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        assert len(result["grouped_questions"]) == 1
        assert "How many platform faces?" in result["grouped_questions"][0]

    def test_unsupported_compound_throat_is_explicit(self):
        req = RequirementNormalForm(
            request_id="test-compound-throat",
            objective="Build station with compound turnout",
            acceptance_wanted="offline_candidate",
            stations=["Station A"],
            tracks=["Track 1"],
            unsupported_requirements=["Compound turnout geometry"],
            facts=[{"fact_id": "F1", "statement": "Compound turnout exists", "source_type": "provided_document", "source": "station.pdf"}],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        assert "Compound turnout geometry" in result["unsupported"]


class TestAIRealStationScenario:
    """A19: AI handles realistic station scenarios."""

    def test_real_station_replication_plan(self):
        """复刻真实车站需要完整的工具链编排."""
        req = RequirementNormalForm(
            request_id="test-real-station",
            objective="复刻一个有三条股道、两个站台面的中间站",
            acceptance_wanted="offline_candidate",
            stations=["示例站"],
            tracks=["1道", "2道", "3道"],
            facts=[
                {"fact_id": "F1", "statement": "车站有两座站台", "source_type": "provided_document", "source": "station_map.pdf"},
                {"fact_id": "F2", "statement": "1道和3道为到发线", "source_type": "provided_document", "source": "station_rules.txt"},
            ],
            requested_capabilities=["railway.reality_station_plan", "railway.platform_reference_build"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        # Must include station planning and platform building
        assert "railway_reality_station_plan" in action_ids
        assert "railway_platform_reference_build" in action_ids
        # Platform build depends on station plan
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_reality_station_plan" in actions["railway_platform_reference_build"]["depends_on"]

    def test_station_with_signals_and_routes(self):
        """带信号和进路的车站需要联锁编辑能力."""
        req = RequirementNormalForm(
            request_id="test-signal-station",
            objective="配置车站信号机和进路",
            acceptance_wanted="offline_candidate",
            stations=["信号站"],
            tracks=["股道1", "股道2"],
            facts=[
                {"fact_id": "F1", "statement": "需要进站信号机", "source_type": "user_statement", "source": "test"},
            ],
            requested_capabilities=["railway.route_interlocking_edit"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_route_interlocking_edit" in action_ids


class TestAIComplexFormationScenario:
    """A19: AI handles complex formation scenarios."""

    def test_multi_engine_formation(self):
        """多机车编组需要 formation_write 能力."""
        req = RequirementNormalForm(
            request_id="test-multi-engine",
            objective="创建双机车牵引的混合编组列车",
            acceptance_wanted="offline_candidate",
            facts=[
                {"fact_id": "F1", "statement": "两台内燃机车重联", "source_type": "user_statement", "source": "test"},
                {"fact_id": "F2", "statement": "编组包含10辆货车", "source_type": "user_statement", "source": "test"},
            ],
            requested_capabilities=["railway.formation_write"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_formation_write" in action_ids
        # formation_write depends on operating_plan_write
        actions = {a["action_id"]: a for a in result["actions"]}
        assert "railway_operating_plan_write" in actions["railway_formation_write"]["depends_on"]

    def test_formation_with_timetable(self):
        """编组和时刻表需要组合编排."""
        req = RequirementNormalForm(
            request_id="test-formation-timetable",
            objective="创建编组并生成时刻表",
            acceptance_wanted="offline_candidate",
            stations=["编组站"],
            tracks=["到发线1"],
            facts=[
                {"fact_id": "F1", "statement": "每日开行3列", "source_type": "user_statement", "source": "test"},
            ],
            requested_capabilities=["railway.formation_write", "railway.operating_plan_write"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_formation_write" in action_ids
        assert "railway_operating_plan_write" in action_ids


class TestAINormalRunScenario:
    """A19: AI handles normal train run scenarios."""

    def test_station_run_candidate_preparation(self):
        """准备开行候选需要完整的工具链."""
        req = RequirementNormalForm(
            request_id="test-run-candidate",
            objective="准备车站开行候选并验证",
            acceptance_wanted="offline_candidate",
            stations=["开行站"],
            tracks=["正线", "到发线"],
            facts=[
                {"fact_id": "F1", "statement": "车站已具备接发车条件", "source_type": "user_statement", "source": "test"},
            ],
            requested_capabilities=["railway.station_run_candidate"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_station_run_candidate" in action_ids
        # station_run_candidate depends on operating_plan_write, route_interlocking_edit, formation_write
        actions = {a["action_id"]: a for a in result["actions"]}
        deps = actions["railway_station_run_candidate"]["depends_on"]
        assert "railway_operating_plan_write" in deps
        assert "railway_route_interlocking_edit" in deps
        assert "railway_formation_write" in deps

    def test_native_evidence_evaluation(self):
        """原生证据评估需要 native_evidence 能力."""
        req = RequirementNormalForm(
            request_id="test-native-evidence",
            objective="评估原生开行结果",
            acceptance_wanted="native_gui_save_reload",
            facts=[
                {"fact_id": "F1", "statement": "已有原生运行日志", "source_type": "tool_output", "source": "opentrack_run.log"},
            ],
            requested_capabilities=["railway.native_evidence"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_native_evidence" in action_ids


class TestAIFailureRecoveryScenario:
    """A19/A20: AI handles failure and recovery scenarios."""


class TestAIEndToEndPublishReachability:
    """A19/A20: AI can drive the real registry from a compiled plan to the
    fail-closed publication authorization gate without launching OpenTrack.

    This is the orchestration-reachability acceptance evidence for the
    toolbox model: the same natural-language request the agent normalizes
    compiles to a plan whose publishable action resolves a real reviewed
    writer through the live registry, and the bridge stops at the explicit
    authorization gate when no native write is authorized.
    """

    def test_real_registry_drives_station_plan_to_authorization_gate(self, tmp_path):
        from opentrack_ai.service import Service
        from opentrack_ai.registry import Registry
        from opentrack_ai.semantic.publication import publish

        service = Service(str(tmp_path))
        registry = Registry(service, profile="ai")
        req = RequirementNormalForm(
            request_id="e2e-reachability",
            objective="复刻一个单面通过站台并准备开行候选",
            acceptance_wanted="offline_candidate",
            stations=["示例站"],
            tracks=["1道"],
            facts=[
                {"fact_id": "F1", "statement": "单面通过站台", "source_type": "user_statement", "source": "user"},
            ],
            requested_capabilities=["railway.reality_station_plan", "railway.platform_reference_build"],
        )
        plan = compile_plan(CompilePlanRequest(requirement=req))
        compiled = CompiledPlan.model_validate(plan)
        action = next(
            row for row in plan["actions"] if row["action_id"] == "railway_platform_reference_build"
        )
        writer = action["inputs"]["implementation_tools"][0]
        assert writer == "opentrack_build_reference_platform_corridor"
        assert action["publication"] == "explicit_publish"
        # The writer must be registered and non-read-only for the bridge to be reachable.
        registered = registry._writer_tools[writer]
        assert not getattr(registered, "read_only", True)
        invoke = InvokeRailwayWriterRequest(
            expected_plan_id=plan["plan_id"],
            plan=compiled,
            action_id="railway_platform_reference_build",
            tool_name=writer,
            arguments={},
            allow_explicit_publish=False,
        )
        with pytest.raises(APIError) as excinfo:
            publish(invoke, registered_tools=registry._writer_tools, dispatch=registry.dispatch_writer)
        assert excinfo.value.code == "PUBLICATION_AUTHORIZATION_REQUIRED"
    def test_missing_station_layout_question(self):
        """缺少站场布局时生成分组问题."""
        req = RequirementNormalForm(
            request_id="test-missing-layout",
            objective="复刻一个车站",
            acceptance_wanted="offline_candidate",
            stations=["未知站"],
            missing_facts=[
                {"fact_id": "Q1", "question": "站场有几条股道？", "affects_design": True, "accepted_default": None},
                {"fact_id": "Q2", "question": "站台是岛式还是侧式？", "affects_design": True, "accepted_default": None},
                {"fact_id": "Q3", "question": "信号机类型是什么？", "affects_design": False, "accepted_default": "色灯信号机"},
            ],
            facts=[
                {"fact_id": "F1", "statement": "车站存在", "source_type": "user_statement", "source": "test"},
            ],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        # Only affects_design=True facts generate grouped questions
        assert len(result["grouped_questions"]) == 2
        questions = " ".join(result["grouped_questions"])
        assert "股道" in questions
        assert "站台" in questions

    def test_unsupported_geometry_explicit(self):
        """不支持的几何结构被明确标记."""
        req = RequirementNormalForm(
            request_id="test-unsupported",
            objective="复刻带复式交分道岔的车站",
            acceptance_wanted="offline_candidate",
            stations=["复杂站"],
            unsupported_requirements=["复式交分道岔", "交叉渡线"],
            facts=[
                {"fact_id": "F1", "statement": "车站有复式交分道岔", "source_type": "provided_document", "source": "station.pdf"},
            ],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        assert len(result["unsupported"]) == 2
        assert "复式交分道岔" in result["unsupported"]
        assert "交叉渡线" in result["unsupported"]

    def test_mixed_supported_unsupported(self):
        """混合支持和不支持的需求."""
        req = RequirementNormalForm(
            request_id="test-mixed",
            objective="复刻车站：站台和信号支持，复式交分不支持",
            acceptance_wanted="offline_candidate",
            stations=["混合站"],
            unsupported_requirements=["复式交分道岔"],
            facts=[
                {"fact_id": "F1", "statement": "车站有2条股道", "source_type": "user_statement", "source": "test"},
            ],
            requested_capabilities=["railway.reality_station_plan"],
        )
        result = compile_plan(CompilePlanRequest(requirement=req))
        # Supported capabilities are planned
        action_ids = [a["action_id"] for a in result["actions"]]
        assert "railway_reality_station_plan" in action_ids
        # Unsupported requirements are flagged
        assert "复式交分道岔" in result["unsupported"]

    def test_stage1_exchange_presentation_and_pathfinding_queries(self):
        """阶段1新增能力（外部格式交换、工作表展示、自动搜路）中英文查询与推理."""
        assert any(
            r["capability_id"] == "railway.external_data_exchange"
            for r in query(query="falko")
        )
        assert any(
            r["capability_id"] == "railway.worksheet_presentation"
            for r in query(query="图表")
        )
        assert any(
            r["capability_id"] == "railway.route_interlocking_edit"
            for r in query(query="自动搜路")
        )
        req = RequirementNormalForm(
            request_id="test-stage1-infer",
            objective="导入Falko时刻表并自动搜路后配置图表与页面排版",
            acceptance_wanted="offline_candidate",
            stations=["中心站"],
        )
        plan = compile_plan(CompilePlanRequest(requirement=req))
        cap_ids = {action["capability_id"] for action in plan["actions"]}
        assert {
            "railway.external_data_exchange",
            "railway.route_interlocking_edit",
            "railway.worksheet_presentation",
        } <= cap_ids
