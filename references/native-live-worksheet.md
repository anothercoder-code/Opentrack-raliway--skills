# 在同一原版会话继续编辑工作表

启动已获完整原版授权的编辑型 `RuntimeBridgeSession` 后，在该进程的 GUI 中打开已有图档
或通过 File → New 创建工作表。编辑期间保持会话存活。启动器遇到独立运行的
`OpenTrack.exe` 会拒绝启动。外部进程中的未保存工作表目前无法由白名单桥接管。

## 绑定工作表

- **有名工作表**。向 `client.adopt_open_worksheet(path, disk_sha256)` 传入实际打开的绝对
  `.opentrack` 路径和已核对的磁盘 SHA-256。默认要求原版 dirty 状态为真。
- **无名工作表**。用 `client.close_live_document(action="list")` 读取原版窗口清单，选择
  `family="worksheet"`、路径为空的条目。将同一条目的 `window_number`、`title`、
  `dirty` 作为 `window_number`、`expected_title`、`expected_dirty` 传给
  `client.live_worksheet_session("adopt_untitled", ...)`。原版文档清单、窗口委托、空文件名及
  本地化 Untitled 窗口标题必须同时吻合。

两种绑定均返回 `doc_handle`。用 `client.snapshot_graph(handle)` 选取实际的图元 ID，
再调用白名单内的编辑动作。窗口关闭后句柄失效。若 GUI 改了图档路径或同一路径同时
匹配多个文档，需重新核对并绑定。

## 原址保存或首次命名保存

完成预定编辑后调用 `client.live_worksheet_session("inspect", doc_handle=handle)`。
回执中的 `live_sha256` 是原版 `NSArchiver` 对当下工作表对象编码的 SHA-256，
并附原版 dirty 状态与有名图档的 `source_sha256`。原版工作表存档含窗口和图面视图状态，
检查后应保持图元、窗口布局及视图位置稳定，或在变更后再次检查。
桥会恢复并核对快照编码时原版可能改动的打印设置。

当 `dirty=true` 且工作表至少有一个原版图元时，调用 `client.live_worksheet_session("save", ...)`。
必填 `doc_handle`、`expected_dirty=true`、`expected_live_sha256`，
并按工作表种类指定一个保存参数。

| 工作表 | 保存参数 | 原版结果 |
|---|---|---|
| 有名 | `source_sha256` | 保存到当前原文件，遵循原版 Preferences 中的备份选项 |
| 无名 | `target_path` | 给该窗口中的同一原版图档首次命名并保存。目标必须位于会话批准的输出目录内，是尚不存在的绝对 `.opentrack` 路径 |

保存调用 `OTDocument.save`，其原版归档入口是
`save:asGModel:` → `NSArchiver.archiveRootObject:toFile:`。原版许可、活体对象、
窗口、dirty 状态、活体 SHA 以及有名图档的磁盘 SHA 必须在保存前通过核对。
`status="saved"` 同时要求原版路径与句柄匹配、原版 dirty 已清、落盘文件的 SHA 与
重新归档的活体 SHA 相同。保留当前窗口，原句柄可继续使用。原址保存前后的路径分别见
`source_path` 和 `current_path`，磁盘哈希分别见 `source_sha256` 和 `saved_sha256`。

`save_unverified` 或 `saved_file_unverified` 时，应核对回执中的 `native_alert`、
当前路径、dirty 状态和目标文件，再决定是否重试。首次命名失败且目标文件确实不存在时，
尝试把同一窗口恢复至原来的无名状态。已有落盘产物会保留供核对。原版空工作表重新打开
可能触发 `NSRangeException`，首次命名保存因此要求至少一个图元。

## 另存审阅副本

已命名且有磁盘基线的工作表仍可使用
`client.checkpoint_open_worksheet(handle, before_path, disk_sha256)` 将当前内存图面发布到
不覆盖现存文件的新副本。可以在编辑前后各取一份，后续提交
`expected_live_sha256` 约束审阅期间的变动。该操作保留当前工作窗口和 dirty 状态。
需要关闭图档时可使用同会话的 `close_live_document` 并明确选择保存、放弃或取消。

原版 `OTDocument.encodeWithCoder:`（0x4abe9c）编码图面与版式。原版 Foundation.dll
的 `archiveRootObject:toFile:`（0x32046794）调用 `archivedDataWithRootObject:`，
再把同一份 NSData 原子写入文件。原版工作表归档未编码文件名及 dirty 标志。

有名脏图原址保存和无名图首次命名保存均已实现候选代码，分别以同一活体窗口完成保存、
由独立新原版进程冷启动重开以及失败回执为验收项。此阶段只作静态核对。

## 在已有未保存编辑的原窗口改轨段线形并出候选

已采用的有名工作表须在受管原版会话中保持打开、激活且 `dirty=true`。首次采用用
`adopt_open_worksheet`。读取 `snapshot_graph` 以核对唯一的原生 Edge ID、按原生
`end1_id`、`end2_id` 顺序排列的普通方向端和现有米数。用 `live_worksheet_session("inspect", ...)`
取得当前窗口号、活体归档 SHA-256 和原盘 SHA-256。检查后保持工作表和原版视图稳定。

```python
candidate = client.live_worksheet_session(
    "edit_edge_length_candidate",
    doc_handle=handle,
    window_number=inspected["window_number"],
    expected_dirty=True,
    expected_live_sha256=inspected["live_sha256"],
    source_sha256=inspected["source_sha256"],
    edge_id=42,
    expected_end_ids=[38, 4],
    before_length_m=125,
    after_length_m=137,
    target_path=r"D:\opentrack\OTAI\workspaces\Example\LengthCandidate.opentrack",
)
```

目标应位于会话批准范围内的现有目录，并且文件尚不存在。原版
`OTEdgeModel.setLength:`（0x004baf1c）修改模型中的米数。桥核对同一原版
窗口、画布、图元视图、轨段和两端，然后尝试写新值和归档。先将长度恢复为原值，
重取完整活体归档，检查先前未保存状态仍吻合。再保留新值，只有完整活体
归档与候选字节相同才报告 `edge_length_candidate_written`。

新文件是原版 NSArchiver 输出的审阅副本。它保持当前窗口的原文件绑定及 dirty 状态。
`current_path` 仍指向原档，`target_path` 指向候选，回执分别给出
`source_sha256`、修改前的 `live_sha256`、`live_sha256_after` 和
`candidate_sha256`。需把原窗口改名或清除 dirty 时，继续走常规原版保存流程。

旧值或工作表身份出现变化时拒绝写入。若候选检查失败，回执区分
`edge_length_candidate_not_written`、`edge_length_edit_rolled_back` 与
`edge_length_edit_unverified`。`candidate_published=true` 时先核对现存文件再决定其用途。
当前实现只检查这张工作表的模型和候选，原版冷开、GUI 显示及运营影响仍待统一验收。
独立原版窗口须走[外部工作表交接](native-external-worksheet-handoff.md)。

需要同时核对长度、坡度和半径时，使用 `edit_edge_profile_candidate`，保留上例的窗口、
散列、轨段、方向端和目标字段。用 `before_profile` 和 `after_profile` 两个对象
分别代替 `before_length_m` 和 `after_length_m`。每个对象须包含 `length_m`、
`gradient` 和 `radius_m`。坡度和半径取原版模型读回值，分别对应 `snapshot_graph`
的 `gradient` 和 `radius`。允许只修改对象中的部分字段，余下值须原样提供。
例如 `before_profile={"length_m": 125, "gradient": 0.0, "radius_m": 0.0}` 和
`after_profile={"length_m": 137, "gradient": -8.0, "radius_m": 1200.0}`。
两个 profile 还可同时带布尔字段 `equal_directional_speed_flag`，对应
`snapshot_graph` 的 `equal_speed`。启用时调用原版 `allSpeed12EqualToSpeed21`
核对两方向速度表，随后只写原版 Same Speed 标志。原速度行在整图回滚和候选归档检查中保持。
两个 profile 还可成对传入 `track_name` 和 `line_name`，每次可选其中一项或两项。
先用 `snapshot_graph(include_edge_name_presence=True)` 区分原生 nil 与空串。
`before_profile` 可用 JSON null 见证 nil，`after_profile` 用字符串，清空名称用空串。
每个值须为可无损转入原版 Windows 字符集的单行文本，最多 256 个 UTF-8 字节。
桥调用原版 `setTrackName:`／`setLineName:`，用完整活体回滚归档核对原属性和字符串归属，
另存候选再核散列。原版 Inspector 在轨道名和线路名字段取当前输入框的字符串
（0x00502520／0x00502558），原版轨段编码器（0x004bd5e0）按同一顺序写入两个字段。
同一对 profile 还可成对传入四个原版属性。先用
`snapshot_graph(include_edge_attributes=True)` 读取确切保存前值。原版参数取值如下。

| 字段 | 原版 Inspector 值 |
|---|---|
| `tunnel_type_raw` | 五种预设为 1–5。因子使用 `10000 + 10 × factor`，原版菜单有 0.5–6.0 的十分位和 7–50 的整数。 |
| `loop_type_raw` | Loop 关为 1，开为 2。 |
| `dlink_type_raw` | Overlap/Slip 关为 1，开为 2。 |
| `rack_rail` | Rack Rail 布尔状态。 |

前值允许见证实际原版旧标签。改变后的值须在对应菜单范围。
桥按原版 `OTEdgeModel.updateModelFromInspector:`（0x004bc8d8）写四个经版本绑定的原生字段，
再用原版 getter 核对。齿轨回滚保留原始字节。该快照选项也给出
`gradient_f32_bits` 和 `radius_f32_bits`，可以用
`struct.unpack("<f", struct.pack("<I", bits))[0]` 获取精确线形前值。
成功回执为 `edge_profile_candidate_written`，提供前后模型值和候选散列。
独立原版窗口可在同一 HWND 由操作者编辑这些轨段字段，分别用两次原版另存和独立冷读核对。
参见[外部工作表交接](native-external-worksheet-handoff.md#同一原版窗口修改单段轨道参数)。
原版界面与组合参数实跑仍待验收。

## 原版窗口定位

`client.locate_worksheet_graphics(handle, [31, 44])` 激活已绑定的原版窗口，
滚动到列表里的第一个图元，用原版 `markMultiple:andIdentificationNumberArray:`
标记这些具体 ID。传 `instrument_id=52` 时从原版测量模型取轨段，
以各轨段的原生端点为标记对象。传 `clear=True` 清除标记。
回执确认原版处理的图元 ID 和原图档 dirty 状态。
标记的可见像素、滚动落点和跨工作表同 ID 的对照留待原版验收。

## 按实际岔位设置整图默认位

编辑会话中用 `client.switch_defaults_from_actual(source_sha256, doc_handle=handle)`
读取整图的实际位、保存默认位、道岔两半端和两条岔腿。
同一请求加 `apply=True` 执行原版 `Set Switch Default Positions`，
按实际位修改默认位，可随后另存工作表。

对暂停仿真，用 `document_path` 绑定到该作业中实际加载的工作表文件，
读取同一仿真步的岔位和时间。再通过 `opentrack_publish_captured_switch_defaults`
把整图的岔位写入一个新的候选工作表。
