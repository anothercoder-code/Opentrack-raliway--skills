# IVT 轨道文本导入

`opentrack_import_native_ivt_infrastructure` 将原版 IVT ASCII 制表符轨道表导入为普通、可编辑的 `.opentrack`。
按里程位置的先后顺序生成一条连续线路。输入为原 IVT `.txt`、`.tsv` 或 `.ivt`、当前图档页眉、对象形状库，
以及含站点标记时所用的原生 `.stations`。输入分别绑定 SHA-256。输出目录可包含原样复制的车站目录。

```json
{
  "source": {"path": "OTAI/workspaces/example/IVTPlatformLine.txt", "sha256": "<SHA-256>"},
  "header_document": {"path": "OTAI/workspaces/example/Header.opentrack", "sha256": "<SHA-256>"},
  "shapes": {"path": "OTAI/workspaces/example/NativeShapes.archive", "sha256": "<SHA-256>"},
  "stations_catalog": {"path": "OTAI/workspaces/example/Stations.stations", "sha256": "<SHA-256>"},
  "signal_sight_m": 500,
  "platform_areas": [{"station_sign": "PLAT", "direction": "ascending", "entry_position_m": "350"}],
  "preview_only": true
}
```

预览回执列出原行号、位置、配对端、原生轨段编号和实际保存的速度及设施。保存时提供新的
`target_directory` 并设置 `preview_only: false`。可选 `worksheet_name` 设置图档名。

| IVT 列 | 数据和写入口径 |
|---|---|
| 1 | 位置，米。严格递增，相邻差为整米。 |
| 2–3 | 递增方向、递减方向的端点名。各自写入原生配对端。 |
| 4–5 | 两个方向的公里标，单位 km。空值保留原生未设定标志。 |
| 6–9 | 递增方向四类限速，使用轨段起点行。 |
| 10–13 | 递减方向四类限速，使用轨段终点行。 |
| 14–15 | 起点行的坡度 ‰ 和曲线半径 m。空值采用原版初值 0。 |
| 16 | 起点行的隧道类型或隧道系数。 |
| 17–18 | 递增、递减方向的信号类型，绑定实际对应 End。 |
| 19 | 站码或原生车站目录中的站名。 |

四类限速写入原生索引 `0` 到 `3`。用于仿真时，`.run` 中的 `TrainType` 顺序与文件的四类依次对应。
首行的递减方向限速和末行的递增方向限速、坡度、半径、隧道属于边界输入。它们没有对应轨段，回执会列出。
用空行或 `//` 行写注释。尾部设施字段允许省略。数字接受点或逗号作为小数符。当前每条线路支持 2–1,000 行，
1022 字节以内的行内容，最多 100 个方向信号。分支和跨工作表连接需要额外拓扑数据。

隧道支持空值／`No Tunnel`、`Tunnel single, smooth`、`Tunnel double, smooth`、`Tunnel single, rough`、
`Tunnel double, rough`。数值可取原生可精确表达的 0.5 到 6.0（步长 0.1），或 7 到 50 的整数。
信号支持 `Main Signal`、`Main/Distant Signal`、`Distant Signal`、`Shunting Signal` 及已映射的二、三、四显示
类型。主信号可带 `home`、`block` 或 `exit`，缺省为 `block`。文件列里是信号类型，生成的信号 ID 使用
`IVT_<导入行序号>_A/D`。默认视距为 500 m，可随请求指定。虚拟信号、车载信号、停车标及其他特殊类型
须通过各自写入入口处理。信号显示与联锁需根据运行场景验证。

第 19 列按现有目录精确查找单一站码。默认写入图档上的点式站点，可在多行重复标记同一个站点。
站台停车范围可用 `platform_areas` 明确指定，起点必须是该方向相邻的轨段边界，参考端须有主出站信号，
并有足够的两端拓扑边界。停车区域信息由调用方补充。原版 GUI 为已导入车站生成的蓝底文字标签和折行排版
属于单独的图面样式。图档可继续使用已注册的进路、路径、交路及时刻表工具编排服务。

## 原版验收

教学文件生成 350、300、150、300、200 m 五个轨段、四类独立双向限速，以及原生站点和方向信号。
服务 IVT01 使用两个补充的 300 m 停车区，原版于 10:22:05 在 650 m 处停稳，停车 120.0 秒，继续开行，
并于 10:24:58 抵达 1,100 m 的 Facility East。原版 `.gradient` 验证前段 +2.5‰、650–800 m 段 −2.5‰，
`.radius` 验证 800 m 和 1,200 m，`.tunnel` 验证 350–800 m 为连续隧道范围，`.kmpos` 验证两向公里标。
运行途中三个实际主信号及站点的位置为 0、650、1,100 m。四类限速和反向远方信号由原生存档回读确认。

在原版 GUI 中对照导入时，打开一张空白工作表，加载对应车站目录，进入 `Functions → Exchange Infrastructure Data →
Import Infrastructure Data → IVT`，选取原始 ASCII 文件，在预览中选中全部有效行并执行 Create。带 IVT 的原版
手册为 E1.6 §9.8，打印页 143。映射依据包括原版 1.7 程序的 `0x430b14`、`0x54a1cc`、`0x549bf8`、
`0x4a7d84`、`0x4a924c` 与隧道函数 `0x4956d8`。

## Siemens 连续线路

`opentrack_import_native_siemens_infrastructure` 使用相同的 `source`、`header_document`、
`shapes`、`stations_catalog` 和新 `target_directory`。必填 `default_directional_limits_kmh`，
用四组 `[递增方向, 递减方向]` 填写目标原版车种序及建轨默认速度。Siemens 文件的速度 1
写入第一类的两个方向。其他类别保留已明确绑定的工程默认值。

ASCII 输入的八列依次为累计米数、速度 1、坡度 ‰、半径 m、隧道代码、站名、时刻、备注。
速度、坡度与半径按原版继承空字段，代码 2 写原生隧道类型 3。站名须与已绑定原生站库完全
相符。原版的 `Start Station` 和 `End Station` 提示会跳过。时刻与备注随存档回执保留，
车次时刻表使用独立的运营写入入口。当前支持位置递增、相邻差为正整米的一条连续线路。

按本机反编译列格式构造的验证文本搭配已有 Facility 站库和原生图档形状。
保存后的里程、分方向车种速度、曲线、坡度、隧道及站点以冷回读核对。

## SBB ZLR 连续线路

`opentrack_import_native_sbb_zlr_infrastructure` 使用同一套工程模板和四类双向默认限速。
在单图档连续线路可写双向限速、方向端公里标、坡度、半径、隧道类型和按原站库匹配的点站。
累计公里差按本机原版的单精度规则取整至米。第十列有 H 或 V 时，通过
`signal_template.worksheet` 绑定真实图档和 SHA-256，再用 `signal_template.signal_id` 选择原生信号设置。
相同累计位置、相同显式公里标的连续互补 H/V 行可写为一个组合信号，其他已审定距离仍严格递增。
已用按原版解析函数构造的文本和 Demo 原生文件验证。冷读与预检证据与本仓库分开存档

## Bentley Rail Track 平纵断面

`opentrack_convert_bentley_railtrack_to_ivt` 读取 SHA-256 绑定的 Bentley 报告。
`orientation` 选择 `horizontal` 或 `vertical`，分别恢复平面的直线及圆曲线，或纵断面的线性坡段。
输出沿用本机转换器的原版 IVT 表头、列序和字段精度。将保存的 IVT 连同工作表和对象样板交给
`opentrack_import_native_ivt_infrastructure`，可另存为可编辑的原生工作表。
两条链路使用按本机转换函数构造的报告和原版 Demo 图档完成冷读。厂商样本仍待核实。
冷读与预检证据与本仓库分开存档

## BVConsulting / Banverket 格式 6

`opentrack_import_native_banverket_infrastructure` 对应原版 **Import Infrastructure Data (BVConsulting-Format)**。
绑定 `source`、`header_document`、`shapes` 的路径和 SHA-256。按目标车种顺序填写
`default_directional_limits_kmh`，每项为 `[沿文件创建方向, 反方向]`。站点字段需要绑定既有
`stations_catalog`。信号字段需要 `signal_template.worksheet` 和 `signal_template.signal_id`，用原生
样板明确目标 Inspector 设置。默认使用 Windows-1252，也可为已转换的文本显式选择 UTF-8。

信号描述支持原版格式 6 和格式 7 共用的内置信号名称。原版格式 6 四行对照验证了限速开始信号、应答器、虚拟两态出站信号和供电开启信号。原版直导与正式发布均另存并独立重开，逐个核对信号方向端、类型、角色、虚拟位和其余已记录的归档字段。 [专用信号原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-special-signals-wt0c9b83/receipt.json) · [正式候选原版另存回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-special-signals-published-eodtnb1m/receipt.json)

| 原文件列 | 原版数据 |
|---|---|
| 1–3 | 累计位置（m）、两个配对端共用的名称、公里标（km） |
| 4–5 | 工作表 X/Y。原版按整数读。缺 X 时步进或换行，缺 Y 时沿用当前图面高度，初始高度取工作表视图框和 `y_offset_pt`。 |
| 6–8 | 沿文件创建方向的三类限速。轨段起点缺值时，沿用前一已选起点的有效值。 |
| 9–11 | 反向的三类限速。轨段终点缺值时使用该车种的建轨默认值。 |
| 12–14 | 轨段起点的坡度（‰）、曲线半径（m）、隧道。缺值向后沿用。 |
| 15–17 | 两方向的信号类型描述，以及既有站库中的站名或站码。 |

数据保持文件顺序。可用 `selected_source_lines` 选择实际参与 Create 的文件行号。空公里标先在全部
数据行中按原版公式补齐，再应用行选择。轨段实长按相邻选中行的累计位置绝对差取整，取整后为零的行
不创建轨段。X 向左时按原版调整配对端图面朝向，文件方向仍决定限速和信号绑定。第四类及后续车种
使用请求指定的建轨默认值。站名查找不区分大小写，未匹配时按确切站码查找。多个同名站须明确消歧。
格式 6 的数值隧道系数以句点识别小数，乘 10 后按原版精度向零截断。逗号小数只读逗号前的数值。
匹配站点按原有目录绑定两个配对端，站点模型在参考点上方 15 点建立。
每个新站生成一枚站名标签，采用隔离原版会话记录的站点参数 `7/4/1`。标签使用黑字白底、14 点
Helvetica 粗体，外框左边距站点参考位置 21 点。空站名保留站点绑定，超出 Windows-1252 或含控制字符的
站名也保留绑定，回执记录标签省略原因。默认将标签垂直居中于站点参考位置。可传入
`station_label_template` 的工作表路径和 SHA-256，按确切站码复用每个站的已存外框底边与站点 Y 坐标之差。
模板须为每个生成标签的站提供一枚未旋转、与站点双向绑定的唯一标签。新标签的文字、字体和横向位置由目标图生成。

Dalarna 论文图 13 中可见的 13 行已按前六列重建。原版预览全选并创建 13 对方向端和 12 条轨段。原版保存及新进程重开核对了 `Dvärgsi 121` 字符、重复 BI 顶点各自的坐标、小数 X 坐标读整、空公里标补齐和首类沿文件方向 200 km/h。复验输入使用 Windows-1252，图中未显示的第七至十七列留空。 [论文图 13](https://du.diva-portal.org/smash/get/diva2%3A518219/FULLTEXT01.pdf#page=22) · [原版十三行回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-published-extended-sxd2rpez/receipt.json)

同一输入由正式工具发布新工作表。原版另存后由新进程重开，两次图形快照一致。正式工具和原版图档的档案对照逐一核对了配对端关系、名称、坐标、公里标、轨段数据和三类双向限速。空限速使用该原版测试会话的 200 km/h 默认设置。 [正式工具复验回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-candidate-_b9sispp/receipt.json)

另用隔离站库让原版建出两个新站，按原版首次保存及重开归档补齐正式工具的站名标签。正式工具生成件经原版另存和独立重开，核对两站的标签文字、颜色、字体、外框尺寸及双向引用。原版首个标签受创建前选定字体影响，纵向比工具居中结果高 1.5 点。 [新站标签复验回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-candidate-stations-i3h0npza/receipt.json)

将原版重开后保存的工作表作为标签模板，BVAW、BVAE 分别复用 `−13.5 pt` 和 `−15 pt` 的纵向偏移。正式工具候选经原版另存和第二个原版进程重开，两站标签的纵坐标与原版创建值均相差 0 点，拓扑和标签归属一致。 [模板对照回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-candidate-stations-dxz8j3zx/receipt.json)

将隔离目录中的 `Diamond AW` 改为 `DIAMOND AW` 后，原版和正式工具仍将 BV-A 的两个方向端绑定到 AW，BV-D 继续绑定 AE。正式候选的标签保留目录原文。原版保存及独立重开一致。 [站名大小写回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-71-station-name-case-lzm1hi1m/receipt.json)

需要由原版直接 Create 时，`make_banverket_native_import_plan` 将源行整理为 17 列 Windows-1252 CRLF 表，保留原行号和预览映射。隔离工作表旁暂存为 `Banverket.txt`，向 `native_banverket_stock_import` 提交暂存表 SHA-256、预期预览和按文件顺序的零基选行。桥在 Create 前核对文件散列，并逐行读取原版的里程、端名、双向信号和站名五项预览。使用五行自编表全选及跳行，原版分别生成四段和两段，保存及独立重开核对两向限速、坡度、曲线半径、隧道、信号和站端。图快照从原版字符串读取 Unicode 端名，与保存档一致。同一输入经正式工具发布的两份候选图档另由原版保存、独立重开，逐组与直导结果核对。 [通用原版导入回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-general-71-_nb85xhg/receipt.json) · [正式工具的原版另存及重开](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-general-candidate-71-d49m7b0h/receipt.json)

另用自编双向表导入十架主信号和四段非对称限速轨道。原版搜得八条进路，桥以 Unicode 读取含瑞典字符的名称，与保存和独立重开的归档一致。AW→AE 和 AE→AW 各在原版单独运行一列车，均走完全程 1,920 m。占用按各自方向通过四段，分段速度样本在各向存档限速内。 [原版双向行车回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/banverket-sim-71-08109vad/receipt.json)

保存时填写新 `target_directory` 和 `preview_only: false`。回执列出行号、原生端点、轨段实长、
双向限速、公里标、工作表坐标和信号及站点的绑定。

图档使用当前原生图档布局和已有工作表视图框，支持最多 1,000 行。信号覆盖主信号及远方组合、
已审二至四显示类型、远方和调车信号及其虚拟选项。特殊运行信号需要对应的独立配置。
完整厂商样本到位后可复核原版 Create 出图、站点附属标签、样板颜色和信号显示。
源静态依据为 `0x430c24`、`0x54a1cc`、`0x551358`、`0x5516c4`、`0x549bf8`、`0x4a7d84`
与 `0x4a924c`。此入口交付普通原生工作表与已绑定的源站库。原版窗口已用自编夹具及历史图示可见行完成导入、保存和重开。完整厂商文件仍待取得。
