# 原版连接选中端点

OpenTrack 的 **Connect Selected Vertices** 对当前工作表的有序选区逐项处理。原版 `OTDocView.connectSelectedVertices:` 位于 `0x4b2068`。桥调用此入口一次，从原版模型和视图读回结果。

| 原版规则 | 可观察结果 |
| --- | --- |
| 选区顺序 | 优先处理选区中靠前的空闲端点。对于同轴距离相同的候选，选区中靠前的候选优先。已获新 Edge 的端点在本次操作后续轮次中跳过。 |
| 方向、同坐标和搜索上限 | 只寻找反向端点，按其所在方向的 X 或 Y 轴距离比较。距离为零或达到 10000 个原版图形坐标单位的候选跳过。另一轴不参与比较。 |
| 已有轨段、非端点、连接器 | 已有第一轨段的端点及非端点图元跳过。连接器不作发起端。若最近候选是连接器，该次匹配跳过，原版当轮不改取次近端点。 |
| 新建和附带编辑 | 原版从当前轨段默认值初始化 Edge，递增工作表图元号，把新 Edge 加入图元表和选区。每次安全单元合并保留新 Edge 的 `end1` 所属单元，吸收 `end2` 所属单元并移除此被吸收单元。 |

原版方向搜索 `selectedEndLeftOfX:`、`selectedEndRightOfX:`、`selectedEndTopOfY:`、`selectedEndBottomOfY:` 分别位于 `0x4b2320`、`0x4b243c`、`0x4b2554`、`0x4b2668`。轨段创建使用 `OTEdgeModel.initFromEnds:::`（`0x4ba23c`）。`OTEndModel.setEdge:`（`0x4c220c`）委托 `OTElement.unionEndElements::`（`0x4c0908`）。

## 在桥管理的原版编辑会话中使用

1. 在活动工作表选定图元。也可用 `worksheet_transform` 的 `action="select"` 按原版选择动作设置图元，并取返回的实际 `after_selected_graphic_ids`。原版选择可自动带入配对端和附属图元，调用时传实际完整有序选区。
2. 调用 `worksheet_connect_selected_vertices`，传 `doc_handle`、`action="inspect"` 和 `expected_selected_graphic_ids`。查看 `planned_edge_end_pairs`，顺序为原版构造 Edge 的 `[end1_id,end2_id]`。查看 `planned_element_merges`，每项为 `[保留安全单元 ID,被吸收安全单元 ID]`。同一个选区可产生多个匹配，单元合并按原版执行顺序列出。
3. 同一会话调用 `action="apply"`，携带同一个有序选区、`expected_edge_end_pairs` 和 `expected_element_merges`。没有对应操作的数组传 `[]`。桥重新演算并比对，图档、选区或计划偏离时会拒绝执行。
4. 核对 `status`、`added_edges` 和执行后选区。成功逐项检查原版新 Edge 的图元号、方向端顺序、双端各自的第一 Edge 回指、实际安全单元、存活安全单元的有序成员以及原图元有序余集。没有符合条件的端点对时，返回 `no_eligible_pairs`。
5. 工作表为活体编辑。需要持久文件时使用现有授权保存入口，再另做存档回读或全新会话复开。若原版操作报错或读回不符，先检查当前活体图和图档 dirty，确认后再保存或重试。

桥目前接受最多 512 个选中视图，候选工作表图元和视图各最多 100000。缺少原始安全单元、组包含异质成员或存在带视图或附属标签的安全单元时拒绝执行。拓扑写入及安全单元合并已实现，构建、回归、原版操作和列车走行效果待统一验收。
