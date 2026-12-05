# 原版列车制动计算

`opentrack_calculate_native_train_braking` 在 `ai` 和 `all` profile 中可用。
请求提供 `train_catalog`（原版 `.trains`）和 `depot_catalog`（配套 `.depot`），
两者均为 `{path, sha256}`，路径相对于配置的数据根目录，并在 `OTProjects`
或 `OTAI/workspaces` 下。再提供存档中的精确 `train_name`、`start_speed_kmh`、
`target_speed_kmh`（0–1000 km/h）和 `allow_native_launch: true`。

工具在有授权记录的 Windows 原版环境启动一个专用的 OpenTrack 子进程。原版解档 TrainList 和
Depot，按名称选中原版 Trains 表中的记录，填写计算面板速度单元格并执行
`OTTrainController goPressed:`（原版 1.7 地址 `0x006d3210`）。返回编组限速、
请求速度、夹限后的实际速度、制动距离（米）、制动时间（秒）、两个结果单元格的原始显示文字
和两个存档的 SHA-256。计算动作按原版约定处理目标速度为零、目标速度不低于起始速度、
0.1 秒的积分步，以及单点减速度表的解析距离分支。工具在采集结果后关闭专用进程，期间无仿真
启动，无工程或车库发布。

实现边界包括原版当前 TrainList 和 Depot 结构、原版 Windows ANSI 可无损表示的名称和路径、
1–1024 个编组车辆以及最大速度为正的编组。需要积分时，桥支持有限的负制动率
（−20 至 −0.02 m/s²），减速度数组最多 1024 行，计算请求限时 20 秒。待统一验收时，应以同一
`.trains` 和 `.depot` 从原版 Trains → Calculate 界面核对两种结果单元格、
限速夹限、停到零、反向速度区间、单点和多点减速度表。

## 导出原版整列车牵引力和阻力曲线

`opentrack_export_native_train_curves` 在 `ai` 和全工具 profile 中可用。
填写同一编组的 `train_catalog`、`depot_catalog`、精确 `train_name`、
`allow_native_launch: true`，并指定新的 `target_directory`。两份源档案均以 SHA-256 绑定。
目标使用相对数据根的路径，父目录应已存在。

工具以同一专用原版会话解档编组和车库，调用整列车的原版计算。速度从 0 起每
1 km/h 取一个有效点，直到不超过编组最高速度的最后一个整数。原版牵引力和阻力统一
以 kN 输出，采用原版 `OT_Plot`、`OT_Zv` 和 `OT_Rv` 的文本格式。两份文件
`OT_Zv.txt`、`OT_Rv.txt` 经点列回读后写入一个新目录。回执含源档 SHA、精确编组名、
点数、两份文件路径和 SHA。保留前后源档哈希核对，不启动列车仿真。

原版 Trains 导出依据为 `OTTrainController` 的 `0x006d3658` 和 `0x006d3a4c`。
文件说明行标注 Skill 发布来源。统一验收用原版界面输出对比单机和混合编组的全部速度点、
末点、牵引力单位、阻力单位及 Plot 重新打开结果。冷读文件是格式核验，原版逐点对照另取证。
