# 原版 Treno 和 trafIT 车次交换

白名单桥操作已授权、空闲的 OpenTrack 1.7 原版编辑会话。Treno 和 trafIT 均有原版车次 XML 导出及导入候选。

## Treno 车次导出

`native_treno_courses` 绑定当前内存中的车次库和时刻表，再用原版 Treno 车次写入器输出单独的 `<courses>` 文档。先调用 `inspect`，回执包含两个同会话库的路径、磁盘哈希和原版活体归档哈希。

```json
{
  "action": "export",
  "output_path": "D:/RailWork/Exchange/TrenoCourses.xml",
  "courses_sha256": "<磁盘车次库 SHA-256>",
  "courses_live_archive_sha256": "<活体车次库 SHA-256>",
  "timetable_sha256": "<磁盘时刻表 SHA-256>",
  "timetable_live_archive_sha256": "<活体时刻表 SHA-256>"
}
```

导出正文使用原版 `OTOutputController.addCourseDataTrenoToFileName:`（0x53203c）。字段包括车次 ID、描述、备注、类型、编组、速度类型、入网速度、准点及延误性能百分比、进路预留字符串、可选的首站延误分布，以及按原版 1 起算的 Itinerary 优先级。原版菜单 `exportCourseTreno:`（0x53dee4）使用相同正文和 `treno.dtd` 声明。

`opentrack_inspect_treno_courses` 可独立按文件 SHA-256 冷读 Treno Course 节。输入为 `{"xml":{"path":"…","sha256":"…"},"offset":0,"limit":50}`。回执列出全部课程字段和 Itinerary 顺序。组合 Treno 文件的其他节会按名称列出。延误分布库可使用 `opentrack_exchange_treno_distributions`。

## trafIT 车次导出

`native_trafit_courses_export(action="inspect")` 读取同一原版会话中车次库与时刻表的路径、磁盘 SHA-256 和活体归档 SHA-256。调用 `action="start"` 时提交这两个库的四个哈希，并指定一个尚不存在的绝对 `target_path`，扩展名为 `.xml`。

1. 记录开始回执中的 `job_id` 和 `native_save_path`。在原版保存窗口输入完整的 `native_save_path`，该路径位于本次作业独有的暂存目录。
2. 调用 `native_trafit_courses_export(action="status", job_id=...)`。桥按本次暂存文件核对原版 `<trafIT>`、`trafit.dtd`、有序车次和 Itinerary 及未变化的源库。在原路径仍可发布时，将同一文件移至批准的 `target_path`。
3. 回执为 `exported` 后，可调用 `opentrack_inspect_treno_courses` 并传 `exchange_format="trafit"` 和 `xml={"path":"…","sha256":"…"}`，独立读回字段和排序。原版 trafIT 车次表含车次、编组、性能及进路预留相关字段。它的导出格式不含启动分布。

原版入口 `OTOutputController.exportCourseTrafit:`（0x53e5e0）直接调 Windows 原版保存窗口，随后用其实例返回的文件名写车次表。当前桥的回执根据唯一暂存文件及读回生成，未读取这次保存窗口实例的 `filename`。取消或选择别处时，只要本次暂存路径没有文件，回执为 `no_export_at_native_save_path`。桥仅发布本次批准的目标。

## Treno 和 trafIT 车次导入

`native_treno_course_import` 支持原版导出排版的 `<treno>` 或 `<trafIT>` XML，正文为一个车次节，单次 1 至 256 条车次。原版课程 ID 和 Itinerary 名须能在本机原版字符集无损往返。目标为会话批准域内尚不存在的 `.courses` 文件。使用只含新增 ID 的车次文件。车次库、时刻表里已有的同名 ID，启动分布及其它 XML 节会在调用原版前被拒绝。

1. 在原版绑定已保存、无未保存编辑的车次库和时刻表。调用 `native_treno_courses(action="inspect")`，记录两个库的磁盘和活体 SHA-256。
2. 调用 `native_treno_course_import(action="start", ...)`，提交这四个库哈希、XML 的绝对 `source_path` 和 `source_sha256`，以及候选的绝对 `target_path`。
3. 检查原版提示 `Remove all existing Courses in Database?`。选择 **No** 保留现有车次。原版 **Yes** 会清空当前内存车次，桥复核基线时会拒绝发布候选。原配置磁盘库在操作期间有只读锁。
4. 用 `native_treno_course_import(action="status", job_id=...)` 查询。只有原版内存库满足新增 ID、Itinerary 顺序和既有对象核对，且原版候选文件与最新活体归档 SHA-256 一致时，才返回 `imported_and_saved`。

原版 Treno 菜单（0x469c78）与 trafIT 菜单（0x469e2c）使用同一 `OTXmlParser` 配置以及 `OTCourseController` 的元素回调。trafIT 原版车次导出器（0x53e5e0）用 `<trafIT>` 根和 `trafit.dtd` 声明，车次属性与无启动分布的 Treno 车次相同。导入先审核并复制允许的 XML，删除外部 DTD 声明，再调用 stock `importCourseAndDistributionTrenoFromFileName:`（0x469b54）进入该解析器。由原版显示、处理保留或清空的确认。trafIT 菜单末尾的原库自动写入由专门的候选库保存工作流代替，使用原版 `exportCoursesToFile:`（0x45c8ac）写出新的候选文件。

`opentrack_verify_treno_course_import` 独立冷读原版输出。给它 `xml`、`baseline_courses`、`candidate_courses` 三组 `{"path":"…","sha256":"…"}`，核对两种 XML 的预期车次、已有车次、无关的车次库数据、顺序和原版性能取整。此冷读遵循后端文件大小上限。原版候选写出和 Python 独立读回分别取证。

普通车次导入可以显式传 `confirmation="keep_existing"`。桥仅在已绑定的原版确认调用点选择 No，保留现有车次。默认由操作者响应原版确认框。
两种格式均已复验错误散列、重名拒绝、转义文字、两个新增车次及四条有序交路。原版候选独立重开后重新导出，原目录保持一致。对照见验收台账第 14 项。

## 同一次原版导入车次和延误分布

原版 `OTCourseController.importCourseAndDistributionTrenoFromFileName:`（`0x469b54`）用同一个 `OTXmlParser` 读取两个节。`xmlEndElement:`（`0x46e554`）把命名分布复制到活体 `OTCourseList.distributionArray`，并把车次的 `startDistribution` 交给 `OTTimetableController.setFirstDistributionName:forCourseID:`（`0x68a99c`）。该 setter 只更新既存的 `<CourseID>#0` 时刻记录，缺行时原版保持原样。因此组合操作要求被引用的首记录已存在，原分布名为空。本工作流以隔离会话中的已审候选库为输入。

1. 准备按 SHA-256 审定的原版 Treno UTF-8 XML，包含一组 `courses` 和一组 `distributions`。车次 ID 和命名分布均须为新增。分布可为空或暂未用于发车。存在 `startDistribution` 时须指向同文件中的分布。省略该属性时，可以没有同名 `#0`，也可以保留分布名为空字符串的既有 `#0`。已有非空或未初始化的分布字段会被拒绝。分布支持原版 `negative exponential`／`piecewise linear`，每组保留有序的 `from`、`to`、`percentage` 步。
2. 在已绑定并记录 Courses 和 Timetable 的磁盘及活体 SHA-256 后，向 `native_treno_course_import` 提交 `action="start_combined"`、`source_path`、`source_sha256`、`courses_sha256`、`courses_live_archive_sha256`、`timetable_sha256`、`timetable_live_archive_sha256` 和 `target_directory`。目标必须是有现存父目录的新目录。可在原版确认框选择保留，也可显式传 `confirmation="keep_existing"` 由桥在同一原版确认调用点选择 No。
3. 查询同一操作的 `action="status"` 和 `job_id`。原版解析完后，桥核对新增车次和顺序、活体分布的名称和函数、各步值、原有车次对象，以及原版首时刻 getter 返回的绑定。随后分别通过 `exportCoursesToFile:`、`exportTimetableToFile:` 写出归档。两份文件都与本次对应活体归档摘要一致后，同盘目录换名为目标目录。成功状态为 `imported_and_saved_pair`，目录内为 `Candidate.courses` 和 `Candidate.timetable`。回执含两份文件的路径和 SHA-256。
4. 将原 XML、两份基线和两份候选的路径与 SHA-256 交给 `opentrack_verify_treno_course_distribution_import`。它独立核对新车次字段和有序交路、新分布的函数及步骤、首记录的分布名和未选库记录。完成这一步才能确认文件的组合内容。原版运行回执和静态文件读回须同时保留。

组合入口已通过增量 Treno 原版导入、成对发布、逐字段冷读和独立原版进程重开重导。夹具核对新增两个车次、两个分布和一个首站绑定，保留既有车次与分布。相同计划的原版仿真中，首站绑定分布后比无绑定晚发 10 秒。对照见验收台账第 14 项。
