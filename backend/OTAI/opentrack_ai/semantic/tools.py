"""Public AI-facing semantic tools."""

from ..errors import APIError
from . import capabilities, compiler, orchestrator, outcomes, registry_bridge, templates
from .models import (
    ApplyPlanRequest,
    CompilePlanToolInput,
    ExecutePlanRequest,
    GetCapabilitiesToolInput,
    InspectRailwayRequest,
    InvokeRailwayWriterRequest,
    PreviewPlanRequest,
    ValidateAIWorkflowTemplatesRequest,
    VerifyOutcomesRequest,
)


def get_capabilities(args):
    matched = capabilities.query(
        args.query,
        args.objects,
        args.effects,
        args.include_unavailable,
        args.limit,
    )
    result = {
        "schema_version": 1,
        "capability_model": "railway intent -> semantic capability -> audited tool composition",
        "capabilities": matched,
        "dependency_order": capabilities.DEPENDENCY_ORDER,
        "important_limit": (
            "A capability groups audited tools; it does not assert arbitrary native parity."
        ),
    }
    if args.include_tool_schemas or args.tool_names:
        requested = list(args.tool_names) if args.tool_names else [
            tool_name
            for row in matched
            for tool_name in row["implementation_tools"]
        ]
        tool_schemas, unavailable = registry_bridge.describe_tools(requested)
        result["tool_schemas"] = tool_schemas
        if unavailable:
            result["unavailable_tools"] = unavailable
    return result


def compile_plan(args):
    try:
        return compiler.compile_plan(args)
    except ValueError as exc:
        raise APIError("RAILWAY_PLAN_INVALID", str(exc)) from exc


def inspect_railway(args):
    inspector_results = (
        registry_bridge.run_inspectors(args.inspector_calls)
        if args.inspector_calls
        else None
    )
    return compiler.inspect(args, inspector_results=inspector_results)


def apply_plan(args):
    try:
        return outcomes.audit(args)
    except ValueError as exc:
        raise APIError("RAILWAY_PLAN_MISMATCH", str(exc)) from exc


def verify_outcomes(args):
    return outcomes.verify(args)


def validate_ai_workflow_templates(args):
    return templates.validate_request(args)


def publish_plan(args):
    return registry_bridge.publish(args)


def preview_plan(args):
    return registry_bridge.preview(args)


def execute_plan(args):
    return registry_bridge.execute(args)


def tool_definitions(registry=None):
    shared = []
    if registry is not None:
        shared.append(
            (
                "opentrack_publish_railway_plan",
                "Execute one writer named by one hash-bound plan action. The tool must be in the fixed reviewed-writer allowlist and the writer's original schema. Explicit requires authorization. Refuse quarantined tools, overwrite elevators and missing saved-commit receipts. This is a controlled composition gateway, not a second archive implementation.",
                InvokeRailwayWriterRequest,
                publish_plan,
                False,
                False,
            )
        )
        shared.append(
            (
                "opentrack_preview_railway_plan",
                "Execute a hash-bound plan in preview mode. Each step is dispatched with preview_only=True so no native archive is written. Returns per-step receipts and a composite preview receipt. Never launches OpenTrack.",
                PreviewPlanRequest,
                preview_plan,
                False,
                False,
            )
        )
        shared.append(
            (
                "opentrack_execute_railway_plan",
                "Execute a hash-bound plan atomically in topological order. Steps are dispatched to reviewed writers; if any step fails, previously completed steps are rolled back in reverse order when a rollback action is available. Returns a composite receipt with per-step results and rollback details. Explicit publication steps require allow_explicit_publish=true. Never launches OpenTrack.",
                ExecutePlanRequest,
                execute_plan,
                False,
                False,
            )
        )
    return shared + [
        (
            "opentrack_get_railway_capabilities",
            "Query railway semantic capabilities by object, effect or text. Each result declares dependencies, audited implementation tools and evidence limits. Set include_tool_schemas=true or pass tool_names to inspect the live Pydantic input schemas of matched or hidden reviewed writers and read-only inspectors before composing calls.",
            GetCapabilitiesToolInput,
            get_capabilities,
        ),
        (
            "opentrack_compile_railway_plan",
            "Compile a normalized railway requirement into a hash-bound capability dependency plan and an assertion matrix. Planning only; it never writes an archive, imports arbitrary code or launches OpenTrack.",
            CompilePlanToolInput,
            compile_plan,
        ),
        (
            "opentrack_inspect_railway",
            "Organize supplied source facts and tool outputs into observations, optionally invoke reviewed standalone read-only inspectors/analyzers via inspector_calls, group unresolved design questions and suggest existing capabilities. Read-only; no topology is inferred from drawing proximity.",
            InspectRailwayRequest,
            inspect_railway,
        ),
        (
            "opentrack_apply_railway_plan",
            "Audit a hash-bound plan against results from explicitly selected reviewed tools. This tool does not dispatch nested tools or write files; publishing remains with audited implementation tools.",
            ApplyPlanRequest,
            apply_plan,
        ),
        (
            "opentrack_verify_railway_outcomes",
            "Evaluate each plan assertion as verified, not_run, unsupported or failed, preserving evidence-level separation. Static and fresh-reload evidence cannot establish native GUI or simulation claims.",
            VerifyOutcomesRequest,
            verify_outcomes,
        ),
        (
            "opentrack_validate_ai_workflow_templates",
            "Validate AI workflow templates for task briefs, formations, operation chains, composition plans, outcome matrices and rollback contracts. Documentation mode returns placeholder locations; require_resolved=true rejects unresolved values. Side-effect free; never launches OpenTrack.",
            ValidateAIWorkflowTemplatesRequest,
            validate_ai_workflow_templates,
        ),
    ]

