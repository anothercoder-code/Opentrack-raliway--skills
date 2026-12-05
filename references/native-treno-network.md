# 原版 Treno 基础设施交换

`native_treno_network_export` 导出当前已授权 OpenTrack 1.7 编辑会话中的 Itinerary 和
Path。原版菜单 `OTOutputController.exportNetworkDataTreno`（0x532c40）负责 XML 头尾，
并调用 `addNetworkDataTrenoToFileName:`（0x53279c）写入这两段。白名单桥沿用该原版
正文写入器，对指定的新 XML 路径交付文件。

## 绑定图档并导出

在桥启动并持有的原版编辑进程中打开欲导出的已保存工作表。用 `open_document` 获取句柄，
或在原版 GUI 打开后用 `adopt_open_worksheet(..., require_dirty=False)` 绑定同一对象。
依原版打开顺序提交当前全部工作表的句柄及源文件 SHA-256。另传会话批准域内尚不存在的
绝对 `.xml` 路径。

```json
{
  "documents": [
    {"doc_handle": 1, "source_sha256": "<第一个工作表的 SHA-256>"},
    {"doc_handle": 2, "source_sha256": "<第二个工作表的 SHA-256>"}
  ],
  "target_path": "D:/RailWork/Exchange/NetworkTreno.xml"
}
```

原版从整个已打开文档清单收集信息。导出时应只有该次计划里的图档处于打开状态。
每份图档必须有不同的文件名主体，因为原版 XML 用 `documentname` 表示归属。
桥在暂存区调用原版写入器，逐项对照原版集合的排序、Itinerary 内 Path 的顺序、
图档身份及首端原生 ID，再无覆盖发布。路径首端没有关联图档时，原版会省略相应 XML
记录。回执中的 `omitted_path_occurrences` 统计这些省略，分别遍历顶层 Path 表和
Itinerary 内引用。同一 Path 在两处均被省略时会计两次。

## 独立冷读

导出回执为 `exported` 时，将其 `target_path` 和 `output_sha256` 分别填入
冷读参数 `xml.path` 和 `xml.sha256`。调用 `opentrack_inspect_treno_network`，
用 `section="itineraries"` 或 `section="paths"` 选择分页结果。读回保留原版名称、
图档文件名主体、首端 ID 及每个 Itinerary 的 Path 顺序。它也统计顶层 Path 表中
找不到的 Itinerary 引用。

原版这条 Treno 路径的内容限于两张运行组织清单。它不导出完整物理轨网，仍缺轨段几何、
道岔连接、信号和联锁等结构的 Treno 交换。单工作表 Itinerary 导入见下方预检和候选工作流。
统一验收应使用同一会话的跨图档 Itinerary，比较原版菜单输出、桥的新文件和独立结果，
并核对错误 SHA-256、重复图档名、输出目标已存在及原版首端 ID 为 0 的情形。
原版整包示例已验证取消保存与完成保存，冷读核对车次、分布、Itinerary 和 Path。 [原版整包导出回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-export-14-4ar20a25/receipt.json)

## 单工作表导入预检

`opentrack_preflight_treno_network_import` 是只读入口。传入 `xml`、`worksheet` 和
`dest_catalog`，每项为 `{"path":"…","sha256":"…"}`。工作表和目的地索引的扩展名
分别为 `.opentrack` 和 `.dest`。预检检查新增 Itinerary 名是否与输入或已有索引相撞，
并按 XML 原顺序核对 `documentname`、首端 ID 和该端点持有的普通 Path 名，同时回读每条
Path 的原生 `array_id`。预检只证明目标存档中的对象身份可以绑定，连通性和仿真效果另验。

单工作表预检、发布和候选冷读接受 `itinerary_conflict_policy`。默认拒绝重复名称。
选 `keep` 时保留当前同名定义，选 `replace` 或 `replace_all` 时按原版删除再追加的顺序保存替代定义。
策略适用于 XML 批内与源图档的精确同名项。源图档已有交路须同时绑定到本工作表、DestInfo 和原版 Path 成员。
`itinerary_count` 统计净新增，`itinerary_write_count` 包含写入的既有替换项。只跳过既有交路的候选工作表应逐字节一致，索引仍按候选目录重绑。

原版 `OTDestInspector.importNetworkDataTrenoFromFileName:`（0x48f600）直接使用原版
`OTXmlParser`。原版 `docWithName:`（0x4993d8）从已打开文档中按精确文件名主体倒序寻找，
`findPathWithName:startingAtEndWithID:`（0x49d57c）再按首端 ID 和 Path 名寻找已存在的对象。
缺失的 Path 成员会被跳过，同名 Itinerary 进入原版替换询问。原版顶层 `<paths>` 中的
引用行不会新建 Path。预检接收这个只含引用的节，并另报行数。它只覆盖普通 Path，原版
首端查找还会尝试 Shunting 列表。

`createDestWithDest:`（0x48d40c）把新 Itinerary 加入第一条 Path 所属工作表的
`destList`，标记工作表待保存，同时更新会话中的 `destList`、`destInfoList` 及
Course 窗格。单图候选可用独立复制的 `.opentrack` 和 `.dest` 承接。复制应保留工作表
文件名主体，并在打开前把原版 Preferences 的 `DestInfoFile` 指向候选索引。原版新建的
`OTDestInfo` 会记录当时工作表的文件路径，事后改名需要同步重绑该路径。原版
`writeDestInfoToFile`（0x487fa8）会写 Preferences 绑定的索引文件，需和工作表各自核对。
现行数据库批量导出的 `.dest` 分支从磁盘复制，无法保存刚导入的活体索引。

trafIT 的原版菜单（0x48f384）对同一 XML 始终按两遍解析，先按 Route 或 Shunting 成员
装配 Path，再处理 Itinerary；共享回调还支持向当前仿真对象登记 OTD RouteRuleSet。
这些混合载荷仍待实现和验收。只读预检不修改输入文件或原版会话。

## 同名候选工作表和 .dest 的原版导入

可使用 `opentrack_import_native_treno_network` 一次编排候选。传与预检相同的
`xml`、`worksheet` 和 `dest_catalog`，以及 `auxiliary_catalogs` 中的
`depot`、`trains`、`courses`、`stations` 和 `timetable` 五份路径及 SHA-256。
`target_directory` 是工作区中新目录，调用时显式提供 `allow_native_launch=true`。
该流程在两个独立原版进程先后重绑候选库，成对写入并独立回读。外部交路索引按原值保留。
候选目录中的同名配套库用来复验绑定。原版路径写入候选 `.dest`，交付目录保持原址。
若只完成部分步骤，回执给出该目录，`treno-import-incomplete.marker` 仍在其中，请保留诊断，改用新目录重试。

直接调用白名单桥时，先对原始 XML、工作表与 `.dest` 执行只读预检。将原工作表和原 `.dest` 各复制到同一个
独立候选目录，保留各自的原文件名。仅在白名单桥持有的原版编辑会话中打开候选工作表，
并按原版 Preferences 的换库流程将 `DestInfoFile` 绑定到候选索引副本。原文件及候选
副本的初始 SHA-256 应成对相同。

调用 `native_treno_network_import`，传下列参数。

| 参数 | 来源 |
|---|---|
| `doc_handle` | 已打开且干净的候选工作表句柄 |
| `xml_path`、`xml_sha256` | 本次审核过的 Treno XML |
| `source_worksheet_path`、`source_worksheet_sha256` | 原工作表路径和哈希 |
| `source_dest_path`、`source_dest_sha256` | 原目的地索引路径和哈希 |
| `candidate_dest_path` | 已在同一原版会话绑定的候选索引完整路径 |
| `itinerary_conflicts` | 选填，使用 `policy` 和按 XML 顺序列出的 `names` 绑定每次同名事件，名称可重复 |

入口接受原版逐标签换行布局和固定字段顺序。桥复核两对文件的真实磁盘身份和 SHA-256，
拒绝候选别名、硬链接和运行中的仿真。原工作表、原索引和原 XML 持只读锁。输入只含
新 Itinerary、同图已有普通 Path 及可选的引用式顶层 Path 表。桥在同一候选目录暂存
审核过的 Itinerary XML，去掉外部 DTD 和无创建作用的顶层 Path 表，并显式补齐空描述，
避免原版解析器沿用前一条记录的描述。

先由原版入口导入内存，并核对新增定义、原版 Path 顺序与首端 ID。旧候选索引中只对已有
本图定义且指向原工作表的行改用候选路径，其他图档的索引行保留。然后调用原版存图和存库
方法，分别复核文件 SHA-256 与原版活体归档。回执状态 `imported_and_saved_pair`
表明两份产物均通过此次原版写入回读。若原版第二份保存失败，回执分别报告已核对的工作表、
未核对的索引和现有文件哈希。应保留候选诊断，并使用新的一对副本进行下一次导入。

调用独立冷读 `opentrack_verify_treno_network_import`。传入原三项 `xml`、`worksheet`、
`dest_catalog` 和候选两项 `candidate_worksheet`、`candidate_dest_catalog`。
每项均为 `{"path":"…","sha256":"…"}`。候选路径及哈希取自 `candidate_worksheet_path`、
`candidate_worksheet_sha256`、`candidate_dest_path` 和 `candidate_dest_sha256`。
若导入时显式处理了同名事件，冷读须传入同一 `itinerary_conflict_policy`。
独立解析对照新定义和索引的顺序及定位、旧本图目的地重绑、其他图档索引和既有图元保真。

同批同名的原版实测用了两组竞争定义，成对互换 Path 和首端。Skip、Replace、Replace All 各触发两次、两次、一次原版询问。原版直导与正式发布均通过独立重开、另存和重导，核对了最终交路、工作表追加顺序及索引首端。 [原版直导回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-itinerary-conflicts-14-1pw4a096/receipt.json) · [正式发布回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-itinerary-conflicts-14-zbqdpwt_/receipt.json)

源图档冲突另以原版刷新后台交路列表，然后执行三种原版选择。五组对照覆盖既有与批内冲突交错、纯 Skip、净新增为零但写入两条替代交路。两条关联车次经独立原版重开及重导仍按原名引用交路。厂商原始 XML 仍待核。 [源库冲突直导](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-existing-itinerary-conflicts-14-nw3pb_dd/receipt.json) · [源库冲突正式发布](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-existing-itinerary-conflicts-14-y7bztlm4/receipt.json)

同一桥接构建另通过了既有 Treno 整包发布和 trafIT Replace All 的独立重开。 [Treno 整包回归](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-bundle-14-xbk2c31i/receipt.json) · [trafIT 回归](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-itinerary-conflicts-14-l0o9ovrg/receipt.json)
