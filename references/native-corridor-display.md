# 原版运行图显示

`native_corridor_display` 操作原版 Train Diagram Inspector 中的图层。用 `source_path` 与
`source_sha256` 绑定当前会话中唯一已打开的 `.otsimcor`。编辑会话可直接使用。在原版 GUI 仿真
会话中，运行图须位于该运行的项目目录，仿真须暂停或停止。回执核对调用前后的原版仿真时刻。

`action: "inspect"` 读取运行图当前选项。Inspector 已显示该图档时，回执同时给出原版控件值、
启用状态与菜单标签。`action: "apply"` 接受 `settings` 中的一项或多项，变更需原版控件受理。
必要时先按原版流程将 Inspector 指向目标运行图，再操作控件。已经等于目标值的字段无需重放回调。

`export_native_corridor_eps(source_path, source_sha256, target_path)` 和 `export_native_corridor_tiff(source_path, source_sha256, target_path)` 分别使用原版 Save Picture 的 `OTCorridorDocView.dataForEPS` 和 `dataForTIFF` 渲染当前图层。目标为尚不存在的本地 `.eps` 或 `.tiff` 文件。回执含文件散列和渲染时的图层状态，核对源档、图档身份、仿真时刻及当前设置后发布。

| `settings` 字段 | 原版行为 |
|---|---|
| `route_occupations` | 显示进路预留及释放占用阶梯。原版需要许可。 |
| `occupation_direction` | `direction_1`、`direction_2`、`both` 分别对应原版 tag 1、2、3。原版按列车首尾事件的图定里程判断方向，tag 1 为里程递减，tag 2 为里程递增。原版需要许可。 |
| `single_track_sections` | 分色显示单线区段。是否启用由原版单线区段数组决定。回执给出实际区段数，数组为空时画面没有对应区段。 |
| `schematic`、`conflicts` | 显示线路示意与冲突图层。 |
| `legend`、`settings_overlay` | 显示图例和原版设置摘要，取决于当前窗口是否提供相应控件。 |
| `train_numbers`、`train_descriptions` | 显示车次编号和列车说明。 |
| `actual_timetable`、`planned_timetable` | 显示实绩或计划时刻。 |
| `full_station_name`、`kilometer_markers` | 显示站全名和里程。原版里程开关同时把 Inspector 当前单位复制到图档，回执记录实际 `unit_type`。 |

除方向外各选项接受布尔值。操作返回控件当前值、实际调用的 Selector、原版图档前后标志位、方向
以及当前单线区段数。方向菜单在回执中保留各 tag 的原版标题，便于核对当前安装语言的显示。
方向过滤只决定画哪一方向的阶梯。是否有阶梯或单线分色，仍取决于原版同一次仿真的运行图数据及
当前原版的绘制状态。

各布尔图层由 `OTCorridorDocument.encodeAnInfo2`（`0x004456c4`）编码。
方向和单位分别由原版 `encodeWithCoder:`（`0x004446f0`）序列化，GModel 编码器也写入对应字段。
`apply` 调用当前 Inspector 的原版回调并将工作表标为待保存，磁盘源图的 SHA-256 在操作前后核对。
应经原版保存流程保存后再做重开和导出。原版验收已用窗口截图、Save Picture EPS 和打印 PostScript 核对逐方向阶梯、双向叠加、单线分色与图例，保存重开继续保留图层设置。证据见验收台账 #79。

核心依据为 `OTTInspector.showRouteOccupationPressed:`（`0x006b7c8c`）、
`showRouteOccupationMenuChanged:`（`0x006b7d28`）、`showSingleTrackPressed:`（`0x006b7b20`）、
Inspector 绑定（`0x006b822c`）及 `OTCorridorPlotView` 的方向过滤（`0x0044add0`）。
