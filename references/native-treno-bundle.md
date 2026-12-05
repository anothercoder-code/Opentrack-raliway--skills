# 原版 Treno 整包交换

`native_treno_bundle_export` 执行已授权 OpenTrack 1.7 的整包导出菜单
`OTController.exportAllTrenoData:`（0x430120）。原版
`OTOutputController.exportAllTrenoData`（0x531f08）弹出保存面板，并用同一个 XML
依次写入 Courses、Distributions、Itineraries 和 Paths。Network 部分包括交路、Path
名称及所属工作表与首端 ID。轨段几何、信号、机车库和逐站计划时刻另有交换方式。

1. 以授权编辑会话打开工程，保持工作表已保存且会话空闲。对每张已载工作表按原版
   `OTDocument.documentList` 顺序提供 `{doc_handle,source_sha256}`。
2. 发送 `action="inspect"` 和 `documents`。回执提供当前 Courses、Timetable、Dest
   配置文件的路径、磁盘 SHA-256 和原版内存归档 SHA-256，以及 Course 和 Distribution
   数量。两类摘要独立反映会话状态和磁盘版本。
3. 发送 `action="start"`、同一 `documents`、新的 `target_path`（以 `.xml` 结束），
   以及 `courses_sha256`、`courses_live_archive_sha256`、`timetable_sha256`、
   `timetable_live_archive_sha256`、`dest_sha256`、`dest_live_archive_sha256`。
4. 保留此调用的 `job_id`。在原版 Save 面板中填写回执的 `native_save_path`，让原版
   写入该私有目录内的 `Treno.xml`，或在原版面板取消。也可在启动时显式指定
   `panel_decision="save"` 或 `panel_decision="cancel"`，由桥在原版面板操作。
   用 `action="status"` 和 `job_id` 查询。
5. `exported` 表示逐节对照了原版会话、原输入哈希和 XML，并将同样的原版字节发布
   到 `target_path`。`no_export_at_native_save_path` 表示该暂存路径没有原版文件。
   在保存面板选择其他文件也会得到此状态。若核对失败且暂存文件存在，
   `native_export_unverified` 回执会保留其路径供检查。

原版将三个性能字段和 Distribution 区间写到小数点后一位。桥对照每个 Course 字段、
有序的交路优先级、启动分布、命名分布区间，以及附着在工作表首端的每条 Path。
保存和发布保留原版 XML 头、DTD 声明和四节次序。XML 摘要须和回执中的
`output_sha256` 一致。

使用 `opentrack_inspect_treno_bundle` 对同一输出传入 `xml={path,sha256}` 和所需
`section`，独立冷读原版四节。冷读核对 Course 到启动分布与交路的名称关联，以及
Itinerary Path 的名称、工作表 basename 和首端 ID 能否在全量 Paths 中找到。
如果原工程已含缺失或重复引用，冷读会返回对应数量，保留原版产物以便核查。

## 原版整包导入候选

`opentrack_preflight_native_treno_bundle_import` 读取一个含 Courses、Distributions、
Itineraries、Paths 四节的已哈希 Treno XML，以及已保存工作表集合和六个源库。输入使用
`xml`、主工作表 `worksheet` 和 `catalogs`，每份文件绑定 `{path,sha256}`。
`catalogs` 须完整列出 `dest`、`depot`、`trains`、`courses`、`stations`、
`timetable`。单图调用省略 `companion_worksheets` 即可。多图按顺序提供余下的
1 至 63 张工作表，整组须覆盖全部 Dest 所有者和 XML 所引用的工作表。预检只读。
回执包含各输入 SHA-256、工作表顺序、预计跨图接续数及每项 Itinerary 的所有者索引。
索引 0 对应 `worksheet`，其余索引按 `companion_worksheets` 的顺序对应。

1. 预检有效时调用 `opentrack_import_native_treno_bundle`，复用同一组来源，提供
   `allow_native_launch=true` 和新的 `target_directory`。
2. 在原版询问是否清除已有车次时选择保留。可选 `confirmation_timeout_s` 规定等待
   时间，默认 180 秒。也可在调用时显式传入 `confirmation="keep_existing"`，
   由桥在原版确认调用点选择保留。
3. 同一获准隔离原版会话依次调用两个原版 parser。首先原版写出 Courses 和 Timetable，
   随后一次原版 Network 解析按 XML 次序处理 Itinerary。同名交路的所属图、首端和有序 Path
   全部吻合时，桥在原版询问中选择 Skip。不同的续接或顺序在启动原版前被拒绝。
   每条新增交路由其首个 Path 的起始端所属图持有。没有新增交路的工作表保留原始字节。
   桥核对保留和新增的交路、Path 顺序、原版写入摘要及唯一的 Dest 索引。
4. 两组原版产物都须通过独立归档冷读。全部工作表和六库在一个全新原版进程中重新打开，
   之后仅将 Dest 索引中图档所有者的绝对路径迁移到最终位置，重新核对索引和工作表。
   全部成员校验后，以同卷目录改名发布。失败候选保留在私有暂存目录，目标目录不接收
   部分成果。成功回执附各发布文件 SHA-256、改动图档、未改动伴随图档和原版暂存证据路径。

原版整包菜单（0x43013c）在单文件 OpenPanel 后，依次把同一个文件交给 Course/
Distribution parser（0x469b54）和 Network parser（0x48f600）。本工具复用这两个
原版 parser 和原版候选写入，按原版顺序传入同一个输入派生的受审分节文件，并保留原始
和分节摘要。回执的 `native_menu_selected=false` 记录了执行方式。原版 Network
解析结束一条 `itinerary` 时调用 `createDestWithDest:`（0x48d40c）。此函数从
`OTDest.firstEnd` 的 `document` 获取要追加交路并标记为已修改的工作表，同时用该图
填写 DestInfo 的所有者路径。

单图和多图整包都可在同一 Itinerary 中混排既有普通 Path 与原版自动 Shunting Path。原版 Treno
解析按 `documentname`、首端 ID、Path 名定位。原版先查该端的普通 `pathList`，再查同端的
`shuntingList`（0x49d57c、0x4c42f4）。显式候选预检拒绝同端同名导致的歧义。原版
`<paths>` 清单只列普通 Path，自动 Shunting Path 由 `<itineraries>` 中的引用和绑定归档核实。
仅查看交换 XML 时，冷读会将这种引用列为未出现在 `<paths>` 节中。整包预检结合源图确认
其确为自动调车路径，回执另列 `automatic_shunting_path_references`。

单图有既存自动调车引用时，桥提交 `worksheets:[]` 和完整 `expected_path_spans`、
`itinerary_owner_indices`，所有图索引为 0。仅有普通 Path 的原有单图调用继续使用原有路径。

自动 Shunting Path 须是已有、非占位的单条本地 `OTShunting`，按名称、原版数组 ID、
起始方向端和原版有序端点链校核。自动调车体与其保存引用可保留原版 `-1, -1`；
包装 Path 的首端仍以真实方向端为准。前后普通 Path 及 Shunting Path 须在同一个方向端衔接。
原版运行时在解析前、解析后和保存后复核相同的 Path 与 Shunting 体。独立归档冷读
核对保存后的交路顺序、同一调车体与首 Path 实际归属，同时验证只有所选所有者图档写入。

当前覆盖新增 Course、Distribution、Itinerary，候选中保留既有条目、普通 Path 及自动 Shunting Path
身份。带 `startDistribution` 的新 Course 需要已有并留空分布名的 `Course#0` 记录，
且分布来自同一输入。省略 `startDistribution` 时允许保留分布名为空字符串的既有 `Course#0`。
`distributions` 节可为空，也可包含尚未用于发车的分布。无新增分布绑定时仍核对原版的时刻表回读，
发布沿用基线时刻表的原字节。多图允许各图各自新增本地交路，也可引用已有原版连接器支持的
连续跨图 Path。桥验证每项首端和预检所有者一致。替换同名条目、新建 Path、跨图 Shunting 体或递归调车
和未审的绝对引用仍待扩展。原版重开在发布前的暂存路径验证，之后的最终 Dest 路径迁移
由独立读取复核。

单图整包和三图跨图整包已在本机原版保存、独立重开并发布。三图用例在 EA、WB 分别
追加一条跨图交路，RDG 保持逐字节一致。单图发布结果还经原版整包导出，取消无产物，保存
后按四节核对了车次、分布、首站绑定和交路。
[单图导入回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-14-favjbi_x/receipt.json) ·
[三图导入回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-cross-14-l6jox6fb/receipt.json) ·
[原版取消与导出回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-export-14-4ar20a25/receipt.json)

空分布节及有一组未引用分布两种工程均先从原版导出四节，再把相同字节交给正式整包回导。两组均保留原两车次、新增两车次，并通过原版独立重开。发布时刻表与各自基线逐字节一致。 [无分布引用原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-unlinked-14-2lcj1kqf/receipt.json)

同一份空分布原版 XML 回导时，基线保留 `T14-DIST-1#0` 的 AW 计划时刻 `10:21:00`。
正式工具新增两条车次，无分布绑定。独立原版重开及发布回读确认首站时刻和空分布保持，
发布时刻表与基线字节一致。已有非空分布的对照在启动前拒绝。 [已有首站记录原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-unlinked-14-_kqjkcnf/receipt.json)

同一份未改写的原版四节 XML 在 Diamond 做两组回导。混合组触发一次原版 Skip，保留
`T14-Treno-A`、新增 `T14-Treno-B` 并保存工作表。全部复用组触发两次 Skip，两条交路及
工作表原字节均保留，并将 Dest 索引重绑到候选工作表。两组均新增 `T14-DIST-1`、
`T14-DIST-2` 和 `T14 Linear Reference`，经独立原版进程重开。原车次的交路引用、时刻表、
供体和日常配置一致。同名交路引用不同 Path 的反例在启动前被拒。 [整包交路复用原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-reuse-14-s3suj_bi/receipt.json)

单图 Line 用例用同一整包入口新增一条交路。普通 Path 和已有的自动调车 Path 按
`0 → 4 → 8` 接续，新进程重开及发布回读均保留原调车体、首站分布与最终 Dest
归属。[整包自动调车回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-shunt-14-hrgi7kb4/receipt.json)
