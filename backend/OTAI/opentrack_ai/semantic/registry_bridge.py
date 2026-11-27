"""Bind the semantic publication gateway to the current Registry instance."""

from __future__ import annotations

from contextvars import ContextVar
from typing import Any

from ..errors import APIError
from ..legacy_geometry_guard import BLOCKED_TOOLS
from .capabilities import CAPABILITIES
from .models import ExecutePlanRequest, InvokeRailwayWriterRequest, PreviewPlanRequest
from .orchestrator import execute_plan, preview_plan
from .publication import (
    REVIEWED_READERS,
    REVIEWED_WRITERS,
    publish as _publish_gateway,
)


_REGISTRY: ContextVar[Any | None] = ContextVar(
    "opentrack_semantic_registry",
    default=None,
)


def bind(registry):
    _REGISTRY.set(registry)


def publish_request(args: InvokeRailwayWriterRequest):
    registry = _REGISTRY.get()
    if registry is None:
        raise RuntimeError("Semantic publication gateway is not bound to a Registry.")
    return _publish_gateway(
        args,
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch_writer,
    )


def publish(args: InvokeRailwayWriterRequest):
    return publish_request(args)


def describe_tools(tool_names: list[str] | tuple[str, ...]) -> tuple[dict[str, Any], list[dict[str, str]]]:
    """Return live Pydantic JSON schemas for allowed capability tools."""
    registry = _REGISTRY.get()
    if registry is None:
        raise APIError(
            "REGISTRY_NOT_BOUND",
            "Tool schema discovery requires a bound Registry instance.",
        )
    allowed_catalog_tools = {
        name
        for capability in CAPABILITIES
        for name in capability.implementation_tools
    }
    schemas: dict[str, Any] = {}
    unavailable: list[dict[str, str]] = []
    seen: set[str] = set()
    for name in tool_names:
        if name in seen:
            continue
        seen.add(name)
        if name in BLOCKED_TOOLS:
            unavailable.append({"tool": name, "reason": "blocked_legacy_tool"})
            continue
        if name not in allowed_catalog_tools:
            unavailable.append({"tool": name, "reason": "not_in_capability_catalog"})
            continue
        tool = registry._writer_tools.get(name)
        if tool is None:
            unavailable.append({"tool": name, "reason": "not_registered"})
            continue
        schemas[name] = {
            "name": tool.name,
            "description": tool.description,
            "inputSchema": tool.model.model_json_schema(),
            "read_only": bool(getattr(tool, "read_only", True)),
            "reviewed_writer": tool.name in REVIEWED_WRITERS,
            "reviewed_reader": tool.name in REVIEWED_READERS,
            "directly_callable_in_ai_profile": tool.name in registry.tools,
            "callable_via_inspect_railway": (
                tool.name in REVIEWED_READERS and tool.name not in registry.tools
            ),
        }
    return schemas, unavailable


def run_inspectors(inspector_calls) -> list[dict[str, Any]]:
    """Dispatch reviewed standalone read-only inspectors inside the ai profile."""
    registry = _REGISTRY.get()
    if registry is None:
        raise APIError(
            "REGISTRY_NOT_BOUND",
            "Read-only inspector dispatch requires a bound Registry instance.",
        )
    allowed_readers = set(REVIEWED_READERS) | {
        name
        for name, tool in registry.tools.items()
        if getattr(tool, "read_only", False) and name != "opentrack_inspect_railway"
    }
    outputs: list[dict[str, Any]] = []
    for call in inspector_calls:
        name = call.tool_name
        if name in BLOCKED_TOOLS:
            raise APIError(
                "INSPECTOR_TOOL_BLOCKED",
                "Quarantined legacy tools cannot be called via opentrack_inspect_railway.",
                {"tool": name},
            )
        if name not in allowed_readers:
            raise APIError(
                "INSPECTOR_TOOL_REFUSED",
                "The selected tool is not in the reviewed read-only inspector allowlist.",
                {"tool": name},
            )
        tool = registry._writer_tools.get(name)
        if tool is None or not getattr(tool, "read_only", False):
            raise APIError(
                "INSPECTOR_TOOL_REFUSED",
                "Only registered read-only tools can be called via opentrack_inspect_railway.",
                {"tool": name},
            )
        result = registry.dispatch_reader(name, dict(call.arguments))
        outputs.append(
            {
                "tool": name,
                "read_only": True,
                "result": result,
            }
        )
    return outputs


def preview(args: PreviewPlanRequest):
    registry = _REGISTRY.get()
    if registry is None:
        raise RuntimeError("Semantic orchestrator is not bound to a Registry.")
    return preview_plan(
        args.plan,
        expected_plan_id=args.expected_plan_id,
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch_writer,
        step_inputs=args.step_inputs,
    )


def execute(args: ExecutePlanRequest):
    registry = _REGISTRY.get()
    if registry is None:
        raise RuntimeError("Semantic orchestrator is not bound to a Registry.")
    return execute_plan(
        args.plan,
        expected_plan_id=args.expected_plan_id,
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch_writer,
        allow_explicit_publish=args.allow_explicit_publish,
        step_inputs=args.step_inputs,
    )

