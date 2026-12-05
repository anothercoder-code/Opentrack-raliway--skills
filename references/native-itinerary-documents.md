# 原版交路检查器定位首末图档

在有权的原版白名单编辑会话打开 Itinerary Inspector，保留面板可见并只选一条交路。
调用 `native_itinerary_documents` 的 `inspect`。工具读取原版表格的单行选择，核对原版
`OTDestInfoList` 中同一行的交路名称、起点及完整文件路径。回执含同会话的
`selection_sha256`、选中行号、原版径路引用条数和以下文件状态。

自有空闲编辑会话可用同一 RPC 的 `select` 选择已核对的原版行。传入
`itinerary_name`、`start_end_id`、归属图档的 `target_path` 和 `target_sha256`，
以及完整有序的 `path_references`。同名条目须唯一。桥先核对原版
`OTDestInfo` 和锁定图档，再按需调用原版 `destInspector:`，选中表格行并调用
`newDestSelected:`。回执含实际选中行及同一原版 `selection_sha256`，可直接用于
下列定位和开档动作。手工选中后仍可使用 `inspect`。

| 回执字段 | 含义 | 对应动作 |
| --- | --- | --- |
| `owner_document` | 选中行 `OTDestInfo` 保存的归属工作表绝对路径 | 未打开时可用 `open_first` |
| `first_document` | 当前原版交路首端实际所属的已打开工作表 | `show_first` |
| `last_document` | 交路与径路均展开后，原版交路末端实际所属的已打开工作表 | `show_last` |

动作传入上一步的 `selection_sha256`，并从相应字段传入 `target_path` 和
`target_sha256`。目标须为已有的普通本地 `.opentrack` 文件。同名但不同路径的原版窗口、
目标路径或 SHA 变化、原版行改变、待开启图档已开或待定位图档最小化时均会停止。
头尾信息为 `null` 时，当前原版未形成可审定的对应端点或工作表。打开首图不会假定
其余图档同时打开。若需在首图打开后继续导航，重新调用 `inspect`。

工具依据原版 `actSelectedDest`、实际首末方向端和面板使用的原版图档单元定位。
末图用实际终端，核对普通 Path 已解析所有保存 Route，已声明的跨档续接已在原版
端点数组中展开。自动调车 Path 须含唯一、非占位的同图调车链。末个保存 Path 的归属
图档可能与末端实际所在图档不同。
定位调用原版首末图按钮动作，并核对目标成为当前原版工作表和键窗口。开首图调用
原版 `tryToOpenFirstDocument`，核对该路径新增了一个原版工作表窗口且原有窗口及
dirty 状态保持。动作期间保护目标文件并核对 SHA。回执有实际路径、窗口号和是否聚焦。
`same_selection_observed_after` 反映原版刷新后是否仍选中同一交路条目。
收到 `ITINERARY_DOCUMENT_ACTION_UNVERIFIED` 时，请先重新查看原版窗口。

原版依据为 `newDestSelected:`（0x488528）、`destShowDocumentPressed:`（0x48e324）、
`destShowLastDocumentPressed:`（0x48e3bc）和 `tryToOpenFirstDocument`（0x48e528）。
原版验收已核对从选行到首图打开及首末图聚焦，同名异路径和重复开启首图会被拒绝。

## 逐一打开完整交路引用的工作表

`inspect` 同时返回有序的 `path_references`。将其中的 `selection_sha256`、
`itinerary_name`、`start_end_id`、`owner_document` 和 `path_references` 原样作为
`selection` 交给 `opentrack_plan_native_itinerary_document_open`，一并提供已核对的
`project_run`、其完整 `documents` 和同一运行文件的 `dest_catalog`。规划要求原版选中行的
归属绝对路径、SHA、起点及有序 Path 身份均与实际归档吻合。

回执的 `native_action_params` 是待审的打开计划。核对其中的绝对工作表路径和 SHA-256 后，
在同一原版桥会话调用 `native_itinerary_documents("open_all", selection_sha256=..., plan=...)`。
图档按交路、径路、进路的首次出现顺序列出。已解析的跨图进路对应的接收图档也列入，
包括交路末条进路的续接。每条普通进路和自动调车都含有序方向端链 SHA。
计划覆盖普通 Path、单续接 Route，以及在原版起点调车列表中的自动调车 Path。
自动调车单项在 `routes` 中标记 `kind: "shunting"`，携带其唯一
`OTShunting` 本体的名称和 ID。`documents` 仅含其同图归属。普通 Route 的原有计划格式可继续使用。
首次保存的本体与其 `OTArrayInfo` 可同为 `-1/-1`。物理首端始终按已核对的
自动 Path 起点和方向端链验证。

原版整组按钮会在动作期间用连接器和目录规则推导附加文件。桥逐个调用固定的原版
`OTController.tryToOpenDocumentWithName:`（0x43334c），只传入计划已锁定的绝对路径。
动作开始前核对同一原版行及其 Path 身份、所有文件 SHA 和同名冲突。已精确打开的文件可复用。
动作结束后，按实际原版窗口核对路径与已有窗口状态，再从原版交路、Path 和 Route 的确切
对象回读每段有向端，包括续接索引、来源和接收图档。调车还核对原版
`isShuntingPath`、起点调车列表内唯一的同一对象、原版 `OTArrayInfo` 和本体身份。
如最后一段是调车，交路末端必须等于它的实际末端。回执含各成员状态、
`verified_route_count`、`verified_shunting_count`、末端图档及编号。
`complete:false` 表示某项开档或引用回读失败，已打开的工作表可能保留。

原版整组开档 `OTDestInspector.tryToOpenAllDocument`（0x0048e620）按每段
保存的 Path 所属图档开档，调用 `OTDocument.findPathForArrayInfo:`（0x0049d240）。
该查找先查普通 Path，再查原版自动调车 Path。`OTDest.updateIfNeeded:`
（0x004754f4）也有同样的原版调车分支，可从前一段的末端接上下一调车径路。
`OTPath.tryToOpenAllDocumentInPath:`（0x0055a238）通过
`OTEndModel.findRouteForArrayInfo:`（0x004c4034）只查普通 Route 列表，缺项时
可依据当前末端的 Connector 尝试打开相邻文件。它没有展开跨图 `OTShunting`
本体的分支。这里开档以明确 SHA 绑定的依赖为准。跨图调车交路可由同图自动调车
与普通跨图 Route 分段组成，单条调车本体跨图和递归调车防护仍属范围外。

原版混合交路验收核对 West、East 开档顺序、两工作表窗口复用、跨图进路、同图自动调车本体与 East:12 末端定位。证据见验收台账 #93。
