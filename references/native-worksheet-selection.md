# 原版工作表扩选和筛选

在白名单桥持有的原版编辑会话中，把目标工作表窗口置为活动窗口，再用该工作表的句柄调用 `worksheet_selection`。此操作读取原版画布的选择列表，`apply` 走原版 `OTDocView` 菜单动作。回执核对活动图档、前后准确图元 ID、画布选择标志和原版普通、拓扑两种未保存标记。

## 请求和回执

```json
{
  "doc_handle": 7,
  "action": "inspect",
  "kind": "same_line_track_name_with_vertices"
}
```

- `inspect` 回读 `before_selected_graphic_ids` 和 `after_selected_graphic_ids`，另提供预测集合 `predicted_selected_graphic_ids`。前后两个列表保留原版选择顺序，预测集合的顺序只用于展示。
- 用 `apply` 执行，建议把预览的 `before_selected_graphic_ids` 原序传给可选的 `expected_selected_graphic_ids`。前后选择的同名图元以该活动图档内的原生 ID 区分。若当前选择或顺序已变，工具会拒绝提交。
- `branch` 返回 `matched`、`no_seed_edge`、`mixed_seed_edges` 或 `filtered_whole_canvas`。回执还包含原版调用的固定选择器名和活动工作表的句柄世代。

## 按轨段属性扩选

| `kind` | 原版比较 |
|---|---|
| `same_gradient`、`same_radius` | 比较轨段存储的原版浮点值，使用精确相等。 |
| `same_speed` | 按原版车种索引比较两个行车方向。原版以候选轨段的车种索引数为比较长度。 |
| `same_line_name`、`same_track_name`、`same_line_track_name` | 用原版对应名称判据比较，保留原版的空值语义。 |
| `same_line_name_with_vertices`、`same_track_name_with_vertices`、`same_line_track_name_with_vertices` | 调用带端点的原版选择。端点选择会带入配对半端及其相连轨段、信号和仪器，因此结果可能包含额外图元。 |

原版用当前选择列表从后往前遇到的第一条轨段作为基准。若当前选择无轨段，或选中轨段的比较值不一致，原版保留原选择。属性一致时，原版在当前画布范围用匹配结果替换原选择。

限速比较中，原版读取基准轨段索引恰好等于速度字典行数时，会补入一个双向 200 km/h 的默认行。短表产生的默认行会在执行预览列入 `original_speed_rows_to_initialize`，执行后核对行数、默认值及 `original_speed_rows_initialized`。有补行时即使选择集合未变，仍应以回执判断轨段速度表发生了什么变化。速度键与字典结构异常、或将要补行的字典和键集合跨轨段共享时，工具在执行前报错。单次回执支持最多 16,384 个选中图元。

## 把公里标冲突轨段加入当前可编辑选区

使用 `edge_kilometre_conflict`。原版清空当前选择，从画布末端逆序检查全部轨段，用原版 hasKilometrePointConflict 判据构成新选区。预览回读预计入选的轨段 ID，施加时核对实际 ID 及顺序。无冲突时返回空选区。原版入口为 OTDocView 0x004b1528。

## 按图元类型筛选

- `edges`、`vertices`、`switches`、`stations`、`instruments`。
- `signals`、`main_signals`、`home_signals`、`block_signals`、`exit_signals`、`main_distant_signals`、`distant_signals`、`shunting_signals`、`virtual_signals`、`balises`。
- `graphics`、`images`、`labels`、`temporary_labels`。普通图形按原版可缩放图元视图判定。
- `routes`、`shuntings` 使用原版进路、调车与重叠选择阶段。两个动作在初始选择为空时先遍历全画布，再按端点及配对半端筛选，跳过跨图连接器。此处只执行筛选阶段，需要原版授权会话。

原版先筛选候选视图，再按原版方式选择它们。选择端点带来的配对半端和相关视图也会出现在最终 ID 列表。未选中任何对象的普通类型筛选保持空选择。

## 原版依据与验收

数值菜单和扩展路径见原版 `OTDocView` 0x004b0a1c–0x004b0a64，线路名和股道名路径见 0x004b0d6c、0x004b1000 和 0x004b1294。类型筛选见 0x004af544–0x004b090c。原版 `OTEndView.select` 0x004c9844 描述配对端点和关联图元的附带选择。`OTEdgeModel.sameSpeeds:` 0x004bbeb8 与 `speed12AtIndex:` 0x004bb66c 说明双方速度及短表补行。

统一验收对比同一原版工作表中的单值和混值坡度、双向车种速度表和短表补行、同线同股道带端点的扩选，以及含信号、装饰图元和站界的混合选择。分别保存原版前后 ID、选择标志和两种未保存标记。

