# 原生工作表打印页面设置

`opentrack_inspect_saved_page_layout` 读取工作表的纸型、打印方向、四边页边距及横向和纵向分页。
`opentrack_edit_saved_page_layout` 将这些设置写入一个新原生 `.opentrack`，保留工作表画布、窗口和既有图元。普通的原版 OTDocument3 和 OTDocument4 文件均可用。

用 `scripts/ot.py --profile generation call opentrack_edit_saved_page_layout`，从标准输入传入 JSON。

```json
{
  "worksheet": {"path": "OTProjects/Demo/OTDocuments/Output4.opentrack", "sha256": "<source SHA-256>"},
  "orientation": "landscape",
  "horizontal_pagination": "fit",
  "vertical_pagination": "automatic",
  "margins_pt": {"left": 18, "right": 24, "bottom": 30, "top": 36},
  "preview_only": true
}
```

- `orientation` 可填 `portrait` 或 `landscape`。切换方向时同步交换存档中的纸张宽高。
- 两轴分页可分别设为 `automatic`、`fit` 或 `clip`。这些是原版 Document Setup 和 AppKit 的打印分页模式。
- 页边距的单位是点。要设置页边距时四边均应明确填写，留出正的可打印面积。
- 要换纸张时填写 `paper`，包含 `name`、`portrait_width_pt`、`portrait_height_pt`。宽高按未旋转的纵向提供。使用原版打印机可识别的纸型名，例如原档的 `A4`。自定义尺寸使用 `name: null`。指定名称时，原版恢复页面可能依据当前打印机的纸型表解释该名称。

其他字段沿用原档。设置 `preview_only: false` 并指定一个新的 `target_path` 即另存工作表，随后可独立回读。原版 1.7 保存时记录左、右、下、上页边距，方向和两轴分页，以及纸张宽高和名称。依据英文手册 9.5 节和原版工作表归档函数 0x4abe9c、0x4ab658。真正出页的分页效果和打印设备设置需在原版打印预览或输出中复核。

## 原版工作表画布尺寸

在 `ai` 或 `generation` 工具集调用 `opentrack_edit_saved_worksheet_canvas`，用 `worksheet`
绑定当前原版 `.opentrack` 的路径和 SHA-256。测量模式显式填写 `allow_native_launch: true`，
工具用专用的获准原版编辑会话打开同名副本，并载入图像。默认只预览，确认后用
`preview_only: false` 和全新的 `target_path` 保存候选。可用预览回执读当前存档和修改后的画布框。

| 模式 | 依据 |
|---|---|
| `content` | Format → Document Setup → Autoscale。原版取所有原生 GraphicView 外框的并集，按坐标上界设置宽高。 |
| `window` | Document Setup → Window Size。原版取当前剪裁视图宽高，再除以显示缩放。测量对应当前专用原版窗口。 |
| `paper` | Document Setup → Paper Size。原版取当前打印设置的有效纸张方向和纸张尺寸。具名纸型可由当前原版打印驱动解释。 |
| `automatic` | Automatic Resize。读取当前剪裁视图宽高，保存原版随窗口变动的自动调整标志。实际窗口变化由原版处理。 |
| `manual` | 显式给出 `size_pt: [宽, 高]`。按当前原版的 10–500000 pt 夹限，使用独立的离线存档编辑。 |

固定模式清除 Automatic Resize 标志。每项改动只触及 `viewRect` 的宽高及该标志，
保留图元、轨网、窗口框、滚动位置、缩放和分页设置。原版 Autoscale 以图面原点和外框上界
确定尺寸，图元坐标有负值时沿用原版这一行为。打印边距和输出分页继续使用上面的 Page Layout 操作。

依据本地手册 §9.5 和原版 `documentSetupAutoscalePressed:`（0x4a2e18）、
`documentSetupUseWindowSizePressed:`（0x4a2fdc）、`documentSetupUsePaperSizePressed:`
（0x4a2f1c）、`documentSetupOKPressed:`（0x4a3100）及 `windowDidResize:`（0x4b9000）。
原版保存及重开通过 `OTDocument` 的存档尺寸和标志位恢复画布。工具校验候选冷读和其他存档字段。
统一验收时在有站场、边缘文字、仪器及外部纸张设置的独立副本中逐个对照原版按钮、保存重开、
图元位置及自动调整的窗口变化。原版运行证据与存档回读分别记录。

## 运行图打印设置

同一对工具可编辑原版 `OTCorridorDocument` 版本 11、12、13 的 `.otsimcor`。
请求仍使用 `worksheet` 字段，填写运行图路径和 SHA-256。发布目标以 `.otsimcor`
结尾。工具保留运行图标题、时窗、绘图选项、区块、仿真事件和已保存的窗口范围。

原版运行图保存（0x4446f0）和解码（0x443e84）使用零基第 9–12 组保存四边边距、
方向与两轴分页、纸张宽高和纸型名。解码将边距转换为整数点。具名纸型接受当前
打印驱动的解释。原版 Page Layout 面板（0x44270c）还会按纸张参数调整当前窗口，
离线字段编辑保留已经保存的窗口范围。

在原版验收时，用回执的 `output_sha256` 绑定实际待打印运行图。打开该副本，
确认纸张、方向、分页与边距后，在原版 Print 对话框选定允许使用的输出设备。
记录同次原版图窗中的文件身份、打印布局、交付物 SHA-256、实际页数和连续性。
原版走 `printDocument:`（0x44293c），通过原版打印授权检查后，使用该运行图的
`documentView` 和 `NSPrintInfo` 创建 `NSPrintOperation`（0x4428cc）。原版
EPS/TIFF 图形导出属于另一条路径。离线回执中的 `native_print_verified` 为
`false`，实际打印证据在统一验收时记录。
