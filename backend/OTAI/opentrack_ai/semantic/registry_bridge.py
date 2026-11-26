"""Bind the semantic publication gateway to the current Registry instance."""

from __future__ import annotations

from contextvars import ContextVar
from typing import Any

from .models import ExecutePlanRequest, InvokeRailwayWriterRequest, PreviewPlanRequest
from .orchestrator import execute_plan, preview_plan
from .publication import publish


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
    return publish(
        args,
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch_writer,
    )


def publish(args: InvokeRailwayWriterRequest):
    return publish_request(args)


def preview(args: PreviewPlanRequest):
    registry = _REGISTRY.get()
    if registry is None:
        raise RuntimeError("Semantic orchestrator is not bound to a Registry.")
    return preview_plan(
        args.plan,
        expected_plan_id=args.expected_plan_id,
        registered_tools=registry._writer_tools,
        dispatch=registry.dispatch_writer,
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
    )

