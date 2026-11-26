"""AI behavior evaluation tests; verify AI orchestration decisions."""

import pytest

from opentrack_ai.semantic.capabilities import query, BY_ID
from opentrack_ai.semantic.compiler import compile_plan
from opentrack_ai.semantic.models import CompilePlanRequest, RequirementNormalForm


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
