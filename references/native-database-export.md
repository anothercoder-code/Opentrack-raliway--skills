# 当前原版会话导出六库

`export_all_databases` 对应原版 OpenTrack 1.7 的 File → Export all Databases。需要已获授权、由白名单桥持有的原版编辑会话，且当前 Preferences 指向可读取的六份数据库。输出保持原版顺序、原生存档格式和 Preferences 中各自的文件名。

| 顺序 | `family` | 原版写出来源 |
|---:|---|---|
| 1 | `depot` | 复制 Preferences 当前指向的磁盘机车库。 |
| 2 | `trains` | 调原版车辆控制器保存当前内存中的编组列表。 |
| 3 | `courses` | 调原版车次控制器保存当前内存中的车次列表。 |
| 4 | `timetable` | 调原版时刻表控制器保存当前内存中的时刻表字典。 |
| 5 | `stations` | 调原版车站控制器保存当前内存中的站点字典。 |
| 6 | `dest` | 复制 Preferences 当前指向的磁盘 Dest。 |

## 检查和执行

1. 在同一个编辑会话调用 `export_all_databases`，参数为 `{"action":"inspect"}`。核对六项 `family`、`source_path` 与 `source_sha256`。四项会话序列化还返回 `live_archive_sha256` 和 `live_count`。任一来源无法绑定时，回执的 `complete` 为 `false`，对应项会指出是文件还是当前会话数据无法读取。
2. 调用 `{"action":"export","target_directory":"D:/RailWork/export-six-databases","databases":[...]}`。按上表原版顺序填写六项。每行传回 `family`、`source_path` 与 `source_sha256`。四项会话序列化还须传回 `live_archive_sha256`，并显式填写布尔字段 `allow_empty`。常规传 `false`。确认导出当前确为空的库时，对该项传 `true`，使用原版确认后的同一序列化路径。
3. 目标应为尚不存在、上一级目录已经可访问的本地目录。桥先核对六项来源、文件名冲突和授权的空库选项，再建立输出目录。实际写出前逐项复核本次会话的控制器、当前数据和输出路径。输出保留原始名称，已有文件会阻止写入。
4. 只有六项都为 `exported` 且回执 `complete: true` 时，才有整批输出证据。行回执给出 `output_path` 和 `output_sha256`。两项复制以磁盘输入摘要核对，四项会话导出以原版编码当前集合所得的字节摘要核对。某项失败后保留已产生的文件和已知摘要，后续条目标记 `skipped_after_failure`。重试时检查失败记录并指定新的目标目录。

原版顺序依据 `OTOutputController exportAllDatabases:`（0x53138c）。四项原版入口为 `exportTrainsToFile:`（0x6cbefc）、`exportCoursesToFile:`（0x45c8ac）、`exportTimetableToFile:`（0x684eb0）、`exportStationsToFile:`（0x665bf8）。

统一验收应选择已经在内存编辑且尚未保存的四库样本，以及可以分辨磁盘版的 Depot 与 Dest。导出后在新原版会话一起加载六库，核对编组引用车次、车次引用的时刻表和站码、Dest 交路引用，以及故意改动当前会话内容后旧绑定的拒绝、空库决定和文件名碰撞。当前候选待构建和原版验收，字节核对与六库回导分别记录。
