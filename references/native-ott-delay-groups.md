# 原版 OTT 延误分组与启用

`native_ott_delay_groups` 对应原版 OpenTrack 1.7 OTT 模式的多组延误输入。按原版的 `opentimetable / actual` 分组对象和原版运行次序准备当前专用编辑会话。原版批次开始时选择 Defined，并按已启用组的顺序逐轮应用延误。

## 数据与检查

准备原版接受的 `.txt` 文件。每行七个制表符分隔字段，依次为组名、Course ID、站码及四个数值时间字段。以 `//` 开头的注释和空行可以保留。第四至第六列提供原版计算延误的时刻。第七列按原版输入保留。工具核对文件为非空有效数据，保守接受 ASCII 组名、车次和站标识，当前上限为 256 组、20 万记录及每行 1023 字节。

调用检查时绑定 OTT 文件和当前原版 Preferences 所指的干净 `.timetable` 文件：

```json
{
  "action": "inspect",
  "source_path": "D:/RailWork/OTT/delay-groups.txt",
  "source_sha256": "<OTT 文件 SHA-256>",
  "timetable_sha256": "<当前活跃工程时刻表 SHA-256>"
}
```

回执按原版字符串排序列出 `groups`，记录每组输入行数、匹配到当前时刻表的行数和启用状态。重复访问同一站时，调用原版车次、站码和最小站序查找方法，沿同车次的记录顺序匹配。匹配数量用于数据范围核对，原版运行仍会应用该会话现有的时间窗、仅始发延误等选项。

## 启用场景

确认软件处于已授权的空闲原版 OTT 模式后，把检查中的三个绑定字段带回，令 `action` 为 `configure`，并提供 `enabled_groups` 与 `confirm_profile_write:true`。所选每组至少要命中当前时刻表的一行。可以在一次配置中勾选两组及以上。选组先后由原版排序确定，回执的 `native_run_index` 从零起算。

原版的组选择写入当前 Windows 用户的 OpenTrack 配置。该确认只授权改动原版的 `OT_RailMLLastTypeArray` 和 `OT_RailMLLastUsedFileName`。桥采用原版组对象和原版序列化方法，写后用原版解析函数核对文件路径、组顺序与 Use 标记。写入失效时尝试恢复先前两项设置和当前控制器列表，并报告回读后的状态。使用专用用户配置开展对照验收，可将这次场景选择与日常项目隔离。

原版入口 `importRailMLTimetableMultiple:`（0x69faa4）打开这个工作流。`analyzeOTTDelayFile`（0x69eacc）读取组名。`ottLoadTimetableDelayForIndex:`（0x69d44c）应用不同组的延误。`OTSim firstStart`（0x5fa85c）和 `start`（0x5faa50）负责批次选择、Defined 以及逐轮载入。现有时刻表的车次和站序来自原版工程。文件按组导入的是运行逐站延误数据，普通 RailML 时刻表导入另有入口。

原版验收已分别跑通两组，并在同一个非脚本原版进程中按一次 Go 依次完成 A37、Z91 两轮。`-scriptinit` 在第一轮结束后退出。后台会话可传入源文件和启用组，在进程内核对 Foundation 的实际应用设置域，并从原版重新解析有效组。原版导入工程后刷新交路列表，确保 OTT 能识别车次实际始发站。 [原版双轮仿真回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/ott-delay-groups-65/prepared-y2lzv0ty/bridge-live-xj66pkji/receipt.json)

独立首选项域中，原版 OTT 面板的 OK 按钮经实测启用。桥核对隔离主目录、六库及输出路径后用原版按钮确认。新原版进程从同一域冷读 TXT 路径和两组次序，并确认 A37 启用、Z91 停用。日常配置及输入保持一致。 [原版按钮和冷读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/ott-delay-groups-65/prepared-y2lzv0ty/native-ok-d780l4z_/receipt.json)
