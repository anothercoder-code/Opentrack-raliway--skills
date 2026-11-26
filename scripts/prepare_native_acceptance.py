"""Prepare a centralized native acceptance checklist for A22-A25.

This script generates a structured checklist binding one selected candidate
project to the final original-OpenTrack acceptance observations. It never
launches OpenTrack or modifies any archive.
"""

from __future__ import annotations

import argparse
import json
from pathlib import Path


CHECKLIST_ITEMS = {
    "A22_load_gui_save_reload": {
        "task": "A22",
        "description": "由原版加载、GUI Save、重载并检查对象",
        "observations": [
            "gui_open",
            "object_inspector",
            "signal_and_lamp_display",
            "gui_save",
            "true_unload_reload",
        ],
        "evidence_level": "native_gui_observation",
        "required_tools": [
            "original OpenTrack application",
            "saved candidate project",
            "object inspector",
        ],
    },
    "A23_normal_stop_departure_arrival": {
        "task": "A23",
        "description": "验证正常停车、计划发车和下游到达",
        "observations": [
            "arrival_at_platform",
            "zero_speed_stop",
            "planned_departure",
            "downstream_arrival",
        ],
        "evidence_level": "native_simulation",
        "required_tools": [
            "original OpenTrack application",
            "saved candidate project",
            "simulation panel",
            "message log",
        ],
    },
    "A24_complex_formation_run": {
        "task": "A24",
        "description": "运行复杂编组候选",
        "observations": [
            "multi_engine_formation_loaded",
            "formation_run_completion",
            "course_completion",
        ],
        "evidence_level": "native_simulation",
        "required_tools": [
            "original OpenTrack application",
            "saved candidate project with multi-engine formation",
            "simulation panel",
        ],
    },
    "A25_physical_coupling_split": {
        "task": "A25",
        "description": "验证物理联挂、摘解和分列继续运行",
        "observations": [
            "physical_join_observed",
            "physical_split_observed",
            "post_split_continue_run",
            "brake_continuity_verified",
        ],
        "evidence_level": "native_simulation",
        "required_tools": [
            "original OpenTrack application",
            "saved candidate project with join/split scenario",
            "simulation panel",
            "traction output",
        ],
    },
}


def make_checklist(
    *,
    candidate_project: str,
    candidate_run_file: str,
    candidate_sha256: str,
    tasks: list[str] | None = None,
) -> dict:
    """Build a native acceptance checklist for the selected candidate."""
    selected = tasks or list(CHECKLIST_ITEMS.keys())
    observations = {}
    for key in selected:
        item = CHECKLIST_ITEMS[key]
        for obs in item["observations"]:
            observations[obs] = "not_run"

    return {
        "schema": "opentrack-native-acceptance-checklist/1",
        "candidate_project": candidate_project,
        "candidate_run_file": candidate_run_file,
        "candidate_sha256": candidate_sha256,
        "tasks": {key: CHECKLIST_ITEMS[key] for key in selected},
        "observations": observations,
        "outputs": {
            "native_messages": None,
            "timetable_export": None,
            "train_statistics": None,
            "run_diagram": None,
        },
        "result": "not_run",
        "rule": "Only actual observations of this candidate may change an observation from not_run.",
    }


def main():
    parser = argparse.ArgumentParser(
        description="Prepare a native acceptance checklist for A22-A25."
    )
    parser.add_argument(
        "--candidate-project",
        required=True,
        help="Path to the candidate project directory",
    )
    parser.add_argument(
        "--candidate-run-file",
        default="Candidate.run",
        help="Name of the candidate run file",
    )
    parser.add_argument(
        "--candidate-sha256",
        required=True,
        help="SHA-256 of the frozen candidate archive",
    )
    parser.add_argument(
        "--tasks",
        nargs="*",
        choices=list(CHECKLIST_ITEMS.keys()),
        default=None,
        help="Specific tasks to include (default: all)",
    )
    parser.add_argument(
        "--output",
        required=True,
        help="Output path for the checklist JSON",
    )
    args = parser.parse_args()

    checklist = make_checklist(
        candidate_project=args.candidate_project,
        candidate_run_file=args.candidate_run_file,
        candidate_sha256=args.candidate_sha256,
        tasks=args.tasks,
    )

    output_path = Path(args.output)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(
        json.dumps(checklist, indent=2, ensure_ascii=False) + "\n",
        encoding="utf-8",
    )
    print(f"Checklist written to {output_path}")
    print(f"Tasks: {list(checklist['tasks'].keys())}")
    print(f"Observations: {len(checklist['observations'])}")


if __name__ == "__main__":
    main()
