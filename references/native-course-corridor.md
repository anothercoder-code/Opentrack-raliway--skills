# 从原版已选车次或交路创建运行图

在白名单桥拥有的原版编辑会话打开工程。打开 Course 或 Itinerary Inspector，
让表格可见且只选一行。用 `native_course_corridor(action="inspect", origin=...)` 绑定
原版当前选区。`origin="course"` 取第一优先交路，`origin="itinerary"` 直接取已选交路。
后台可先用 `native_itinerary_documents("select", ...)` 绑定并解析原版交路。对车次调用
`native_course_corridor("select_course", origin="course", ...)`，在同一工程和目录清单中给出
`expected_course_id` 和 `expected_itinerary_name`。原版 Courses 面板将选中唯一车次，
桥回读该车次的第一优先交路与站序。手工选行仍可直接 `inspect`。

| 字段 | 要求 |
|---|---|
| `documents` | 当前原版工程的全部工作表，每项为 `{doc_handle, sha256}`。 |
| `catalogs` | 四库的 `{family, path, sha256}` 清单。`family` 为 `courses`、`timetable`、`stations` 或 `dest`。路径须与原版活动配置一致。 |
| `expected_course_id` | `start` 在 `origin="course"` 时填写，须与预览的实际 Course ID 一致。 |
| `expected_itinerary_name`、`expected_station_signs` | `start` 提交 `inspect` 的原版交路及完整有序站码，不省略回环。 |
| `native_save_path` | `start` 绑定本次的新 `.otsimcor` 路径。 |
| `panel_decision` | `start` 可用 `save` 或 `cancel` 响应本次原版面板。省略时由操作员在原版面板响应。 |
| `job_id` | `status` 使用 `start` 的准确任务号。等待原版面板期间可查询。 |

`station_signs` 是原版为交路推导的完整站序。`expected_axis` 按原版规则在首个
重复站之前截断。原版仍会检查邻站连通，重新读取工作表拓扑并确定能否创建。`inspect` 可返回空站序，
开始时截断后的轴至少须有两站。`selected_row` 从零计数。
原版保存成功时，`native_corridor_saved` 回读新窗口、原版归档轴
`station_axis`、输出散列和 `native_archive_readback`。未产生运行图时，
`no_corridor_created` 同时涵盖原版取消和原版未创建，不能仅按这个状态归因。
显式 `cancel` 由原版面板确认且回读窗口及路径均未新增时，返回 `native_corridor_cancelled`。
选择了另一保存路径时，回执不会认定指定目标已完成。

原版 Course 按钮 `0x004609d4`、Itinerary 按钮 `0x0048bd78` 到同一原版
站选择处理 `0x0068a1fc`。运行图浏览器 `0x004397dc` 更新拓扑并调用
`OTTController.createCorridor:`（`0x006702ec`），由原版 Save Panel 和
`NSArchiver` 落盘。原版实测覆盖车次首选交路、正向跨图交路、反向取消、一站前缀拒绝、回环截断及保存档独立冷读。证据见验收台账 #104。
