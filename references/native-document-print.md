# 原版工作表和运行图打印到文件

`native_document_print` 在白名单桥持有的 OpenTrack 1.7 Windows 原版编辑会话中，使用已经打开的原版工作表或走廊运行图出页。原版页面布局设置来源见 [工作表与运行图页面设置](native-page-layout.md)。先把所需方向、纸型、边距和横纵两轴分页写入候选，在原版打开该 SHA-256 绑定的副本。

## 操作

1. 调用 `close_live_document` 的 `{"action":"list"}` 查询当前编辑窗口的原版 `window_number`。工作表用 `family:"worksheet"`，走廊运行图用 `family:"corridor"`。
2. 调用打印工具的检查动作。它读取当前文档的原版打印信息，包括纸张实际尺寸、边距、方向、横纵分页和默认比例。原版分页值 0 为 Automatic，1 为 Fit，2 为 Clip。
3. 明确请求输出新的本地 `.ps` 文件。可以同时指定 `first_page` 和 `last_page`，页码从 1 开始。省略两项时由原版出全部页面。可指定 `scale`，例如 0.85 表示 85%。省略时沿用当前原版打印比例。作业使用正序、单份和每张纸一页。

```json
{
  "action": "file",
  "family": "corridor",
  "window_number": 17,
  "source_sha256": "<当前 .otsimcor 的 SHA-256>",
  "output_path": "D:/RailWork/print/corridor-pages-02-03.ps",
  "first_page": 2,
  "last_page": 3,
  "scale": 0.85
}
```

只检查时填写相同的 `family`、`window_number`、`source_sha256`，以及 `action:"inspect"`。这两种动作都需要同一原版窗口中的文档已保存且当前没有未保存编辑。

## 证据与边界

- 原版工作表和运行图均使用自己的 `documentView`、`NSPrintInfo` 和打印许可检查，交由同一 Windows AppKit `NSPrintOperation` 出页。运行图沿用原版 Print 使用的窗口内容视图。窗口的现有布局在作业结束时回读。
- 作业只走 AppKit 的 `NSPrintSaveJob`。桥在调用前确认实际打印 operation 的设置副本仍指向指定目标、打印面板已关闭。该 Windows AppKit 的实体打印进入不同的原版作业分支。输出使用原生 PostScript 打印文件。
- `printed_file` 要求原版调用正常返回、源文件和布局回读一致、无原版警报，以及输出包含完整的 PostScript 页记录、页尾和文档尾。回执的 `native_returned` 表示调用正常返回，`native_success` 原样记录 `runOperation` 的布尔值。本机 Windows AppKit 在保存作业成功交付后返回 `false`，由 `postscript_verified` 与实际文件散列确认出页。回执另记录 `page_count` 和 DSC `dsc_pages` 的原版页标签、序号。超出原版总页数的请求由原版 AppKit 自己决定选页。
- 原版许可、打印组件、有效纸张和可分页内容共同决定运行结果。状态 `print_unverified` 时保留当前文件与回执。根据 `native_returned`、`native_success`、`postscript_verified`、`native_alert` 和 `output_sha256` 分析，使用新路径重试。

原版应用入口为 `OTDocument printDocument:`（0x4a3438）与 `OTCorridorDocument printDocument:`（0x44293c）。当前固定 Windows AppKit 的 `createContext` 和 `deliverResult` 分别在 RVA 0x143358 与 0x143724 区分文件和实体打印。其内部 `_spoolFileName` 在 RVA 0x1790bc 根据 `NSPrintSaveJob` 和 `NSPrintSavePath` 选择文件。`NSView` 的打印助手在 RVA 0x175388 保存交付结果，于 0x1757ab 在交付成功时返回 `nil`。上层 `runOperation` 将该值报告为 `false`。

工作表用同一站场内容制作三种分页设置的副本。原版 Auto 输出 6 页，指定第 4–5 页可核对各自的图面标记。Fit 缩放至约 39.78% 后输出一页，保留全部标记。Clip 在 100% 和 60% 比例下从画布上沿裁切。含实际列车轨迹的 H2 运行图在 A4 横向输出 3 页，按第 2–3 页选印保留原页标签。已核对原版页界、图面平移及两种比例的实际裁切，证据见验收台账 #55 和 #69。
