"""Python client, compound-throat macros, and cold-read verifier for OpenTrack 1.7 Runtime Bridge."""
from .client import (
    ALLOWLISTED_OPS,
    BridgeError,
    RuntimeBridgeClient,
    RuntimeBridgeSession,
    Win32NamedPipeTransport,
)
from .throat_macros import (
    ThroatBuildResult,
    build_diamond_crossing,
    build_double_slip_switch,
    build_ladder_track,
    build_scissors_crossover,
    build_single_slip_switch,
    verify_snapshot_invariants,
)
from .cold_verify import ColdVerifyReport, cold_read_opentrack_archive, verify_saved_archive_against_snapshot

__all__ = [
    "ALLOWLISTED_OPS",
    "BridgeError",
    "ColdVerifyReport",
    "RuntimeBridgeClient",
    "RuntimeBridgeSession",
    "ThroatBuildResult",
    "Win32NamedPipeTransport",
    "build_diamond_crossing",
    "build_double_slip_switch",
    "build_ladder_track",
    "build_scissors_crossover",
    "build_single_slip_switch",
    "cold_read_opentrack_archive",
    "verify_saved_archive_against_snapshot",
    "verify_snapshot_invariants",
]
