"""A14: Multi-engine and multi-trailer formation tests."""

from __future__ import annotations

import hashlib
import os

import pytest

from opentrack_ai.current_archive.consist_workflow.core import generate_consist


def _sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


@pytest.fixture
def sample_blobs():
    # Test data from the full test suite's stock project fixture.
    # Use absolute path from the opentrack workspace root.
    workspace_root = "D:\\opentrack"
    base = os.path.join(
        workspace_root,
        ".pytest-temp-20261125-full",
        "test_complete_stock_project_pr0",
        "OTProjects",
        "StockDonor",
    )
    trains_path = os.path.join(base, "sample.trains")
    depot_path = os.path.join(base, "sample.depot")
    if not os.path.exists(trains_path) or not os.path.exists(depot_path):
        pytest.skip("Sample test data not available")
    with open(trains_path, "rb") as f:
        trains_blob = f.read()
    with open(depot_path, "rb") as f:
        depot_blob = f.read()
    return trains_blob, depot_blob


class TestMultiEngineFormation:
    """A14: generate_consist supports multiple engines."""

    def test_single_engine_baseline(self, sample_blobs):
        """Single-engine formation works as baseline."""
        trains_blob, depot_blob = sample_blobs
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "PassengerClone",
            "formation": [
                {"kind": "engine", "name": "Motor"},
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        output, receipt = generate_consist(trains_blob, depot_blob, spec)
        assert receipt["operation"] == "mixed_consist_clone"
        assert receipt["static_summary"]["engine_reference_count"] == 1
        assert receipt["static_summary"]["trailer_record_count"] == 0
        assert receipt["static_summary"]["train_name"] == "PassengerClone"

    def test_two_engine_formation(self, sample_blobs):
        """Two-engine formation is accepted."""
        trains_blob, depot_blob = sample_blobs
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "DoubleHeader",
            "formation": [
                {"kind": "engine", "name": "Motor"},
                {"kind": "engine", "name": "Motor"},
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        output, receipt = generate_consist(trains_blob, depot_blob, spec)
        assert receipt["operation"] == "mixed_consist_clone"
        assert receipt["static_summary"]["engine_reference_count"] == 2
        assert receipt["static_summary"]["trailer_record_count"] == 0
        assert receipt["static_summary"]["length_m"] > 0
        assert receipt["static_summary"]["cold_mass_t"] > 0

    def test_engine_trailer_mixed_formation(self, sample_blobs):
        """Mixed engine+trailer formation is accepted."""
        trains_blob, depot_blob = sample_blobs
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "MixedConsist",
            "formation": [
                {"kind": "engine", "name": "Motor"},
                {
                    "kind": "trailer",
                    "name": "Coach1",
                    "length_m": 25,
                    "mass_t": 40,
                    "rotating_mass_factor": 1.05,
                    "axles": 4,
                    "cw": 0.35,
                    "number_of_items": 1,
                    "maximum_speed_kmh": 160,
                    "power_loss_kw": 0.0,
                    "delta_load_power_loss_kw_per_t": 0.0,
                    "vehicle_marker": 17,
                    "vehicle_reserved": 0,
                    "trailer_reserved": 0,
                },
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        output, receipt = generate_consist(trains_blob, depot_blob, spec)
        assert receipt["operation"] == "mixed_consist_clone"
        assert receipt["static_summary"]["engine_reference_count"] == 1
        assert receipt["static_summary"]["trailer_record_count"] == 1
        # Total length = engine + trailer
        assert receipt["static_summary"]["length_m"] > 25

    def test_formation_preserves_template_model(self, sample_blobs):
        """Template model is preserved after formation change."""
        trains_blob, depot_blob = sample_blobs
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "PreservedModel",
            "formation": [
                {"kind": "engine", "name": "Motor"},
                {"kind": "engine", "name": "Motor"},
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        output, receipt = generate_consist(trains_blob, depot_blob, spec)
        assert receipt["template_nonformation_model_preserved"] is True
        assert receipt["non_target_graph_and_aliases_preserved"] is True
        assert receipt["depot_modified"] is False

    def test_formation_rejects_duplicate_trailer_name(self, sample_blobs):
        """Duplicate trailer names are rejected."""
        trains_blob, depot_blob = sample_blobs
        trailer = {
            "kind": "trailer",
            "name": "Coach1",
            "length_m": 25,
            "mass_t": 40,
            "rotating_mass_factor": 1.05,
            "axles": 4,
            "cw": 0.35,
            "number_of_items": 1,
            "maximum_speed_kmh": 160,
            "power_loss_kw": 0.0,
            "delta_load_power_loss_kw_per_t": 0.0,
            "vehicle_marker": 17,
            "vehicle_reserved": 0,
            "trailer_reserved": 0,
        }
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "DuplicateTrailer",
            "formation": [
                {"kind": "engine", "name": "Motor"},
                trailer,
                dict(trailer),  # duplicate name
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        with pytest.raises(ValueError, match="Duplicate Trailer name"):
            generate_consist(trains_blob, depot_blob, spec)

    def test_formation_rejects_unknown_engine(self, sample_blobs):
        """Unknown engine names are rejected."""
        trains_blob, depot_blob = sample_blobs
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "UnknownEngine",
            "formation": [
                {"kind": "engine", "name": "NonExistent"},
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        with pytest.raises(ValueError, match="Unknown Engine"):
            generate_consist(trains_blob, depot_blob, spec)

    def test_formation_requires_at_least_one_engine(self, sample_blobs):
        """Formation with zero engines is rejected."""
        trains_blob, depot_blob = sample_blobs
        spec = {
            "mode": "clone",
            "template_name": "Passenger",
            "output_name": "NoEngine",
            "formation": [
                {
                    "kind": "trailer",
                    "name": "Coach1",
                    "length_m": 25,
                    "mass_t": 40,
                    "rotating_mass_factor": 1.05,
                    "axles": 4,
                    "cw": 0.35,
                    "number_of_items": 1,
                    "maximum_speed_kmh": 160,
                    "power_loss_kw": 0.0,
                    "delta_load_power_loss_kw_per_t": 0.0,
                    "vehicle_marker": 17,
                    "vehicle_reserved": 0,
                    "trailer_reserved": 0,
                },
            ],
            "model_policy": "inherit_template",
            "accept_uncalibrated_inherited_model": True,
        }
        with pytest.raises(ValueError, match="At least one Engine required"):
            generate_consist(trains_blob, depot_blob, spec)
