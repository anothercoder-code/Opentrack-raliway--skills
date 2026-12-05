# 审核并切开站区或保存态在用双顶点

`opentrack_edit_saved_geometry` 的 `cut_double_vertex` 按选定的本地图档方向端切开一个双顶点。
`end_id` 的原半端保持坐标，原配对半端移到 `second_x`、`second_y`，保存态形状样本
由 `shapes` 提供。两侧各与一个无轨的原生新帽端配对，每个新端有自己的安全单元。原轨段、
信号与其归属、原安全单元均保留。两个新配对之间形成断口。

用 `cut_double_vertices` 复刻原版工作表的有序批切。`selected_end_ids` 对应原选区
的方向端次序。同一双顶点的两半都在选区时，按先选半端处理一次。`grid: {x, y}`
取 `worksheet_display(action="inspect")` 回执的 `native_cut_grid`。
原配对半端及其新帽端按原版的 `(2*x, -2*y)` 偏移，保留原轨和物理长度。
两半端的信号、持久互指标签和原版测量仪继续挂在旧端，保存图元自身坐标保持。
原版 `OTGraphicView.moveBy::` 对本次两个端点视图只改它们自己的模型位置。
整个批次共用一次影响预览，重复涉及的走行只退役一次。

经过审核的单切和批切允许二图互指的连接器，也允许同一图档内两个原版连接器互指。
后一种须有两个确切的原生内部连接标志和双向相对 ID。若其中一端仍记录旧图名，
预览列出两端 ID、原目标名和原版会采用的当前图档本名。确认这对连接器后，只更新
两端中受影响的目标名。切开继续保留连接器 ID、内部标志和双向相对 ID。每个被切开的连接器改与
空帽端配对，原有轨道仍挂在旧普通端。未切的对侧保持原普通端。两侧都在同一次
批切时，回执核对两只新帽端在实际邻接中互达。

原版新建但尚未绑定的连接器也可参与受审单切或网格批切。源档须保存
`blockTopo=""`、`blockEnd=-1`、`internalConnection=0`。首次预览在原方向端见证中
标为 `stock_unbound`，纳入同一切开审核哈希。切后原有普通半端、入轨和终止在该半端的
已保存 Route 都保留。连接器保留原 ID 和三个空绑定字段，只与自己的新帽端配对。
冷读核对连接仍然没有远端，另一侧原有终止进路及所引用的 Path、Itinerary 和运行依赖保持有效。

原版进路退役会检查 Route 的有序端点。图内走行和跨图入向续接都可能只通过实际邻接
引用接收侧原半端。审核回执按实际邻接列出这类主进路及经过的连接器，并清点使用相同
断口的调车。提交 `retire_connector_routes` 中的确切进路身份，才允许将这些主进路、
实际续接、Path 和 Itinerary 纳入退役事务。行车交路或 Incident 如受影响仍须显式处置。

## 审核和发布

1. 正常提交完整运行文件、全部活动工作表、DestInfo 和形状样本。设置
   `preview_only: true`，并在 `operation` 中传 `reviewed_cut: {}`。
2. 查看 `change_report.station_ends`、`retirement`、`blockers` 和 `review_sha256`。
   回执列出由切端出发或继续通过切端的 Route、续接、Path、Itinerary／DestInfo 和
   调车记录，也列出继续保留的终点 Route 和终点调车。此调用只读，回执标记 `impact_only`。
   影响了 Course 时，可在 `reviewed_cut.course_rebindings` 逐班填写 `course_id`、
   `expected_itineraries` 和等长的 `itineraries`。允许替换待退役的列表位置，新交路须
   保留有向始末端、站点引用顺序和已有安全余量。提交这些映射重新预览并使用新审核哈希。
   其余依赖也可在同一 `reviewed_cut` 内明确处理。

   | 字段 | 需要审核的内容 |
   |---|---|
   | `direct_incident_rebindings` | 按 `name` 选中已列出的全进路或全径路限速，提供 `expected_target` 和 `replacement_target` 的图档、名称、数组 ID 和始端 ID。原限速、启用、时间、概率及 IncidentSet 归属保留。 |
   | `span_incident_rebindings` | 用现有[区间事件审查](saved-geometry-editing.md)的原选择器、替代选择器和两侧有序轨段引用。回读覆盖原报告中的中间进路及单车交路引用。 |
   | `overlap_rebindings` | 提交保留 `route`、实际 `owner_end_id`、`expected_shunting`，以及带道岔和安全单元核对的 `replacement`。显式填 `null` 时按原版清除 Overlap 名称并保留惰性锚点。 |
   | `retire_shunting_itineraries` | 列出因独立调车径路退役而失效的交路名称。可同时给受影响 Course 配置经核对的替代交路。 |
   | `retire_connector_routes` | 审核回执已列出因实际邻接断开而额外需要退役的进路。提交图档、进路名、数组 ID 和始端 ID。 |
   | `internal_connector_target_repairs` | 逐对原样填入预览给出的 `document`、按升序的两项 `connector_end_ids` 和对应的两项 `stored_target_documents`。当前图名由原版文件名确定。 |
   | `saved_rule_route_rebindings` | 使用 `retired_route` 和 `replacement_route` 的完整身份。替代进路须继续有效，且两端方向与旧进路一致。审核回执列出原版规则对象和每个改绑位置。 |
   | `saved_rule_route_id_mode` | 当名称和复合 ID 的字面值相同，可绑定原版实际模式 `route_name` 或 `compound`。所选模式须能唯一解析工作表中的全部规则指派和排斥条件。 |

   包含上述处置时，重新预览以取得审核哈希。回执可展示候选冷读的原、新走行与保护字段。
3. 在无阻塞时重新提交同一选择、坐标及输入哈希。
   在同一 `reviewed_cut` 中增加 `review_sha256` 确认。可保持预览查看候选回执，
   也可设置 `preview_only: false` 并提供新的 `target_directory` 发布恢复用替换包。
   两侧轨、站区引用、已识别的级联退役和需要更新的 CourseFile 一次发布。源工程保留。

每个新帽端从自己的原半端继承原生 StationModel 和保存的方向端类型。审核覆盖
普通端或站区成员（type 1），以及局部原版站参考端（type 2）。站码必须仍在所选
运行文件的 StationFile 中。切端上的终点进路继续连接相同的原方向端，并保留其原来
能到达的物理轨道。确认后的冷读核对全部剩余动线的身份、走行及其物理属性，两侧附件、
新安全单元和保存的区段 Incident 指向。

未审核的 Course、Incident、Overlap 和交路引用会阻止保存。对于工作表中已识别的
原版调度规则，按原生进路名或图档、始端和进路名组合识别所指的主进路。默认保留无关
规则。对受影响的规则，预览可核对规则集的指派项和排斥条件，显式改绑后维持各处原版
ID 模式、规则顺序、时长、条件和未变内容，发布前比较整组保存规则的冷读指纹。
若全部保存引用只在一种原版模式下唯一解析，回执记录该模式和解析依据。也可在两种模式
均有候选时使用经确认的实际模式。模式内重名、共享的规则对象或列表、无法解析的规则、
没有同向替代动线的规则仍需另行处置。
有外部 OTD XML 时，可把已确认切开包交给 `opentrack_prepare_station_run_candidate`，
在 `dispatching_rules` 提交原包、逐条替代进路或已无存续指派的整组退役审核。
工具将剩余规则和新工程成组发布，并记录被移除的规则集。若已显式确认工作表 ID 模式，
外部规则包须使用相同模式。空目标但带内部标记或残留目标 ID、单向或不互指的图内连接器、
未知附着图元和其他未审核的站端类型仍需专用处理。显式图面坐标单切沿用
选定半端的信号随动及受审坐标约定，带附着文字或测量仪的移动半端可用原版网格批切。
原版当前选择状态、屏幕上附着图元的重绘、保存重开及动态行车各自验收。

## 原版静态证据

- `OTConnView` 继承原版方向端视图，`OTConnModel` 继承 `OTEndModel`。
  `setRelated:`（`0x004c21dc`）只改本地 End 配对。连接器的物理邻接由
  `actualRelated`（`0x004c2190`）取相对连接器的本地配对端。
  `getBlockEnd`（`0x0040ff1c`）按原版目标图名和 ID 寻址。图内的
  `adjustInternalConnection`（`0x0040fa78`）把非空的旧图名调为本图名。
  `setBlockTopo:`（`0x0040fe54`）走本图同名分支时保留内部标志，也不会通知跨图进路断开。
  候选以该规则验证实际对端，保存时只改已确认的连接器对。
- `OTConnModel.mouseDownAt:::`（`0x0040fb44`）可用原生连接器替换无轨、无信号的
  本地空半端，保留另一半及其原配对关系。`init::`（`0x0040fd6c`）初始化空图名、`-1`
  目标及关闭的内部标志，`getBlockEnd` 对该状态返回空。`isBumper`（`0x004c5a28`）
  只检查本地配对端的轨槽。该性质允许原普通半端作为已有 Route 的实体末端。
  `cutVerticesOfArray:` 不改远端绑定。候选按原版空状态核对旧连接器、两只帽端和终止进路。
- 原版调度规则归档依据 `OTRouteRuleSet.encodeWithCoder:`（`0x00712dcc`）、
  `OTRouteExclusionRule.encodeWithCoder:`（`0x007123b8`）及
  `OTRouteExclusionCondition.encodeWithCoder:`（`0x007128b0`）。
  进路原生 ID 模式见 `OTSecurityArray.otd_routeID`（`0x005bd8b0`）。

- `OTDocView.cutVertex:`（`0x004b16b0`）按原选区顺序收集一对端点中先出现的一个。
  `OTDocument.cutVerticesOfArray:`（`0x0049b94c`）移动原对端及其空帽端，
  调用 `OTGraphicView.moveBy::`（`0x004dd9e8`）及
  `OTGraphicModel.setLoc:`（`0x004dc208`）更新它们自己的坐标字段。

- `OTDocView.testConsequenceOfCut`（`0x004b6260`）在发现受影响 Route 时调用
  `askRouteConsequences`。确认后 `cutVerticesOfArray:`（`0x0049b94c`）分别把既有
  方向端的站区和角色写入新端。 `OTEndModel.isStationEndModel`（`0x004c1898`）
  在保存类型不等于 1 时为真。
- `OTRouteList.informRoutesAboutCuttedEnd:`（`0x005b8e90`）与
  `OTShuntingList.informShuntingsAboutCuttedEnd:`（`0x005c97d0`）删除包含切端且以
  其他端为终点的记录。终点记录保留。
- `OTEndModel.informPathAboutDeletedRoute:`（`0x004c5d38`）与
  `OTDestInspector.informAboutDeletedPathIn:`（`0x0048a2fc`）核准普通 Route 到
  Path、Itinerary 和 DestInfo 的退役链。

本阶段完成源码和静态审查。原版显示、确认对话框和车辆走行留待统一验收。

