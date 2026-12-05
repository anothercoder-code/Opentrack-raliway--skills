# 原版 Netvisio 基础设施导出

原版运行时桥 `native_netvisio_export` 使用 OpenTrack 自带 Netvisio Export 菜单和原版保存对话框。原版启动菜单只在 `licensed` 为真时安装该动作。桥核对 `isLicensed` 和 `versionAllowsSaving`。

1. 在已授权的编辑会话中保存参与导出的工作表，激活其中一张并绑定当前原版 Stations 目录的 SHA-256。为导出准备现存本地目录和新文件名 `network.node`。同名的 `.node`、`.edge`、`.nodeattr` 和 `.edgeattr` 均须不存在。
2. 调用 `action="start"`，提交活动表的 `doc_handle`、`source_sha256`，以及 `station_sha256`、`target_path` 和 `coordinate_mode`。多图导出时另外提交 `documents`，按原版打开顺序列出全部工作表的 `doc_handle` 与 `source_sha256`。`grid` 对应图网整数坐标，`geographic` 对应经度、纬度。桥核对并选择原版选项，再调用原版 Export 按钮。在原版面板输入准备好的完整路径，或在后台指定 `panel_decision="save"` 或 `"cancel"`。
3. 调用 `action="status"` 和返回的 `job_id`。`native_files_written` 表示原版动作结束，绑定的源文件仍匹配，且四个预定文件均已出现。将回执的 `source_path`、`source_sha256`、`station_path`、`station_sha256`、`target_path`、`coordinate_mode`、四个输出散列以及多图时的 `documents` 交给 `opentrack_verify_native_netvisio_export`。

冷读工具支持分岔合流、独立线路、多股道站及由互指连接器接续的工作表。它按连接到物理轨道、同属站点模型的成对站端核对 `Number of Tracks`。多条站间路径指向同一对站码时，`.edge` 保留一条邻接。接有轨道的孤立站仍出现在 `.node` 和 `.nodeattr`，没有相邻站时 `.edge` 可为空。工具同时核对空 `.edgeattr`，并按 UTF-8（含 ASCII）或 Windows-1252 解码 TSV。全部输出使用同一编码，与绑定的站目录逐站核对名称和坐标。回执记录匹配的 `text_encoding`。冷读仍拒绝连在相同方向端之间的重复轨段、直接连接配对端的轨段，以及到达站端前重复经过同一方向端的路径。

原版保存及取消已覆盖格网和经纬度两种坐标。正式冷读工具核对了原版直线的两套坐标输出，各为 3 站、2 条邻接边，以及 ThroatGallery 格网输出的 21 站、17 条邻接边。LALEAD 的四个支路端与原版一致。给副本插入一条虚假的支路间连接并重新计算散列后，工具拒绝了该副本。分支实测使用原工程的拓扑和 Stations，车次及时刻表使用空库副本。 [原版直线回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/release-line-aost0yco/receipt.json) · [原版分支回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/throat-gallery-o7qtc3m6/receipt.json) · [正式冷读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/public-verifier-zus1eqoy/receipt.json)

同一分支图又在站目录副本中填入 21 对经纬度，原版导出经独立校对和正式工具逐站回读。两种坐标输出的邻接和两份属性文件 SHA-256 一致。 [原版分支经纬度回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/throat-gallery-jon3g7uu/receipt.json)

用原版保存的 ETC 自编工程复验多股道格网导出。AW、AE 各有两对站端，BW、BE 各一对。原版 `.nodeattr` 分别写出 `2、2、1、1`，`.edge` 只含 AW–AE 和 BW–BE。正式冷读核对四份输出；重算散列后仍能拒绝改写的股道数和重复邻接行。 [原版多股道回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/multi-track-x4aigm9h/receipt.json)

Reading 三图工程以两个互指连接器接续 EA、RDG、WB。原版取消未写文件，另存的四件文件经独立冷读核对三站、各一股道及 EA–RDG、RDG–WB 两条邻接。遗漏工作表、顺序错误或散列不符的请求均在保存面板打开前拒绝。 [原版多图回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/cross-document-2nhsmvr5/receipt.json)

自编分岔合流图的两条路径同时连接 A 和 B，原版仅写一条站间邻接，冷读也只计一次。另将 A、B 各放在一条独立尽头轨道上，原版仍导出两站各一股道，并创建空 `.edge`。两组四件输出均通过含散列的独立冷读。 [原版分岔合流回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/reconvergence-7rl4371q/receipt.json) · [原版孤立站回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/isolated-pn66_zsk/receipt.json)

将两处孤立站的站名设为 `Åstorp` 和 `Kävlinge`，原版 `.node` 将 `Å` 和 `ä` 分别写为 `C5` 和 `E4`。独立冷读识别为 Windows-1252，两处站名、各一股道、空邻接及四件文件散列均一致。 [原版瑞典语站名回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/swedish-sdx7q__v/receipt.json)

另用两份自编图从原版导出。单站环线四段轨道首尾相接，原版只列一站一股道，`.edge` 为空。同一对配对顶点之间的两段平行轨道使用不同的方向端，原版保留两段的存档引用，Netvisio 仍只写一条 A–B 邻接，两站各有一对站端。两组四件原版输出均以绑定散列独立冷读。 [单站环线回读](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/single-station-ring-wocb4v8k/formal-cold-readback.json) · [平行轨道回读](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/netvisio-15/parallel-vertices-ubfpvwyr/formal-cold-readback.json)

本机静态入口为 `OTController.exportNetworkDataNetvisio:`（`0x00430870`）、`OTOutputController.exportNetworkDataNetvisio`（`0x005318b4`）、`netvisioExportExportPressed:`（`0x0053190c`）、`OTTTopoController.determineNet`（`0x006de7c4`）。当前原版打开四件文件，站行写入 `.node`，邻站写入 `.edge`，股道数写入 `.nodeattr`，`.edgeattr` 为空。OTD／RTSE 专项导出菜单另有原版模式条件。ETC 导入委托原版 `importNetworkDataInDoc:importFormat:` 格式 4，仍需从真实来源在隔离副本上验收。

SMA 年报记载 Netvisio 由 SMA 开发，SBB 用它做网络规划，BLS 于 2010 年购入许可。本轮验收仍需可读取四件原版输出的 Netvisio 会话。 [SMA 开发记录](https://sma-partner.com/storage/app/media/Dokumente/Gesch%C3%A4ftsberichte/GB-2008_de.pdf#page=32) · [BLS 许可记录](https://sma-partner.com/storage/app/media/Dokumente/Gesch%C3%A4ftsberichte/GB-2010_de.pdf#page=44)
