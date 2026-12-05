# 原版工作表诊断标记

白名单桥的 `worksheet_diagnostic_markers` 操作接受已绑定的 `doc_handle`。
`inspect` 回读该图档当前内存中的条件命中项。`mark` 把绑定的原版工作表置前，
按请求顺序调用原版 Functions → Markers 动作。回执列出规则对应的对象 ID 和同顺序的新
原生临时标签 ID，并校对实际标签数量、类型、归属工作表及前后的未保存状态。

```python
receipt = client.call("worksheet_diagnostic_markers", {
    "doc_handle": handle,
    "action": "mark",
    "rules": ["ungrouped_station_vertex", "main_signal_without_routes"],
})
```

| 规则 | 原版动作 |
|---|---|
| `vertex_kilometre_conflict` | Mark Vertices with Kilometre Point Conflict |
| `vertex_kilometre_difference` | Mark Vertices with different Kilometre Points |
| `ungrouped_station_vertex` | Mark ungrouped Station Vertices |
| `edge_kilometre_conflict` | Mark Edges with Kilometre Point Conflict |
| `edge_without_instrument_area` | Mark Edges not belonging to an Instrument Area |
| `edge_with_multiple_instrument_areas` | Mark Edges belonging to multiple Instrument Areas |
| `main_signal_without_routes` | Mark Main Signals without Routes |

原版逐规则决定范围。图档中已选中该规则对象类型时，只检查已选中的该类型对象。
否则检查图档中该类型的全部对象。可用 `expected_selected_graphic_ids` 绑定当前选中的
End、Edge、Signal ID 集合，核对成功后执行。空数组表示这三类对象均未选中。选择状态以
`inspect` 回执为准。规则列表不允许重复，每条规则、当前选区或清除批次最多回执 512 个 ID。

两个 Instrument Area 规则要求原版会话处于已获许可的 OTD 或 RTSE 模式，与原版菜单的出现条件一致。
使用 RuntimeBridgeSession(..., edit_otd=True)，或由白名单启动器使用 --edit-otd 执行原版编辑会话。
启动器使用原版 -otd 与 -psmdebug 参数。原版校验 OTD 许可，-psmdebug 禁用原版 SOAP 自动启动计时器。
该模式与原版仿真观察模式互斥。
任何规则权限或输入不匹配都会在开始前返回。原版允许重复添加临时标记，重复执行
`mark` 会产生新标签。读回异常时先检查图面上的已有标记。

在普通编辑会话中，可单独以 `inspect` 请求 `inspect_instrument_area_coverage`。它按当前轨段选区调用原版 `numberOfInstrumentAreasForEdge:`，在 `instrument_area_counts` 中逐条返回 `model_id` 和 `count`。未选中轨段时检查全图。本规则只接受单独读取。用原版另存并重开的工作表实测，轨段 20 和 37 各覆盖一次，21 覆盖两次，22、23 和 32 为零。只选 21、22、37 后读回 2、0、1。过期选区、生成标记和混合规则请求均被拒绝，图快照及保存状态一致。原版两条 Instrument Area 标记仍要求相应许可。 [原版只读计数回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/instrument-counts-46-yuqgt8va/receipt.json)

```python
cleared = client.call("worksheet_diagnostic_markers", {
    "doc_handle": handle,
    "action": "clear",
})
```

`clear` 与原版 Remove Markers 使用同一路径，删除该工作表当前的全部临时标签，
包括由其他原版标签命令产生的临时标签。回执含删除的原生 ID 和删除前后的
`dirty`／`topology_dirty`，供调用方判断当前原版会话的保存状态。

只读计数加入后，原版复跑五条普通标记规则。两张工作表中相同的图元编号分别绑定各自标签。选区和清除回读通过，独立检查点仍保留原永久标签。 [普通标记复验回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/diagnostic-markers-46-d9bgb0ns/receipt.json)

原版静态依据为主菜单 0x412cb4、`OTDocument` 0x4a6a44、0x4a6c24、
0x4a6e58、0x4a708c、0x4a7384、0x4a759c、0x4a7798、0x4a692c 和
`OTDocView` 0x4ae9dc。原版验收应包含每条规则的正反例、连续两个打开图档的同 ID
以及临时与永久标签并存的清除对照。
