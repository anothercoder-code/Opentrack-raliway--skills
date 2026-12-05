# 原版命名 Document Sets

`native_document_sets` 操作当前白名单编辑进程的 `Document → Document Sets` 菜单。
原版用 `OT_DocumentSetArray` 保存组名、文件路径及窗口展开标志。
回执中的 `catalog` 按本次原版菜单采用的内存记录顺序返回。同一名称的各行组成一组。

| 动作 | 参数与结果 |
|---|---|
| `list` | 列出已保存的组名、成员路径及 `was_open`。 |
| `capture` | 读取原版已有文件路径的窗口，可预览随后 `save` 捕获的成员。回执含文档类型、未保存修改标志和最小化状态。 |
| `save` | 给出 `name`，用当前有路径的窗口创建一组。确需替换同名组时一并提供 `replace_existing: true`。 |
| `open` | 给出 `name`，并按原版组的当前顺序提供 `members: [{"path": "...", "sha256": "..."}]`。每个成员均须与路径、文件内容和原版支持类型相符。 |
| `delete` | 给出 `name`，删除这一组的原版菜单项与偏好记录。 |
| `delete_all` | 必须传 `confirm_delete_all: true`。删除当前目录里所有原版组的菜单和偏好记录。 |

组名按原版精确字符串匹配，由 Windows ANSI 解释。空名、控制字符以及原版记录分隔串
`_$#$_` 会被拒绝。原版组只记录文件路径及当时的展开状态，窗内还未另存的修改继续留在
当前会话。关闭画布或写入工作表文件属于各自的命令。

`open` 默认用 `conflict_policy: "error"`。任一成员与现有窗口冲突，会在调用原版开组前报告。
需要继续使用同一路径已打开的文档时，明确提供 `conflict_policy: "keep_open"`。原有窗口
保持当前最小化、身份和未保存状态，余下成员按组顺序打开。不同路径的同名窗口仍会阻止开组。
既有无关窗口也保留。无冲突时直接调用原版的整组打开动作。有同路径复用时调用相同的原版
底层打开动作和刷新流程。

可打开的成员类型取自 Windows 原版，分别是 `.opentrack`、`.otsimcor`、`.otsimcorgmodel`、
`.otsimnet` 和 `.otsimnetgmodel`。运行结果网络文档可以被捕获，但原版 OTT 最小化回调
只对运行图文档恢复最小化状态，回执会如实返回结果。开组回执列出每个成员实际打开或复用的状态。
要继续编辑新打开的工作表，可用 [绑定已打开工作表](native-live-worksheet.md) 的另一路径及 SHA-256
入口取得编辑句柄。候选限制为每组 64 个成员、偏好目录 1024 行及同进程 128 个受观察文档。
待打开文件沿用工作表候选的 64 MiB 读取上限。

变更后核对原版偏好与内存目录的记录、组菜单和既有窗口身份及状态。
开组前核对每个文件 SHA-256，完成后再次回读。若原版在开组过程中失败或返回
`DOCUMENT_SET_READBACK_MISMATCH`，部分新窗口或目录修改可能已生效。用 `list`、`capture`
查清现场再决定是否重试。已从原版菜单打开 Save Set 并按 Cancel，当时的集合目录、集合菜单及工作表未保存修改均保留。 [原版取消回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/document-set-56-menu-cancel-91oh8kk5/receipt.json)

在已获许可的原版会话中，Save Set 的 OK 确认创建两份工作表和一份运行图，随后用原版菜单项按名称删除。三个具名窗口的状态保持一致，未命名脏图和轨段 667 m 的未保存编辑继续留在会话。验收只将该测试集合在原版写入器处生成的记录写到工作区的 `CreatedSet.plist` 和 `DeletedSet.plist`。 [原版确认、删除和冷读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/document-set-56-persistence-xp8lv4ty/receipt.json)

写入进程退出后，新原版进程将两份 plist 的散列绑定到原版集合读入器，分别得到三条记录和空目录。对已读回的集合调用 `documentSetOpen:`，开组后核对两份缩小的文档，并恢复临时的集合数据、菜单、最近集合名和打开目录。日常首选项与测试副本前后散列一致。此前独立首选项域在首次读取集合时返回 `NATIVE_OPERATION_UNLICENSED`。 [原版开组对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/document-set-56-open-mgre9dsw/receipt.json) · [独立首选项域回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/item-56-isolated-iq1thjsq/receipt.json)

本机原版确认创建及命名删除均经同一个集合写入器。Foundation 的 `setObject:forKey:` 使用先前打开的注册表句柄立即写入，随后 `synchronize` 重建查找缓存。调整查找顺序或在启动后重新映射当前用户根键，无法将该次写入导向独立域。 [原版写入器](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/004122a4_OTController__Private__instance__writeDocumentSetItemsFromDefaultsFromArray___4122a4.c:57) · [Foundation 隔离查找对照](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/foundation-defaults-suite-mc2sasjr/receipt.json)

原版依据为 `OTController.tryToOpenDocumentSetWithName:`（`0x004326e8`）、
`documentSetOKButtonPressed:`（`0x00432bac`）、`deleteDocumentSetWithName:`（`0x00432aa4`）、
`documentSetDeleteAll:`（`0x00432968`）、两个 UserDefaults 数组读写方法（`0x00412134` /
`0x004122a4`）及 `OTTController.miniaturizeDocumentWithName:`（`0x0066f7ac`）。
