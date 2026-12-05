# 既有信号的原版跨族换型

沿用 [原版信号显示制式](native-signal-display.md)的
`opentrack_configure_native_signal_display`。给出原图 SHA-256、确切 Signal ID、方向端 ID、
原名、原生原类型与显示标签，以及目标 `signal_type` 和 `show_type`。
跨族候选适用于单张原版 `.opentrack`、普通双顶点的现有附着信号。进路信号族
类型 1、2、24、25、26 与预告信号族 3、27 可互换。原版授权及显示标签的限制沿用原入口。

| 变更 | 审查与原版端点结果 |
|---|---|
| 预告信号升为主／组合信号 | 选中方向端须没有已存的始发进路。若有进路的终点正是该方向端，原版 `endSignal` 会开始识别该信号。已有进路对象、方向端序列和显示码保留。 |
| 主／组合信号降为预告信号 | 选中方向端须没有始发进路，且原版 `routeConsequencesByDeletionOf:` 必须判定无进路或调车撤除后果。符合条件的既有终止进路可以保留，其原版 `endSignal` 变为空。 |

原版编辑器对会触发撤除的换型有单独确认流程。候选返回
`SIGNAL_RETYPING_REQUIRES_ROUTE_RETIREMENT`，该路径不会换型。
有明确退役需求时使用下文的逐对象审核入口。
本候选实际枚举当前图档各方向端的原生 `routeList`，逐条核对相关进路的名称、数组 ID、
始末方向端、运行时 `startSignal` 与 `endSignal`、显示库和保存实体。未受换型影响的一端保持原有信号。
同一图档内较长的径路／交路引用由保存图元图核对。规格覆盖当前单图档。多个工作表、多段保护区重绑和专用信号类型不在此入口范围内。

跨族换型会按普通原版 Inspector 行为关闭 `accelerationForbidden`，归档为 Signal11
标志 `0x40`。显式改变显示标签时，使用原版显示码转换；只改信号族时沿用现有显示码，
颜色、故障和列车运行行为需用原版场景另行验收。回执 `endpoint_routes` 逐条给出原版始末信号
ID 与显示码，原版不将某端识别为进路信号时该 ID 为 `null`。
保存工作流会以原版另存生成新图档，由冷读和新进程重开确认字段与连通图后发布。

静态依据为 `OTSignalModel.updateModelFromInspector:`（`0x005d0134`）、
`isRouteSignalType:`（`0x005d08ac`）、`setSignalType:`（`0x005ceab0`）、
`OTDocument.numberOfRoutesEndingAtEnd:`（`0x0049d760`）、
`routeConsequencesByDeletionOf:`（`0x004a0eb4`）及
`OTRoute.startSignal`／`endSignal`（`0x005a6d14`／`0x005a6d5c`）。
原版图面、两方向变化、拒绝实际撤除场景及保存重开待统一验收。


## 在用进路的审核退役及换型

`opentrack_migrate_native_signal_family` 接收 `.run` 列出的完整工作表集合、`.dest` 和
CourseFile，并校验各文件 SHA-256。可处理一至 32 张工作表，多图场景使用
`retirement_scope="stock_confirmed"`。图档字典以文件主名为键，同时提供
`target_document`、`end_id`、`signal_id`、`signal_name`、原类型和原显示制式，以及目标
`signal_type` 和 `show_type`。目标类型是 3 或 27，原类型是 1、2、24、25 或 26。

1. 用默认的 `preview_only=true` 获取 `review_sha256` 和
   `approved_retirements`。默认 `retirement_scope="outgoing"` 只审始发进路。
   `retirement_scope="stock_confirmed"` 审核原版确认路径中的始发和终到进路。
   进路和径路按工作表、名称、数组 ID、始端 ID 列出，交路及对应 DestInfo
   按工作表和名称列出。跨图接收片段也按上述进路身份列入
   `approved_retirements.continuations`，并附 `connector_end_id`。预览记录随进路退役的显示码和 Overlap 引用，
   并展示未解决的 Course、Incident、Route Rule 或保留停站和始终点用法。
2. 逐条确认退役对象。可在 `course_rebindings` 为每个受影响车次指定
   `course_id`、`expected_itineraries` 和变更后的等长 `itineraries`，获取包含改绑的预览。
   只替换待退役的列表位置。替代交路须保留两端方向、站点引用顺序和已有安全余量。
   若有基于距离的余量，替代走行须保持原有方向端序列。
   以 `preview_only=false` 提交原样的审核哈希、
   `approved_retirements`、`allow_native_launch=true` 和来源工程之外的全新
   `target_directory`。目录为数据根内相对路径且父目录须存在。
3. 候选先生成已审核退役的工作表和匹配的 DestInfo。多图时先在同一原版进程打开并绑定完整
   候选组，再对精确目标执行换型。原版 `routeConsequencesByDeletionOf:` 须确认无额外
   撤除后果。保存后从第二个原版进程重开整组候选，核对其他工作表以及保留的进路、径路、交路、
   调车和 Overlap。回执逐项比较进路显示码和防护字段，并重解 Course 交路引用。
4. 原子发布替换包，内含新版工作表及确需更新的 `.dest` 和 CourseFile。清单记录每个替换文件
   和全部来源哈希。包可供现有工程流程按清单替换对应文件。

原版确认换型经 `OTDocument.informDocAboutSignalNoRoute:`（`0x004a1824`）
清理当前图档中受影响的始发和终到记录，并由 `informDocAboutDeletedRoute:`（`0x004a1a1c`）
通知已开图档的径路。跨图候选按完整有向走行识别异地主进路及接收片段，逐项批准并先清除，
随后调用原版换型和后果检查。

`route_span_incident_rebindings` 可改绑受影响的 Route 区间限速事件。按名称审定完整的原选择器、
替代选择器及两端的有序轨段引用。复核两份 CourseFile 和工作表后，必须保留同一车次、
起讫位置及方向物理区间。`signal_incident_rebindings` 可改绑信号故障、信号组间隔或信号停车，
分别使用 `expected_kind` 2、10、11。按名称给完整的 `expected_signal_ids` 顺序、
替代主信号的 `replacement_signal_id`、`replacement_end_id` 与 `replacement_signal_name`。
预览列出改接前后的信号 ID 顺序、替代方向端和名称。
`direct_incident_rebindings` 可迁移退役 Route 或 Path 的全程限速。按名称绑定原、新原版
图档、数组 ID、始端 ID 和走行名称。回执记录原、新有序方向端，事件类型、限速、运行日和
分布，以及原 IncidentSet 引用均保持。

### 保留服务的驻站审核

归档中的 StationModel 可以被多条股道和两个方向引用。预览中的
`station_signal_review.retained_station_movements` 按精确工作表、走行和方向端核对保留对象。
同站另一股道可用确切走行排除目标方向端和与其配对的半端。反向走行在配对半端附近时，
审核实际保留交路的有序站点、区段、停车位置、出口及按车长生效的停车标剖面。
全部剖面须在换型投影中一致，并在退役候选和原版保存工程的冷读中复核同一指纹。
原版读取确切方向端，依据 `OTSecurityArray.appendStationEndsForHalt:`
（`0x005be8e0`）、`OTSimCourse.calculateSimBrakeActionsForStationsFromRouteSequenceWithIndex:toRouteSequenceWithIndex:`
（`0x0063f6f0`）、`OTDestGroup.endForSimPos:`（`0x0047af6c`）及
`OTEndModel.getSignal`（`0x004c17d4`）。`OTDest.fillElementLists`（`0x00476138`）
可为不连续的径路边界生成返折追加方向端，这类边界在现行精确连续交路的归档契约之外。

保留走行直接经过目标方向端、原停车剖面引用目标、或近端剖面存在变化或解析疑问时，
预览按确切走行列出阻碍。涉及退役交路的时刻表服务可使用审核过的 `course_rebindings`。
保留交路若确需改变实际停点或站台出口，仍需要单独审核迁移。现有回执的冷读仅核对保存态，
原版实际停车、制动及动态显示仍待运行确认。

在用站台始终点变更、存在非普通所有者的限速事件和受影响的调车仍需相应的引用迁移。
原版确认、保存、界面和动态行车待统一验收。
