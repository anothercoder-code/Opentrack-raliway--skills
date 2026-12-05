# 原版工作表批量属性标签

`client.worksheet_property_labels(handle, kind, action="inspect")` 按当前原版工作表的内存对象和选区
预览。使用 `action="apply"` 执行原版 Functions → Labels 的具体命令。回执逐条列出
`graphic_id`、关联的 `paired_end_id`、新 `label_id` 和原版文字 `native_text`。
文字按工作站原版代码页读取。无法读出的文字以 null 返回，仍保留已核对的原版标签 ID。

| `kind` | 原版标签 |
|---|---|
| `all_ids`、`vertex_id` | 所有基础图元编号、顶点编号 |
| `vertex_name`、`vertex_name_at_signals`、`vertex_name_at_switches` | 普通顶点名称、仅有信号的顶点、仅有道岔的顶点 |
| `vertex_kilometre`、`signal_name` | 顶点公里标、信号名称 |
| `edge_id`、`edge_element_id`、`edge_length`、`edge_gradient`、`edge_radius` | 轨段编号、安全单元编号、长度、坡度和曲线半径 |
| `edge_speed` | 当前原版偏好设置里指定车种的两个方向速度 |
| `edge_overlap` | 原版 Slip 轨段和已保存进路 Overlap 的轨段 |
| `edge_line_name`、`edge_track_name`、`edge_line_track_name` | 轨段线路名、股道名或组合 |
| `station_name`、`station_name_colored` | 永久附属的普通／彩色站名标签 |

原版按标签所用对象类型统计当前选区，有对应类型时限定到选中图元，否则覆盖该类型全图。
Signal Name Labels 原版例外按选中轨段数量切换，虽标注的是信号。命令可指定
`expected_selected_graphic_ids`，绑定当下选中的 End、Edge、Signal、Station 四类对象，
原版选区变化时要求重新查看。保留原版双顶点合并标注和临时标签追加顺序。

`edge_speed` 同时传入精确的车种序号和名称。序号从 0 开始，以原版当前偏好车种表为准。
工具完成两项绑定后直接调用原版实际生成路径。原版在请求序号恰等于轨段速度表项数时
会给该轨段补一条双向 200 km/h 的原版默认行。预览以 `original_initializes_speed_row` 报告
对应轨段，实行后核对两向数值及原版速度表项数。

```python
receipt = client.worksheet_property_labels(
    handle, "edge_speed", action="apply",
    speed_type={"index": 0, "name": "Passenger"},
    expected_selected_graphic_ids=[44, 45],
)
```

站名标签由原版直接附到 Station。已附有标签的 Station 会按原版删除旧标签并连接新标签。
先预览，核对回执的 `graphic_id` 和 `old_label_id`，再通过 `expected_station_labels` 给出要替换的
全部 `{"station_id": 12, "label_id": 23}` 对。新标签的双向归属、旧标签实际删除及其他图元的存续
和顺序均在同一次原版调用后核对。附属站名标签保持普通永久类型。

其余命令创建独立临时标签。可通过[原版诊断标记入口](native-worksheet-diagnostic-markers.md)
的 `clear` 执行原版 Remove Temporary Labels。原版生成与移除可更新 dirty，回执提供前后状态。
每批最多 512 个图元或标签。Overlap 标签要求可绑定当前工作表的轨段身份。
工作表的持久保存由获准的原版保存操作完成。

原版依据为 `OTDocument` 0x4a43fc–0x4a66a4、`OTController` 0x42e710、
`OTGraphicModel.setLabel:` 0x4dc40c、`OTLabelModel.string` 0x5168c0。
原版验收覆盖选区和全图、双顶点编号、双向不等限速、空名称、0 坡度、无半径、
Slip/Overlap、两份图档同 ID 和已存在站名标签替换。随后核对永久标签原版另存、重开和临时清除后的图面。
