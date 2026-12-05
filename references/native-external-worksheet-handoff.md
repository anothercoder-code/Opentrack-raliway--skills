# 独立原版窗口的未保存工作表交接

适用于在受管白名单会话外已经打开的 Windows 原版 OpenTrack 1.7。可在现有窗口按原版菜单另存，或显式批准工具操作原版保存面板。工具核对窗口和落盘内容。使用前须有工作区原版完整许可声明。相关工具在同一 MCP 服务会话中调用。

## 交接操作

1. 在任务管理器确认原版 OpenTrack 的进程 ID，调用 `opentrack_inspect_external_worksheet_windows(pid)`。返回当前桌面中该进程可见顶级窗口的 `window_handle`、`thread_id`、`window_class`、`title`，以及进程创建时间、程序路径和磁盘可执行文件 SHA-256。人工确认哪一项是所需工作表窗口。
2. 调用 `opentrack_prepare_external_worksheet_handoff`。传入 `pid`、同一个 `window_handle`、逐字一致的 `expected_title`、`target_path` 和 `expected_graphics`。目标必须是 `OTProjects` 或 `OTAI/workspaces` 下的新 `.opentrack` 文件，父目录已存在，目标基名未出现在该进程的可见窗口标题里。
3. 在原版选中的同一图档窗口使用 **Document → Save As**，保存到工具回执中的 `target_absolute_path`。工作表保留打开。已命名工作表继续使用 Save As，避免改动磁盘原档。
4. 将 `handoff_id` 交给同一 MCP 服务会话的 `opentrack_verify_external_worksheet_handoff`。交接凭据有效 30 分钟。成功回执包含目标路径和 SHA-256、图元数、验证过的图元字段、有名基线是否保留，以及是否观察到同一个可见窗口。发现原版仍开着保存面板、标题未更新或文件还未写完时，先检查原版界面，再使用相同凭据重试。

### 可选的原版保存面板操作

准备交接凭据后，可用 `opentrack_execute_external_worksheet_handoff` 并传 `allow_native_gui=true`。
`action="open_save_as"` 只处理原版当前前台工作表上唯一、可用的 Win32 Document 或 File 菜单项。
若该原版菜单由自绘控件实现，可在原版界面正常打开保存面板，再用后一步。
用 `opentrack_inspect_external_worksheet_windows` 核对实际面板的 `window_handle` 和 `title` 后，
以 `action="submit_save_as"`、`dialog_handle` 和 `expected_dialog_title` 提交。
工具要求面板是同进程同线程、由已审工作表拥有的前台标准 Save As，核对文件名输入和保存按钮，
读回实际填写的完整路径后才提交。当前识别英文 `Save As` 以及窗口显示的 `另存为`、`另存新档`、`另存新檔`。
同一窗口或目标只登记一个活动凭据。提交前会重新检查目标是否存在。若原版之后弹出覆盖确认，
该工具不会处理确认。回执表示原版命令已排队，完成仍以相同凭据的图元与文件冷读为准。
[Win32 菜单命令](https://learn.microsoft.com/en-us/windows/desktop/menurc/about-menus) · [Win32 原版文件面板控件](https://learn.microsoft.com/en-us/windows/win32/dlgbox/open-and-save-as-dialog-boxes)

### 有名图档和无名图档

- 有名图档附上 `source` 对象，包含工作区内相对 `path` 和已核对的 `sha256`。预检要求标题中只有一个可见窗口匹配这个源基名，并且至少一个审定图元事实在当前磁盘基线中缺失或不同。保存后再次核对有名源文件哈希。
- 无名图档省略 `source`。当前仅接受标题以英文 `Untitled` 开始的已审核原版窗口。工作表文件必须包含原版图元。

每个 `expected_graphics` 条目有唯一的整数图元 ID `graphic_id` 和原版类名 `class_name`，可加以下审定值。一个图元只填写一个条目。

| 可选字段 | 审定值 |
| --- | --- |
| `position_xy` | 原版图面 X、Y，按归档 float32 坐标核对 |
| `edge_length_m` | 已审定 `OTEdgeModel` v3 的实长，单位米 |
| `edge_gradient_per_mille` | 同一轨段沿归档 End 1 到 End 2 的有向坡度，单位 ‰，按 float32 核对 |
| `edge_radius_m` | 同一轨段的归档曲线半径，单位米，按 float32 核对 |
| `standalone_label_text` | 已审定独立 `OTLabelModel` 的单段正文 |

图元新的 ID 和类名也可作为审定事实。坐标、轨段参数或文字适用于核对原来已存在的同一图元发生的编辑。

## 原版依据和证据边界

静态复核的原版 `OTController.fileSaveAs:`（0x43361c）调用 `doSave:asGModel:`（0x411578）。它以关闭跨文档连接器改名操作的参数进入 `doSave:asGModel:updateConnectors:`（0x411598），通过 `NSSavePanel` 取得用户路径，为当前图档设置文件名并调用正常保存。这个调用分支不会移除旧原址。`OTDocument.setFileName:`（0x49ca64）更新同一图档的窗口标题。核验结合实际可观察的标题、新文件与预先审定的图元值。

检查、准备与回读入口通过 Windows 查询窗口和进程并读取绑定的文件。执行入口只向已绑定的原版窗口和保存面板投递获准命令。可执行文件 SHA 针对原版磁盘文件。窗口标题是窗口归属和前后变化的佐证，活体工作表的原版对象、实际打开路径、dirty 标志和其余未声明图面变化均未从外部进程证明。通过 `OTDocument` v4 冷读后可使用目标路径和 SHA-256，在另一个已获授权的受管原版进程中独立冷开验收。受管启动器仍要求先由用户正常结束独立原版进程。本流程保存时保留独立进程原窗口。活体图面编辑仍由原版窗口承担。

状态为实现候选。当前完成原版调用点和存档读取的静态核对，尚待 Windows 原版有名、无名和失败场景分别验收。


## 同一原版窗口修改单段轨道参数

独立原版窗口使用本节流程。操作者在同一窗口的 Inspector 提交字段。
已受管的原版窗口可使用[单段轨道参数候选](native-live-worksheet.md#在已有未保存编辑的原窗口改轨段线形并出候选)
直接绑定其活体模型。

如果必须在首次保存前继续编辑，先用原版 **Tools → Inspector** 单选一段，
核对 Edge ID、方向端和米制单位，再提交 **Length**、**Gradient** 或 **Radius**。
首次另存前登记普通交接，`expected_graphics` 同时填写本次批准值和此前未保存编辑的
独立图元见证。回读核对这些明确列出的字段。

需要核对旧编辑所在的完整工作表对象图时，使用两次原版另存。

1. 调用准备工具，顶层 `target_path` 填新检查点文件。附加下方的 `edge_profile_edit`。
   `before` 与 `after` 填写同一组要编辑的字段，每个批准字段在存档精度下都须有变化。
   两个路径均须尚不存在且基名不同。有名工作表的 `expected_graphics` 需包含至少一个
   独立于本次批准字段的旧编辑，例如已有注记，或另一图元的位置改动。
2. 在已绑定窗口定位目标 Edge，保持当前视图，再用 **Document → Save As** 写检查点。
   用同一个 `handoff_id` 回读。之前的图元见证、轨段的两个有序方向端和初始值
   全部通过后，流程进入 `edit_edge_in_original_window`。
3. 留在同一窗口。按回执中的 Edge ID 单选一段，核对方向、单位和原版 Inspector 的当前值。
   按 `gui_edge_profile_input` 输入并提交批准的字段，再另存到 `final_target_absolute_path`。
   两次均可使用已有受控 Save As 操作，也可由操作者在原版手动打开面板。
4. 用原来的 `handoff_id` 再回读。`edge_profile_edit_verified` 核对同一原版窗口、
   有序方向端、检查点与有名原档 SHA-256、图元见证及完整工作表对象图。
   比较时仅将批准的轨段字段替换为最终冷读值。其他保存字段、图元或对象关系发生变化时，
   此项校验会失败。

```json
{
  "edge_profile_edit": {
    "graphic_id": 42,
    "before": {"length_m": 125, "gradient_per_mille": 2.5, "radius_m": 800, "equal_directional_speed_flag": false},
    "after": {"length_m": 137, "gradient_per_mille": -1.5, "radius_m": 600, "equal_directional_speed_flag": true},
    "target_path": "OTAI/workspaces/Example/Edited.opentrack"
  }
}
```

现有的单轨长请求仍可填写 `edge_length_edit` 的 `before_length_m` 与 `after_length_m`，
成功状态仍为 `edge_length_edit_verified`。每次选择一种编辑请求。

`equal_directional_speed_flag` 对应单段轨道 Inspector 的 **Same Speed**。可单独审核这一项，
也可与上面的线形字段合并。开启前要核对全部保存车种的两个方向限速已经相等。
若检查点仍有不等的限速行，两次另存流程停在预检。可在 `expected_graphics` 中用
`edge_equal_directional_speed_flag` 见证这个布尔值。有名原档仍需另一个字段或图元作为旧编辑见证。

同一 `edge_profile_edit` 可审核 `track_name` 和 `line_name`，用
`edge_track_name` 和 `edge_line_name` 见证原有编辑。明确的 JSON null 表示旧原生值为 nil，
空串表示原生空白字符串。经批准的新值用单行字符串，清空用空串。由操作者在同一原版
Inspector 提交修改。独立冷读核对两次另存的工作表，按原版编码器（0x004bd5e0）
审核两项字符串并比较其余图对象和引用。

同一 `edge_profile_edit` 还可选 `tunnel_type_raw`、`loop_type_raw`、
`dlink_type_raw` 和 `rack_rail`，并可用相应的 `edge_` 前缀字段见证原有编辑。
Tunnel 预设是 1–5，因子菜单标签按 `10000 + 10 × factor` 存储。0.5 至 6.0 以 0.1 递增，
7 至 50 以整数递增。Loop 和 Overlap/Slip 关为 1、开为 2。Rack Rail 为布尔值。
最终比对只投影经批准的归档值。Same Speed 和 Rack Rail 分别占 bit 0 和 bit 1，未批准的位保持。
两方向速度表和完整工作表对象图一起核对。交接记录来自同一窗口的两份原版归档，
实际勾选和提交由操作者在原版 Inspector 完成。

原版 `trackLength`（0x00501ff0）读取整数。`trackRadius`（0x00502028）与
`trackGradient`（0x00502060）读取浮点数。`changeTrack:`（0x005054ec）
将当前选区交给 `OTEdgeModel.updateModelFromInspector:`（0x004bc8d8）。
后者分别检查并设置三个可用字段。归档 `encodeWithCoder:`（0x004bd5e0）在
`iiffii` 字段组保存整数长度、float32 半径和 float32 坡度。坡度方向为 End 1
到 End 2，长度与半径用米，坡度用 ‰。原版 `OTInspector.nib` 的 **Same Speed**
接到 `changeTrackEqual:`（0x0050548c），设置有效位后调用 `changeTrack:`。轨段更新器
用 `allSpeed12EqualToSpeed21`（0x004bbae8）逐项比较两个方向，保存时该旗标写入
`OTEdgeModel` 字段组 11 的 bit 0，同一整数中的 bit 1 是齿轨。操作者在原版 AppKit
Inspector 核对并提交。工具使用已绑定 HWND 执行受审另存步骤，读取两个原版归档。

两次另存流程用于 `OTDocument` v4 中的 `OTEdgeModel` v3。本流程核对同一工作表。
跨工作表的引用更新走单独项目工作流。坡度、半径、同速旗标、组合输入和两个另存阶段
仍待原版统一验收。
