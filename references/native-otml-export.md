# 原版 OTML 基础设施导出

`native_otml_export` 使用 OpenTrack 1.7 的原版 `OTController.exportNetworkOTML:` 菜单动作。
当前活动工作表使该菜单可用。经由菜单触发的 `OTOutputController.exportNetworkOTML`
沿原版文档列表顺序收集同一会话中的全部已打开工作表，写入同一组 `otml.xml` 和
`otml.dtd`。桥检查原版 `isLicensed` 与 `versionAllowsSaving`。

1. 在获准的空闲编辑会话打开完整的已保存工作表集合。选择其中一张作为活动工作表，
   准备其 `doc_handle` 与 `source_sha256`。按原版文档列表顺序准备
   `documents=[{doc_handle,source_sha256},…]`。
2. 调用 `native_otml_export(action="inspect")`，一并传入活动工作表的两项参数和
   `documents`。读取回执的 `stations_path`、`stations_sha256` 和
   `stations_live_archive_sha256`。工作表和原版配置的 Stations 目录按实际活体身份和
   磁盘 SHA-256 绑定。
3. 调用 `action="start"`，保留活动图身份与 `documents`，加上传
   `stations_sha256`、`stations_live_archive_sha256` 和 `target_path`。选择现有本地
   目录，其中的 `otml.xml` 和 `otml.dtd` 均须尚不存在。使用真实原版保存面板，
   在其中按 `target_path` 指定的完整路径确认。原版 XML 使用相对名称 `otml.dtd`，
   因此使用固定文件名 `otml.xml`。在受管后台会话中可随完整审核清单填写
   `panel_decision="save"` 或 `"cancel"`。桥仅向这次调用的原版面板提交决定，核对实际响应和保存路径。
   省略该字段时，由操作者在原版面板选择路径。
4. 同一会话调用 `action="status"` 和回执的 `job_id`。状态
   `native_files_written` 时，源文件与原版会话仍通过范围和身份检查，两文件都已出现。
   Windows 原版保存面板为该次调用创建，桥以预约路径实物、SHA 和后续冷读核对结果。
5. 调用 `opentrack_verify_native_otml_export` 并传入回执的 `source_path`、
   `source_sha256`、`target_path`、`xml_sha256`、`dtd_sha256`、`documents`、
   `stations_path` 与 `stations_sha256`。回执的 `documents` 每项还含
   `source_path`，冷读读取这些来源。旧的单图调用继续可用，`start` 仍接受
   `doc_handle`、`source_sha256`、`target_path` 三个参数。此方式校验限定在当时
   只打开一张图的会话，单图旧冷读仅检查地理坐标字段的格式。

冷读核对原版顺序中的站点与画布位置、成对节点和叶片朝向、物理轨段及长度、主／预告
信号的类型与侧别。两张图的外部 Connector 在保存态按原版 basename 和端 ID 互相指向。
同图内部 Connector 的两端均须设为内部模式，目标名均与当前原版 basename 完全一致，
并按端 ID 互相指向。显式 `documents` 路径可以处理一张或多张图里的这种内部配对。
原版每对生成一条 `length="0"` 边，顺序取自最先遇到的原版图形，连接器叶带
`connector="true"`。未指定目标的外部 Connector 没有跨图边。显式集合冷读还按同一个
Stations 归档核对原版整数 X／Y／海拔及坐标字段的出现条件。输出包含 `worksheets`、
`physical_edges`、`connector_pairs`、`internal_connector_pairs`、
`external_connector_pairs` 和 `unconnected_connectors`。原版文件头声明 UTF-8，站名可能按
Windows-1252 写出。冷读先按 UTF-8 对照源工作表和站库，必要时再按 Windows-1252 对照，
只有全部内容与绑定来源匹配才通过。`xml_text_encoding` 报告通过核对的编码。

显式工作表集合要求本地保存图档及原版可稳定导出的互补叶朝向。图内 Connector 的
目标名为空、未闭合命名端、间接对象别名和归一后 ID 前缀相同的图档
仍待独立处理。现有归档冷读沿用本地绝对 ASCII 工作表路径规则。

冷读按原版代码中的模板比较 DTD。原版 DTD 缺少对 XML 实际写出的
`geoposition`、信号 `side` 和 `connector` 的声明。逐条对照验证采用原版写出
规则。Reading 导出用独立严格 DTD 校验器复核，`leaf.connector` 和 `signal.side` 均因缺少声明而被报错。

需要交给严格 DTD 校验的接收端时，可以调用 `opentrack_prepare_native_otml_strict_consumer`。
它接受相同的原版回执字段，默认预览。提供新 `target_directory` 并将 `preview_only` 设为
`false` 后，工具原子发布 `otml.xml` 和派生的 `otml.dtd`。编码和 ID 均符合要求时逐字节复制 XML。
通过 Windows-1252 核对时，将接收副本转码为 UTF-8。数字开头或含非法 XML 名称字符的 ID
在接收副本中改为唯一合法 ID，并同步更新站点、叶片、轨段和信号引用。原版输出保留原字节。
接收包保留相对 DTD 引用，并补上站点 `geoposition`、叶片 `connector` 和信号 `side` 的声明。
此入口使用 `lxml` 校验接收包。回执含原版和派生文件的散列、`xml_payload_preserved` 和
`xml_identifier_rewrites`。
Reading 和 Training 两份原版
输出均已用严格解析器从新目录重开，并核对 XML 散列与原版一致。 [严格接收回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/strict-consumer-u_taazpw/receipt.json)

含 `HJÄL` 的隔离图由原版另存并导出。严格解析器在原版 XML 的 `C4` 字节报 UTF-8 错误。
冷读核对 5 个站点、10 条物理轨段及 6 架信号。独立解析器从发布目录读取 UTF-8 接收包，
通过 DTD 校验，并读回 `HJÄL`。原版 XML 和 DTD 散列一致。 [编码和严格接收回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/swedish-uytaao2n/strict-consumer-readback.json)

将 Diamond 隔离副本命名为 `01 Diamond.opentrack` 后，原版输出 `01_Diamond_` 开头的 ID。
严格接收包转换 28 个 ID 及所涉引用。独立重开通过 DTD 校验，按回执映射还原后的 XML
与原版具有相同内容和拓扑。 [编号工作表原版接收回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/numbered-z4uogeb9/strict-consumer-readback.json)

原版 Reading 三图另用含地理坐标的站库保存输出。严格接收包在独立解析中保留 EA 的 `x/y/z` 和 RDG 的 `x/y`，XML 散列仍与原版逐字节一致。 [原版地理坐标回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/strict-consumer-lnw3_q4f/receipt.json)

同一原版导出经转换交给 SUMO 1.28.0。接收网络保留 12 段物理轨道、总长 6,425 m 及两处跨图连接。EA→WB、WB→EA 各走 4,225 m 并到达。运行使用测试速度和车辆参数，信号只在源档核对。原版导出文件散列一致。 [独立接收回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/sumo-receiver-x0qny2b6/receipt.json)

Training 的原版导出也由 SUMO 独立编译，保留 117 段物理轨道、246 条有向接续及 20 对站台端。
`ST_D` 和 `ST_H` 双向各走 1,630 m，均经过同一图内连接器和跨图连接器并到达。接收验证采用
10 m/s 的固定测试速度，原版导出两文件散列一致。 [Training 接收与行车回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/sumo-receiver-training-68zm26ur/receipt.json)

图内连接器保存了旧图名时，可用 `opentrack_prepare_native_otml_source_set` 预览。
提供有序的 `documents` 和 `stations`，每项采用工作区相对路径及 SHA-256。
预览以图内标志和双向端 ID 识别原版实际会修复的图名，在
`required_internal_connector_repairs` 逐对返回两端 ID 和顺序对应的保存图名。
需要使用这批来源时，将匹配项填入 `internal_connector_target_repairs`，设置
`preview_only=false` 并选择新 `target_directory`。回执提供准备好的工作表与 Stations
路径及 SHA。按其顺序在隔离原版会话打开，将原版 Stations 设置绑定到
`prepared_stations_path`，核对 `inspect` 返回的来源及磁盘 SHA，再走上面的原版保存面板和独立冷读。
只有待修目标图名进入候选变化，原图档保留。空目标或不互指的内部端仍须修复拓扑。

原版静态证据包括菜单入口 0x430654、写出器 0x53a4e4、全局图遍历 0x496a24、
0x496cc8、0x497220、0x496ecc、0x497b10，以及 Connector 名称校正 0x40fa78、解析 0x40ff1c 与
图形身份计算 0x4dc6e4。Diamond 单图和 Reading 三图已通过原版保存及取消实测。
独立冷读核对 8／12 段物理轨道及 Reading 的两对跨图连接器。Training 的两份 v3 工作表另经原版另存为 v4，保持原 basename。原版 OTML 保存和取消通过，冷读核对 117 条物理边、两对同图和两对跨图零长连接边，并与原版 Stations 坐标对照。原工程、测试输入及日常配置一致。 [Training 原版导出与冷读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/otml-15/training-b3d6xbn6/receipt.json)
