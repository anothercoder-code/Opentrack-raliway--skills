# AePlan 原版基础设施导入

`opentrack_import_native_aeplan_worksheet` 面向已获得授权的 Windows OpenTrack 1.7。
使用本机安装包自带的 `railML4OT.jar`，并在同一个授权原版进程中打开转换出的原生 GModel。

## 调用和回执

1. 在 `source` 提供 `path` 与 `sha256`。输入为 `OTProjects` 或 `OTAI/workspaces` 下的原始
   `.aeplan` 或 `.xml` 文件，文档根为 AePlan。工具核对 Header、Data、项目数据库及轨道分段，
   并拒绝外部实体、DTD、XML 处理指令和超过大小或深度限制的输入。
2. 设置 `allow_native_launch: true`。预览也会启动隔离原版会话和固定转换器。原版报告
   `aeplanMode` 与 `isLicensed` 均为真且进程 ID 与本次会话一致后，才调用 `a2p`。
   Java 使用 `OPENTRACK_JAVA_HOME`、`JAVA_HOME` 或本机 PATH 上已安装的 Java。
3. 核对 `native_aeplan_mode`、`native_readback`、`cold_gmodel_inventory`、`original_mapping` 和
   `members`。列出物理轨段数、累计实长、图元及映射身份。预览不提交候选文件。
4. 将 `preview_only` 设为 `false`，并提供新 `target_directory`。完整候选以原文件名保存
   源 XML 的原字节、一份相应的 `.plist` 和一份以源完整文件名追加 `.map` 的原版映射。
   原来源文件由 SHA-256 绑定并复核，候选目录以无覆盖方式一次发布。

工具要求原版 `a2p` 同时产出有效 GModel 和身份映射。它独立解析 GModel 的原生图元，
再由同一授权原版进程读取准确的 GModel 路径和 SHA，核对方向端、轨段实际端点及长度和
安全单元身份。映射首行是原转换器采用的参数名 MD5，后续行是源身份到目标身份的映射。
源 XML 的实际内容通过 SHA-256 审核。保留的映射对应同名相对调用，原版 GUI 的绝对路径
导出与迁移使用需独立验收。工作表候选也可交给已有的原版 GModel 导入流程。

## 导出映射后的公里标与工程属性

1. 调用 `opentrack_export_native_aeplan_worksheet`。以 `{path,sha256}` 分别填写
   `original_aeplan`、`mapping` 和 `worksheet`，并设置 `allow_native_launch: true`。
   `mapping` 须与原 AePlan 文档在同目录，文件名为源完整名称追加 `.map`。
   工作表可用从同一模板导入产生并编辑的 `.plist`、`.opentrackgmodel` 或 `.opentrack`。
2. 保持 `preview_only: true` 做预览。工具在独立完整版原版进程打开工作表，核对准确活动
   图档和原生保存状态，再用原版 GMArchiver 保存临时 GModel。随后用同版本原包的 `a2p`
   确认模板与映射，再调用 `p2a` 写新文件。
3. 核对 `original_converter.native_changes`、`native_warnings`、`roundtrip_engineering` 和
   `output_sha256`。候选再次交给 `a2p`，按原 ID 对照方向端、轨端、实长、轨道半径、
   坡度、保存的双向速度、公里标、轨道类型、有效隧道断面积，以及已映射信号的所属端、名称、类型、角色、视距和虚拟标记。回执列出由实际回读确认的变化边、方向端及信号。
4. 将 `preview_only` 设为 `false`，提供新 `target_path`（`.aeplan` 或 `.xml`）。
   发布前重新读取三份源输入与授权记录。模板、映射和图档继续保留各自的原始字节。

同名相对调用的原版 map 以原字节使用。对于首行对应模板当前准确 ASCII 绝对路径的
原版 map，可使用原版 `a2p` 在隔离目录重生成同名相对 map。工具比较全部身份映射
关联的校验值，后续转换使用这份身份关系相同的原版映射。回执 `p2a_mapping_source`
给出采用的路径，`p2a_mapping_sha256` 绑定实际使用的字节。

随包版本已用自编夹具验证映射端点的公里标由 0.250 km 变为 0.275 km，重导保留 250 m
轨段、坡度与 15 类速度。坡度和双向速度能导入。同一版本在坡度与速度修改对照中报告 0 项变化，
重新导入仍为修改前的值。回读不一致时工具拒绝发布。原版 Save 控制台的取消及确认已用
工作区副本实测。导出预览与发布均使用本次启动的隔离原版图窗。

轨段 5 的隧道对照保留已通过的公里标改动，同时把活动工作表改为轨道类型 2、断面积 42.5 m²。随包转换器回读仍为露天类型 1。正式导出和 Save 审核均返回 `NATIVE_AEPLAN_EXPORT`，候选未发布。 [隧道回读保护原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/aeplan-tunnel-guard-15-ojpan68l/receipt.json)

带两架信号的自编 AePlan 文件也已通过原版导入、导出和独立重导。原版保留两架信号的名称、类型、角色和所属端，并保留三段 125／62／62 m 轨道。只改第一架信号名称时，随包转换器回读为原名。正式导出及 Save 审核均拒绝该候选。 [信号回读保护原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/aeplan-signal-guard-15-enivbear/receipt.json)

## 审核原文件 Save 替换包

1. 用上面的 `p2a` 流程先发布一份新 XML。调用 `opentrack_prepare_native_aeplan_save`，
   将此文件的 `{path,sha256}` 填入 `replacement`，一并提供同一次导出的
   `original_aeplan`、`mapping`、`worksheet` 和 `allow_native_launch: true`。
2. 保持 `preview_only: true`。工具独立运行同版 `p2a` 和 GModel 回读，逐字节比较替换
   候选。比较时只省略原版 Header 写入的 `FileGenerationDate`、`FileGenerationTime`。
   回执 `review_sha256` 仍绑定候选完整字节、三个绑定源、目标路径以及原文件和 map 备份。
3. 核对 `manifest.source_binding` 和 `manifest.replace_one_file`。原版保存态
   `OTDocument4` 已有 `importFileName` 时，需与目标的准确本机路径一致。存在导入来源
   名称时，必须是 `AePlan`。对没有导入路径的图档，此工具以明确审核的模板生成同样的
   替换包，并在回执标记 `explicit_reviewed_aeplan_target`。
4. 将 `preview_only` 设为 `false`，提交同一个 `review_sha256` 和新
   `target_directory`。包里有 `save-manifest.json`、`backup/` 内的原 XML 和原 map、
   `replacement/` 内用确切原名保存的候选。目录一次无覆盖发布后冷读，原文件仍保持
   原貌。审查过程中编号槽或任何一个源 SHA 改变时，重新预览。

`replace_one_file` 规定后续受批准的单文件应用目标、原字节 SHA、候选 SHA、完整备份以及
需保持的 map SHA。实际应用前须重新核对目标、map 和备份槽，再由受控文件替换事务提交。
这一步的回执为 `replacement_applied: false`，当前工具只发布替换包。

原版 `OTRailML.saveNetworkDataAeplan`（`0x00596db0`）取活动工作表的
`importFileName`。该路径存在时，它同时作为原 AePlan 模板和保存目标。路径为空或
缺失时，原版进入 Export 流程。原版 GUI 导入在 GModel 开档后依次设置图纸无名、
`setImportFileName:`、`setImportSource: AePlan`。原版 `OTDocument4` 的
`encodeWithCoder:`（`0x004abe9c`）和 `initWithCoder:`（`0x004ab658`）将后两个
对象字段用于导入文件名和来源。

原版控制台接受按钮（`0x00597f90`）写答复值 2，取消（`0x00597fd0`）写 3。
接受后，`0x0059770e` 从 `源文件全名.1.backup` 开始，搜索首个可用编号。
`0x00597770` 尝试将原目标复制到备份，`0x00597789` 尝试将转换临时件复制到实际目标。
这两个调用的返回值未参与后续分支，完成日志也无法确认目标字节。取消跳过这两次复制，
结束时原版尝试删除转换临时件。隔离实测中，取消保留原散列且无备份，确认生成原字节的
`.1.backup`，所写 XML 与确认前候选一致。修改公里标后，重导确认两个方向端均为 0.275 km。
[取消回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/aeplan-menu-15-595bizih/receipt.json) ·
[写回与重导回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/aeplan-menu-15-nthin4kk/receipt.json)

独立 Export 菜单的原版选择器取消后没有启动转换或生成目标。确认后，新 XML 的散列与控制台所核对的候选一致，源 XML 保留 0.250 km，新文件重导为 0.275 km。源 map、工作表及其活体内容均经核对。 [独立 Export 回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/aeplan-menu-15-4hlnwrju/receipt.json)

## 原位应用已审核替换包

仅在明确批准覆盖清单中的一个原 AePlan 文件时调用 `opentrack_apply_native_aeplan_save`。
服务须已启用原位应用权限 `--allow-apply`，并通过现有完整版 OpenTrack 授权检查。传入
`package_manifest: {path,sha256}`、`expected_review_sha256`、`expected_source_sha256`、
`expected_replacement_sha256` 和 `confirm_apply: true`。清单 SHA 可从准备工具的
`publication.member_sha256["save-manifest.json"]` 读取。实际路径由清单明确指定。

应用前重新核对清单、包内成员、原 XML、邻接 map、工作表和原导出文件，逐项检查 SHA 和实际字节。早期替换包若缺少轨道类型和隧道断面积的回读证明，或有信号却缺少信号回读证明，需先按本页流程重新审核。
已有较小备份编号须仍占用，审核指定的编号须仍空闲。打开正写锁的 Windows NTFS 事务后，再检查原
XML 和 map。事务先创建同目录编号备份与临时转换件、刷盘并逐字节读回，再用同一原文件句柄完成
准备好的字节更新。Windows KTM 将更新与完整备份作为同一事务提交。随后重新持锁读回原文件、
编号备份及 map，核对源文件身份与原访问控制。

工作卷必须是本地固定 NTFS，且实际报告 `FILE_SUPPORTS_TRANSACTIONS`，并能建立 KTM 事务与
TxF 句柄。可锁定的普通单链接文件和兼容访问控制是这一步的文件条件。事务能力失效会拒绝应用，
流程不会切换成普通路径覆盖。TxF 写句柄的事务锁、结束事务与文件改动可见性以 Windows 文档
为准。 [TxF 隔离与锁](https://learn.microsoft.com/en-us/windows/win32/fileio/txf-basic-concepts) ·
[TxF 操作顺序](https://learn.microsoft.com/en-us/windows/win32/fileio/how-to-use-transactional-ntfs)

成功回执包含原路径及备份、摘要、原生文件 ID、事务结果和三文件最后回读。失败分别给出未提交、
已提交但冷读失败或提交结果未确定；失败回执列出当次能重新观察到的源、备份、map 的实际状态。
应先结合这些状态检查源文件与原备份，避免重复应用。已在 D 盘专用测试副本上验证事务提交。
关闭写回授权及提交错误源散列时，目标、邻接 map 和备份槽保持原状。获许可提交后，目标、首份备份和 map 逐字节回读通过，目标文件身份保持一致。
[TxF 实测回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/aeplan-exchange-15-ssfg1q_i/receipt.json)

## 原版静态证据和本次边界

| 核对位置 | 观察到的原版行为 |
| --- | --- |
| `OTController.awakeFromNib` `0x00412cb4` | `0x0084a688` 为原版 `-aeplan` 启动选项，三个 AePlan 菜单项同时受模式和原版完整版许可限制 |
| `OTController` `0x00430a24`、`0x00430954`、`0x004309bc` | 导入、保存和导出都转交原版 `OTRailML` |
| `OTRailML.importNetworkDataAeplan` `0x005977b8` | `.aeplan` 或 `.xml` 输入，经 `railML4OT.jar a2p` 生成 `.plist`，由原版 GModel 开档器读取。GUI 随后应用缺省进路命名、视图及导入来源属性 |
| `OTRailML` `0x00596db0`、`0x00596e8c`、`0x005971dc` | 保存优先从活动图的原导入文件更新。导出使用确切原 AePlan 文档加当前 GModel，通过 `p2a` 写临时目标，经原版控制台确认后复制 |
| 原包 JAR 的 `ch.trafit.opentrack.Interface.main`、映射方案 `ch.trafit.opentrack.a` | 核准 `a2p`、`p2a`、终止标记 `ok`，以及绑定第一个原 AePlan 参数的 `.map` 命名和格式 |

静态核对绑定原版 EXE SHA-256
`f1274d5c03ac7fe07196c999eb088e6de7414a1da55b0276d3956513c866f104` 和 JAR SHA-256
`7ddcb5759fa51e0819373227dbb430d479046b62c614529143d64e011101cfbe`。
自编 250 m 夹具通过授权原版菜单导入及新进程重开。验收进程仅在原版的 Java 查找调用处提供
工作区内已核对的 Java 8，原版 `OTRailML`、`NSTask` 和随包 JAR 执行实际导入。`a2p`、
`p2a`、公里标重导、Save 预览和 TxF 实际应用另有运行回执。厂商样本及外部系统往返仍待独立验收。

