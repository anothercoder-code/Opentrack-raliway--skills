# 原版 Protim/PIF 首版时刻表导入

`opentrack_import_native_protim_pif_timetable` 按原版 OpenTrack 1.7 的 Protim 首版读取器解析制表符 PIF。将连续走行段还原为既有原生 Course 的计划到发、日偏移、停车和站停。保存流程核对完整工程 SHA-256、已排车次、站序、交路及运营引用，并发布新的 `.timetable` 增量。

```json
{
  "source_project": {
    "project_directory": "OTAI/workspaces/Example",
    "files": {"example.run": "<SHA-256>", "OTData/example.timetable": "<SHA-256>"},
    "complete_project_inventory": true,
    "run_file": "example.run",
    "execution_root": "D:/opentrack/OTAI/workspaces/Example"
  },
  "exchange": {"path": "OTAI/workspaces/Inputs/ProtimExample.pif", "sha256": "<SHA-256>"},
  "course_by_pif_id": {"PIF804": "IVT01"},
  "station_by_pif_sign": {"ALT-PLAT": "PLAT"},
  "source_encoding": "windows-1252",
  "thd_week_pattern": "Y******",
  "endpoint_clocks": "mirror_for_run",
  "mirror_passage_arrivals_for_run": true,
  "preview_only": true
}
```

`source_project.files` 需要完整文件清单。站码默认与本地原生站码一致，变体按需提供 `station_by_pif_sign`。使用 `python scripts/ot.py --root D:/opentrack --profile all call opentrack_import_native_protim_pif_timetable --args-file <请求.json>`。指定新 `target_directory`、设置 `preview_only: false` 后另存，并可将增量纳入原生工程重定位。

## 记录布局

列号包含记录标记本身，从 1 起。

| 记录 | 首版读取字段 |
| --- | --- |
| `PIF` | 文件首行标记，后接制表符和头字段。 |
| `THD` | 第 4 列为源车次号，同时封闭前一个车次。 |
| `TMV` | 第 4、5 列为起讫站码，第 7、8 列为发到时刻，第 9 列参与停站判定。 |
| `TSP` | 第 4 列为原版读取器最近一次记录的停站站码。 |
| `PIT` | 封闭最后一个车次。 |

- 一个车次的走行段必须按源站码首尾连续。始发写发车，终到写到达；原版终到标为停车。
- 在中间站，最近的 `TSP` 站码与当前 `TMV` 起点相同，且 `TMV` 第 9 列是 `0` 时，写入上一走行段的到达及本段出发。否则按原版通过语义仅写本段出发。
- 支持 `HH:MM` 和 `HH:MM:SS`，两位小时显式超过 23 表示跨日。原版三组导入及归档回读确认，`23:59:59` 保持当天，`24:00:00` 落为当天 `00:00:00`，`24:00:01` 正确保留次日偏移。工具在输入恰为午夜时拒绝导入，提示显式设置次日偏移。 [原版午夜边界回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-midnight-53-eh1tz1j7/receipt.json)
- `endpoint_clocks: preserve` 保留首尾单边到发。选择 `mirror_for_run` 可补齐首尾的对侧时刻；选择 `mirror_passage_arrivals_for_run: true` 可用通过站的发车时刻补齐缺失到达。两个选项用于满足高级版运行预检对成对计划到发的要求，回执标出补齐项，停站判定沿用源记录。
- 识别原版过滤器携带的 `TRF`、`TDT`、`REF`、`TLD`、`LOC`、`PLT`、`NWK`、`TLK`、`NTE` 并统计。运营日历、列车和线路库、站台属性、接续继续沿用已有原生工程。区间派生的计划时刻由原绑定管理。

## 按 THD 七位周模式选择

`thd_week_pattern` 可选。省略时沿用首版固定列导入，同号 THD 收到重复错误。启用后，
对 THD 按制表符切分并略过空项，同时核对第 4 个非空字段与原版固定的第 4 列车次号相同。
模式读自第 8 个非空字段的前七个源字节。筛选要求这七位明确存在。源中大小写的 Y 和 N
分别视为 Y、N，其余位为通配。查询接受 Y、N、`*` 和 `?`，不足七位补 `*`，超出七位时取
前七位。只有源和查询在同一位置分别为明确的 Y 与 N 时，该版本才被排除。

对同号 THD，按 `course_by_pif_id` 绑定的每个源车次须恰有一个版本匹配。零个或多个匹配
会退出另存。每个版本只采用自身的移动和 TSP 停站记录。`thd_week_filter` 回执列出查询的
七位模式、匹配和排除数、所选 THD 源行及其模式。该模式仅用于导入筛选，原版函数证据覆盖
七个位置的比较。星期名称与位序的对应、具体年月日和节假日例外规则仍需供应方格式资料。

原版 `0x697a6c` 读取 THD 非空字段，`0x6a8a6c` 提供三种预设，
`0x6a8b5c` 执行位置比较，`0x6aa480` 以已选择车次名写入正式时刻表。
本工具用显式唯一匹配避免临时表内同号行的歧义。原版始终时刻条件和专用过滤文本再导出通过下文独立入口调用。


## 筛选并发布新 PIF

`opentrack_filter_native_protim_pif` 接受原 PIF 文件路径及 SHA-256，不要求已有原生工程。
筛选从空集合开始，按 `selection` 顺序应用 `include`、`exclude` 或 `invert`。
同一规则内各条件相交。多个站码或车次号分别取并集。空条件选择全部源车次。

```json
{
  "source": {"path": "OTAI/workspaces/source.pif", "sha256": "<原 PIF 的 SHA-256>"},
  "source_encoding": "windows-1252",
  "selection": [
    {"action": "include", "course_ids": ["PIF804", "PIF805"], "station_signs": ["WB"],
     "week_pattern": "Y****NN",
     "departure": {"comparison": "ge", "clock": "23:20"},
     "arrival": {"comparison": "le", "clock": "25:00"}},
    {"action": "exclude", "course_ids": ["PIF805"]}
  ],
  "preview_only": false,
  "target_path": "OTAI/workspaces/evening-filtered.pif"
}
```

- 星期条件沿用原版七位模式，不引入日历日期语义。始终时刻读取原版两种 THD 字段布局，
  读取原表头的完整八位时刻值。规则允许 `HH:MM` 或 `HH:MM:SS`，并支持
  `eq`、`gt`、`lt`、`ge`、`le`。跨午夜使用大于 23 的小时。
- 带起止日期的 `PIF 001` 固定列文件，可在同一条规则传 `operating_date`（`YYYY-MM-DD`），再叠加站码、车次和到发时刻条件。工具校验 THD 的逐日 `Y/N` 串覆盖 PIF 日期范围，首个开行日与 THD 初始日期一致，到发时刻分别从第 12、14 列读取。旧七位周模式仍用 `week_pattern`。含逐日历法且同号有多个版本的文件，先按日期筛到唯一版本，再导入时刻表。
- 固定列 THD 的第 15 列在回执中显示为 `bid_offer_status`，可按两位 ASCII 大写状态码筛选。第 6 列 `train_layer` 可明确筛选基础层 `base`（`0`）或覆盖层 `overlay`（`1`）。同一车次同日命中多个版本时，原样筛选保留所有命中记录，旧版转写要求先筛到唯一版本。将 `CA` 映射到有效 Course 时，时刻表导入预览和发布都会拒绝请求。Network Rail 附件公开的 Freightliner PEX 图示包含 `OV`，原样筛选可保留该状态，旧版转写仅接受 `BI`、`BA` 和 `AG`。 [APlan FS028 §4.4.2](https://www.scribd.com/document/800946718/Public-Interface-Format-Definition) · [Network Rail 附件 B](https://accessdisputesrail.org/accessDisputesCommitteeIndex/TTPDeterminations/SubmissionsFromTheParties/TTP2320%20-%20NR%20Appendices.pdf#page=4)
- `legacy_timetable_output: true` 用于将按同一明确运行日选出的 `PIF 001` 报价车次（`BI`）另存为 OpenTrack 1.7 自带导入可读的 PIF。每条筛选规则使用同一个 `operating_date`。导入件保留站序、计划时刻和中途停站，补齐旧版读取所需的线路代码列，重算 PIT。完整日历与附加字段保留在原文件中，回执记录所选日期。默认输出继续保留源格式及源记录。
- ATTUne 教程的 `exampleOffer.txt` 在 2023-05-05 有 10 条 `BI` 和 2 条 `CA`。用 `bid_offer_status: "BI"` 生成的整日旧版 PIF 与逐个指定这 10 个车次号的输出逐字节一致。原版普通菜单导入后，库中保留旧 3 条并新增 100 条，独立进程重开核对两方向各 5 车、全部到发时刻以及 30 次中途停车。重复导入时 10 车逐一 Skip，库记录一致。 [整日筛选离线回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-whole-day-53-vz2esi6j/receipt.json) · [整日原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-date-day-8ap7rui2/receipt.json)
- 与原版站点表相同，命中站码来自 TMV 的起点或 TSP 的站码。筛选保留车次的全部记录，
  不截取途中区间。REF、TLD、LOC、PLT、NWK 和 TLK 原样保留。
- 原版文件输出按车次号及原始星期字段前七字节合并选择。若两条 THD 的组合键一致，
  选择一条会保留两条，回执列出被一起保留的行。保留源记录顺序、行字节、编码和换行。
- PIT 按原版顺序重算每种记录的 A、C、D 数量。回执列出源和输出 SHA-256、保留
  THD 行及计数。零匹配按原版输出全局记录和 PIT，回执中的保留车次为零。

原版依据为扫描源文件的 `0x697a6c`、站点选择 `0x6a87cc`、
星期与时刻条件 `0x6a8b5c`／`0x6a8ae4`，以及文件输出 `0x6a95f0`。

原版过滤面板的跨午夜对照使用同一份六车次 PIF。`到达 > 23:59:59` 只选中 `PIF808`，保存件保留 `24:20:00` 和两条 TMV 的空第六列，PIT 计数与正文一致。输入 `到达 ≤ 24:12:00` 后，原版控件实际显示 `00:12:00`，选中零条。工具可直接按 THD 累计秒比较超过 23 点的过滤条件。 [原版过滤面板对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-midnight-filter-53-k0fxinkv/receipt.json) · [同日过滤与工具回导复验](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-native-53-73sk5g06/receipt.json)

## 验证范围

原版依据为 Protim 首版入口 `0x6983d8`、原生站码写入 `0x689380`、扩展时刻 `0x68ed24`／`0x68effc`、站停时间 `0x679f7c` 和 PIF 筛选输出 `0x6a95f0`。

Demo／Training 未发现随附 PIF。验证输入按上述原版读取规则编制，使用已有原版开行实绩的 IVT01 工程。
分别完成原版单边时刻策略与运行补齐策略的 CLI 另存和冷读。THD 筛选用两个同号版本另存并
独立冷读。第 1 股道分别为 10:23:44 到、10:26:54 发、站停 190 秒，以及 10:25:55 到、
10:28:46 发、站停 171 秒。零匹配和多匹配的请求均核对了无输出。

原版筛选、普通导入和原版重开已用第六列完整的自编 PIF 验证。另将同一原版筛选件的两条 TMV 分别以空线路代码和 `0` 作普通菜单回导。两组均保留原三条记录并新增三站。填 `0` 时 West `23:38:00` 发车，PLAT 停站 240 秒，East `23:51:00` 到达。留空时 West 发车变为 `23:42:10`，PLAT 发车变为 `23:51:00` 且变为通过，East 到达留空。两组由新原版进程重开并逐行回读。工具按原始列位读取空字段。Railtrack APlan FS028 §4.4.6 允许部分范围外的走行段不填线路代码。经工具导入的跨午夜自编案例在原版从 23:58:00 跑至次日 00:07:04。 [空列与填 0 回导对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-movement-line-53-9qlx1dvt/receipt.json) · [原版筛选与普通导入回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-a0adr9so/receipt.json) · [跨午夜原版运行回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-filter-53-foi6de23/receipt.json) · [APlan FS028 公开版](https://www.scribd.com/document/800946718/Public-Interface-Format-Definition)

Bellvedi ATTUne 官方教程的两份 `PIF 001` 样本均保留原始字节。每份含 12 个车次和 148 天运营日历。用日期、到发时刻、车次及站点筛选时，样本星期一各留一条，星期六均为零条。两份筛选件均保留选中车次的原始记录并重算 PIT，时刻表导入器各回读 10 个到访点。保留厂商字段的 `1F04AA` 筛选件已由原版直接回导并独立重开。十站中八站字段偏离，三处计划停车均丢失到达时刻。旧版兼容件的原版回导结果见下文。运营机构实际交换文件仍待取得。 [厂商方言原版回导回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-vendor-jpq3m6i0/receipt.json) [Bellvedi 官方教程](https://support.bellvedi.com/userguide/tutorials/Bid-Offer-Network-Rail.html) · [厂商样本筛选及回读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-bellvedi-demo-53/filter-readback-svsz1rac/receipt.json)

从同一教程压缩包重新筛出 `1F04AA` 后，工具将十个到访点发布为原生 `.timetable`，原版直接读入该时刻表并跑完。工程使用 14.4 km 合成线路，十个站码只用于绑定时刻表。三个中途停站的计划时长各为 60 秒，均在原版检测到实际停车，分别于 13:41、13:48、14:00 按计划发车。原版记录 13:30 发车、14:04:10 实际终到、14:19 计划终到。两个原版统计文件均绑定回执散列。 [原版运行回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-bellvedi-stock-53-t8_9n731/receipt.json)

同一 `exampleOffer.txt` 中，`1F07BB` 的 `CA` 记录带有十站时刻。修复前预览会把十站写入计划候选。修复后筛选件保留撤销原字节和计数，时刻表预览及发布均拒绝，且发布目标未生成。同一文件中的 `BI` 车次 `1F05BB` 仍发布十行并通过归档回读。 [厂商样本撤销对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-cancelled-fixed-53-u801qv93/receipt.json)

对教程原件选择 2022-12-12、车次 `1F04AA`、站码 `SWANSEA` 和到发时刻后，正式入口直接生成旧版 PIF。1.7 原版普通 ProTim 导入将十站写入时刻表，三处计划停站均为 60 秒，旧库三行保留。重复导入选择 Skip，归档在新原版进程重开一致。将原版导入的十条记录用于合成线路时，仅在运行副本补齐七个单边时刻。原版记录 13:30 发车、14:04:10 终到、里程 14.4 km。 [筛选、原版回导、重开与仿真回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-date-vbh9h31x/receipt.json)


同一自编输入在原版筛选前补齐 TMV 第六列。原版以 `到达 > 23:59:59` 只留下 `PIF808`，另存后锁定同一路径与散列，直接交给普通 ProTim 导入。独立原版进程重开核对 West 23:38 发车，PLAT 23:42:10 到、23:46:10 发，East 次日 00:20 到达且日偏移为 1。原三条记录保留，重复导入选择 Skip 后仍为六条。 [PIF808 原版同文件回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-authored-midnight-1sl08vxn/receipt.json)

Bellvedi 教程原件按 2023-05-05 同批生成 `1F03AA` 和 `1F05BB` 的旧版兼容 PIF。经原版普通菜单导入并独立重开，逐站复核两车共 20 条时刻、各三次 60 秒停车及零日偏移。重复导入时两车分别 Skip，库中仍为 23 条。源文件、供体和日常配置散列一致。 [厂商样本双车次回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-date-batch-2fxorjkd/receipt.json)

原版普通导入会沿用上一车次最后一个 TSP 站码。旧版兼容发布将通过行的 TMV 第 9 列从 `0` 写为 `-1`，并在 `legacy_pass_markers_normalized` 中计数。两车次对照只改这一标记。正式件的 PIF805 在 RDG 10:10 通过，到达时刻为空。标记改回 `0` 的对照件在 RDG 写成停车，到发均为 10:10。两组独立原版重开后，PIF804 的 60 秒停车及其余四条新增记录完全一致。 [跨车次 TSP 原版对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-tsp-boundary-53-9lkc06pb/receipt.json)

用 Bellvedi 教程时刻自编同一车次、同一运行日的基础层和覆盖层。基础层生成的旧版 PIF 与先前原版通过的 `1F04AA` 输入逐字节一致。覆盖层把有值的到发时刻整体推迟 300 秒。2022-12-12 的覆盖层经普通原版 ProTim 导入，保存并由独立原版进程重开。十站到发、三次 60 秒停车和零日偏移一致，原库三条记录保留。再次导入选择 Skip，归档保持 13 条。 [分层筛选离线回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-train-layers-53-_gy0w9er/receipt.json) · [覆盖层原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-roundtrip-53-date-overlay-h9ssqimp/receipt.json)

对同一 `1F04AA` 的两组既有原版重开归档补查站台字段。原样筛选件保留 `TSP` 第七列的五处原始值 `1、2、2、2、[B]`。旧版兼容件省略该列。两条导入路径均由独立原版进程重开，十站时刻表行的 `track_id` 均为空。站台标识仍可从原样筛选件取回，`[B]` 按原文保留。 [Railtrack FS028 §4.4.5](https://www.scribd.com/document/800946718/Public-Interface-Format-Definition) · [原字段与原版归档对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/protim-platform-fields-53-8xi6pprj/receipt.json)
