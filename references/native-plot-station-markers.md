# 工作表 Plot 站码标线和延误站码筛选

## 保存档上的轴标线

`opentrack_edit_saved_plot_station_markers` 用原工作表 `source.path` 与 `source.sha256`、
原生 `plot_id` 以及 `axis: "x" | "y"` 选择已有 Plot。操作使用当前分组和组内从零开始的索引，
并在同一批中按顺序执行。默认预览。使用 `preview_only: false` 和全新 `target_path`
发布工作表副本。

| 操作 | 参数 |
|---|---|
| `add` | `group_index`、`station_sign`、`position` 和可选的 `index`。省略 `index` 追加到分组末尾。分组索引可等于现有分组数，新建一组。 |
| `update` | `group_index`、`index`、`expected_name` 和 `expected_position`，再提供新 `station_sign` 或 `position`。保留原角度、颜色及另一轴坐标。 |
| `delete` | 用 `group_index`、`index`、`expected_name` 和 `expected_position` 精确删除一条。 |
| `sort` | 用 `group_index` 稳定地按该轴坐标排序站码标线。可指定 `order: "ascending" | "descending"`，默认升序。文字及信号标记留在原位置。 |
| `clear` | 给出 `group_index`，移除这组的全部站码标线，保留其他类型和组索引。 |

新站码标线按原版 `OTPlotModel` 导入（`0x00565340`）建立 type 5 的 `OTPlotAxisLegend`，
初值为 `(position, position)`、90°。允许同站和同坐标重复出现，删除与更新以实际组内序号绑定。
排序是候选编辑器按绘图坐标执行的操作。现有图形视口、线系列、占用数据、其他轴和其他图元
保持原存档内容。回执列出位置和是否落在轴范围内。站码坐标按原轴单位填写，视口和车站网格
开关可通过 [Plot 设置](native-worksheet-plots.md)单独调整。

仅支持已审定的 `OTPlotModel3/4` 和独立轴标线分组。每个轴最多 32 组和 8,192 条标记。
原版实时延误柱形会接管它的 X 轴标记，候选工具在该 X 轴返回边界错误。
发布前仔细回读新存档的标线坐标、顺序和完整对象关系，再在原版中核对画面和关闭重开。

## 当前原版会话的延误站码筛选

`native_plot_delay_station_filter` 操作原版 Plot Add 面板的延误输出条件。支持观察已绑定的编辑会话，
以及暂停或停止的原版 GUI 仿真会话。此过滤条件适用于整个当前 Inspector，由原版
`OTBarPlot.removeStationsNotSelectedInAddPanel` 消费。列表为空时接受所有站码。

| 动作 | 参数 |
|---|---|
| `list` | 查看原版当前站码序列。 |
| `add` | 提供 `station_signs`。原版按输入顺序追加尚未出现的确切站码。 |
| `sort` | 调用原版 Sort，使用原版字符串比较顺序。 |
| `delete` | 提供 `rows: [{"index": 0, "expected_station_sign": "RDG"}]`，按当前原版列表选择精确行。 |
| `clear` | 调用原版 Delete All，恢复所有站码均可纳入延误输出的条件。 |

任一动作还可提供 `probe_station_signs`，用原版 `createDelayOutputForStationSign:` 回读这些站码
在当前过滤器的接受结果。回执保留变更前后列表及同次仿真时刻。原版启动从
`OT_InspectorAddDelayStationSignArray` 加载设置，正常退出时保存到同一用户默认配置。
保存已有 Plot 文件时，轴标线随图档序列化，延误过滤器随原版偏好流程处理。

核心原版入口为 Add From Cell（`0x005090e0`）、Sort（`0x0050904c`）、
Delete（`0x00509184`）、Delete All（`0x00509224`）、过滤判断（`0x00509084`）及
延误柱形过滤（`0x0040dda0`）。实际原版生成、图面和重启偏好需逐项验收。

## 整组旋转和换轴

原入口也接受 Plot 图例整组操作，例如
`operations=[{"action":"rotate_group","group_index":0}]` 或
`operations=[{"action":"flip_group","group_index":0}]`。用 `axis` 指定原选区
所在轴。批处理按顺序执行，换走一组后本轴的后续索引随之变化。
整组操作须单独提交；可连续旋转或换轴。组内可同时包括站码和其他原生标线。

`rotate_group` 复用原版角度循环 0° → 90° → −90° → 0°，其他角度保留。
`flip_group` 从本轴移除整组，原顺序添加到另一轴的末尾。组内的坐标、文字、
类型与颜色保持。要求目标轴有原版标线数组，X 轴被在线延误柱图接管时须走柱图
编辑合同。回执含每次操作前后的角度、图例组指纹和冷读后的轴内顺序。

依据为 `OTPlotModel.rotatePlotAtIndex:`（0x00562750）、
`flipPlotAtIndex:`（0x00562538）和 `OTPlotAxisLegend.rotate`（0x00560a30）。
原版 Inspector 的 Rotate 和 Flip 已验证角度、换轴顺序和新进程重开。
原版按钮还会把颜色控件的值写到操作后同一表格行，可能统一原组颜色，
换轴后也可能给该行的新图例组着色。保存态编辑保持每条图例原色。
原版渲染复核见验收台账第 102 项。
