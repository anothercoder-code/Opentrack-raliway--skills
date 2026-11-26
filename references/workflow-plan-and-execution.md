# Workflow plans and controlled execution

A Plan IR is a dependency DAG, not a prose checklist. Each action binds typed
inputs, an actual source snapshot, the selected capability and the exact
discovered implementation tool or family. It also declares expected outputs,
side effects, rollback boundary and the assertions it contributes to.

## Plan requirements

```yaml
plan_id: <stable id>
requirement_sha256: <normal-form digest>
source_project: {path: <path>, member_sha256: {}}
mode: inspect | plan | preview | stage | publish
actions:
  - id: <dependency-safe id>
    capability_id: <semantic capability>
    tool: <discovered MCP tool>
    inputs: {}
    prerequisites: []
    expected_outputs: []
    side_effect: none | create | replace
    target_scope: []
    verification_assertions: []
journal: []
rollback:
  strategy: <fresh_target | reviewed_patch_journal | not_applicable>
```

## Execution boundary

Planning, inspection and verification default to no mutation. Preview may
create only isolated temporary artifacts. Publication requires a fresh explicit
target, reviewed plan digest, unchanged source hashes and the selected tool's
actual publishing contract. Existing-project patches preserve paths and require
a reviewed before/after journal.

For a compiled plan, call `opentrack_publish_railway_plan` separately for each
dependency-ready action. The call names exactly one writer declared by that
action, sends arguments valid for that writer's original Pydantic model, and
sets `allow_explicit_publish=true` only after publication is authorized. When a
writer exposes `preview_only`, the gateway forces it to `false`. It accepts a
receipt only when the commit is confirmed or an atomic no-replace copy is saved
while the source stays unchanged. A request contains no nested action list, no
arbitrary tool name, no shell and no continuation token. Check every receipt
before invoking its dependants.

When executing or previewing a multi-step compiled plan through
`opentrack_preview_railway_plan` or `opentrack_execute_railway_plan`, query
live hidden-writer input schemas first via
`opentrack_get_railway_capabilities(include_tool_schemas=true, tool_names=[...])`
and pass per-action tool selection and arguments in `step_inputs` keyed by
`action_id`. Passing `step_inputs` preserves the compiled `plan_id` hash while
selecting any tool listed in that action's `implementation_tools`. During
preview, non-read-only tools without a `preview_only` switch fail closed.
During execution, each `explicit_publish` step delegates to the same reviewed
publication gateway and records fresh-target rollback metadata
(`__delete_fresh_target__` or `__delete_fresh_target_directory__`) if a later
step fails.

`opentrack_apply_railway_plan` audits supplied step results. It is not a DAG
executor. Before the next bridge call, verify the previous receipt's action ID,
plan hash, target, saved or atomic-commit state and declared limitations. A
multi-action scenario therefore takes multiple bridge calls with the same
compiled plan, each selecting one dependency-ready action.

The direct low-level writer names stay visible in `all` and relevant diagnostic
profiles but are absent from `ai`. The AI gateway internally reaches only the
fixed reviewed-writer allowlist. Registration in that list does not establish
that the writer can satisfy every railway requirement. Check the compiled
action's prerequisites and unsupported results.

Reuse the established publication, reviewed-application and native-writer
guards. Do not import backend internals, run arbitrary shell, bypass
`LEGACY_GEOMETRY_DISABLED`, or reinterpret a blocked tool as available.

After every action, re-read the produced bytes or native candidate and record
the actual hash. On failure, stop dependent actions, retain the original and
write the concrete error. A retry must address the cause and verify the source
snapshot again. Never resume from a speculative receipt.

## Native boundary

Opening the original application, loading the actual project, GUI Save,
unloading and true reload, Inspector checks, live train movement and station
observations are separate actions. Keep them in the final native acceptance
phase unless the user requests a bounded native task sooner. This Skill does
not launch OpenTrack as an implicit consequence of planning.
