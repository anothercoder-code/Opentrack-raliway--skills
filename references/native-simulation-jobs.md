# 原版仿真任务和延误场景

`opentrack_simulation_control` 在 Windows 上用原版 OpenTrack 1.7 运行已保存的
工程。使用此前确认的[原版软件授权](software-authorization.md)。`job_directory` 是
资料根中的新目录，和原工程分开。工具从源 `.run` 读取六类目录、图档和可选运行图的
明确绑定。实际仿真使用逐场景重绑定后的副本。新建任务不改源工程、源输出和源实际时刻。

使用 `all` 或 `simulation-evidence` 工具配置，提交 UTF-8 JSON。

```json
{
  "action": "start",
  "project_directory": "OTAI/workspaces/ReadingP9Aligned_20261123",
  "run_file": "chain.run",
  "job_directory": "OTAI/workspaces/ReadingBatch",
  "scenarios": [0, 17],
  "expectations": {
    "courses": [
      {
        "course_id": "RDG09",
        "origin_station": "Twyford-side boundary",
        "terminal_station": "Tilehurst-side boundary",
        "distance_m": 4225,
        "required_stops": [
          {"station": "Reading Platform 9", "min_dwell_s": 120, "position_min_m": 1700, "position_max_m": 2025}
        ]
      }
    ]
  }
}
```

```powershell
python -X utf8 -B scripts/ot.py --root D:/opentrack --profile simulation-evidence call opentrack_simulation_control --args-file D:/opentrack/reading-job.json
```

用同一工具提交 `{"action":"status","job_directory":"OTAI/workspaces/ReadingBatch"}`。
查看任务及场景状态、实际运行进程结果和验收标记。用同样的目录和 `action:"stop"`
请求取消。后台进程只用它保留的句柄停止自己启动的原版进程。取消在轮询后生效。
若后台进程已经消失，`worker_lost` 保留最后记录状态，进程状态需要重新观察。

每个场景会创建 `runs/<场景号>/project` 和 `evidence`。任务保留源快照、
重绑定前后哈希、写回差异、原版日志和对应新输出。仿真副本会清空已保存的实际时刻，
并移除原版曾从其他图档存入 `.dest` 的无关索引。选定车次引用该索引时，任务会报告
缺少相关图档。任务关闭断点并打开逐车时刻、速度、距离、消息、占用、统计和仿真协议输出。
场景通过原版 `-scriptinit -runfile=...` 逐个执行，原有分布和故障选择被保留。
`completed` 表示原版进程完成，`native_simulation_verified` 还要求对应的逐车证据。
验收多轮后，`delay-summary.json` 按车次、计划站点事件和访问次序统计原版实际延误，
并列出通过及未通过验收的场景编号。
多场景的延误分位数、准点次数和区段占用汇总可用[原版随机批次统计](native-delay-batch.md)独立复核。

多个已准备的工程可用 `scripts/native_validation_queue.py --root <资料根> --queue <SHA-256 绑定清单>` 集中预检。
默认只在内存重演每案的原生输入。`--report` 可以保存工作目录、数据变化及预期输出。最终原版验收使用 `--execute`
和新的报告路径，沿原版运行任务逐案提交，每案保留独立输出和核验结果。

需要加载已导出的 OTD 进路排斥规则时，在同一 `start` 请求设置 `dispatching_rules`，填写规则清单
路径与 SHA-256。规则会按 `.run` 和工作表身份核对并复制到每个运行副本。 [原版 OTD 规则绑定](dispatching-rules-otd.md)

### 原版 Defined 延误

原版仿真窗口中的 **Defined** 选择保存为 `.run` 的 `Delay Scenario#-1#`。
`Mean Delay` 保存全局初始延误的默认秒数。逐车逐站的均值和命名分布名保存在
`TimetableFile` 绑定的原生 `.timetable`，常见路径为 `<工程>/OTData/<工程名>.timetable`。
Defined 使用同一份时刻表，无需单独的延误文件。

将以下 `defined_delay` 与原有 `source_project` 及保存参数一同提交给
`opentrack_edit_current_operating_plan`。工具把模式、全局值与逐站均值作为一批原生文件
更改另存，并回读各站次。`station_sign` 是要核对的原生站码。`index` 从零起算，
以保存时刻表的实际行定位，同一站重复访问可用各自索引填写。

```json
{
  "global_mean_delay_s": 15,
  "visits": [
    {"course_id": "RDG09", "index": 0, "station_sign": "EA", "delay_s": 60},
    {"course_id": "RDG09", "index": 1, "station_sign": "RDG", "delay_s": 35}
  ]
}
```

逐站均值按原版设置器的整秒口径写入。现有命名分布可用 `clear_distribution: true` 明确
移除后改成固定均值。只切换模式时可省略 `visits`，省略全局值时写入 0。也可用
`opentrack_edit_runfile_parameters` 单独写入 `Delay Scenario` 的文本值 `"-1"`，保留原时刻表。

原版从交路实际首站查找初始延误。车型启用专属初始延误时优先使用车型设置，其后才查
首站的命名分布或均值。无命名分布且首站均值为零时，原版查全局均值。中间站的均值用于站停延误，
加入计划发时或站停时长由原版车型设置决定。原版 Defined 能启用概率门控及命名分布，
因此固定均值的存档值只是输入，可用原版完程与时刻记录核对实际执行。

将候选 `.run` 和 `.timetable` 作为同一工程使用。`opentrack_preflight_simulation_prepare`
报告原版选择值、绑定时刻表、全局均值、非零均值行数及仍含命名分布的行数。
可以在正常运行请求选择 `"scenarios": [-1]`，也可以沿用 `.run` 中的 `-1`。
场景副本会保留 `.timetable` 中的逐站延误，并在未来运行时核验原版协议的 `Delay Scenario : -1`。
Reading P9 已完成 `.run` 与 `.timetable` 成对保存、回读、路径重绑定和静态运行预检。
Defined 专用原版动态验收仍待完成。

整秒发车间隔任务使用同一批处理入口的 `headway_sweep` 参数。每个计划间隔单独保存到
`runs/<计划间隔秒数>/project` 和 `evidence`，任务状态显示当前候选，全部继续使用原版零号延误场景。
同一交路沿用默认模式，不同交路使用 `comparison_mode="shared_fixed_block"` 并从图档验证共用闭塞区段。
用[原版追踪间隔核验](native-headway.md)复核完整范围和原始通行权证据。

`opentrack_edit_runfile_parameters` 可写入运行窗口、步长、延误场景和平均延误、
黏着、运行性能、断点和已验证记录格式的显示/输出及调度开关，也可写标签字号、
延误格式、移动闭塞通信和优化周期及安全距离。时间倍率使用原版标签，例如 `5:1` 或 `Best`。用
`opentrack_inspect_runfile_parameters` 查看 `editable_options`。选项编辑写入一个
新 `.run`，保留档案绑定及未选记录。存档可写与改动后实跑的证据分别记录。

## 多工程集中验收

`scripts/native_validation_queue.py` 读取一个 UTF-8 JSON 清单。外层用 `schema_version: 1` 和
`cases`。每个案例提供小写连字符 `id`、运行请求的相对路径 `request`、其 `request_sha256`
及一行 `focus`。运行请求沿用 `opentrack_simulation_control` 的 `action: "start"` 参数，
并完整绑定源工程各文件的 SHA-256。可以为案例声明 `required_files` 及 `manual_checks`。

```powershell
python -X utf8 -B scripts/native_validation_queue.py --root D:/RailWork --queue D:/RailWork/verification/queue.json --report D:/RailWork/verification/dry-run.json
```

默认干跑复用原版工作进程启动之前的工程检查，报告冻结输入、任务位置、预计输出和人工检查项。
可重复使用 `--case` 选择部分案例。进入原版集中验收阶段后，`--execute` 按队列顺序提交并等待
现有运行任务。这个模式须使用新的 `--report` 文件。需要原版界面操作的交互案例须在当前案例结束后再继续。

## 原版交互运行

启动请求加上 `"mode": "interactive"`，只运行一个场景。源 `.run` 需要配置一个严格
处在运行窗口内的 `Break Time`，或在启动请求提供
`"breakpoint": {"clock": "10:22:27", "day_offset": 0}`。显式断点只写入该任务的运行副本。
跨日时用断点的 `day_offset` 或原 `.run` 的 `Break Day Offset`。原版断点以整秒为单位。
交互任务打开原版
窗口，保留断点和模拟步长，在隔离副本启用多线程、当前时钟、列车及消息显示。
`timeout_s` 按真实时间计算，包含暂停期间。

在相应任务图档旁的原版 **Simulation** 面板操作。等消息窗口出现 `Pause of Simulation`，
确认对应的时间。点 **Step** 后读两次 `Current Time`，验证只前进一步；点 **Start** 续跑。
需要人工暂停时选择较慢的倍率，再在时钟推进期间点 **Pause**。读取最终时刻表及消息，
按同一任务的车次、距离、停站和终到验收。

第一份 Reading 原版任务从 10:21:30 单步到 10:21:31，再续跑至终点。第二份工程在
`5:1` 倍率下从 10:23:30 续跑，10:24:39 手动暂停，单步至 10:24:40，再恢复运行。
原版的站场动画在暂停点显示 RDG09、相邻轨段颜色和信号位置。原版面板也确认加载了
`XL` 标签和 `M:SS` 延误格式。 [厂商动画说明](https://www.opentrack.ch/mobile/opentrack_e/opentrack_e.html#simulation)

使用 `status` 查看所属任务及最终验收，实时操作从原版窗口进行。局部人工进路按下节操作。
独立远程控制接口和共享输出目录的多轮累计统计仍待验证。

### 原版信号停车断点

调用 `opentrack_simulation_control` 的 `start` 时，在常用工程、作业、`.run` 和
`source_sha256` 参数之外提供 `"mode": "interactive"` 及
`"pause_if_signal_stop_s": 30`。本例在原版判定列车因信号停车超过 30 秒后暂停，
检查发生在仿真步上。可另行提供显式 `breakpoint` 同时保留按时钟的断点。只给停车阈值时，
作业副本关闭按时钟的断点。此模式使用已构建的白名单运行时桥，作业放在
`OTAI/workspaces` 下，每次一个场景。

固定闭塞及移动闭塞的原版计算都使用此阈值。作业以原版 GUI 模式启动，并在第一步前调用
原版控件设定阈值。原版脚本模式超过阈值时会结束运行，所以这个断点模式与现有脚本
`dispatching_rules` 启动选项不可组合。冻结的工程输入与普通作业一样绑定哈希。

通过 `status` 查看 `signal_stop_breakpoint`。其中记录读回的阈值、观察到的暂停时刻及当前原版
状态。若要续跑，在原版 **Simulation** 面板调整或清除 **Pause if Sig. Stop [s] >** 后点 **Start**。
冻结输入、原版输出和暂停现场的车次、信号及原版时钟可用于核对暂停原因。

### 原版输出采样、单位与占用统计

在 `opentrack_simulation_control` 的交互启动请求中加入 `native_output`，
使用已构建的白名单运行时桥。以下是该字段的内容。

```json
{
  "sampling": "changes_only",
  "units": "uk_imperial",
  "occupation": {
    "slot": {
      "start": {"clock": "23:55", "day_offset": 0},
      "end": {"clock": "00:10", "day_offset": 1}
    },
    "thresholds": {"low": 20, "medium": 50, "high": 80},
    "display": "occupation_percent_in_slot"
  }
}
```

`sampling` 支持 `continuous` 逐步采样及 `changes_only` 仅变化时采样。
`units` 支持 `metric`、`uk_imperial` 和 `us`。各字段均可省略。
`occupation.display` 支持 `none`、`average_train_count`、`maximum_train_count`、
`average_occupation_percent`、`maximum_occupation_percent`、`train_count_in_slot`
及 `occupation_percent_in_slot`。后两个选项需要 `slot`。起止按原版整分钟填写，
结束必须晚于开始。分析窗口所用的高、中、低阈值按显示指标计量。

这一路径在第一步前应用并读回原版 Output 面板设置。若提供占用时段，按
[原版占用组](native-occupation-groups.md) 确认至少有监视组可生成统计。
作业完成时将同次 `OT_OccStatistics.txt` 的时段标题与原版应用回执核对并记录哈希。
`status` 返回 `native_output_settings` 中的请求、原版读回值及统计文件凭据。
原版结果保留所选单位，已纳入单位换算的验收读数仍按标准单位报告。

### 准备成对试验与灯色观察

`opentrack_prepare_native_experiment` 在 `ai`、`simulation-evidence` 和 `all` 配置下
接收源工程目录、`.run` 名称、新任务目录、预期车次和试验参数。它只读冻结源输入，
返回 `cases[].request`、`evidence_checks` 和 `plan_sha256`。把完整返回对象放到
`opentrack_read_native_experiment_progress` 的 `prepared` 中，可核对任务请求、当前状态、
缺少的原版回执和下一条可提交的请求。Defined 与 OTD 的两组输入齐备后会调用对应回读器。
后续实跑时，把 `next_job.arguments` 交给 `simulation-evidence` 的
`opentrack_simulation_control`。进度入口只读取证据，也可用于定位失败或超时。

```json
{
  "project_directory": "OTAI/workspaces/MyDefinedCandidate",
  "run_file": "project.run",
  "job_directory": "OTAI/workspaces/MyDefinedComparison",
  "courses": [
    {"course_id": "RDG09", "origin_station": "Origin", "terminal_station": "Terminal", "distance_m": 4225}
  ],
  "experiment": {"kind": "defined_delay"}
}
```

- `defined_delay` 生成同一封存工程的 `[0, -1]` 批任务，并返回 Defined 输入预检。
  完程后交给 `opentrack_compare_native_defined_delay`。它对照两场的封存输入和 Preferences，
  按车次、站点、事件、访问次序和计划时刻对齐原版实绩，列出 Defined 相对基准的逐事件时差
  及无法对齐的记录。
- `otd_toggle` 接收 `dispatching_rules` 的相对 `path` 与 `sha256`，以及两份进路见证
  `target`、`holder`。见证填写 `course_id`，在 `route` 内填写 `document`、
  `start_end_id`、`route_name` 和 `array_id`。两个任务都固定场景 `0`，只有启用组
  附规则；结果附上 [OTD 比较器](native-otd-reservation-effect.md) 的完整参数。
- `signal_observation` 接收 `signals` 数组，每项给出 `document` 与原生 `model_id`。
  `expected_family` 默认为 `main`，独立预告信号选 `distant`。
  `checkpoints` 数组用 `label`、仿真绝对秒 `event_s` 和可选 `lead_s` 定位观察。
  例如 `37347.66` 会准备 `10:22:27` 的原版断点；到断点后按原版 Step 观察，
  以当前时钟和两架实际灯头为证据。输入的事件秒数和静态信号字段只用于定位。

## 按原版证据验收几何与行车

这些入口在 `ai` 和 `all` 配置下可用。准备结果与验收回读的参数可分别保存，便于按同样
哈希重放。原版操作和证据回读留在实际验收阶段。

| 功能 | 入口与参数 | 验收依据 |
|---|---|---|
| 原版 Inspector 修改轨段坡度并保存 | `opentrack_prepare_native_track_property_save` 传入完整已哈希 `source_project`、新 `target_directory`、有序轨段身份 `track`（工作表、Edge ID、End 1/2 ID）和 `new_gradient_per_mille`。默认预览。 | 用原版 Inspector 核对轨段与方向、修改坡度、保存副本并冷重开。将后档 SHA 补进 `opentrack_compare_native_track_property_save`。回读核对坡度、前后文件、进路引用及防护字段。Inspector 与冷重开的观察由验收者记录。 |
| 菱形交叉优先级 | `opentrack_prepare_native_diamond_priority` 传入同刻发车的两趟车、源输入哈希、工作表与已选占用监视组，以及独立的新候选和任务目录。默认预览，生成同刻、反转 Course 存档顺序、A 提前、B 提前四组候选。 | `opentrack_compare_native_diamond_priority` 核对四份封存原版输出的先行车、实际发车、获权、物理占用和释放。反转存档顺序的实验只说明这组条件下是否改变结果。 |
| 中间站台停发 | `opentrack_prepare_native_platform_journey` 传入已编组并排定时刻的候选，逐列车选 `visit_index`、最低停时、发车容差及可选占用监视组。 | `opentrack_verify_native_platform_journey` 核对停靠股道、目标里程、零速、最低停时、计划发车时差、恢复运行和下游终到。选定监视组时还核对出清与解锁。 |
| 咽喉反向与其他股道 | `opentrack_prepare_native_directed_passage` 接收已写入候选的 Course 及精确 `document/edge_id/entry_end_id/exit_end_id`，从交路解析真实方向和里程。 | `opentrack_verify_native_directed_passage` 用同一封存输入的原版 `.st1` 核对逐段通过，逐项标识缺少轨迹见证的走法。 |
| 信号附近速度 | 用交互断点记录灯面。用 `opentrack_read_native_signal_speed` 选择同一 Course 方向上的 Signal11 及相对信号位置的里程窗口。 | 读取相同时钟的 `.st1` 与 `.vt`，报告与阈值比较的实测速率。灯色和速度变化成因仍需各自证据。 |
| 扰动传播 | `opentrack_compare_native_disturbance_propagation` 接收只切换一条确定性 Incident 的两份原版回执、见证车、完整车次名单和车站。 | 报告逐列车逐站的到发差、同窗通过量差，并在扰动效应与事件对齐证据充分时计算观测恢复时间。 |
| 物理折返 | `opentrack_prepare_native_turnround_trials` 接收已绑定的折返工程、按顺序的 Course、每次折返的进路身份与占用监视组。可以提供同一计划的无联结对照。 | `opentrack_verify_prepared_native_turnround_trials` 重核两组输入哈希及唯一的 Connection6 差异，再交给原版折返证据读取器。 |
| 站台联挂 | `opentrack_prepare_native_platform_join_trial` 选择已配置联挂的工程、接收车与供车、站点标识和准确站台 End，生成所需启动及证据参数与哈希。 | `opentrack_verify_native_platform_join` 回读同向同股道的原版联挂。 |
| 跨图档调车 | 用 `opentrack_rebind_multi_boundary_shunting_project` 准备明确的多边界调车交路，选定原版占用监视组。 | 把冻结运行、完整路径顺序、局部 Shunting Path 和至少两处有向边界交给 `opentrack_verify_native_segmented_shunting`，核对占用、终到前释放和可选的限速采样。 |

比较源工程和候选的引用时，用 `opentrack_audit_project_references` 提供各自完整文件清单与
SHA-256。可逐页查看方向 End、Edge、Route、Path、Itinerary、站台所属 StationModel、
Course 和时刻表引用的改动。RailML 2.2 往返完成后，用 `opentrack_compare_railml_roundtrip`
读取导入前与再导出两组 XML，逐字段检查股道、站台边、XML 进路、列车和站次。发生 ID 重编时
填写显式映射 `after_id_to_before_id`。

### 同站双股道编组

用 `opentrack_generate_existing_network_operating_plan` 的 `composition_events` 提交同站的两组
联挂或两组解编，四趟车的 Course ID 各自独立。另填 `double_track_formation`，其中
`kind` 为 `join` 或 `split`，`tracks` 每项填写 `main_course`、`station_end`
（工作表与有向 End ID）、`stop_edge_id` 和 `track_id`。生成过程核对两组停车覆盖的实轨与
安全单元，并在新候选中开启原版信号位置输出。

联挂时，用 `opentrack_prepare_native_double_track_join` 绑定两组接收车、供车和精确站台端点。
在同一次封存运行中，`opentrack_verify_native_double_track_join` 按股道读取接触位置、联挂消息、
接收车继续运行和下游终到。每组车在各自的股道上完成联挂。

解编时，在两个 `composition_events` 中分别给出 `reverse_split`。使用
`opentrack_prepare_native_double_track_split` 绑定四个固定闭塞车次的独立候选、两条有向股道、
母车停车端、子车反向出生端及各自前后轨段的占用监视组。准备入口默认预览。统一验收时，
`opentrack_verify_native_double_track_split` 从封存原版输出核对两组停车、子车激活、前后区段
占用、子车反向开出与四趟车的终到。两组可以在不同时间解编。原版后部占用监视有可能在
子车激活后继续记录母车，直到母车向前开出。分别记录子车后部占用开始、母车后部释放及两者的
记录重叠时间。仅在两者的释放和接管时钟相符时认定即时独占移交。

将咽喉接到既有工作表时，`opentrack_build_native_throat` 的可选 `attachments` 逐项指定
`existing_free_end_id`、`expected_related_end_id`、`expected_approach_edge_id`、
`template_vertex`、`template_half`、`length_m` 和 `speed_kmh`。
只接同一工作表中有一条准确接近轨、未被既有进路使用且无信号、站台或检测对象的自由端。
原版另存后核对连接轨及既有站台、信号、轨段和运行引用。目标工作表的进路搜索、运行工程绑定
和第二个站场的复验需各自建立。

独立咽喉图档用 `opentrack_attach_cross_worksheet_throat` 接入所选运行工程，详见
[跨图档咽喉与在用端点改接](saved-geometry-editing.md#跨图档咽喉与在用端点改接)。

### 使用原版运行固定、移动闭塞或 CBTC 案例

通过 `opentrack_edit_current_operating_plan` 对跟踪同一交路的车次执行 `update_course`，
在 `fields.spacing_mode` 分别写入 `discrete`、`moving` 或 `moving_cbtc`。
用 `opentrack_edit_runfile_parameters` 另存通信周期、优化周期和安全余量。比较各次运行时保持
轨网拓扑、列车、时刻表和环境参数一致，逐项改变设置，并在原版窗口内选定有跟驰的时窗。
用[同径路参考距离验收](native-run-evaluation.md#验收同径路两列车的参考距离间隔)核对两车轨迹与终到。

## 为暂停中的列车手动预留进路

使用 `mode: interactive`，在列车进站停稳后、其下一条进路预留前设置断点。读取原版当前
时钟、车次标签和对应主信号。右键该车次标签，选 **Set Dispatching Manual**。再次打开
相同车次的菜单，应显示 **Set Dispatching Automatic** 以及 **Reserve Route**。先确认车次、
出站主信号和当前进路目录中的准确名称，再从 **Reserve Route** 的子菜单选定该进路。
选择后检查原版信号和轨段显示，然后使用 **Start** 恢复运行。原版可能在授予进路时推进一个
模拟步长。重复打开菜单并选择 **Set Dispatching Automatic** 可把列车交回原版自动调度。

Reading 验收中，RDG09 在 10:25:02 被 `S:RDG:8` 拦停。10:26:34 在原版窗口为该车
选择 `R:RDG-WB`，原版预留文件以 10:26:34 记录从 2.025 km 至 4.225 km 的区间，
出站信号显示绿灯。原版在 10:26:35 记录发车，10:28:50 终到。该工作流使用原版车次菜单，
不需要启动 OTD 网络服务。

## 将本次原版实际时刻回写为计划

在已授权的 `opentrack_simulation_control` 启动请求中选择
`mode: "interactive"`，再提交
`adjust_planned_from_actual: {"course_id": "G1001"}`。
需要整表时明确提交 `{"all_courses": true}`。由同一次原版运行结束后执行。
运行前冻结并清空候选输入的旧实际时刻。运行结束且当次协议已落盘后，
白名单桥读取原版 `OTTimetable.isActualDataValid`，按原界面的先到后发顺序
调用原版计划时间 setter、间隔族传播回调和变更通知。缺到站或发车的原版
时间哨兵交给原版处理。间隔参考联动沿用同一原版窗口的当前设置。

原版许可允许保存时，将 `AdjustedPlanned.timetable` 写到该候选仿真的
`output` 目录，保持输入时刻表文件。作业状态返回
`timetable_adjustment`，包含原版 PID、仿真时间、处理的有效实际行数、
输入输出 SHA-256，以及冷读的计划到发变更清单和实际时刻。
没有有效实际行、运行途中、文件内容变化或其他字段冷读不一致时，作业失败并保留诊断。
该入口使用单次原版候选会话，调整后的文件需要重新作为下一次运行输入并验收。
重新加载时，预检接受原版首站缺到和终站缺发的 `HH:MM:SS`。用同一行的有效发车或到达时刻核对运行窗口和站序，保留存档中的占位符。

## 运行中调整原版播放倍率

在当前 `RuntimeBridgeSession(gui_run=True)` 处于运行或暂停状态时，
`client.simulation_time_ratio()` 无参数读取原版选择项。
`client.simulation_time_ratio(60)` 切换到 60:1。
可用原版菜单标签为 0（Best）、1、2、5、10、20、30、60、120、300、600。
仅在标签变化时调用 `OTSimController.timeRatioFactorChanged:`，
由原版处理事件循环的唤醒。回执含原版前后标签、实际倍率、运行状态和两次时钟。
实际墙钟变化、暂停／单步行为及事件顺序待原版验收。

## 原版逐车驾驶

在已经开始并暂停的原版 GUI 仿真中，用
`client.drive_sim_course("G1001", "read")` 查询实际与请求速度、牵引状态和仿真时刻。
指定 `accelerate`、`hold`、`brake`、`stop` 或 `full` 执行原版逐车驾驶面板的确切按钮。
`client.drive_sim_course("G1001", "set", target_speed_kmh=60)` 使用同一原版速度入口。
`full` 清除手动速度约束，原版以 3600 km/h 记录该状态。
可传回上次的 `request_bits` 作为 `expected_request_bits`，拒绝在原版已改变请求后执行。

动作选中精确车次，要求实际头部位置及原版可操作列车状态。读取结果必须仍在同一个
仿真步，且外部调度模式未随驾驶请求改变。在后续单步或续跑中另取实际速度和运行日志，
核对命令的牵引、制动和停止效果。

## 同次原版运行的时刻表显示

白名单桥持有的原版 GUI 仿真暂停或结束后，
`client.native_timetable_display("G1001", actuals=True, delay_colors=True, track_id=True, delta_load=True)`
按确切车次打开时刻表，用原版回调控制实际到发列、延误分色、站台和载重列。
省略的显示参数沿用原版面板当下的值。回执包含原版开关、四列的实际宽度和同一
仿真时刻的计划、实际到发与实际有效位。无效实际值和原版缺失时刻显示为空。
可指定新建的 `.tiff` `render_path`，在原版会话内渲染绑定的时刻表面板，并回读图像散列。原版集中验收已将跨午夜的缺到／发、站台、载重、黄色小幅晚点和绿色提前到达与同次 `OT_TimetableStatistics.txt` 核对，见验收台账 #45。
