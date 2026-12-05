# 保存态冲突类别顺序与配色

OpenTrack Preferences 的 Conflict Categories 与 Train Categories 分开保存。
`opentrack_inspect_saved_conflict_categories` 读取当前原版 `.trains` 的冲突类别，
按归档顺序返回显示名称、类别码、启用状态和已识别的颜色。用工作区相对路径和 SHA-256
填 `source`。

`opentrack_edit_saved_conflict_categories` 在一次候选中按所给顺序执行
`operations`。每项填写读取到的精确 `name` 与 `category_type`。

| 动作 | 字段与结果 |
| --- | --- |
| `move_up` | 在当前数组中向前交换相邻一项。 |
| `move_down` | 在当前数组中向后交换相邻一项。 |
| `set_color` | 用 `rgb` 指定三个 0–255 的整数，写入不透明校准 RGB。 |

数组边界的移动无变化。默认预览返回调整前后数组和每一步结果；确认后以
`preview_only: false` 和新的 `target_path` 保存同扩展名文件。冷读核对完整
TrainList 对象图、记录顺序和颜色。校验同一源文件的 SHA-256，并保留车辆、普通车种、
所有原有类别码、启用位与其他记录及引用。整批无变化时返回报告。

原版上、下移分别见 `OTTrainList.upConflictCategoryAtIndex:`（0x006d9370）
与 `downConflictCategoryAtIndex:`（0x006d93d4）。颜色由 Preferences
回调（0x0057e77c）写入 `OTConflictCategory.setCategoryColor:`（0x0040f690），
该颜色随类别归档。原版 `OTTrainList.initWithCoder:`（0x006d9644）读取现行
列表后按固定 `categoryRank` 再排序（0x006d9328、0x0040f808、0x0040f6dc）。
所以回执能证明磁盘中写入的顺序，关闭后原版另开仍会按其内置秩显示；
单次原版活动会话内的顺序和颜色仍需单独验收。

## 活动 Preferences 会话

在授权的 Windows 原版会话打开 **Preferences → Conflict Categories**，使
该窗口成为活动窗口。桥的 `native_conflict_categories` 用 `{"action":"inspect"}`
读取原版表当前显示的业务顺序、零起始选中行、类别字段、各颜色的原版归档 SHA-256
及整个类别数组的 `categories_sha256`。`selected_index: -1` 表示尚未选中。

| 动作 | 输入 |
| --- | --- |
| `move_up` / `move_down` | `selected_index`、`expected_name`、`expected_category_type`、`expected_categories_sha256`。先在原版表中单选该行，用同一会话的观察结果填写。 |
| `set_color` | 上述四个核对字段，另加 `rgb`，三个 0–255 的整数，表示不透明校准 RGB。 |

桥从 Preferences 的原版 outlet 绑定可见表，并与其当前 `OTTrainController` 的
`OTTrainList` 核对。上下移执行原版 `upConflictCategoryPressed:`（0x0057e634）
或 `downConflictCategoryPressed:`（0x0057e6d8），核对原生列表仅交换两项、
表在原版动作后选中移动的类别、列车目录被标记为待保存。边界行返回
`changed: false`。配色使用原版校准色和同一个 `NSColorWell`，随后执行
`conflictCategoryColorChanged:`（0x0057e77c）。表的原版选中行更新回调
（0x0057e3e8）也通过同一 well 的 `setColor:` 注入颜色。回读比较生效颜色的
原版归档 SHA-256，核对其他类别及顺序，保留原版刷新后的选中行。已有颜色可能来自
其他颜色空间，读取时提供归档 SHA-256。

如果选择或类别指纹变化，先重新观察。若原版动作已尝试而回读失败，先检查同一
会话的表和待保存状态再决定是否重试。桥动作报告 `saved: false`，保存候选通过
已有的归档或数据库导出功能单独执行。原版 `doAutoSave`（0x00411ad0）遍历工作表
文档。目录保存后另开会按内置类别秩重新排列。

后台可先对精确的 `source_path`、`source_sha256` 执行 `bind`。每次用同一绑定和
审核行调用 `select`，再带完整绑定移动或改色。原版操作、重导和新进程冷开已实测。
同一原版运行图的两种时间轴方向均核对了四个冲突标记的位置和配色，关闭冲突图层后标记消失。
