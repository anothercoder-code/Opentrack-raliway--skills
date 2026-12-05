# Saved-data information exchange and connection records

Discover the current edition/profile schemas; the historical 33-tool profile count is not the present registry size. This selected text/record tool group accepts inline structured inputs without reading or changing a native archive. The handlers do not launch an executable or control a desktop. That function boundary does not prohibit a separately authorized local agent or original-software workflow.

## Original timetable text

`opentrack_decode_timetable_text` accepts `content` and optional
`preserve_source`. Pass its `document` to `opentrack_encode_timetable_text`.
Edit typed row fields between these calls. Current 1.7 uses 16/8 TSV columns;
legacy 1.6 uses 14/7. An unchanged document preserves source bytes, including BOM,
comments and CRLF. Edits/format changes use canonical compatible columns and
report losses. ASCII fields, byte/row/buffer limits and unknown fields are
validated. This is not a native saved Timetable or RailML import.

## Z/V curves

`opentrack_parse_engine_curve_text` accepts `content`, returns a typed `diagram`
and ordered source rows. `opentrack_render_engine_curve_text` accepts `diagram`,
optional `engine_name` and `diagram_index`. Original atoi quirks, next-row H flag,
force-sign split and first-speed-wins ordering are explicit; inspect every loss
warning. Do not infer a complete Engine, native exporter comment byte identity,
traction feasibility or native saved diagram verification from these operations.

## Connection/turnround JSON records

1. Construct the schema's explicit state with rows, courses, formations, categories.
2. Call `opentrack_inspect_connection_records` to validate and obtain `version`.
3. Pass that same `state` and `expected_version` plus commands to
   `opentrack_apply_connection_records`. Review all `diff` and `actions`, not only
   the bounded preview. Retain the returned state/version/undo token.
4. In the **same running stdio/HTTP service**, use
   `opentrack_undo_connection_records` with that exact resulting state/version.
   Tokens are single-use and kept only in server memory. A restarted server or a
   separate CLI invocation cannot use them. JSON state may be saved by the client;
   this is not native persistence or native Undo.

Version hashes bind the caller-supplied JSON snapshot, not a server-owned project.
Apply is a pure data transformation: replaying old input may create another branch;
there is no project lock or durable optimistic-concurrency claim. Undo rejects a
mismatched state/version, invented token and token reuse. Target-0 placeholders
remain pending data, never valid native dispatch. Helpers preserve audited
counterpart/default-field semantics but do not schedule rolling stock or verify
runtime feasibility. The low-level save/load helper is not a filesystem MCP tool.

## Errors, test evidence and native boundary

Schema errors use INVALID_ARGUMENTS; domain errors retain their specific codes.
Production stdio tests cover successful calls and rejected malformed inputs;
CLI bridge returns exit 2 on tool failure. Existing archive APIs still fail with
NATIVE_DEPENDENCY_MISSING without typedstream_writer; do not bypass a denied
source download to obtain it. Read capabilities before native operations.

Full contracts ship in the companion MCP package under OTAI/contracts:
`timetable-text-document.md`, `engine-curve-pure.md`, `connection-records-pure.md`.
The 176-item coverage table retains unsupported/partial entries. These tools
establish only documented information-exchange subscopes, not a complete clone.

## 原版另存 GModel Property List

`opentrack_export_native_gmodel_worksheet` 接收 `source_archive`、
`source_sha256`、新的 `output_plist` 和 `allow_native_launch: true`。
在授权的专用原版进程中以带图像模式打开精确工作表，由原版 `GMArchiver`
输出 .plist。冷读核对 End、Edge 和安全单元 ID、轨端、长度和安全单元成员。
多图档连接器的原版重开及全部图形类逐项比对仍待原版验收。

原版 GModel 编码器保留原版注册信息。该文件用于获准的本机交换，
工具回执仅返回图档结构摘要及 SHA-256。

## 原版打开 GModel 并转存工作表

`opentrack_import_native_gmodel_worksheet` 接收已有本机绝对路径 `source_gmodel`、
`source_sha256`、新的 `output_archive` 和 `allow_native_launch: true`。
输入支持原版 `.plist` 与 `.opentrackgmodel`，输出为同名主干的常规 `.opentrack`。
原版桥按 GModel 方式打开独立候选，带图像加载，再用原版 typedstream 编码器归档。
先核对输入中的主要图元、物理端点及安全单元，再核对完整图元类清单和冷读结果。
第二个原版进程重开常规归档后，重新检查原版拓扑及完整归档对象图指纹，才以新路径交付。

本入口用于可作为单图打开的原版 GModel。原版报告需要修复时，整次候选不发布。
使用跨图连接器和目录引用的工作表还需提供同一完整工程做原版运营验收。
厂商专用 GModel 扩展、旧格式修复和运行行为暂待另案核对。

## 原版车次与专项基础设施交换

[Treno 和 trafIT 车次交换](native-treno-courses.md)使用同一工程的车次、时刻表和源文件摘要，
审查原版车次导入、导出和独立读回。原版导入时应明确选择保留既有车次，写出全新候选。
[Treno 原版 Network 导出](native-treno-network.md)用原版写入器导出已打开工作表关联的 Itinerary
和 Path 清单，核对存档首端和跨工作表来源。
[Treno 跨工作表交路导入](native-treno-cross-document-import.md)绑定两图已有普通 Path，
复核跨连接连续性并隔离保存所有图与目的地索引。
[trafIT Network 导出](native-trafit-network-export.md)绑定原版实际工作表和 Save 面板，并独立核对 XML。
[trafIT 两遍导入](native-trafit-network-import.md)用同一封存输入新增普通 Path 与 Itinerary，
对照原版分配的 ID 和两个候选档案。
[AePlan 原版导入](native-aeplan-exchange.md)在授权原版 AePlan 模式检查通过后调用原版转换器，
用原版打开生成的 GModel 并同时保存源文件副本与身份映射。
AePlan 导出使用同一原版模式的工作表检查点及源 AePlan/映射，调用原包 p2a 到新文件，
再逐轨复核原版能够回传的坡度和方向速度。
AePlan Save 同样用原版转换结果生成具有确切备份槽与目标的审核包。后续原路径应用要求
显式写入授权及本机支持同卷事务，按同一审核哈希复核原图和原 XML。

[OTML 导出](native-otml-export.md)与 [Netvisio 导出](native-netvisio-export.md)使用原版菜单
和真实保存面板。OTML 校对 XML 和 DTD。Netvisio 进一步绑定原版 Stations 库和坐标选项，
独立检查四个输出与所选闭合单线图的实际对象。

[ETC 格式 4](native-etc-format4.md)支持检查文本字段和距离顺序。原版已用自编输入核对导入、保存、重开、部分选行与省略字段，正式发布器与这些对照的已审字段一致。厂商原始样本待取得。
