# 原版工作表选区 EPS / TIFF

`export_native_worksheet_selection` 在已拥有的 OpenTrack 编辑会话中导出当前选区。请先在要导出的原版工作表中选好图元，并取得该工作表的 `doc_handle`、当前 `expected_dirty` 和有序的 `expected_selection_ids`。填写 `format` 为 `eps` 或 `tiff`，把 `target_path` 指向现存本地目录下尚不存在的同扩展名文件。请求中的工作表须为原版活动画布，空选区会拒绝。

成功回执包括工作表句柄及代次、实际所选图元 ID、原版选区矩形 `bounds`（左下横坐标、纵坐标、宽、高）、输出路径、字节数与 SHA-256。导出前后核对工作表、选区、图元和视图数量，以及保存状态和拓扑脏状态。

原版 `OTDocView.dataForSelectedEPS` 和 `dataForSelectedTIFF` 按所选图元的外接矩形裁图。裁图保留画布在该矩形内的原版显示，因此相交的其他未选图元也可能显示。TIFF 接受每轴最多 8192 个画布单位、总面积最多 32 Mi 画布单位平方的矩形。输出字节上限为 64 MiB，两种格式都会核对文件头再发布。

## 原版剪贴板

`native_worksheet_clipboard` 的 `copy` 和 `cut` 都要求 `doc_handle`、`expected_selection_ids`、`expected_dirty`。按原版选区顺序提供图元 ID。复制支持闭合混选，可含普通双端、轨段、附着信号、附件归属清晰的标签和独立图片。请同时选中关联的配对端、轨段和附件。其中 `action="cut"` 接受由会话打开的干净工作表，且选区为无图元依附关系的独立图片和独立自由文字。剪切以原版方式移除已审图元，保存原址文件仍需单独操作。最多 512 个图元，也须符合本页 TIFF 裁图大小限制，因为原版 Copy 同时渲染图面。

桥在原版动作前按原版顺序对当前选区做进程内预编码，动作后核对 `OTTypes` 的代次及实际字节。`clipboard_verified` 为真时回执给出 `clipboard_sha256`、`clipboard_bytes`、`clipboard_change_count`。`removed_graphic_ids` 来自实际确认的剪切结果。若剪切回执显示图元已删除而 `clipboard_verified` 为假，先重新检查工作表和剪贴板状态，避免重复剪切。

### 粘贴单个自由文字标签

若 `copy` 或 `cut` 只处理一个合格自由文字标签并返回 `paste_text_available=true`，可在同一个原版运行时桥会话调用 `action="paste_text"`。把目标工作表设为活动，提交它的 `doc_handle`、当前 `expected_dirty`、有序的 `expected_selection_ids`（可以为空）、上一步 `clipboard_sha256`，以及目标画布坐标 `x`、`y`。剪贴板代次和内容仍须与捕获时一致。

桥把从来源标签原版 `RTFFromRange:` 取得的私有 RTF 交给原版 `OTLabelModel.pasteAt:::withData:`，核对新图元、位置和正文，并报告 `rtf_bytes_identical`。它使用原版自由文字粘贴样式。带式样的整对象、嵌入图片及轨道混选可用下文的活动工作表操作或工作表文件流程。

原版 `OTController.paste:` 自行从 AppKit 通用剪贴板重新读取 `OTTypes` 并交给存档解码器。当前原版入口无法把外部板预读 SHA 绑定到实际解码字节。已实现的自由文字分支只消费本会话原版生成并持有的私有 RTF。

#77 的原版操作对照在独占 `pbs` 上使用命名私有板。原版 Copy→Paste 和 Cut→Paste 各在同一会话执行，保存后分别核对目标新增的 8 个混选图元和 3 个安全单元。原版两处板名调用点在每次操作后还原，日常共享剪贴板序列号贯穿测试保持一致。 [原版回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/private-board-77-d7ng61r2/receipt.json)

### 在活动工作表粘贴闭合混选

在自有原版编辑会话选择完整轨道部件，执行 `copy`。`paste_closed_available=true`
表示桥已持有一份由本次原版复制核对的私有归档。目标可为同会话的另一个原版工作表
或同一张工作表。将目标设为活动，在仿真停止时调用：

```python
receipt = client.native_worksheet_clipboard(
    "paste_closed",
    target_doc_handle,
    expected_selection_ids=target_selection_ids,
    expected_dirty=target_was_dirty,
    clipboard_sha256=copy_receipt["clipboard_sha256"],
    dx=200.0,
    dy=-40.0,
)
```

偏移按画布单位填写。选区最多 128 个图元，至少包含一条普通轨段，配对端、
全部相连边、附着信号及安全单元的全部成员须闭合。安全单元必须能从实际轨段和
端点重建。可同选独立自由文字、内嵌图片，以及持久附着在普通 Edge、End 或 Signal
上的图面标签。所属图元与标签须同时明确入选，标签与所属图元的两条引用须互反。
常规 `copy` 的私有混合粘贴限无运营进路的图元。下文 `copy_closed_route` 可带一条
明确审定的本地 Route。两者都要求排除临时或仿真标签、调车、径路、站点、仪器、
排他链接、供电、牵引区段和在用占用／预留。已有普通 Edge 物理长度与信号类型随对象复制，
目标中由原版分配新图元 ID。

`OTController.paste:`（0x00434d1c）自行读取通用粘贴板，无法传入数据。
本分支从桥已持有且 SHA 已核对的私有 `NSData` 解包，粘贴时不再从通用粘贴板
取数。原版 End 编码（0x004c7910）以条件引用写 Edge、Signal 和安全单元，
并独立写配对端原 ID。桥先核对这些原版解包结果，再按原版的两批追加流程，
依次调用 `createView:`、`OTDocument.addObject:`、`OTElement.initWithEnd:`、
`unionEndElements::`、`setRelated:` 和 `resetAllRspID`。轨段中心由原版按
两个新方向端计算。原版菜单的视口中央、格网和连续粘贴偏移另有一套规则。

原版 `OTGraphicModel.encodeWithCoder:`（0x004dcb30）写入所属图元的 `label`
对象。`OTLabelModel.encodeWithCoder:`（0x00517120）以条件引用写入 `owner`。
明确同选两者时，原版解包后的 `owner` 和 `label` 应分别指向同一批解包的新对象。
桥在创建视图前、追加新对象后各核对一次两个方向的引用。原版
`OTLabelView.oldText:`（0x00518068）按模型设置文字及背景颜色。桥回读新的
原版编辑器与标签模型，核对 RTF 摘要、标签类别、旋转角、对齐方式、颜色和背景绘制标志。
若原版重建改变文字或式样，此次粘贴会报告未经验证。

回执包含新旧图元 ID、原版新建的安全单元 ID、实际选区和已有目标图元归档 SHA-256。
`attached_label_count` 为本次确认的附件数。标签给出 `source_owner_graphic_id`
和 `target_owner_graphic_id`，所属图元给出 `target_label_graphic_id`。
读回核对配对端、轨段、信号、位置、安全单元、原生视图、图文内容摘要及先前图元
归档。桥报告 `saved=false`，候选可独立另存和原版重开。若返回
`WORKSHEET_PASTE_RESULT_UNVERIFIED`，应先检查原版活体候选。这个阶段可能已有
部分变更，因此只在审阅到完整结果后保存。

### 复制并粘贴包含一条本地进路的选区

将本地轨道部件完整选中，在同一自有原版编辑会话调用 `copy_closed_route`。
除通常复制参数，再填写 `expected_local_route={"name":"R1","array_id":4,"start_id":42}`。
`start_id` 必须同时是本进路原生始发方向端的图元 ID。选区只能包含这一条归档
Route，须完整包含有序方向端、实际轨段、配对端和各安全单元的全部成员。
释放组端和本地限速区端应同属这条走行。停仿真后操作。
跨图接续、普通径路或未审核调车对象超出范围。具名终端 Overlap 见下文的独立分支。

若 Route 带显示记录，`expected_local_route` 另填 `display`，例如
`{"start_signal_id":41,"end_signal_id":56,"route_aspects":[1,2],"start_aspects":[1],"end_aspects":[2]}`。
两台原版起止进路信号均须随各自方向端入选，按原版顺序填写三处显示银行。
Route 银行至少一行，信号银行可为空。三处分别归属这条 Route、起始方向端和
终到方向端。其他已打开工作表中与这些对象共用银行、显示记录、归属或起止信号的
进路和调车，会阻止此复制。划入选区的其他信号须无显示行。

`OTSecurityArray.encodeWithCoder:`（0x005c2c3c）和
`OTSignalModel.encodeWithCoder:`（0x005d3fd0）均保存银行。
`OTSigInd.encodeWithCoder:`（0x005ccc1c）保存显示代码及所属 Route 或 End 的对象引用。
私有归档解包后及原版重新分配图元和进路 ID 后，桥分别核对三处银行、顺序、
显示类型和实际新归属。回执 `local_route.display` 给出新旧信号 ID 和银行代码。
同一份显示审核也可用于下文的原版剪切确认工作流。

若同一闭合选区含带车种数组的辅助信号，在 `expected_local_route` 再填写
`category_signals={"graphic_ids":[58,63],"category_order":["Passenger","Freight"]}`。
列出需保留非空数组的全部辅助信号 ID，并逐项按当前原版 TrainList 顺序填写真实车种名。
车种名须可通过原版 Windows 字符集精确核对。
最多 16 台信号，单台的有序记录数不得超过 999 或当前车种数。支持 type 50 的
Performance Category 和 type 49 的 Coasting。每台信号须连着同一所选方向端，
使用非共享数组和自身 End 所属的空或默认 0 号显示记录。两组可与首末信号的
`display` 并用。

桥读取原版 Performance 行的延误秒和性能百分比、Coasting 行的 0／1、速度上下限、
信号延误及显示制式。车种顺序按原版 `indexOfTrainCategoryWithName:` 逐名核对。
复制、排队剪切、原版动作及目标粘贴读回都绑定该顺序。桥检查已打开图档中的其他信号
或运动记录是否引用同一数组、可变行、显示对象或归属端。Coasting 的原版不可变
NSNumber 布尔行可按值共用。

原版 `OTSignalModel.encodeWithCoder:`（0x005d3fd0）将两数组编码为对象，
`initWithCoder:`（0x005d3c14）恢复当前版本数据。`OTDelayPerformance`
以两个浮点字段保存有序行。回执 `local_route.category_signals` 带源和目标信号 ID、
类型、行数、配置 SHA-256、Coasting 限速。`category_order_sha256` 表示本次同会话
原版车种名序列。读取混合归档及粘贴后，桥分别核对字段值和归属。

收到 `clipboard_verified=true` 和 `paste_closed_available=true` 后用原来的
`paste_closed`、目标工作表和确认的 `clipboard_sha256`。桥仅解包本次进程内持有的
原版数据。回执 `local_route` 给出新旧 array/start ID、有序方向端、实际轨段
和释放组端。读回比对新进路的预留和释放参数、占用进入参数、限速区端、进路描述
及方向连续性。两张工作表可在同一受管会话打开，原图元仍留在来源工作表。

原版 `OTEndModel.encodeWithCoder:`（0x004c7910）归档原有进路列表。
`resetAllRspID`（0x004c71b8）为粘贴进路按新始发端分配 ID。
`removeUncompleteRoutesAndShuntings`（0x004c4a54）移除有跨图接续的 Route，
或任意相邻方向端无真实轨段的 Route。完整的纯本地进路通过这项原版检查。
仍需统一验收原版粘贴、目标冷开及运行。

### 剪切并迁移一条本地进路

先在同一受管会话只打开一张干净、已有存档的来源工作表，按顺序选中完整部件，
用 `copy_closed_route` 确认精确起始端、进路名、array ID、选区和原版剪贴板字节。
来源全图仅允许这一条 Route。径路、调车、交路、车次、运营事件、占用监视、
附着标签或其他未审定的运营参考会阻止剪切。

若 Route 带显示记录，`start_cut_closed_route` 的 `expected_local_route.display`
须与前一次 `copy_closed_route` 的审核对象一致，包含两台选中信号 ID 和三个有序显示银行。
桥在排队时和原版动作前重新读取 Route、始末端、信号、显示行实际归属以及所有银行的闭合关系，
并核对完整原版 OTTypes 字节。共用银行、外部归属或其他依赖 Route 会阻止剪切。
带车种数组时，Cut 须重复提交 Copy 同一份 `category_signals`。按本节边界复核数组
归属和内容后，原版剪切才会进入确认。

用刚完成的复制回执调用：

```python
job = client.start_cut_closed_route(
    source_doc_handle,
    reviewed_ordered_ids,
    {"name": "R1", "array_id": 4, "start_id": 42},
    reviewed_source_sha256,
    copy_receipt["clipboard_sha256"],
    allow_native_cut=True,
)
```

等待原版窗口显示该次剪切的删除后果确认。操作者在原版弹窗决定是否继续。
随后用 `client.cut_closed_route_status(job["job_id"])` 查看实际结果。弹窗处理期间
可查询状态。其余桥接编辑须等待。说明中所列文件继续由操作者另存为新路径。

- `cut_verified` 表示实测选中图元和预期级联安全单元已从来源移除。回执包含
  删除 ID、幸存对象图 SHA-256、拓扑脏状态、原档哈希、交路和车次库核对结果，
  以及原版本次写出的剪贴板见证。再在同会话打开并激活目标工作表，用该回执的
  `clipboard_sha256` 执行 `paste_closed`，核对目标新进路身份和实际走行。带显示记录时
  `closed_route_displays_available_for_paste` 表示私有归档中的三处银行已具备粘贴条件。
  粘贴回执另行提供目标信号、进路及各银行的新归属。
- `no_removals_verified` 表示原版动作返回后来源图元、选区、源文件和相关库无变化。
  原版先执行 Copy，因此即使未删除，剪贴板也可能已更新，回执分别提供两个证据。
  带显示记录时，`source_signal_displays_unchanged` 根据同一份原版对象图归档的前后散列确认。
  带车种数组时，同时记录 `source_category_signals_unchanged`。
- `source_changed_before_cut` 表示原版 Cut 未被调用。`native_cut_unverified` 表示
  原版已被调用，前后证据未能收齐。检查活体候选之后再决定是否保存或重试。

原版 `OTController.cut:`（0x00434350）先调用 Copy，再调用 `OTDocView.delete:`。
`testConsequenceOfDelteting`（0x004b6048）通过全图检查决定是否调用
`askRouteConsequences`（0x0042a254）。后者只有在原版 `NSRunAlertPanel` 返回
确认值 1 时才放行删除。桥安排这个专用操作在同一 UI 线程的 RPC 之外执行，
保留原版弹窗及操作者选择。剪切前后核对原档与原版剪贴板。粘贴解析本次桥已持有的
私有原生归档。选中信号删除分支见 `OTSignalModel.delete`（0x005cf8f4），方向端的
原有进路从原版 `OTEndModel.delete`（0x004c24e4）移除。确认、取消、原版目标冷开
与可运行性仍待统一验收。

### 成组复制、剪切和粘贴多条闭合进路

`copy_closed_routes` 接受 2–8 条本地 Route。选区须完整覆盖每条走行的有序方向端、
物理轨段、配对端、附着信号及安全单元。每个涉及的始发端须列出原版 RouteList
中的全部进路。允许多条进路共用同一个始发端、区段或真实的终端信号。
终端信号保留其 End 和自有显示银行，每条 Route 的显示银行仍归属于各自原版 Route。
银行或原版显示行由不同所有者持有、图外进路或调车使用选区，以及跨图接续、普通径路或
未审核的 Overlap 依赖会阻止处理。保留非空银行时逐条提交与单条用法一致的 `display`。
共用信号重复出现时，各次明确提交的信号银行顺序须一致。若有 Performance 或
Coasting 辅助信号，可把同一个 `category_signals` 放在整个审核对象内。

```python
review = {
    "routes": [
        {"name": "R1", "array_id": 21, "start_id": 42},
        {"name": "R2", "array_id": 24, "start_id": 42},
    ],
}
copied = client.native_worksheet_clipboard(
    "copy_closed_routes", source_handle, reviewed_selection_ids, False,
    expected_local_routes=review,
)
job = client.start_cut_closed_routes(
    source_handle, reviewed_selection_ids, review, source_sha256,
    copied["clipboard_sha256"], allow_native_cut=True,
)
```

复制可直接粘贴。上面的剪切步骤用于移动来源对象，需首次只打开一张已保存、干净、
无其他运营依赖的源工作表。操作者在原版弹窗确认或取消。用 `cut_closed_route_status`
读取实际移除或保留结果。原址通过前后哈希核对。取消后核对未删除的原图、选区和显示数据。
确认后以 `cut_verified` 的剪贴板 SHA 走原 `paste_closed`。两种动作的回执均按
`local_routes` 列出每条原版 Route，保留其本地 ID、原版列表顺序、走行和释放组。
普通单条请求仍使用 `local_route`。

原版 `OTEndModel.encodeWithCoder:`（0x004c7910）强归档整个 RouteList。
`resetAllRspID`（0x004c71b8）将计数重置为 -1，再逐条按原版顺序分配新编号，
`createNewRspID`（0x004c7188）对每个新始发端独立递增，故同一端内是 0、1、2……
随后原版 `removeUncompleteRoutesAndShuntings`（0x004c4a54）核对实体接轨。
桥回读每条新 Route 的编号、End、实际轨段、释放组和显示所有者，且复核既有目标模型。

先让原版 `save_as` 将粘贴结果保存到新工作表，再调用
`client.verify_closed_route_paste_archive(output_path, pasted_receipt)`。
独立 decoder 逐条验证已存 RouteList 顺序、新 ID、方向端配对、物理轨段、释放组和指示银行归属。
有辅助信号时同时核对归档数组指纹。车种顺序在同一原版会话中核对。
确认、取消、目标保存重开和仿真为后续原版验收。

### 复制并粘贴具名的同图终端 Overlap

在 `copy_closed_route` 的 `expected_local_route`，或 `copy_closed_routes` 的
每条 Route 审核里，填写原版 Overlap 的自动调车径路身份：

```json
{
  "name": "R1",
  "array_id": 21,
  "start_id": 42,
  "overlap": {"name": "BR-1", "array_id": 17, "start_id": 58}
}
```

`overlap.array_id` 是终端 End 的原版 ShuntingList 中自动 OTPath 的编号。
自动径路内部的 OTShunting 体和自动保存引用各保留原版的 `-1, -1`。
每个审核终端须有唯一的一条自动调车径路。它从同一 Route 的终端方向 End 开始，
物理轨段、End、配对端和信号均须包含于同一闭合选区。支持多条已审核 Route
共用同一原版自动调车径路。普通径路、递归 Overlap、不同方向端或不同图折接、
未随选的轨段、未审核的关联 Route 或其他对象共享显示银行时拒绝操作。

原版 `OTEndModel.encodeWithCoder:`（0x004c7910）强归档 ShuntingList，
`resetAllRspID`（0x004c71b8）为自动径路的新包装对象分配编号。
`removeUncompleteRoutesAndShuntings`（0x004c4a54）清理未完成的走行，但原版 Paste
（0x00434d1c）对 Route 原有的显式 Overlap End 图元号没有重绑定步骤。
`OTSecurityArray.getOverlapWithName:andOverlapArrayStartEndID:`（0x005c213c）
在值为 `-1` 时从当前 Route 的终端查名；有显式 ID 时从终端所属图档按 ID 定位。
桥保留隐式 `-1`，对显式终端锚值在新图元落位后调用原版 Inspector 的
`setOverlapArrayStartEndID:`（0x005c1e94），再用 `getOverlap` 验证目标解析为
同一随迁的自动调车体。粘贴回执含新旧 End、轨段、自动径路编号、锚值、限速、
预留和释放时间，以及原版查找结果。

先用原版 `save_as` 将粘贴结果存为新目标，再调用 `verify_closed_route_paste_archive`。
独立冷读核对目标 Overlap 的名字、End 编号、真实调车体、自动保存引用、配对方向、
实际轨段、限速、预留和释放时间、原版 code 0 指示及其唯一所有者。原始工作表在复制、
粘贴中保留。

### 原版确认剪切具名 Overlap 并粘贴

先用相同的选区和逐 Route 审核完成原版 Copy，取得私有归档 SHA-256。然后传入相同的
`start_cut_closed_route` 或 `start_cut_closed_routes` 审核，保留每条受影响 Route 的
`overlap` 身份，并给出冻结源工作表的 SHA-256 和显式剪切许可。单源工作表中须覆盖所有
引用这些自动调车体的 Route。源选区须包含终端与自动径路的全部轨段和配对 End。
使用具名 Overlap 操作时，源图有普通 Path、额外 Shunting、外部引用、站区依赖或正在使用的安全单元，
Cut 审核会阻止操作。目的地、交路与列车目录须符合现有原版剪切的空目录要求。

原版 `OTController.cut:`（0x00434350）先更新原版剪贴板，再交给工作表 Delete。
`OTDocView.testConsequenceOfDelteting`（0x004b6048）发现原版 Route 后果才请操作者决定。
`OTEndModel.shouldDeleteRouteByDeletionOf:`（0x004c5f30）同时检查 RouteList 和
ShuntingList。确认后，`OTEndModel.delete`（0x004c24e4）向文档通告实际删除，随后清空
该 End 的 RouteList 和 ShuntingList。桥在工作表移除这些 End 后读回同一个原版
ShuntingList，核对它确实已空、图元与安全单元仅发生审核中的移除、存活图面归档及运营目录
保持一致。`cut_closed_route_status` 返回 `cut_verified` 和 `source_named_overlaps_retired`。
若原版弹窗关闭后未删除，且原始选区、源图和同一 ShuntingList 的原 OTPath 均完好，
则返回 `no_removals_verified` 和 `source_named_overlaps_unchanged`。该状态记录原版实际后果。

完成 Cut 后，先将源工作表用 `save_as` 写到一个新路径。再从当次保留的私有归档
`paste_closed` 至目标工作表，并将目标另存为另一个新路径。传入两个输出及同一 Cut 的
原版 Paste 回执做独立验收。

```python
client.verify_closed_overlap_cut_archives(
    original_source_path, cut_status,
    source_after=source_after_path,
    paste_target=paste_target_path,
    paste_receipt=paste_status,
)
```

独立冷读冻结原档中的原版自动路径及对应 Route，核对本次剪切的物理图元与安全单元，
证明新源档中没有残留调车体、进路或被移除图元的引用，并按同一私有归档逐一连接原版
Paste 的新旧编号，再核对目标存档的具名 Overlap。若原版确认未产生删除，把原始路径
和 `no_removals_verified` 回执传给同一检查方法即可。

### 闭合同图普通 Path 的原版复制、剪切和粘贴

用 `copy_closed_routes` 的 `expected_local_routes` 审核普通 Path 及其全部 Route。
以下 `route_indices` 按零起点绑定同一 `routes` 数组的行，不使用相似名称推断。

```json
{
  "routes": [
    {"name": "R1", "array_id": 7, "start_id": 42},
    {"name": "R2", "array_id": 4, "start_id": 58}
  ],
  "paths": [
    {"name": "P1", "array_id": 10, "start_id": 42, "route_indices": [0, 1]}
  ]
}
```

审核范围为一至八条 Route、一至八条普通 Path。每条 Path 的第一条 Route 须从它的所有者
End 出发，每一后继 Route 须从上一条 Route 的最后一个方向 End 出发。选区须包含所有
Route 和整个物理闭包。复制及剪切时，源工作表须是唯一打开的图档，源中所有普通 Path 都须
逐条审核。目标工作表可保留原有普通 Path。它们必须归属原来已有的本图 End，并且原版已经
按精确 Route 与 End 编号完整展开。最多审核 32 条旧 Path，每条 1–8 段。每个涉及 End 的
原 RouteList 最多 64 条。源仍须使用空运营目录。目标可以保留最多 32 条本图既有交路
`OTDest`，每条 1–8 段旧普通 Path，同时允许与其完全对应的 Inspector `OTDestInfo`。
目标列车 Course 和 Incident 表须为空。占用配置、跨图走行、未审核原版引用及同批具名
Overlap 仍会阻止操作。剪切沿用源档 SHA、精确选区、原版许可、私有剪贴板归档和人工确认。

原版 `OTPath.encodeWithCoder:`（0x0055a600）保存第一条 Route 的实际对象及全部有序
`OTArrayInfo`。原版 Paste 用 `resetAllRspID` 改图元下 Route 和 Path 的编号，
随后清理过时首段并 `updatePath`（0x004c4c00、0x004c4e24）。在
`findRouteForArrayInfo:`（0x004c4034）中，找不到编号会按名回退，可能把旧编号写回 Route。
因此桥在原版展开前，把私有板里的每条 `OTArrayInfo` 通过其原版 setter 绑定到对应的新
Route ID 和 End ID，再按原版顺序清理、展开、读回实际 Route 指针。目标 `save_as`
之后可以用 `verify_closed_route_paste_archive` 独立核对首段实际指针、所有保存引用、方向接续、
路径归属和新编号。目标已有普通 Path 时，桥记录原版的旧 PathList、Path、逐项
`OTArrayInfo`、实际 Route 和所在 RouteList 指针，以及每个 RouteList 的完整编号顺序。
新 End 完成展开后，前述原始对象和编号须保持一致，目标既有图元的原版归档 SHA-256
也须相同。`prior_target_paths` 回执记录旧 Path、原 Route 序号和列表编号摘要。
`verify_closed_route_paste_archive` 从同一目标另存档独立核对新旧两套 Path 的归属、编号、
顺序和旧 Path 的首条 Route 指针。粘贴前未完整展开、引用断裂及跨图的旧 Path 会阻止操作。

目标交路的每个 `OTArrayExtInfo` 须有确切 Path 编号、方向 End 编号、名称及本图文件名主干。
每个后续 Path 须从上一段的末端方向 End 开始。原版 `OTDest.encodeWithCoder:`
（0x00478058）保存首 Path 的实际指针和全部有序扩展引用，然后调用 `update`。
因此桥在归档前核对每一项可以按现有编号解析到同一个旧 Path。桥不调用会按名回退的查找
再猜配交路。粘贴前后核对同一交路和 Inspector 活动目录、原版引用指针及目录归档 SHA-256。
`prior_target_itineraries` 回执记录现存交路和原 Path 解析顺序。
`verify_closed_route_paste_archive` 从目标另存档核对原 `OTDocument` 持有的交路、
首 Path 强引用、本图文件名主干及扩展引用顺序。Inspector `OTDestInfo` 属独立目录，
其保存和跨进程复开另行验收。本次回执记录同一原版进程中目录及引用的前后核对。

Cut 传入相同的 `routes`、`paths` 和 Copy SHA，调用 `start_cut_closed_routes`。
原版 `informPathAboutDeletedRoute:`（0x004c5d38）会沿 Route 指针移除引用的普通 Path，
而拥有它的 `OTEndModel.delete`（0x004c24e4）清空该 End 的原版 PathList。确认后同一个
原版 PathList 须已清空，回执为 `source_ordinary_paths_retired`。原版未删除时，须保持原
选区、名单及展开后的 Route 指针关系，回执为 `source_ordinary_paths_unchanged`。
完成 Cut 和 Paste 后，分别将两张工作表另存为新路径，用
`verify_closed_route_cut_archives(original_source, cut_receipt, source_after=..., paste_target=..., paste_receipt=...)`
核对原 Path、源端退役和目标重建。原版无删除时，用原档和对应回执调用同一函数即可。

### 剪切闭合的轨道选区

在自有编辑会话中只打开一张已保存、干净的原版工作表，并设为活动画布。用单独的审阅副本时，有内嵌图片的图档以 `open_without_images=False` 打开。在原版画布选中完整的轨道部件后调用：

```python
receipt = client.native_worksheet_clipboard(
    "cut_closed",
    doc_handle,
    expected_selection_ids=reviewed_ordered_ids,
    expected_dirty=False,
    source_sha256=reviewed_disk_sha256,
)
```

选区至少含一条轨段，配对端、关联轨段、附着信号和全部安全单元成员都须闭合。可同选独立图片和自由文字。剪切须为审定的普通轨段类型（原版 `dLinkType=1`），且没有排他链接、供电绑定、牵引区段或占用。所选端须没有站点、仪器、进路、调车、径路、预留及占用关系。当前工作表须没有占用监视配置或临时搜路，原版对每个所选对象均须报告无进路、调车和径路删除后果。选区附着标签及工作表中的其他未审图元类型须分步处理。必须至少保留一个工作表图元。

原档在动作期间由只允许共享读取的文件句柄保护，前后核对同一 SHA-256。桥调用原版 `OTController.cut:`，并将选区图元和原版在最后一个成员删除时移除的安全单元分别记录为 `removed_graphic_ids` 和 `removed_safety_element_ids`。桥对剩余图元顺序和原生对象图做前后核对，回执含 `surviving_models_archive_sha256` 以及剪切前后的原版拓扑脏标志。原址没有落盘操作。只在确认剪切结果后可另存新候选。收到 `WORKSHEET_CUT_UNVERIFIED` 时，动作可能已改变活体图档，应检查或放弃这份未保存的编辑。

做两图档迁移时，可先从当前未剪切的磁盘源走下文的子图文件流程，在另一份的新目标中核对目标图元及关系。随后依照同一份源 SHA 和原版选区剪切来源图档，并另存来源结果。两份候选分别冷读和原版重开后再交付。

原版 `OTController.cut:`（0x434350）先调用原版复制，再走 `OTDocView.delete:`（0x4b6304）。`OTElement.removeEnd:`（0x4c088c）在删除最后一个成员时移除该安全单元。预检同时调用全图 `routeConsequencesByDeletionOf:`（0x4a0eb4）和 `pathConsequencesByDeletionOf:`（0x4a1034）。原版剪切对周边应用数据的影响须在授权场景单独核验。

### 将保存的混合选区导入另一张工作表

用 [存档子图复制](geometry-editing.md#copy-a-selected-track-graph-between-worksheets) 的
`opentrack_copy_saved_track_subgraph`。给出两个已保存工作表的路径与 SHA-256，
并选 `edge_ids`、`end_ids` 和 `graphic_ids`。后者接受独立自由文字和内嵌图片的
ID。闭合信号默认随轨道复制，`attached_labels="copy_closed"` 可保留所选轨道、方向端、
信号或站点的互反附着标签。坐标和绘图框一起平移。预览列出新旧图元 ID、已分离的边界及
已核对的图文；目标原有对象保留，新增内容仍是原版模型。

正式保存可用 `verify_in_original=true` 与 `allow_native_launch=true` 加上原版确认。
桥打开工作流自产的工作表，原版另存，再由独立进程重开。冷读复核完整的工作表对象图、
图文数据和依附关系满足候选后，才发布原版另存的字节。

原版 `OTController.copy:`（`0x0043442c`）过滤选区后归档。
`OTController.paste:`（`0x00434d1c`）在同一入口读取并解码通用 `OTTypes`，再按非
Edge、Edge 两批创建视图，由 `OTDocument.addObject:`（`0x0049cbc4`）生成 ID，并重建
双端、合并安全单元、去除不完整进路及径路。文件流程的候选由明确选区和归档规则构造，
附带其原版打开及另存路径。活动工作表的私有混合粘贴见上文。跨原版进程通用板混合粘贴、
带依赖的进路和径路迁移、原版菜单的连续粘贴偏移属于剩余范围。

静态入口已核对。闭合混选的原版粘贴、附件实际样式、另存冷开和 EPS/TIFF 视觉内容留待统一验收。闭合剪切须另外验收原版级联移除的安全单元、剩余对象图和旧源文件 SHA。
