# AI workflow template kit

This directory contains JSON contracts for AI-selected, multi-step OpenTrack
work. They describe what the agent must obtain, preserve, compose and verify.
OpenTrack remains the railway solver.

## Templates

| Template | Purpose |
|---|---|
| `ai-task-brief.template.json` | Bind the objective, task refs, sources, uncertainties, preservation rules and acceptance target |
| `station-scope-envelope.template.json` | Declare the station objects included, excluded, unresolved or unsupported |
| `formation.template.json` | Bind ordered multi-engine and multi-trailer members, measures, references and checks |
| `operation-chain.template.json` | Bind formations, station visits, day offsets, connections and native acceptance |
| `ai-composition-plan.template.json` | Bind the AI-selected sequence to one hash-bound compiled plan |
| `outcome-matrix.template.json` | Keep each assertion status and evidence layer separate |
| `preservation-rollback.template.json` | Freeze hashes, affected scope, journal and recovery before writes |

The supplementary `route-path-itinerary.bundle.template.json` binds supported
Route, Path and Itinerary identities. The `examples` directory holds a simple
yard throat, one end-to-end station-run chain and an expected non-contiguous
platform rejection.

## Use

1. Read `SKILL.md` and the relevant reference documents.
2. Copy a template and replace every `REPLACE_...` token with actual evidence.
3. Keep task references in the `AI-A01` through `AI-A28` namespace.
4. Resolve source, native object, capability, action and writer references
   against the selected project and live tool registry.
5. Validate the copied object before drafting a plan or selecting a writer.
6. Keep `not_run` for every observation that was not performed.

`template_not_validated` describes the supplied shape. It never means that a
copied object is ready to publish. `ready_for_native_write` must come from an
actual inspection and validation result.

## Boundaries

These templates contain no route-search algorithm, train dynamics, interlocking
solver, timetable optimiser or physical-coupling simulation. They may name
evidence and tool-family outputs, but the concrete implementation remains in
the reviewed `opentrack_*` tools and original OpenTrack.

The following are always invalid claims without corresponding evidence:

- drawing proximity proving connectivity;
- a planned Join or Split proving physical coupling;
- proxy vehicle physics proving calibrated dynamics;
- static resource closure proving deadlock freedom;
- a file publication proving native load, GUI Save or train movement;
- project-wide atomicity for a sequence of file replacements.

Native load, GUI Save, true reload, Inspector values, signal and lamp display,
zero-speed stop, departure, downstream arrival and complex-formation movement
remain `not_run` until the final native acceptance phase.

## End-to-end chain

The intended composition is:

1. normalize source and intent;
2. inspect project and native identities;
3. validate station scope, topology, platforms, signals and Routes;
4. compile a hash-bound toolbox plan;
5. publish one reviewed action at a time;
6. read back each artifact and prepare the operating candidate;
7. aggregate each assertion in the outcome matrix;
8. run the fixed native acceptance scenario last.

Failures stop dependent actions. Independent partial artifacts remain useful
only when their own scope and evidence are recorded.
