# 原版 Treno 跨工作表交路导入

原版 Treno 导入回调 `OTDestInspector.xmlEndElement:`（`0x490300`）对每条 Path 记录独立解析 `documentname` 和首端 ID。它经 `+[OTDocument docWithName:]`（`0x4993d8`）在全局已开工作表中按精确文件名主干查找，再经 `findPathWithName:startingAtEndWithID:` 定位 Path。原版 `createDestWithDest:`（`0x48d40c`）把定义放到首 Path 的首端所属图档，在 `.dest` 索引中登记该图绝对路径和所有 Path 的有序外部引用。原版 `OTDest.updateIfNeeded:`（`0x4754f4`）重新从前一 Path 的末端定位后续 Path。

本入口接受 2 到 64 张工作表作为完整依赖集，包括恰好一张交路所属图。工作表须已有双向配对的跨图连接器、已定义的普通 Route 和 Path，以及与全部工作表原有定义逐项匹配的 `.dest`。交路首 Path 必须在所属图，批次至少包含一次从前段跨图末端到下一张图首端的接续。遇到来源图中已有的确切同名交路，在三个工具中均传入相同的 `itinerary_conflict_policy`。可用值 `keep`、`replace`、`replace_all` 分别对应原版的 Skip、Replace、Replace All。替换须保留原交路所属图。附加的 `<paths>` 声明按原版 Treno 用法作为引用清单。普通 Route、Path、物理轨段和连接器都沿用原有图档。

```xml
<?xml version="1.0" encoding="UTF-8"?>
<treno>
<itineraries>
<itinerary name="A-to-C" description="">
<path name="A-Boundary" documentname="A" id="201"/>
<path name="B-Boundary" documentname="B" id="301"/>
<path name="C-Onward" documentname="C" id="402"/>
</itinerary>
</itineraries>
</treno>
```

这个三图示例要求 `A-Boundary` 经原版连接延续到 B 的首方向端 301，`B-Boundary` 再延续到 C 的首方向端 402。依赖输入的顺序为 B、C 时，A、B、C 的图档索引分别为 0、1、2。源文档名匹配原版文件主干，`id` 为原版首方向端图元号。

| 工具 | 用法 |
| --- | --- |
| `opentrack_preflight_native_treno_cross_document_import` | 绑定 XML、交路所属图 `worksheet`、依赖图列表 `companion_worksheets` 与 `dest_catalog` 的文件和 SHA-256。独立展开连接器与 Route 延续，输出原版 Path ID、末端、交接次数。 |
| `opentrack_import_native_treno_cross_document` | 在预检输入外提供其余五个库、全新候选目录及明确的原版启动授权。复制候选再开原版，通过白名单桥运行正式 Treno 解析和保存。 |
| `opentrack_verify_native_treno_cross_document_import` | 额外绑定 `candidate_worksheet`、与源列表同序的 `candidate_companion_worksheets` 及 `candidate_dest_catalog`。核对所属图、Path 完整顺序和跨连接器链、遗留定义，以及字节不变的所有依赖图。 |

两图用户仍可传单数的 `companion_worksheet` 和 `candidate_companion_worksheet`，或使用长度为一的复数列表。不能同时传单数和复数。

白名单桥复用 `native_treno_network_import`，多图请求增加 `worksheet_dependencies` 对象。其 `worksheets` 数组按预检顺序列出每张依赖图的候选句柄 `doc_handle`、原始 `source_path` 和 `source_sha256`。同一对象的 `expected_path_spans` 使用预检返回的三元组 `[Path 原版 ID,末端 ID,末端图索引]`。索引 0 对应交路所属图，其余索引从 1 起按依赖清单顺序对应。旧 `companion_worksheet` 桥参数继续支持单个依赖。每批最多接受 256 条新交路、每条 1000 个 Path 引用、总计 4096 个引用。现有索引最多 16000 条。高层工具采用最多 228 字符的本地 ASCII 路径和紧凑 JSON，其上限落在桥的 256 KiB 请求和 65536 个 JSON 节点限制内。

桥核对全部已开图与清单一致，并在解析前核对每个活体 Path 的所有者、实际末端及后续首端身份。原版保存有写入的交路所属图和候选 `.dest`。纯 Skip 保持全部工作表字节一致。索引中的旧记录按各自所属图统一绑定候选路径。其他工作表有只读文件锁、原始 SHA 和逐图回执约束。

批次保存或回读失败时保留候选目录及未完成标记。工具具备全新会话打开清单中各图并核对 clean 状态的步骤。跨图交换以原版写入、两件变化产物冷读、依赖图字节不变和复开分别记证。

已用 EA／RDG／WB 三图工程验证正式入口。原版导出 7 条径路和 7 条交路，选取原版导出的两条连续径路建成新交路。正式入口保存 EA 和候选 `.dest`，依赖图 RDG、WB 保持源字节，三图均在新进程重开。逆序引用被预检拒绝。原版 RDG09 按新交路自 EA 10:20:55 出发，依次占用三张图，在 10:27:14 到达 WB。实跑里程 4,225 m 与图中含连接器接续的轨段总长一致。 [原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-cross-documents-14-wsw6hn0s/verified-receipt.json)

同一三图工程还验证了已有交路 `I:EA-RDG` 的 Skip 与 Replace。Skip 保留原单 Path 到 RDG，Replace 追加第二条 Path，将终点延至 WB。两条路径均保留 EA 所有权并在独立原版进程重开。Replace 只改写 EA 与候选 `.dest`，净新增为零。隔离车次库中的 RDG09 继续指向同名交路，五份辅助库的散列一致。 [跨图同名冲突回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-cross-conflicts-14-35poqxdx/receipt.json)

同批包含 `I:EA-RDG` 与 `I:EA:station-origin-witness` 时，Skip、Replace、Replace All 分别触发 2、2、1 次原版询问。两种替换均保留 EA 所有权和已有车次引用，只写 EA 与候选 `.dest`。三组均通过独立原版重开。 [跨图双冲突回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/treno-cross-conflicts-14-hyogqpdg/receipt.json)
