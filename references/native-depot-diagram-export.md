# 原版机车库图面导出

通过 RuntimeBridgeClient.depot_diagram_export 在白名单桥持有的原版编辑会话导出当前机车库窗格。原版窗口中可以同时存在多个机车库。

1. 用 `open_depot_document(path, expected_sha256)` 打开或复用已有 `.depot` 窗口。也可用默认 `inspect` 查询已经打开的 `documents`。回执给出 `window_number`、`expected_title`、`expected_path`、`expected_dirty`。
2. 用 `select_depot_engine` 提交该窗口身份、上次读到的 `expected_engine_index` 和新的 `engine_index`。索引从 0 开始。打开及选用机车分别调用原版 `OTEngineController.fileOpen:` 与 `OTEngineDocument.setCurrentEngineToIndex:`。
3. 用 `action="export"` 提交窗口身份。`format` 为 `eps` 或 `tiff`，`target_path` 为尚不存在的对应扩展名绝对路径。
4. 读取回执的 `output_sha256`、`bytes` 和 `document_dirty`。可用另一窗口再次导出。

使用 OTEngineDocView 的 dataForEPS（0x004d7054）和 dataForTIFF（0x004d7128），与原版机车库的 Save To 共用渲染方法。校验原版输出头后，将原始字节发布到指定新文件。整列车牵引或阻力数据另用原版曲线导出工具。该 Windows 原版不提供此窗格的 PDF、JPEG 或 GIF。

统一验收使用两个机车库窗口和至少两条牵引曲线，对照原版 Save To 两种格式的图面边界、曲线、颜色和图例。核对窗口选择、已有目标拒绝和导出前后脏状态。
