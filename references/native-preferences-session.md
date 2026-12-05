# 同一原版编辑会话的 Preferences

`native_preferences_session` 在获准的专用 OpenTrack 1.7 Windows 原版编辑会话中核对六库、加载同目录候选、导入设置和预约原版导出。使用前应已打开原版工程，六个 Preferences 目录库均可读。原版会话须处于空闲状态，实际变更与预约原版导出均检查原版保存许可。

| 动作 | 参数 | 回执 |
|---|---|---|
| `inspect` | 仅 `action` | 当前输出目录与 Dest、Depot、Trains、Courses、Stations、Timetable 六库的路径和文件 SHA-256。 |
| `rebind` | `directory`，以及六条 `catalogs`，每条含 `family`、`path`、`sha256` | 原址、当前生效库的路径和 SHA-256、原版内存存档摘要与记录数。 |
| `import` | `source_path`、`source_sha256`，可加 `project_effects` | 原版导入结果、当前库路径、仿真选项，以及选择执行的图档、Incident 和文档组结果。 |
| `export` | `output_path`，必须是已有目录中的新 `.txt` 路径。后台会话可选 `panel_decision` 为 `save` 或 `cancel` | `export_id` 和预约的目标，原版 Preferences 保存面板随后出现。 |
| `export_result` | `export_id` | 原版输出文件摘要、原版文件头和六库绑定核对结果。 |

## 目录换库与导入

`rebind` 的 `family` 为 `dest`、`depot`、`trains`、`courses`、`stations`、`timetable`，每种填一条。六份候选必须是所选目录内的实际文件。该目录同时出现多份同类库时，由请求选择精确路径。已有目录内的文件保持原址。桥核对当前控制器的未保存状态，并把现有库仍在内存中的对象和磁盘解档后的规范摘要进行比较。目录选定后调用原版六个 FileName setter 与 `OTController readAllFiles`，回读时用新库原版解档结果对照当前控制器。失败时尝试恢复原先绑定，并报告是否恢复。处于部分状态时先检查回执再决定是否重试。

`import` 可以加载同一工程原版格式的 `.txt` 或 `.run`，内容须列出当前会话原版已绑定的六个库名。需要换库时先执行 `rebind`，再导入对应配置。源文件包含的 `OutputPath` 应指向已存在的目录。桥使用 Preferences 和 Simulation 各自的原版读取器。Preferences 设置在当前会话生效。省略 `project_effects` 时只读入设置，基础设施及运行图声明留给调用方处理。调用方可在获准的独立原版配置中按原文次序明确批准其余效果：

```json
{
  "action": "import",
  "source_path": "D:/RailWork/ExportedPreferences.txt",
  "source_sha256": "<原版文本 SHA-256>",
  "project_effects": {
    "open_documents": [{"path": "D:/RailWork/Diagram.otsimcor", "sha256": "<文件 SHA-256>", "decision": "open"}],
    "incident_names": ["Track work"],
    "document_sets": [{
      "name": "Afternoon study",
      "documents": [{"path": "D:/RailWork/Station.opentrack", "sha256": "<文件 SHA-256>"}]
    }],
    "confirm_document_sets_profile_write": true
  }
}
```

三份清单须覆盖原文中对应的记录，每份都可为空。组内文件按原有顺序绑定。
`open_documents` 的默认决定是 `open`。它只打开同名冲突为空的新窗口。
精确相同路径已经打开时可用 `reuse`，由原窗口及当前文件 SHA-256 绑定并保留未保存修改。
异路径同名可明确 `skip`，保留原窗口。重复出现同一路径时可批准一行 `open`、其余行 `skip`。缺失文件可用 `decision: "skip"` 与 `sha256: null`，
并在读回再次确认仍缺失。若要打开同名的另一份文件，先经原版关闭当前窗口，再提交 `open`。
包含复用或跳过时，前两个读取器仍使用原文件。第三读取器使用临时锁定副本，其中仅省略已批准
不再重复打开的记录。其他开档、Incident 和组记录保留原文顺序，回执给出 `native_projection_sha256`。
原版第三读取器可能把文本保持打开直到会话结束。本次临时文件若不能立即清除，
回执的 `projection_cleanup` 为 `retained`，并给出确切临时目录与 Windows 错误码。
使用 `RuntimeBridgeSession` 时，会话退出并确认原进程结束后按原进程目录和 SHA-256 重试清理，
结果记在 `preference_projection_cleanup`。有同名组时，原版依次尝试 `组名-1`、`组名-2`，请在该项提供 `expected_result_name` 以批准最终名称。按精确名称解析当前原版 Incident 表。有 Incident 行时，原版先取消所有启用项，再启用列出的项目。没有 Incident 行时保留当前启用状态。源档、待开的文档和组成员在同一次处理过程中按 SHA-256 绑定。

`confirm_document_sets_profile_write: true` 会运行原版第三阶段 `OTController readPreferencesFromExportedPreferencesFile:`。该方法即使在原文组列表为空时也会向当前用户的 `OT_DocumentSetArray` 写入集合。若只需在同一会话打开图档和选择 Incident，把该字段设为 `false` 且将 `document_sets` 留空。桥按原文次序调用第三阶段所用的原版开档和 Incident 回调，回执分别标出第三读取器和会话回调是否执行。会话路径拒绝任何命名组记录。

回执的 `project_effects` 核对逐个图档的打开、复用或跳过结果、原有窗口、Incident 顺序和启用标志、原有组及新增菜单和持久记录。若回执为 `import_unverified`，先按当前会话和回执检查已经发生的操作。

## 原版导出与取消

`export` 回复后，在同一个原版进程的 Save 面板中选择预约的完整路径并保存。该动作使用原版 `OTPreferencesController exportPressed:`，由原版写出自己的页眉、工程概览、目录、仿真选项和已存在的集合记录。可以在原版窗口取消。对话框结束后调用 `export_result`。回执为 `exported` 且提供 SHA-256 时，表示原版文件、预期路径以及本次会话的六库同时核对成功。回执 `no_export_at_target` 表示指定位置没有文件，取消或另选路径均可能出现该结果。

原版目录菜单的后处理为 `loadSetFromDirPressed:`（0x57a07c）和 `loadSetFromDirOKPressed:`（0x57aa34）。它们会调用高层换库方法，先保存旧库并写入用户配置。本操作只通过原版名称设置器及读取器改变当前会话，避免跨会话持久化。原版权限检查保留。原版导入涉及 `OTPreferencesController`（0x578d80）与 `OTSimController`（0x6109bc）。原版导出写文件分支见 0x57b040。

Diamond 与 Reading 六库换入、原版配置导入、同一会话重导出和取消已实测。后台面板回执核对本次原版对话框的路径、响应和回调恢复。上一项导出得到终态回执后可预约下一项。会话路径已实测打开工作表、运行图和仿真网络，复用带未保存编辑的同路径工作表，并跳过异路径同名、重复和缺失记录。Incident 替换和保留均已回读，替换结果在原版导出文本中确认。

独立首选项域中，从原版 Preferences 导入按钮取消后无新增集合记录。确认导入后，原版写入一个命名组及两份工作表，独立域持久记录经冷启动保持一致，同次导出和新原版进程导出的成员顺序一致。六库路径和输出目录经原版回读。 [原版命名组导入及冷导出回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/prefs-native-sets-80-em0w2x1k/receipt.json)
