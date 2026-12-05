# ETC 格式 4 工作表导入

适用于已静态核对的 Windows OpenTrack 1.7 格式 4 原版入口。原版菜单通过 `OTController.importNetworkDataETC:`（`0x430cfc`）进入 `OTOutputController.importNetworkDataInDoc:importFormat:`（`0x54a1cc`）。原版菜单受完整版许可和当前活动工作表限制。

OpenTrack 官方接口表列有 ETC 基建导入。其转载的 ETC Transport Consultants《Subjects + Facts》2002 年第 1 期报道记载了吕贝克港务公司、柏林－勃兰登堡铁路试验与技术中心项目公司、DB Projekt Verkehrsbau 柏林项目中心及 Alcatel 的仿真项目。公开附件为单页报道与图示，可用于追查项目档案。原始格式 4 输入仍待取得。 [官方接口表](https://www.opentrack.ch/opentrack/opentrack_e/opentrack_e.html) · [ETC 当期报道](https://www.opentrack.ch/opentrack/images/ETCArtikel.jpg)

## 预检与发布

1. 用 `opentrack_inspect_native_etc_format4` 读取 `source.path` 和 `source.sha256`。通过 `offset`、`limit` 分页核对原始行号、累计距离排序、本行字段和相邻名义长度。
2. 调用 `opentrack_import_native_etc_format4_infrastructure`。继续使用同一 source SHA-256，提供已审原生 `header_document` 和 `shapes`。含站点时传入准确的 `stations_catalog`。已匹配的站码写入站对象引用，目录缺项保留未绑定的站点端。提交 `selected_source_lines`，按累计距离递增列出 2 至 1,000 条明确审过的源行。预览报告逐项列出已选和排除的候选行。只有所选区段缺少有效速度时才需提供 `default_directional_limits_kmh`，按两类车依次提供 `[上行, 下行]`。无需补入的方向可以填 `null`。
3. 核对预览的两方向半端、每条轨段长度和速度、站点绑定和信号。确认后把 `preview_only` 设为 `false`，填写新的 `target_directory`。可指定 `worksheet_name`，默认 `ETCWorksheet.opentrack`。有站点目录时输出原目录的完整副本 `ETCStationCatalog.stations`。输出是可编辑工作表候选，配套 .run 与运营数据另由项目工作流绑定。

## 格式和保存规则

- Windows-1252 制表符行最多 15 列，依次为公里标、累计距离 km、坡度‰、半径 m、隧道代码、两类上行速度、两类下行速度、方向端属性、信号标签、方向端名称、站码、线路名称、轨道名称。数值和格式标签使用 ASCII，名称可使用 Windows-1252 字符。首字段为十进制位置，允许小数逗号。只接受空行、`//` 注释和能够无歧义识别的记录。前导制表符、额外字段、重复或模糊累计距离拒绝写入。
- 原版预览采用 `OTExchangeElement.compareDistance:`（`0x4da834`）排序。`importCreatePressed:`（`0x549bf8`）使用相邻已选累计距离的绝对差。换算成 float32 米数，经 `0x6def2c` 加 0.5 截断成正整数米。候选拒绝生成零长度和超出有符号 32 位整数的区段。
- `createVerticesAndEdgesFromArray:lastImportedEnd:callIndex:yOffest:importFormat:`（`0x4a7d84`）为格式 4 的出段应用起点行的线路和轨道名称、坡度、半径和隧道。空的坡度、半径及隧道沿之前选中行的值补足。隧道代码 `0`、`1`、`2` 分别写入原生 Track Type 1、2、3，初始默认 1。
- 每条轨段的上行限速取起点行，下行限速取终点行，两类车分别写入。末行之前，各列独立沿已选行继承最近的有效值。末行只用本行的下行速度。所需速度仍缺值时，原版保留新轨段从 Inspector 取得的同类同向值。候选用显式提供的同类同向默认值，缺值时指出缺少速度的行和类别。
- `setAttributesOfEnd:withExchangeElement:importFormat:`（`0x4a924c`）在具名方向端写公里标和名称，`is` 与 `az` 分别给两个方向端写绝缘节或计轴器。信号支持 `Hv`、`Hs`、`Vs`、`Ht`、`Rs` 及大小写不敏感的 `ba`（原版类型 44）。`SG` 把信号装在具名方向端的配对端，其他已审属性装在具名端。候选使用生成的 `ETC_` 信号名、原版格式 4 的显示标志 `640` 和未设置的警告速度 `−1`。视距由 `signal_sight_m` 指定，默认 500 米。其他未审标签拒绝写入。
- 工具通过独立 typedstream 回读核对物理分段、起止方向端、名称、公里标、坡度、半径、隧道、速度、探测标记、信号身份及站点。绘图沿用导入面板默认偏移，在视图内侧 30 点起绘，按原版的 30 点步长和视图宽度换行，并在两处转角互换配对端的绘图朝向。所选线路超出图面高度时，候选报出源行号。

自编四行夹具已在原版通过菜单导入、保存和新进程重开。三段的原版归档回读确认两类车的上下行速度分别取自相邻起点行和终点行。厂商互通待取得可确认来源及版本的输入后复测。[原版夹具回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-format4-15-do40jm7b/receipt.json)

另在既有 Diamond 工作表用原版选择 A、C、D 三行，保存后重开回读，得到 821 m 和 430 m 两段。`SG` 信号在配对端，其余两架信号在各自具名端，C 的两个方向端均带计轴器。同一源表通过正式工具生成候选，原版打开并另存后再次核对信号方向、计轴器和轨段。 [部分选行及正式候选回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-signal-sides-15-9fiqhx8m/receipt.json)

省略字段对照用全空限速的两行输入测得本次原版 Inspector 的两类双向默认限速均为 200 km/h。四行输入另核对起点和终点的缺失速度采用该默认值，中间行沿已选行继承速度、坡度、半径和隧道。原版保存件经新进程重开。同一输入和实测默认值驱动正式发布器，原版另存候选后，三段的长度、双向限速、坡度、半径和隧道逐项一致。 [省略字段对照回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-omissions-15-wojiftxn/receipt.json)

四行信号对照中，原版将 `SG + BA` 装到配对端，将小写 `ba` 装到具名端，均保存为类型 44。`Hs` 与 `Hv` 对照分别保存为类型 1 与 2。正式工具使用实测的 400 米视距生成候选。两份原版保存件经独立进程重开，逐架核对方向、类型、角色、位置、显示、警告速度初值、显示码归属与相对绘图位置均一致。原版与正式工具各自分配图元 ID 和信号名。 [四行信号对照回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-balise-sides-15-wpdph3ky/receipt.json)

目录缺少输入行中的站码时，两个方向端仍保留站点类型 `2`，站对象引用留空。工具将该站码、源行和方向端 ID 列入 `unbound_station_markers`。以仅移除 AW 的隔离目录复验，ETC-A 保留两个未绑定站点端，ETC-D 双端继续绑定目录中的 AE。原版直导和正式候选均经另存与独立重开。 [目录缺站回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-missing-station-15-b7z0rbjj/receipt.json)

半径字段按原版读取逗号前的数字，并保留句点小数。原版把 `850,5`、`850.5`、`-450,75` 分别保存为 850、850.5、−450 m。正式候选按同样规则发布后，经原版另存和独立重开逐段一致。坡度继续转换小数逗号。 [半径对照回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-radius-15-cbkoxs8x/receipt.json)

## 在原版工作表导入

用 `make_etc_native_import_plan(blob, selected_source_lines)` 准备原版输入。计划保留物理数据行顺序和列值，统一为 15 列 Windows-1252 CRLF，补齐省略的末尾空列，去除注释和空行。预览按累计距离递增返回源行号和零基选择索引。随后将 `canonical_tsv` 保存为已打开的工作表副本旁的 `ETC.txt`。

通过 `native_etc_stock_import` 提交该干净工作表的 `doc_handle`、工作表的 `source_sha256`、规范化表的 `source_path` 和 `table_sha256`，以及计划返回的 `expected_preview`、`selected_rows`。原版预览逐行核对公里标原文本 `position`、累计公里原文本 `distance`、端名 `forward` 和空配对端名称 `reverse`，再应用 Create。回执含实际核对的预览和索引。完成后可用原版保存并独立重开。

乱序五行表在另一个工作表副本中实测。全选生成 300／480／395／425 m，跳行生成 780／820 m。两份原版保存件和正式候选另存均经独立原版进程重开。错报规范化表散列和错报累计距离均在 Create 前被拒，图面与磁盘文件一致。 [ETC 通用原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-general-15-ul66off2/receipt.json)

同一组乱序输入另用含德语名称的 Windows-1252 自编表验证。原版预览保留 `Köln-West`、`Überholung`、`Düsseldorf` 和 `Böschung` 等端名。跳选后两段为 780／820 m，实时图和保存档均保留 `Rheinbrücke`／`Äußerer Ring` 两个线路名及 `Gleis Süd`／`Gleis Ost` 两个轨道名。原版直导与正式候选的保存档均通过独立重开。 [Windows-1252 原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-windows1252-15-8b73fw_7/receipt.json)

在 `300×150 pt` 工作表的十四行自编表上，原版直导与正式发布均经原版另存和独立重开。逐一核对十四对端点的坐标、两个换行端的朝向和十三段轨长，三条绘图水平线分别位于 `110`、`80`、`50 pt`。 [窄工作表原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-layout-15-7pk9v3nj/receipt.json)

## 导入后原版开行

以四行自编表的原版导入归档为基础，只在试验副本的 AE 方向端 `82` 补设出发信号 `87`。原版搜得进路 `82→77→71→67`，以导入时在 AW 配对端生成的 `SG` 主信号 `75` 终止。搜路保存件经独立原版进程重开，随后按该进路建立径路、交路及车次 `ETC15-REV`。

原版记录列车 10:21:00 从 AE 发车，10:22:58 到达 AW，行驶 1,251 m。占用日志确认依次经过导入轨段 `85→80→74`，分段长 430、570、251 m。三段远离换段处的采样峰值分别为 42、51、51 km/h，均在该车次对应的下行限速 42、51、63 km/h 内。原始输入、导入归档和日常配置的散列检查通过。 [AE→AW 原版实跑回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/etc-sim-15-lpd691mq/receipt.json)
