# 从活动选区打开原版多选运动表

`native_movement_table` 在同一白名单编辑会话内操作已绑定、当前活动的原版工作表。
`kind: "routes"` 使用 Multiple Routes，`kind: "shuntings_overlaps"` 使用原版
Multiple Shuntings and Overlaps。

| 动作 | 操作 |
|---|---|
| `open` | 从当前选区按原版动作筛选有相应运动的方向端，调用原版表数据来源，打开原版面板并保存取消用的原值。 |
| `inspect` | 查看当前已打开表的行身份、字段和工作表选区。 |
| `apply` | 用 `rows` 中的精确身份选择行。将 `changes` 的显式字段写到这些原版对象。结果留在当前会话。 |
| `accept` | 结束当前表操作，将工作表标记待保存。 |
| `cancel` | 恢复打开时捕获的运动字段，并关闭表。原有工作表待保存状态保留。 |

所有动作都用 `doc_handle` 指定工作表。可以提供 `expected_selected_graphic_ids` 核对调用前
原版活动选区的完整顺序。原版会对空的有效端点选区回退至整张图档。此入口要求有效方向端，
所以不会因一次无关选择把范围扩展到全图。原版排序菜单决定显示顺序。行身份使用
`{"name": "...", "array_id": 12, "start_end_id": 30}`，与排序位置独立。同名且起点相同的
双行会被拒绝，因为原版 Cancel 的基线匹配只采用这两个值。

| 表 | `changes` 字段 |
|---|---|
| 进路 | `reserve_time_s`、`release_time_s`、`reservation_distance_m`、`release_distance_m`、`approach_zone_length_m`、`approach_zone_speed_kmh`、`use_reservation_distance`、`use_release_distance`、`reserve_with_previous`、`description` 及 `clear_overlap: true`。 |
| 调车与重叠区 | `release_time_s` 和 `shunting_speed_kmh`。 |

时间和距离字段中原版整数字段使用非负整数，Approach Zone 长度和速度使用非负有限值；
调车速度须在原版单精度中为正。同一请求可以同时切换开关和填数。
原版只把预留距离写到启用了该项的行，回执给出因开关关闭而跳过的行数。
`release_distance_m` 是保存的原始值，开关关闭时原版有效读数 `effective_release_distance_m`
为零。清除 Overlap 只清空名称，原编号继续保留。取消会恢复先前的名称、原始提前释放米数
及说明，包含原版普通对象复制没有保留的字段。

原版面板以非模态方式显示，允许白名单桥在后续请求中继续工作。结束操作使用这里的
`accept` 或 `cancel`。在接受以前，写入已经反映在会话中，保留取消路径。接受后可使用
现有原版保存入口另存工作表。每次最多 512 个有效运动对象。此功能用于编辑且原版仿真停止的会话。

静态来源包括原版两个面板入口（`0x005afd28`、`0x005b177c`）、表数据来源
（`0x0049dfb8`、`0x0049de3c`、`0x0049de70`）、批量数值入口（`0x005b0e74`、`0x005b1f98`）
及原版取消（`0x005b142c`、`0x005b2168`）。原版窗口显示、应用、取消和保存重开待统一验收。
