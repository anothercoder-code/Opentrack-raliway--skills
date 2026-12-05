# 原版 trafIT 网络两遍导入

Windows 原版菜单 `OTController.importNetworkDataTrafit:`（`0x430cac`）委托 `OTDestInspector.importNetworkDataTrafit`（`0x48f384`）。原版对同一 XML 调用两次 `OTXmlParser`。

| 集合 | 两遍中的原版行为 |
| --- | --- |
| `paths` | 第一遍按 Route 引用的图档、名称和首方向端定位对象。回调 `xmlEndElement:`（`0x490300`）把找到的成员交给 `OTPathInspector.createPathWithPath:`（`0x55daec`），由原版分配首端本地 Path ID。找到同名同首端现有 Path 时，原版写日志并跳过创建。 |
| `itineraries` | 第二遍定位现有或刚创建的 Path，创建 Itinerary 和目的地索引行。原版发现同名 Itinerary 时调用 `askItineraryReplaceAllForName:`（`0x423c78`），由原版对话框选择保留、替换或全部替换。 |
| `routes`、`shuntings` | 顶层移动定义位于 `paths` 状态之外，这两遍不调用新增 Route 或 Shunting 的逻辑。位于 Path 内部的引用是另一种用途。 |
| `vertices`、`edges` | 这两个顶层拓扑集合没有适用的导入写入回调。 |

## 输入与保留策略

工具可以直接接收原版顺序的六集合导出，依次为 `itineraries`、`paths`、`routes`、`shuntings`、`vertices`、`edges`。也可继续提交两个集合的旧投影。直接导入时，无需在外部删改四个只读集合。桥和冷读都校验原始 XML 的 SHA-256，识别四个只读集合的原版结构并逐项报告记录数。受管临时 XML 移除原版外部 DTD 声明，规范化缩进和换行后，四个只读集合的标签与属性进入两遍解析。解析器开启 standalone，XML 最大 16 MiB，每个标签独立一行。

完全相同的已有 Path 留在两遍原版输入中，由原版跳过创建，再核对旧 Path 对象、成员、ID 和分配计数器。完全相同的已有 Itinerary 要匹配描述、完整有序引用、已存第一 Path 和 `.dest` 对应行。桥保留这个对象，并在私有临时 XML 中给该条目留下原版无新增效果的空条目。这一步不调出原版替换对话框。内容不同的同名 Itinerary 需要显式 `itinerary_conflict_policy`。内容不同的同名同首端 Path、重复定义及歧义引用会在原版解析前被拒绝。空的原版 Itinerary 集合使用同样的空条目清理两遍之间的临时解析标志。

只导入交路时可提交空的 `<paths></paths>`，在 `<itineraries>` 中按工作表、名称和首方向端引用已有普通 Path。Diamond 对照新增 `TF14 IT ONLY` 和一项 `.dest` 索引。独立原版进程重开后，交路仍引用原 `PATH-A`，归档 ID 为 1，首末端为 0 和 36，Path 数量一致。不存在的 Path 在启动原版前被拒绝。 [独立交路原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-itinerary-only-14-9cilnch_/receipt.json)

只导入径路时，在 `<paths>` 定义普通 Path，可以留空或省略 `<itineraries>`。Diamond 单图和 Reading 三图均经原版首次导入和独立重开，两个新径路的当地编号均为 2。Reading 只写径路属主 RDG，EA 与 WB 保留原字节。重复导入保留同一径路及编号，未知 Route 在启动原版前被拒。 [独立径路原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-path-only-14-r25ewsuq/receipt.json)

单图入口要求一张封闭工作表、既有普通 Route，以及可核对的 `.dest`。Path 内的混合调车成员仍待另行实现。顶层 `shuntings` 可以出现在完整导出中，随其它非写入集合一起报告。跨图范围见下节。

下例为此前兼容的两个集合输入。 `id` 为原版首方向端图元号。

```xml
<?xml version="1.0" encoding="UTF-8"?>
<trafIT>
<paths>
<path name="NewPath" description="" documentname="Worksheet" id="201">
<route name="ExistingRoute" documentname="Worksheet" id="201"/>
</path>
</paths>
<itineraries>
<itinerary name="NewItinerary" description="">
<path name="NewPath" documentname="Worksheet" id="201"/>
</itinerary>
</itineraries>
</trafIT>
```

## 使用

1. 用 `opentrack_preflight_native_trafit_network_import` 传 XML、工作表和 `.dest` 的路径及 SHA-256。预检给出待新建 Path、Itinerary、原版跳过或保留的对象，以及四个只读集合记录数。
2. 用 `opentrack_import_native_trafit_network` 在隔离候选中运行两遍原版解析和保存。候选工作表和 `.dest` 保存入口、哈希绑定、回读与失败时保留候选目录均沿用现有工作流。
3. 单独复核时，调用 `opentrack_verify_native_trafit_network_import`，传原 XML、两件原档及两件候选的路径和 SHA-256。冷读核对新建 Path 和 Itinerary 的原版身份与引用、已存对象保留、索引对应和其余图元。
4. 用 `full_stock_export_layout` 与 `ignored_collection_counts` 查看输入类型和非写入集合。原版桥同时返回原始 XML SHA 和送入原版解析器的临时文件 SHA。`path_count` 统计新增 Path。`itinerary_count` 统计新增和替换的 Itinerary，`itinerary_addition_count` 给出冲突批次的实际新增数量。完全相同的原版导出可有零新增，此时仍会按原版入口保存候选，并按候选位置重绑 `.dest` 的图档路径。

## 同名交路冲突

在预检、导入和独立冷读时使用同一个 `itinerary_conflict_policy`。`keep` 向原版选择 Skip，`replace` 逐条选择 Replace，`replace_all` 在第一处选择 Replace All，让原版处理余下已经预检的冲突。桥只在原版第二遍解析中确认已审核名称，并核对关闭提示后的定义、所属图和 `.dest` 索引。替换会创建同名的新交路与索引，车次仍按名称引用交路。请以预检列出的起始端、Path 及安全余量变化审核这一决定。

Diamond 原版用例包含两处同名冲突。Skip、Replace、Replace All 分别出现 2、2、1 次原版提示。第一条替换使用另一条同起终点及原版进路顺序的 Path，第二条更新描述。工作表和 `.dest` 中的交路总数不变，两个车次在新进程仍引用原交路名称。 [原版三种决策回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-itinerary-conflicts-14-pj9fdj4f/receipt.json) · [公开工具回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-itinerary-conflicts-14-12cquh8z/receipt.json)

## 跨图新增 Path 和交路

同一原版 `xmlEndElement:` 回调会根据每条引用自己的 `documentname` 调用 `+[OTDocument docWithName:]`（`0x4993d8`），再按首端与名称找 Route 或 Path。原版 `OTPathInspector.createPathWithPath:`（`0x55daec`）以第一条 Route 的首方向端为所有者，分配该端的 Path ID、追加到该端的 PathList，再标记该端所属工作表有修改。原版 `OTPath.encodeWithCoder:`（`0x55a600`）持久化第一条 Route 对象和完整有序引用。其余 Route 在原版根据上一条已展开进路的末端重建。原版 `createDestWithDest:`（`0x48d40c`）把新交路写入首 Path 的首端所属工作表，并用同一工作表文件名建立 `.dest` 对应行。

跨图入口接受 2 到 64 张候选工作表。源清单必须闭合双向连接器、既有普通 Route 和索引。第一遍可以把不同 Path 分别写入它们各自首端所属的图，也可以核对并跳过已有相同 Path。每个 Path 跟随原版 Route 延续，后续 Route 的首端必须等于前一段跨图后的末端。第二遍由原版创建 Itinerary，引用第一遍已创建或既有的 Path，并逐条检查相邻 Path 的交接。每条新 Itinerary 按自己首 Path 的所有者分配，单批可新增多个工作表各自的 Itinerary。完全相同的旧 Itinerary 可保留在其原有工作表。

例如，在 A 的方向端 201 新建 `A-B`，使用经过已有连接器、终止于 B 方向端 301 的 Route。在 B 的方向端 301 新建 `B-C`，再由经过已有连接器的 Route 到 C。第一遍由原版分别在 A 与 B 创建 Path。第二遍可在 A 建立以 `A-B`、`B-C` 开头的 Itinerary，同时在 B 建立以 `B-C` 开头的另一条 Itinerary。两条可继续引用 C 内同一末端的既有 Path。A 与 B 分别保存，若 C 仅被引用，候选 C 保持源文件字节一致。只创建 Path 时，使用原版六集合输入并留空 `itineraries`。

只导入跨图交路时也可提交空的 `<paths></paths>`。每条引用都须定位到既有普通 Path，并至少有一个精确的跨图接续。原版三图对照复用 EA 与 RDG 的两条既有 Path，只在 EA 和 `.dest` 新增交路及其索引。RDG、WB 及五份辅助库的字节一致，独立原版重开核对了属主和引用顺序。 [原版跨图独立交路回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-cross-itinerary-only-14-jgn7tpqo/receipt.json)

1. 调用 `opentrack_preflight_native_trafit_cross_document_import`。提供 `worksheet`、`companion_worksheets`、`xml` 与 `dest_catalog` 的文件和 SHA-256。两图也可用单数 `companion_worksheet`。回执含每条新 Path 的文件、方向端、原版预计 ID、有序 Route 和实际末端，以及每条新 Itinerary 的 `owner_document` 与实际写入图 `worksheet_write_documents`。
2. 调用 `opentrack_import_native_trafit_cross_document`。额外提供五个原版辅助库、全新候选目录及原版启动授权。桥调用同一个 `native_trafit_network_import`，用 `worksheet_dependencies` 传依赖图候选句柄、原文件及 SHA。原 XML 中的 Itinerary Path 按声明顺序绑定 `expected_path_spans`，保留条目也计入。新增 Path 必须由 `path_writes` 明确列出，每项为 `[图索引,首方向端ID,预计新Path ID]`。图索引 0 对应 `worksheet`，其余索引按依赖图顺序从 1 起算。只要有一个新 Itinerary 属于依赖图，还会提交 `itinerary_owners`。此数组按新建 Itinerary 在来源 XML 的顺序逐条给出所属图索引，跳过保留的旧条目。桥按原版已解析的第一个 Path 核对它，回执分别给出 `native_itinerary_owners` 和 `itinerary_additions_by_document`。
3. 单独冷读时用 `opentrack_verify_native_trafit_cross_document_import`。附上候选所属图、候选索引以及与源同序的候选依赖图。回读逐图查验实际新增 Path 的所有者、局部 ID、原版追加顺序和计数器、有序 Route、完整跨图节点链、每条新 Itinerary 的实际所属图和有序 Path、原有图元和交路、未修改图档的相同字节，以及候选 `.dest` 对应的实际图档。另有全新原版进程复开全部候选图档的检查。

有新 Path 或依赖图新增 Itinerary 的批次，只保存实际受影响的候选图和 `.dest`。其余图保持 SHA-256 一致。桥分别记录每个文件的保存尝试和已核对产物。部分写入时保留隔离目录和未完成标记供诊断。没有新 Path 且新增 Itinerary 全属主图的旧跨图流程沿用原版保存主图和候选 `.dest`。

跨图冲突可以改变交路的所属图。替换时同时保存旧定义移除的图和新定义所属的图，并核对每张图上的实际移除与写入数量。Reading 原版用例的 `I:EA-RDG` 从 EA 移到 RDG，同一个 Replace All 决策也替换了原属 RDG 的 `I:RDG-WB`。EA 与 RDG 保存，WB 保持原字节，`RDG09` 和 `RDG10` 仍引用未参与冲突的 `I:chain:forward`。两处冲突都选择 Skip 时，三张候选工作表均保持原字节。 [跨图公开工具及原版重开回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-cross-conflicts-14-ywthwrtl/receipt.json) · [加入调车支持后的原版回归](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-cross-conflicts-14-oood9x3m/receipt.json)

跨图 Itinerary 可以按顺序引用普通 Path 和已有的原版自动调车 Path。两者都在 `<itinerary>` 中写成 `<path>` 引用，按工作表、首方向端和原生名称定位。调车 Path 须是已经保存的单条本地 `OTShunting`，与前一 Path 在同一方向端衔接。预检核对实际有序端链及调车本体 ID，原版处理前后再验引用和本体。West/East 对照保留一条已有交路并新增一条，两条交路均先走 West 的普通 Path，再走 `East:4 → 8 → 12` 的既有调车 Path。原版保存及独立进程重开一致。只写 West 工作表和 `.dest`，East 工作表散列一致。 [跨图调车接续回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-shunting-14-4ztr2140/receipt.json)

单图入口也可在同一 Itinerary 中串接普通 Path 与既有本地自动调车 Path。`Line` 原版夹具先新增一条交路，再保留该条，并新增另一条交路及一条普通 Path。两个交路均按 `Line:0 → 4 → 8` 展开，原版分别核对调车本体的 `−1/−1` 存档 ID 与真实起点。再次提交相同输入时原版保留两条交路，工作表字节一致，`.dest` 索引绑定候选路径。三次结果均由新原版进程重开并独立冷读。 [单图调车接续回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-single-shunting-14-b301xm5d/receipt.json)

另用 `Line` 隔离副本验证 `0 → 4` 先调车、`4 → 8` 后走普通进路。两条 Path 的局部 ID 都为 3。原版按起端分别绑定，保存及独立重开后仍为 `0 → 4 → 8`，`.dest` 指向起端 0。原版再次导出的 XML 按同一顺序列出调车和普通 Path，两条引用的起端分别为 0、4。 [调车优先原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-shunting-first-14-0hjakf1n/receipt.json)

完整六集合导出中的顶层 `<path>` 可保留既有自动调车 Path。该声明须只有一条 `<shunting/>`，名称、工作表及首方向端与原版已有对象一致。独立 `<shuntings>` 集合中的本体有序端链也须逐项相同。原版导出省略自动调车 Path 的描述，保存后的归档保留原描述。桥把该声明交给原版两遍解析并复核对象，回执 `retained_shunting_path_declarations` 单列这类声明，也把它计入 `retained_identical_path_count`。

从原版直接导出的两份六集合 XML 均以原字节回导。单图首次新增一条普通 Path 和一条混合交路，保留既有调车 Path。用同一文件再次回导时，四条 Path 和两条交路均保留，工作表字节一致。West/East 跨图回导保留三条 Path，包括一条自动调车 Path，新增一条混合交路。East 工作表字节一致。各候选均经新原版进程重开并独立冷读。 [单图完整文件回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-single-shunting-14-qc5de5bz/receipt.json) · [跨图完整文件回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-shunting-14-k6sb5e6v/receipt.json)

新建 Path 仍由普通 Route 组成。单条 Path 内混排 Route 和调车体仍超出可闭合的保存范围。原版 `OTPath.encodeWithCoder:`（`0x55a600`）保存第一成员和完整引用，`OTPath.updateIfNeeded:`（`0x5599e0`）重建后续成员时向前一成员发送 Route 续接消息，再按普通 Route 查找下一条。

对照使用 `Line` 原版保存件的隔离副本。保持第一成员 `R0` 和其余图元相同，把第二条已存引用从普通 `R1` 换为同一方向端的 `Item91 Shunting`。两份文件都由原版打开、另存和独立进程重开。普通对照的原版再导出包含 `R0 → R1`，混合副本的两次原版导出均只有 `R0`。原版另存档仍可冷读出第二条调车引用。原版运行态走行和已存引用应分别核对。 [混合 Path 保存与重开对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-mixed-path-14-82wj8be2/receipt.json)

正式跨图入口已用 EA／RDG／WB 三图工程和自编 XML 经原版执行。EA 和 RDG 各新增一条 Path 和一条交路，WB 被引用并保持源字节。候选经独立冷读和新原版进程重开，核对所属图、成员顺序及 Dest 索引。回读按原版 NSArchiver 的方式比较空字符串等内部记录，原版保存产生的记录合并可通过。回读仍拒绝将 EA 轨段 20 从 600 m 改为 601 m 的候选。厂商原始整套数据仍待取得。 [三图原版复验回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-cross-documents-14-o5x2tftq/receipt.json)

## 原版多图导出及回导

调用 `native_trafit_network_export` 时，可用 `documents` 依原版打开顺序提交全部清洁工作表，每项包含 `doc_handle` 和 `source_sha256`，另指定新建 XML 的 `target_path`。原版用同一保存面板导出全部工作表。桥核对文档绑定、顺序及散列，返回 `document_count`、`documents_preserved` 和 XML 散列。原版把跨图顶点的邻接图写入 `neighbourdocumentname`，方向端编号写入 `neighbourid`。回导接受该原版字段，由既有工作表提供实际拓扑。

EA／RDG／WB 复验核对原版 XML 的 12 条轨段与两对双向跨图邻接。取消与缺少 WB 的请求均未生成目标文件。同一份原版 XML 回导至导入前的三图工程，保留 7 条 Path 和 7 条交路，新增 2 条 Path 和 2 条交路。新进程重开一致。`RDG09` 用回导交路从 EA 经 RDG 到 WB，实际走行 4,225 m。 [原版导出回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-cross-stock-14-8j_kwzxi/receipt.json) · [回导、重开与实跑回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/trafit-cross-stock-14-v2qh5pmq/receipt.json)
