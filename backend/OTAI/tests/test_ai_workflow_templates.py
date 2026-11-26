"""AI workflow template validation; documentation vs resolved mode."""

import json
from pathlib import Path

import pytest

from opentrack_ai.semantic.templates import validate_templates


TEMPLATES_DIR = Path(__file__).resolve().parents[3] / "assets" / "ai-templates"


def _load_templates():
    templates = {}
    for path in sorted(TEMPLATES_DIR.glob("*.json")):
        templates[path.name] = json.loads(path.read_text(encoding="utf-8"))
    return templates


def test_documentation_mode_accepts_placeholders():
    result = validate_templates(_load_templates(), require_resolved=False)
    assert result["ok"] is True
    assert result["counts"]["errors"] == 0
    assert result["counts"]["placeholders"] > 0
    assert result["resolved_bundle_required"] is False


def test_resolved_mode_rejects_placeholders():
    result = validate_templates(_load_templates(), require_resolved=True)
    assert result["ok"] is False
    assert result["counts"]["errors"] > 0
    codes = {issue["code"] for issue in result["issues"]}
    assert "TEMPLATE_PLACEHOLDERS" in codes


def test_formation_duplicate_position_rejected():
    templates = _load_templates()
    formation = templates["formation.template.json"]
    formation["ordered_members"][1]["position"] = 1
    result = validate_templates(templates, require_resolved=False)
    assert result["ok"] is False
    codes = {issue["code"] for issue in result["issues"]}
    assert "FORMATION_DUPLICATE_POSITION" in codes


def test_operation_chain_departure_before_arrival_rejected():
    templates = _load_templates()
    chain = templates["operation-chain.template.json"]
    chain["visits"][0]["arrival_s"] = 3600
    chain["visits"][0]["departure_s"] = 3540
    chain["visits"][0]["arrival_day_offset"] = 0
    chain["visits"][0]["departure_day_offset"] = 0
    result = validate_templates(templates, require_resolved=False)
    assert result["ok"] is False
    codes = {issue["code"] for issue in result["issues"]}
    assert "OPERATION_STOP_ORDER" in codes


def test_composition_cycle_rejected():
    templates = _load_templates()
    plan = templates["ai-composition-plan.template.json"]
    action_b = dict(plan["actions"][0])
    action_b["action_id"] = "action-b"
    plan["actions"].append(action_b)
    plan["actions"][0]["action_id"] = "action-a"
    plan["actions"][0]["depends_on"] = ["action-b"]
    plan["actions"][1]["depends_on"] = ["action-a"]
    result = validate_templates(templates, require_resolved=False)
    assert result["ok"] is False
    codes = {issue["code"] for issue in result["issues"]}
    assert "COMPOSITION_DAG_CYCLE" in codes


def test_composition_missing_dependency_rejected():
    templates = _load_templates()
    plan = templates["ai-composition-plan.template.json"]
    plan["actions"][0]["depends_on"] = ["nonexistent-action"]
    result = validate_templates(templates, require_resolved=False)
    assert result["ok"] is False
    codes = {issue["code"] for issue in result["issues"]}
    assert "COMPOSITION_MISSING_DEPENDENCY" in codes


def test_outcome_evidence_downgrade_rejected():
    templates = _load_templates()
    outcome = templates["outcome-matrix.template.json"]
    outcome["assertions"][0]["status"] = "verified"
    outcome["assertions"][0]["required_evidence"] = "native_simulation"
    outcome["assertions"][0]["evidence_level"] = "static"
    result = validate_templates(templates, require_resolved=False)
    assert result["ok"] is False
    codes = {issue["code"] for issue in result["issues"]}
    assert "OUTCOME_EVIDENCE_UPGRADE" in codes
