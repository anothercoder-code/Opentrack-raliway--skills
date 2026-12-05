# Opentrack-raliway--skills

> **Skill**: `opentrack-assistant` · **Version**: `0.34.0-zeroaccept1-v5` (`maintained`) · **Date**: `2026-12-05` · **Python**: `3.13.x`

原版 OpenTrack 是铁路仿真求解器。本 Skill 是面向 AI 的工具箱和编排契约，帮助 AI 检查工程、选择可复用工具、编译依赖计划、发布有边界的候选并评价各层证据。

The original OpenTrack application remains the railway solver. This Skill is the AI-facing toolkit and orchestration contract for inspecting projects, selecting reusable tools, compiling dependency plans, publishing bounded candidates, and evaluating evidence.

**使用铁路业务功能前，必须持有覆盖使用者、设备及用途的有效、合法的原版 OpenTrack 完整软件授权，并获得当前任务和数据的使用授权。** 本仓库不包含 OpenTrack 商业软件、运行库、用户工程、私人模板或许可证材料。授权确认方法见[软件授权说明](references/software-authorization.md)。

**Before using railway functions, you must hold a valid, legal full licence for the original OpenTrack software covering the user, device, and intended purpose, and have authorization for the specific task and data.** This repository does not include the commercial OpenTrack application, runtime libraries, user projects, private templates, or licence materials. See [software authorization](references/software-authorization.md) for the confirmation process.

## 当前版本亮点 / Release Highlights (`0.34.0-zeroaccept1-v5`)

| 指标 / Metric | 当前值 / Current |
|---|---|
| Skill 名称 / Skill name | `opentrack-assistant` |
| 配套协议版本 / Paired protocol | `0.34.0-zeroaccept1-v5` (`2026-12-05`) |
| 工具入口 / Registered tools | `ai` **119** · `generation` **256** · `all` **383** · `simulation-evidence` **5** |
| 语义能力 / Semantic capabilities | **27**（含 5 项 `railway.live_*` 原版交互能力） |
| 受控发布白名单 / Reviewed gateway | **148** reviewed writers · **82** reviewed readers |
| 原版运行时桥 / Native runtime bridge | **120 / 120** 白名单操作 + 暂停信号灯色截帧（25 个 `ai` 直连工具） |
| 原版 GUI 对齐台账 / Native GUI ledger | **110 项**：**98 已验收**（89.1%）、**9 部分验收**、**3 条件待核** |
| 离线回归测试 / Offline regression | **1,711 passed**, 9 skipped, 0 failed（含 4/4 原版隐藏窗口冒烟回执） |

- 将发行 Skill 正式统一命名为 `opentrack-assistant`，并将协议版本从 `0.33.1-zeroaccept1-v4` 升级至 `0.34.0-zeroaccept1-v5`。
- 新增 5 项 `railway.live_*` 语义能力与 25 个 `ai` 直连原版交互工具，完整覆盖全部 120 项白名单桥接操作（仿真调度/断点/手动控信号道岔轨段/占用表/灯色截帧、活文档与偏好会话、工作表交互与剪贴板/导出、运行图/时刻表/OTT 延误面板、合作端与 OPN 诊断）。
- 修复 `Save` 基类校验器命名覆盖导致的 `CopySavedTrackSubgraph` Schema 缺失与警告，并按 `.gitattributes` 统一跨平台 LF 换行符与原始夹具保护。

- Renamed the maintained Skill distribution to `opentrack-assistant` and bumped the paired backend protocol from `0.33.1-zeroaccept1-v4` to `0.34.0-zeroaccept1-v5`.
- Added 5 `railway.live_*` semantic capabilities and 25 direct `ai`-profile live GUI tools covering all 120/120 allowlisted Windows runtime-bridge operations plus paused signal-lamp capture (simulation dispatch, live document/preferences sessions, interactive worksheet operations, corridor/timetable/OTT panels, and partner/OPN diagnostics).
- Fixed `CopySavedTrackSubgraph` JSON-schema field shadowing on `Save`, normalized line endings to LF across source/docs per `.gitattributes`, and protected the verbatim AePlan `.plist` fixture.

## 可以做什么 / Capabilities

查看[能力范围与证据](references/capability-scope.md)，按存档编辑、原版建图与搜路、原版仿真和 SOAP/OTD 联调选择入口。该页记录五种咽喉模板、南京南站双向 56 趟和菱形交叉对照的已验收范围，以及受测安装的 OTD 专项授权阻塞。

See [capability scope and evidence](references/capability-scope.md) to choose between archive editing, native geometry and route discovery, simulation, and live SOAP/OTD. The reference records the five throat templates, the 56-run Nanjing South example, the crossing counterfactual, and the tested installation's OTD authorization blocker.

- 按已提供接口检查和处理线路拓扑、进路、车辆、时刻表及相关原生数据。
- 用语义能力目录把需求整理为有依赖、输入哈希和证据边界的执行计划。
- 在各自输入合同范围内使用工程初始化、数据生成及文件发布工具；结合原版软件验证工程。
- 通过 5 项 `railway.live_*` 能力与 25 个 `ai` 直连原版交互工具（需显式 `allow_native_launch=true`），在已授权 Windows 原版 OpenTrack 1.7 上执行仿真单步/断点/手动控图、文档会话与保存/回退、工作表交互、运行图/时刻表及 OPN 附件导出等 120 项白名单操作。
- 支持 RailML 1.00 / 2.2 以及 InfraAtlas、Treno、trafIT、ProTim/PIF、AePlan、ETC、OTML、Netvisio、RTSE/OTD、BVConsulting、GModel、SIMON、MVP、Transrapid 等多格式数据交换。
- 在实际轨迹和对应原生接口可用的条件下，协助生成软件内的列车运行图及导出结果。
- 直接操作可用工具；需要用户协助时，按用户意愿提供分步指导。
- 通过多个通用工具族的依赖有序调用完成复杂任务，而不要求为每个原版函数制作一一对应的求解器。

- Inspect and process infrastructure topology, routes, rolling stock, timetables, and related native data through the provided interfaces.
- Turn a railway requirement into a dependency-ordered plan through the semantic capability catalog.
- Use project initialization, data generation, and file publication tools within their respective input contracts; validate projects with the original application.
- Run 120 allowlisted live OpenTrack 1.7 GUI-parity operations (plus paused signal-lamp capture) through 5 `railway.live_*` capabilities and 25 direct `ai`-profile tools with explicit `allow_native_launch=true` on authorized Windows installations.
- Exchange bounded RailML 1.00 / 2.2 and specialized formats (InfraAtlas, Treno, trafIT, ProTim/PIF, AePlan, ETC, OTML, Netvisio, RTSE/OTD, BVConsulting, GModel, SIMON, MVP, and Transrapid) within their verified scopes.
- Assist with producing and exporting train diagrams in the software when actual trajectories and the relevant native interfaces are available.
- Operate available tools directly; when user assistance is needed, provide step-by-step guidance according to the user's preference.
- Complete complex work by composing general tool families in dependency order instead of requiring a one-to-one solver for every original function.

三站示例、复杂站场和多线交汇网格是示例，不是所有工程必须采用的布局。各操作的可用性取决于接口、输入资源、授权及运行环境；详见[操作范围](references/operation-scope.md)。

The three-station example, complex yards, and multi-line junction grids are examples, not required layouts for every project. Availability depends on the interface, input resources, authorization, and runtime environment; see [operation scope](references/operation-scope.md).

## 安装与使用 / Installation and usage

需要 Python **3.13.x**。开发 checkout 可以使用目录名 `railnet-studio-advanced-hakimi`，但 Skill 声明名和安装目录都是 **`opentrack-assistant`**。Windows PowerShell 示例：

Python **3.13.x** is required. The development checkout may use the directory name `railnet-studio-advanced-hakimi`, but both the declared Skill name and installed directory are **`opentrack-assistant`**. Example for Windows PowerShell:

```powershell
git clone https://github.com/anothercoder-code/Opentrack-raliway--skills.git railnet-studio-advanced-hakimi
cd railnet-studio-advanced-hakimi
py -3.13 -m venv .venv
.\.venv\Scripts\python.exe -m pip install -r backend/OTAI/requirements.txt
```

将下例中的 `D:/RailWork` 替换为实际的数据根目录。以下命令只做工具发现和能力查询。

Replace `D:/RailWork` below with the actual data root. These commands discover tools and query capabilities without reading a native project:

```powershell
.\.venv\Scripts\python.exe -X utf8 -B scripts/ot.py --root D:/RailWork tools
.\.venv\Scripts\python.exe -X utf8 -B scripts/ot.py --root D:/RailWork call opentrack_capabilities --json '{}'
.\.venv\Scripts\python.exe -X utf8 -B scripts/ot.py --root D:/RailWork --profile ai tools
```

`--root` 或 `OTAI_DATA_ROOT` 指向实际数据根；`OTAI_ROOT` 如需设置，则指向包含 `OTAI/server.py` 的配套后端父目录。详细步骤见[本地安装](references/local-installation.md)。

`--root` or `OTAI_DATA_ROOT` identifies the actual data root. If set, `OTAI_ROOT` identifies the paired backend's parent directory containing `OTAI/server.py`. See [local installation](references/local-installation.md) for details.

Use the `ai` profile as the compact semantic entry point. Compile the request,
inspect any hidden reviewed writer's live Pydantic input schema through
`opentrack_get_railway_capabilities` (`include_tool_schemas=true`), preview or
execute the dependency DAG with `opentrack_preview_railway_plan` /
`opentrack_execute_railway_plan` (`step_inputs`), or call
`opentrack_publish_railway_plan` once per hash-bound action and reviewed
writer. The gateway enforces the reviewed writer allowlist and each writer's original
Pydantic schema, forces its supported preview switch to publication and accepts
only a saved receipt with either a completed commit or a verified atomic
no-replace copy whose source stayed unchanged. The `ai` profile also exposes
selected stock operations with their own launch authorization. For diagnostics of
a named implementation tool, use `generation` or `all`.

Skill 的发现目录名必须与 frontmatter 的 `name: opentrack-assistant` 一致。安装、校验和回滚步骤见[本地安装](references/local-installation.md)；不要直接把带开发缓存的 checkout 当作发行安装。

The Skill discovery directory must match the frontmatter name
`opentrack-assistant`. See [local installation](references/local-installation.md)
for checksum verification, installation and rollback. Do not install the
development checkout with its caches.

AI 默认工作模式是先理解需求，再检查实际工程、选择语义能力、编译依赖计划、预览或暂存并逐项验证。详见 [需求正规形式](references/requirement-normal-form.md)、[能力组合](references/capability-and-composition-model.md) 和 [结果证据矩阵](references/outcome-verification.md)。

The AI workflow normalizes the requirement, inspects the actual project,
selects semantic capabilities, compiles a dependency plan, previews or stages,
then verifies each outcome. See [requirement normal form](references/requirement-normal-form.md),
[capability composition](references/capability-and-composition-model.md), and
[outcome verification](references/outcome-verification.md).

开始铁路业务前，按[授权流程](references/software-authorization.md)确认许可与适用范围。原版软件中新增的名称、文本、文件名及执行路径使用可打印英文 ASCII；现有模板中的查找名称应保持原样。

Before starting railway work, follow the [authorization process](references/software-authorization.md) to confirm the licence and its scope. Use printable English ASCII for new names, text, filenames, and execution paths in the original application; preserve existing template lookup names exactly.

## 使用边界与验收 / Scope and validation

工具列表中的登记项不代表都可执行，也不代表已形成可编排的任务路径。当前任务族使用 `supported`、`composed`、`partial`、`unreachable` 和 `requires_native_app` 描述。部分旧几何写入接口已封存；应使用实际支持的接口和输入合同，不绕过限制。新建发布器只接受新目标，修改现有工程时应保留其路径并核对写回结果。

Registration in the tool list does not establish a usable orchestration path. Current task families use `supported`, `composed`, `partial`, `unreachable`, and `requires_native_app`. Some legacy geometry-writing interfaces are quarantined; use the supported interfaces and their input contracts without bypassing those restrictions. Fresh-project publishers only accept new targets; when modifying an existing project, preserve its paths and verify written results.

当前工具快照有 27 项语义能力（含 5 项 `railway.live_*` 原版交互能力，覆盖全部 120/120 桥接白名单操作及信号灯截帧）和 119 个 `ai` 入口。原版操作台账共 110 项，其中 98 项已验收、9 项部分验收、3 项条件待核。技术状态和逐项证据分别见[工具箱快照](references/coverage/ai-toolbox-status.json)和[原版操作台账](references/coverage/gui-operation-parity-20261130.md)。历史 176 项清单继续作为来源库存。

The current toolbox snapshot records 27 semantic capabilities (including 5
`railway.live_*` live GUI capabilities covering all 120/120 allowlisted runtime
bridge operations plus paused signal-lamp capture) and 119 `ai` entry points.
The separate native GUI ledger records 98 accepted, 9 partly accepted, and 3
condition-dependent operations out of 110. See the [toolbox
snapshot](references/coverage/ai-toolbox-status.json), [native GUI ledger](references/coverage/gui-operation-parity-20261130.md),
and [task-family coverage](references/advanced-original-function-gaps.md).
The 176-item historical inventory remains source evidence.

- **运行环境与授权边界**：实时桥接操作仅支持 Windows 下的合法完整授权原版 x86 OpenTrack 1.7 及本地编译桥，须串行运行；暂停信号灯截帧要求原版窗口桌面可见且未被遮挡；涉及 OTD/RTSE 专项许可的功能（如 `#46` 仪器区域规则及 live SOAP/OTD 联控）必须持有原版专项授权，不提供任何绕过或破解。
- **建模与外部样例边界**：8 个旧版全工程几何写入器已按 `LEGACY_GEOMETRY_DISABLED` 封存，超出 5 种已审核咽喉模板的任意异形复合道岔由 `railway.unsupported_compound_turnout` 显式拒止；台账中剩余 9 项部分验收与 3 项条件待核（`#13–15`、`#46`、`#53`、`#71–74`、`#108–110`）受外部厂商真实生产原件或授权合作端（PSM / OpenPowerNet / PULS）限制。

- **Runtime and licence boundaries**: Live bridge workflows require an authorized full Windows x86 OpenTrack 1.7 installation and locally built bridge executed serially; paused signal-lamp capture requires visible, unobscured desktop windows; OTD/RTSE-gated features (such as `#46` instrument-area rules and live SOAP/OTD control) require the corresponding vendor licence and no bypass is provided.
- **Modelling and external-sample boundaries**: Eight legacy whole-project writers remain quarantined under `LEGACY_GEOMETRY_DISABLED`, and arbitrary compound turnouts outside the five reviewed templates are rejected via `railway.unsupported_compound_turnout`; the remaining 9 partial and 3 conditional ledger items (`#13–15`, `#46`, `#53`, `#71–74`, `#108–110`) depend on external vendor production originals or licensed partner systems (PSM, OpenPowerNet, PULS).

预览、文件发布、原版加载、原版保存、真正重载、仿真运行和原生运行图导出是不同的验收步骤。历史示例只能证明对应案例，不能替代当前工程的验证；具体证据要求见[验收层次](references/acceptance-levels.md)。

Preview, file publication, native loading, native saving, true reloading, simulation, and native train diagram export are separate validation steps. Historical examples only establish results for those cases and do not replace validation of the current project; see [validation levels](references/acceptance-levels.md).

## 目录 / Directory

- [SKILL.md](SKILL.md)：Skill 入口、工作方式和关键约束。
- [references/](references/)：操作合同、授权和验收说明。
- [scripts/](scripts/)：CLI 与专项工作流入口。
- [backend/OTAI/](backend/OTAI/)：配套后端和依赖清单。
- [assets/](assets/)：示例数据及辅助资源。
- [native-inspector-guard/](native-inspector-guard/)：可选 Inspector 组件源码；先用 `build.cmd` 生成二进制，再运行离线 `test.cmd`；不代表已通过原版验收。
- [native-runtime-bridge/](native-runtime-bridge/)：可选 Windows x86 白名单桥源码，覆盖全部 120 项原版 GUI 交互操作（咽喉建图、搜路、仿真控制、工作表/文档会话、运行图、时刻表、数据交换与暂停观测）。

- [SKILL.md](SKILL.md): Skill entry point, workflow, and key constraints.
- [references/](references/): Operation contracts, authorization, and validation guidance.
- [scripts/](scripts/): CLI and specialized workflow entry points.
- [backend/OTAI/](backend/OTAI/): Paired backend and dependency list.
- [assets/](assets/): Example data and supporting resources.
- [native-inspector-guard/](native-inspector-guard/): Source for the optional Inspector component; build with `build.cmd` before running offline `test.cmd`. Its inclusion does not establish native acceptance.
- [native-runtime-bridge/](native-runtime-bridge/): Source for the optional Windows x86 allowlisted bridge covering all 120 live native GUI operations (throats, route discovery, simulation dispatch, worksheet/document sessions, corridors, timetables, exchanges, and paused observation).

## 许可证 / Licence

本仓库的许可证见 [LICENSE](LICENSE)。原版 OpenTrack 软件授权需单独取得，不由本仓库授予。

See [LICENSE](LICENSE) for this repository's licence. A licence for the original OpenTrack software must be obtained separately and is not granted by this repository.
