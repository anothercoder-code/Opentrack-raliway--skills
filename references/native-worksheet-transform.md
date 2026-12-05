# 原版工作表选区变换

在已绑定的白名单编辑会话中，对活动工作表的选区调用原版命令。
可镜像、展开、压缩、吸附和对齐，也可平移现有混合选区或把信号图标换到轨道另一侧。句柄须属于
当前原版进程，且指向当前活动工作表。

| 字段 | 取值 |
|---|---|
| `doc_handle` | 已绑定的原版工作表句柄。 |
| `kind` | `flip_horizontal`、`flip_vertical`、`expand`、`compress`、`translate`、`flip_signal_side`、`snap_to_grid`、`align_row`、`align_column`、`picture_original_size` 或 `picture_natural_size`。 |
| `action` | `inspect` 读取当前选区；`select` 由图元 ID 建立原版选区；`apply` 执行所选的原版命令。 |
| `graphic_ids` | `select` 使用的本图可见图元 ID，至少一项，无重复。原版按传入次序选择，并自动选择方向端的配对端、附属信号、相邻轨段和测量仪器。 |
| `expected_selected_graphic_ids` | `apply` 必填，`inspect` 可选。使用最新回执的完整有效选区与原版顺序，包含原版自动选入的图元。 |
| `drag_from_xy`、`drag_to_xy` | `translate` 应用时必填，预览时可选。每个参数是工作表坐标中的两个数值，原版分别吸附起点和终点。 |

先用 `inspect` 获取人工建立的原版选区，也可以用 `select` 给出一组已核对的图元 ID。
回执的 `after_selected_graphic_ids` 是原版有效顺序，供随后 `apply` 核对。
一个请求的输入及有效选择均至多 512 个图元。执行前要求选区非空，已有配对关系的方向端
须成对入选。直接选择轨段只选择其视图，方向端进入选区后才会产生相应图面位移。

## 混合选区平移

选中待平移的轨网方向端或装饰，可同时包含相邻轨段、附着信号与标签、独立文字、图片及
内嵌 Plot。方向端的成对端、附着信号、仪器和相邻轨段须包含在有效选区。轨段按实际两端
重绘，只有一端移动时，图上计算位置也随该端更新。轨长、坡度、曲线半径、轨道安全单元和
进路连接通过现有物理拓扑校验。要保持信号的锚定位置，平移信号需同时选中其 End。

桥读取并核对完整有序选区，使用原版 `grid:` 分别取得拖动两点的吸附坐标，然后按原版
`moveSelection` 的视图变更路径调用 `moveBy::`、`endMove` 和重绘。普通图元按原版
通用实现移动，Plot 走原版覆写以同时更新图中的鼠标追踪区域，Edge 在两端完成位移后重绘。
桥把修改标记到原版文档，支持后续另存。只有轨段而没有可直接移动图元、两点吸附后重合、
选区缺少附属对象或发现未审定的原版视图分支时，执行前拒绝。

例如先调用 `worksheet_transform(doc_handle, "translate", action="inspect",
drag_from_xy=(20, 40), drag_to_xy=(115, 64))`。核对回执的实际 `effective_delta_xy`、
原版吸附点与 `after_selected_graphic_ids` 后，同参数改为 `action="apply"`，并把完整
选区 ID 传入 `expected_selected_graphic_ids`。回执增加前后各对象实际绘制框和未选
对象位置核对。拖动两点均以工作表坐标填写。

## 信号图标换侧

选区可包含一个或多个既有原版信号。使用 `kind="flip_signal_side"`，核对实际 `signal_end_id`、
`signal_side` 后对同一有序选区执行 `apply`。动作调用原版 Inspector 的工作表入口
`flipSideOfSelected`，把各选中信号的图标侧位置从 0 换为 1，或从 1 换为 0。原版按当前方向端
定位信号并重新计算图框。回执记录前后 `signal_side`、End ID、End 位置和图框。桥核对方向端、
原 Signal 与 End 的互反关联、信号类型、显示制式、当前图档 Route 所见的首尾信号和两类显示银行
中的对象、归属及有序显示码。

这项动作改变工作表展示，行车方向与进路归属继续由同一 End 和 Signal 控制。带未读取
信号显示记录、非本图有向端或混入其他图元的选区，执行前拒绝。保存和原版重开须独立执行。

## 吸附网格和行列对齐

`snap_to_grid` 使用当前工作表的两轴网格间距及原版 `grid:` 舍入，包括负坐标。
`align_row` 固定原版有效选区的第一个图元，以它的 Y 坐标对齐其余图元。`align_column`
使用首个图元的 X 坐标。回执含实际 `anchor_graphic_id`、`anchor_coordinate`，以及前后坐标和图框。

按回执的完整有序选区施加。移动方向端时，选区需要纳入配对端及其附属轨段、信号和仪器。
轨段按其两端重绘。桥核对未选图元坐标和受追踪的轨网连接、轨长、坡度、半径、信号及仪器绑定。
成功后可通过原版检查点或另存入口保存。调用对应 `OTDocView.snapToGrid:`（`0x004b88dc`）、
`alignRow:`（`0x004b8a30`）、`alignColumn:`（`0x004b8ba4`）。

## 活动工作表图片尺寸

选择一张已加载的原版 Picture。`picture_original_size` 恢复档案里的原始宽高，
`picture_natural_size` 保持图片自身横轴上的当前显示宽度并恢复原始长宽比。
`inspect` 和 `select` 可读 `picture_size_available`、`picture_original_size_pt` 和
`picture_target_size_pt`。按回执的有序选区施加，原版保留图片框原点与角度，
桥回读尺寸、图框与图像对象。变化可用原版检查点或另存保存。
见[工作表图片](native-worksheet-pictures.md)。

## 镜像、展开和压缩

| 动作 | 原版行为 |
|---|---|
| 水平镜像 | 围绕原版选区边框并集中心的 X 坐标反射。原版按方向端的图元宽度校正位移，并交换水平朝向。 |
| 垂直镜像 | 围绕同一边框中心的 Y 坐标反射。原版按方向端的图元高度校正位移，并交换垂直朝向。 |
| 展开 | 常规分支 `scale_by_two` 将相对于各轴最小坐标的图面间距扩大两倍。至少三个选中方向端完全同位时，原版按选区有无轨段分别执行 `expand_along_edges` 或 `expand_along_ends`。这两个分支按图元 ID 重排选区。按方向端展开时每两个端沿 X 增加 30 个图面单位。按轨段展开时检查轨段双端的选中状态，并调整图面尺寸。 |
| 压缩 | `scale_by_half` 从相同的最小坐标锚点将图面间距减半。 |

常规展开和压缩每次都按当前选区计算锚点，选区中边界轨段的图面中点也参与。只有一个方向端移动的边界轨段在重绘后可能改变下次锚点，展开后压缩可恢复已选端之间的距离，同时让它们在图面上整体偏移。未选方向端仍留在原位置。

镜像通过原版方向端回调更新附属信号的朝向、位置和绘制。独立文字、图片和普通装饰移动其位置，
保留原字形和图像载荷。轨段沿方向端重绘。回执列出的轨段坐标是由当前双端计算的图面中点。

每次操作返回原版 `branch`、选区 ID 实际顺序、前后绘图边框、图元坐标、朝向、角度和关联的配对端、
信号 ID。回读核对直接位移及常用方向端朝向，原版附属信号的位置和特殊展开分支返回实际读值。
操作前后还核对工作表图元身份、双端与轨段连接、已有信号和仪器关联、进路列表身份、
安全单元端成员、排他链接身份、轨长、坡度、半径及限速表身份和规模。
图面操作会将工作表和原版拓扑缓存标为待更新，回执分别记录这两个状态。

几何修改在当前会话内生效，可用既有原版检查点／另存入口另存新图档。
若返回 `WORKSHEET_TRANSFORM_READBACK_MISMATCH`，原版会话可能已经部分修改，应从可信检查点重新打开。
候选依据本版本的原版静态方法和保存关系实现，GUI 对照、重开、搜路及边界样例留待统一验收。

原版方法对应 `OTDocView.flipHorizontal:`（`0x004b853c`）、
`flipVertical:`（`0x004b870c`）、`getBBox:of:`（`0x004b52e4`）、
`OTEndView.rotateGraphic:draw:`（`0x004c9b94`）、
`OTEdgeView.moveBy::`（`0x004bf68c`）、
`OTController.expand:`（`0x0042c630`）、`compress:`（`0x0042c6a0`）、
`OTDocView.scaleByFactor:`（`0x004b8340`）、`expandAlongEdges`（`0x004b7bc0`）
和 `expandAlongEnds`（`0x004b814c`）。平移复用 `moveSelection`（`0x004b2c6c`）中的
`grid:`（`0x004b51b4`）、`OTGraphicView.moveBy::`（`0x004dd9e8`）、`endMove`
（`0x004ddbb4`）和 `OTPlotView.moveBy::`（`0x0056b6f8`）。
信号换侧来自 `OTInspector.flipSide:`（`0x00503f8c`）、`OTDocView.flipSideOfSelected`
（`0x004b5588`）及 `OTSignalView.flipSideWithoutValidateRect`（`0x005d8900`）。
