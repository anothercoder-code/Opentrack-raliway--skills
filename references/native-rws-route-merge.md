# RWS 进路导入与合并

`opentrack_inspect_native_rws` 接收 RWS 文件绝对路径 `rws_source` 和文件的 SHA-256 `rws_sha256`，按 `offset`、`limit` 列出源进路及其有符号 Link 顺序。可以据此确认文件进路编号、灯色显示编码、每条 Link 的长度和坡度方向。

`opentrack_merge_native_rws_route` 需要另提供原工作表 `seed_archive`、`seed_sha256`、新文件 `output_archive` 与 `allow_native_launch=true`。通过 `rws_route_id` 选择文件进路，用 `route_name`、`array_id`、`end_ids` 和 `edge_ids` 绑定工作表中的原版进路。按运行方向提供完整 End 顺序、物理 Edge 顺序、对应的 `expected_rws_link_ids`。有共享轨段或两端信号的其他本地进路及调车移动要逐项填入 `expected_shared_movements`，每项带 `kind`、`name`、`array_id`、`start_id`。同一入口信号下的其他进路须保留原来的信号类型、角色、显示制式和所需灯色。选中的资源如果影响无法在单工作表内完整核对的跨图延续移动，发布会拒绝。

## 源文件格式

当前解析三行表头、四列或五列 Link 记录、`0` 分隔、Route 段标题和 Route 段终止 `0`。原版工作表读入器在该终止行后忽略目的地、图形、时刻表和衔接段。正进路号使用普通释放，负进路号另有释放时间字段。有符号 Link 引用对应方向，Link 段的绝对 ID 需能解析，行尾 `0` 连接下一行。限速区段使用成对的 `@`。只围住一条 Link 时保留两个相等的索引，原版合并沿用现有慢行区间。常规灯色是正十进制字符串，原版逐位读取。公制灯色有 `-` 前缀，原版逐两位读取。当前合并要求有实际灯色、唯一的本地进路和普通 End、一对一的有符号 Link 到物理 Edge 映射，以及入口原生信号。存在未识别的方言、混合编码、含无归属 Link 的序列和跨图目标时会拒绝。

## 原版执行与证据

工作流从 SHA 核对过的工作表创建隔离副本，把已解析的行构造成原版 `OTRWSLink` 和 `OTRWSRoute` 对象。桥使用应用已有的 `OTRWSController` 调用 `importRWSFile:` 装入自带 RWS 面板，在两个原版表格里核对并选中精确的进路对象及来源行，再调用 `mergeAllowed` 和 `mergePressed:`。原版核对 Link 数等于进路 End 数减一。End、Edge、Link 和共享移动的精确绑定在进入原版之前完成。

读回将比较进路及入口信号的灯色、信号类型和角色、可用的末端信号视距、释放分组和时间、限速区段端点，以及每条 Edge 的长度、有向坡度和线路类型。保留源文件读取时的灯色顺序，合并后的预期顺序按原版比较，先降序排列速度，同速时再降序排列显示码。RWS 路由速度、DLink/XLink、附加 Link 信息是源记录字段。已审阅的原版合并代码没有将这些字段单独写成对应的原版设施或速度限制。其他图元字段通过存档图指纹核对。发布要求新文件能由原版保存、类型流独立读回、第二个原版进程重开，并且源 `.opentrack` 与 RWS 文件的 SHA-256 仍相符。

静态依据来自当前 Windows 原版 `OTRWSController.importRWSFile:`（`0x005ba550`）、`loadRWSFilePressed:`（`0x005ba818`）、`mergeAllowed`（`0x005bb870`）、`mergePressed:`（`0x005baf6c`）、`produceRWSFile:`（`0x005bb904`）以及 `OTDocument.fillAllRWSRoutesInList:`（`0x004983ec`）。当前实现由技能读取文件，原版负责匹配后的合并。此安装版本的 `OTOutputController.convertRws:` 菜单转发目标为空实现。原版控制器的文件选择、取消、重开和原版写出回读均已实测。 [选择器回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-picker-84/readback-u3i6ltoa/receipt.json) · [原版写出回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-writer-84/readback-exhcg008/receipt.json)

ETH 馆藏的 Peter Giger 1994 年 RWS 1.7 手册表 10 给出了随发行盘交付的 `Demo.RWS` 完整打印。119 行转录按 PDF 第 17、22 页分表复核了 Link 与 Route，并保留随后四个输入段，转录统一采用 ASCII 和 LF。原版选择器读取后逐条核对 42 条 Link、24 条 Route 和全部 `@` 索引。将第 12 条进路合并到 AH→AE，原版保存及新进程重开均回读 200、100、500 m 三段与既有慢行区间 `[8,36]`。 [ETH 馆藏原版手册](https://hdl.handle.net/20.500.11850/47982) · [转录回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-vendor-manual-84-ysv2k4sm/transcription/transcription-receipt.json) · [原版读入与合并回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-vendor-manual-84-ysv2k4sm/demo-stock-nyzph3ue/receipt.json)

17 秒合并图与只改为 5 秒的对照图均由原版完成两车仿真。在这份末端停车工况里，两次 DIA-A 都在 37549.66 s 释放共用区段，DIA-B 都在 37549.80 s 取得预留。 [末端停车回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-merge-84/release-simulation-a7u1x0eg/receipt.json)

另一组用原版生成的 RWS 文件分别设置 AW→AH 进路的 5 秒和 17 秒显式释放，再分别由原版合并、保存和重开。两份仿真图仅释放时间不同。DIA-A 驶过 AH 后，轨段 40 的两次占用均在 37365.59 s 结束，分别在 37370.79 s 和 37382.79 s 释放，实差 12.00 秒，均早于 AE 到达。 [驶过释放点回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-merge-84/release-approach-kxmio5ng/receipt.json) · [原版轨段释放调度](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/005145dc_OTInterlock____instance__tryToFreeEdgesFromSimPosition_toSimPosition_forSimCourse_ignoreReleaseDistance_show___5145dc.c:147)

将原版导出且未改写的 `Original.RWS` 第 2 条进路合并回 AH→AE 的 17 秒副本，原版把释放时间写为 5 秒，释放组由 `[4,36]` 扩为 `[4,8,32,36]`。慢行区间、进路灯色及轨段属性保持一致。独立归档冷读和新原版进程重开均复现该结果。 [原版导出回合并回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/rws-merge-84/stock-roundtrip-06du2ipo/receipt.json)
