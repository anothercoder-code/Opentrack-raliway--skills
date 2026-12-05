# 原版 RTSE 与 OTD 静态网络导出

RTSE 和 OTD 菜单共用原版 `OTOutputController.exportNetworkDataOTD:`（`0x535398`）。两个公开菜单动作分别是 `OTController.exportNetworkDataRTSE:`（`0x4306f4`）与 `exportNetworkDataOTD:`（`0x430710`）。原版保存窗口接受 XML，分别写 `<rtse>` 或 `<otd>`。文件带原版 ISO-8859-1 声明和相应外部 DTD 引用。

## 会话与原版另存

1. 在合法授权覆盖的原版会话中启动对应的 RTSE 或 OTD 模式，打开全部目标已存工作表，令一张成为活动图。原版 `-rtse` 可同时启用两个模式标志，此时原版菜单以 RTSE 为准。
2. 通过白名单桥调用 `native_rtse_otd_export`，传入 `action="start"`、`format="rtse"` 或 `"otd"`、`doc_handle`、`source_sha256` 和 `target_path`。多图或使用原版连接器时，再传 `documents`，按原版打开列表顺序逐张提供 `{doc_handle, source_sha256}`，包含活动图。省略清单时使用原有单图调用。桥核对原版启动许可、对应模式、保存许可、活体工作表身份、无改动状态及磁盘 SHA-256。为本次作业保留独立的新目录，目标为其中从未存在的 `rtse.xml` 或 `otd.xml`。
3. 在原版保存窗口选择预约的绝对目标。用同一操作的 `action="status"` 和 `job_id` 获取状态。原版返回且预约处出现可读取文件时，桥回报 `native_file_written`、`xml_sha256` 和原版首选项里的 `train_categories`。有清单时回执含相同顺序的 `documents`，各行附 `source_path`，并给出 `connector_pair_count`。另选路径、取消或窗口没有产生文件时，预约处会报告没有产物。保存窗口内填写的路径由操作员确认，桥以预约处实际文件取证。
4. 将回执的 `format`、`source_path`、`source_sha256`、`target_path`、`xml_sha256`、`train_categories` 交给 `opentrack_verify_native_rtse_otd_export`。有清单时同时传回执中的 `documents`。工具按 SHA-256 重新读取每张工作表，按严格 XML 结构解析文件，回报连接器两侧普通半端的引用及配对数。外部 DTD 留在声明中，解析过程无需读取该资源或访问网络。

## 核对内容与边界

| 原版集合 | 核对内容 |
| --- | --- |
| `vertices` | 按工作表和原图对象顺序核对普通方向半端、双向伙伴、站码和站内股道标签。连接状态正常时，原版跳过连接器本体，以 `partnerRef` 连接两侧普通半端。 |
| `edges` | 原图物理边标识、两端及方向、整米长度、千分比坡度、半径、原版类别顺序下的双向限速、预告信号方向及视距。连接器不产生零长边。 |
| `infraParts` | 非空测量仪的导出标识、名称和监测轨段顺序。 |
| `routes` | 原版 XML ID、原档局部编号、名称、起点及完整方向端序列。跨图续接以主进路为一条 XML 记录，依序比对来源和接收片段。 |
| `paths`、`itineraries` | 按工作表、起点、名称核对标识。跨图径路引用每条进路的原版导出 ID，跨图交路使用每条径路实际起点工作表的 ID。 |

有序清单支持同图与跨图的双向已连接 Connector。两侧必须分别是可解析、无物理轨段直接挂接的连接器，以及本图互为 `related` 的普通非站台方向半端。缺档、连接未配对和未审存档布局会被拒绝冷读验收。桥拒绝速度档少于活体原版列车分类的轨段，因为原版 `speed12AtIndex:`（`0x4bb66c`）读取缺档时会向活体轨段补写默认速度。列车分类使用原版实际顺序，当前限可准确通过原版 XML 属性写入的 ASCII 类别名。

原版工作表范围由 `0x5355f0`、`0x535a56`、`0x535ea0`、`0x536083`、`0x53631d` 和 `0x53654d` 的全量枚举调用确定。`OTDocument.fillAllEndsInArray:`（`0x497084`）与 `fillAllEdgesInArray:`（`0x497220`）按全局打开列表及各图 `graphicArray` 遍历。原版 `actualRelated`（`0x4c2190`）经对端 Connector 取普通半端，`0x53592e` 处理连接器顶点的跳过分支，`0x5359ca` 取原版 `partnerRef` 的对端 ID，`0x535b92` 写物理边且使用原始端 ID，`0x535d53` 从 `actualRelated` 取预告信号。

## 跨图运营引用

桥打开工作表使用原版 `OTController.doOpen:asGModel:openWithoutImages:`（`0x434248`）。该入口调用 `OTDocument.informDocAboutOpeningOfDoc:`（`0x49e51c`）先更新全局工作表中的 Route，再更新 Path 和 Itinerary。`OTRoute.continuingArray`（`0x5a5594`）通过对端 Connector 的 RouteList 寻找接收片段。原版 `appendObjectsOfContinuation`（`0x5a575c`）将接收端节点和释放组追加到主 Route。`fillAllRoutesInList:`（`0x496770`）排除 Connector 所拥有的接收片段，导出循环 `0x536678` 至 `0x536718` 逐端写活体 Route 的完整节点和每端真实所属工作表。Path 在 `0x53638c` 跳过长度不为正的条目，在 `0x53647c` 起使用每条成员 Route 的 `otd_routeID`。Itinerary 在 `0x5361cc` 起按每条成员 Path 的名称与真实起点引用写出。

使用同一个 `documents` 清单即可验收跨图普通进路、径路和交路。冷读从各工作表重建续接，并要求接收片段的编号和名称唯一对应。逐跳用已绑定的物理 Edge 推导长度。XML 没有额外的 Route 或 Path 总长度属性，冷读回执的 `length_m` 由已核对的轨段长度合计。`cross_document_movements` 包含原版 Route ID、完整端点和物理轨段引用、跨图 Path 有序 Route ID，以及跨图 Itinerary 有序 Path ID。

遇到跨图运营引用时，还核对主进路和接收片段的完整有序释放组。只有一个释放组且其锚点为起点时，原版省略 `parts`（`0x5a5d68`、`0x536741`）。防护区段按原版 `getOverlap` 的终点所属图定位并核对有序物理边。原版允许模糊名称修复，冷读要求精确已存身份。支持单条 Route 的一个接收片段，普通 Path 和 Itinerary 可依多个已核对的 Route 或 Path 继续跨图。这条冷读使用已审的当前多图存档模型。调车自动 Path、嵌套 Route 接收片段及依赖名称修复的档案超出验收范围。

本入口用于静态网络文件。SOAP 调度、预留、取消、自然释放与动态灯色分别通过原版运行验收。当前完成静态路径核对和实现，构建、回归、原版窗口实跑及外部系统互通待验收。
