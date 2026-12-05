# 当前原版会话批量保存

在白名单桥持有的原版编辑会话中调用 `client.save_all_documents()`。先用默认的
`inspect` 读取有序文档清单。顺序为工作表、编辑中的机车库、OTT 控制器中的文档。
工作表和 OTT 文档通过原版 dirty 标志判断是否有待保存内容。机车库控制器只列出已编辑的
机车库窗口，保存后以原版窗口核对同一文档仍在。

提交 `save_all_documents(action="save", documents=...)` 时，保留 `will_save=true`
条目的原版顺序。每项传回 `family`、`index`、`window_number`、`expected_title`、
`expected_path`、`expected_dirty` 和明确的 `decision`。清单里未修改的文档不需提交。

| 文档与决定 | 紧随共同身份字段的参数 |
|---|---|
| 有原址的工作表、机车库、运行图 | `decision="save"`，以及检查所得 `source_sha256` |
| 要命名的工作表、机车库、运行图 | `decision="save"`，以及尚不存在、扩展名匹配的绝对 `target_path` |
| 跳过原版要求命名的普通条目 | `decision="cancel"` |
| 仿真网络原址单存 | `decision="save_individually"`，以及 `document_binding` 和检查所得 `source_sha256` |
| 仿真网络首次命名 | `decision="save_individually"`，以及 `document_binding` 和批准域内尚不存在的绝对 `target_path`，末尾为小写 `.otsimnet` |
| 跳过仿真网络条目 | `decision="cancel"`，以及 `document_binding` |

`family="simulation_network"` 表示原版整网仿真结果文档，`window_number=0` 是原版没有
文档窗口的标记。`expected_title` 取原版 `documentName`，`document_binding`
来自最近一次检查。它绑定同一活体对象和 OTT 控制器中的索引。再次检查或者完成一次提交后，
下一次操作需取新绑定。仿真运行或暂停期间可以显式跳过仿真网络。已命名的
`.otsimnetgmodel` 也可显式跳过。原版单存会使用二进制归档编码，因此 GModel 原路径
不适用于这条自动化写入路径。其他确定的条目照常保存。

## 原版入口与结果

原版 `OTTController.fileOpen:`（0x66f4a8）会把 `OTCorridorDocument` 和
`OTSimDocument` 加入同一个 `documents` 数组。新建仿真网络的
`newSimulation:`（0x670054）确认单存后，也把仿真网络加入该数组。
`OTController.fileSaveAll:`（0x433810）向每个数组成员直接发送
`saveDoc:asGModel:`。原版运行图支持该入口（0x43fa64）。精确类 `OTSimDocument`
直属于 `NSObject`，它的原版元数据和分类没有这条入口。
原版 OTT 单文档命令 `fileSave:`（0x66f44c）检查 `versionAllowsSaving` 后，
调用所选对象的 `saveDoc`。混合计划按原版数组顺序执行；显式批准的仿真网络行直接调用
这一单文档入口（0x65a730），并保留不同的行类型和单存标记。

所有行在首次写入前校验。结果中的 `simulation_network_entries` 是已识别的仿真网络数，
`unsupported_corridor_entries` 仍报告其余无法分类的 OTT 成员。遇到后者会拒绝执行。
逐项保存会核对原版对象、当前路径、dirty 状态和文件 SHA-256。机车库及仿真网络还将
锁定文件里读到的字节与原版内存归档比较。回执区分 `saved`、`clean`、`cancelled`、
`save_unverified` 和 `skipped_after_failure`。显式取消保留该条目的未保存状态。
中途失败时，先前保存成功的文件保留，其余待执行的保存条目未写入。应依据本次回执重新
检查原版会话后再操作。

## 待统一验收

使用一个同时含有工作表、机车库、运行图和脏 `.otsimnet` 的原版会话，分别观察原版
Save All 与选中仿真网络单独 Save，记录原版遇见异质成员的实际表现、桥返回的逐项结果
及原版冷重开。继续核对仿真网络取消、绑定过期、磁盘 SHA 不一致和中途失败后的副作用。
候选实现沿用 64 MiB 的原版读回上限。当前证据来自源码与固定 PE 的静态核对。
