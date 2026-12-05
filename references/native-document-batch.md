# 原版目录批量开档和最近文档

RuntimeBridgeClient.native_document_batch 在桥持有的原版编辑会话操作。inspect_directory 给目录绝对路径，按原版文件管理器顺序检查一层内的基础设施、运行图和仿真结果文件。inspect_recent 读取原版上次关闭时的文档顺序及最小化项。

open_directory 或 open_recent 提交相同顺序的 members。每项回传 path、sha256 和明确的 decision。无可读基线的文件回传 sha256:null，并可跳过。目录方式继续提供 directory。

- open 让原版打开已核验的完整路径。遇到同名已开窗口须先选决策。
- reuse 适用于路径完全相同的现有原版窗口，可保留尚未保存的编辑。
- skip 跳过此项。stop 在指定项前结束，后续成员须明确审定为 skip。原版冲突弹窗的继续、停止结果由显式决策表达。

回执逐项给出打开或复用状态、窗口编号和缩小状态。`.otsimnet` 及其 GModel 版本由原版 `OTTController` 登记进文档清单。`OTSimDocument.docWindow` 固定返回空，因此完成原版对象、路径和散列核对后，其回执为 `window_number: null`、`minimized_after: false`。工作表和运行图仍须有原版窗口。最近文档会恢复原版支持的工作表和运行图缩小位，随后调用原版相关控制器刷新。异路径同名和无法核对的输入不会以猜测打开。

原版入口对应 `OTController.fileAllDocumentsInFolder:`（0x00432474）、`fileOpenRecentDocuments:`（0x0043222c）和实际开档选择器 `tryToOpenDocumentWithName:`（0x0043334c）。仿真结果文档登记和窗口行为分别见 `OTTController.fileOpen:`（0x0066f4a8）和 `OTSimDocument.docWindow`（0x0065b068）。集中验收应覆盖混合类型目录、缺失项、同名停止、复用脏窗口，以及两次原版会话之间的文档和缩小状态恢复。

编号 82 已用两个串行原版进程验证。第一个进程通过原版 Quit 写入独立持久域，第二个进程从同一域读取四份文档和三份缩小记录，直接重新打开两份工作表和一份运行图。缺失文件被跳过，两份文档保留缩小状态。 [独立域退出及原版重开回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/item-82-isolated-persistence-vzq09y8d/receipt.json)

原版 Quit 重新归档隔离的 Dest 副本。六库记录数量、名称和业务引用一致，六个供体散列一致。 [目录库冷读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/item-82-isolated-persistence-vzq09y8d/quit-catalog-readback.json)

另在授权会话核对实际 Open Recent Documents 菜单及 `fileOpenRecentDocuments:`。原版冷读记录经回执散列绑定，作为菜单调用期间的临时参数。菜单结果一致，回调后恢复临时参数域和原有两项有效设置，日常配置散列一致。 [授权原版菜单回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/item-82-recent-reopen-9hgist0f/receipt.json)
