# 原版工作表刷新和恢复已保存状态

在白名单桥持有的原版工作表编辑会话中，使用 `worksheet_document_action`。先在原版窗口中使要处理的工作表成为当前活动文档，并用已有工作表句柄绑定同一内存对象。其他工作表可继续开着。适用范围为桥拥有的原版进程。

## Refresh

提交 `doc_handle` 和 `action: "refresh"`。桥执行原版菜单的 `OTController.documentRefresh:`，由 `OTDocument.refreshWithNormalShowState` 恢复图元的标准显示状态并重绘。回执读回原版 `OTGraphicView.showState` 并核对图元集合、文档身份和未保存标记。

刷新后的句柄可继续使用，内存编辑仍可保存。查看当前图档状态时，把 `action` 换成 `inspect`，取得未保存标记、可确认的盘上 SHA-256、图元视图数及处于标准状态的视图数。

## Revert to Saved

```json
{
  "doc_handle": 7,
  "action": "revert",
  "source_sha256": "<已保存原版 .opentrack 的 SHA-256>",
  "expected_dirty": true,
  "confirm_discard": false
}
```

- `confirm_discard: false` 返回 `cancelled`，继续使用原句柄。确认并确保该窗口未保存修改可以丢弃后，才能显式设为 `true`。
- 桥使用仅共享读取的只读文件句柄，将当前图档绑定到请求的原址及 SHA-256。目标须为唯一打开的命名 `.opentrack`，预期未保存标记也必须相符。抢先修改、打不开锁或 SHA 不同均在关闭前返回失败。
- 图档保持原已保存状态时返回 `already_saved`，可继续使用原句柄。需要撤回时，原版关闭旧窗口并从同一原址带图像重开。仿真、车次控制器及在场的 RWS 控制器调用原版 `update`。回执核对盘上 SHA、当前新窗口、其他工作表的身份和未保存标记。
- 成功回执返回 `status: "reverted"`、`previous_doc_handle` 和新的 `doc_handle`／`doc_epoch`。一旦开始实际撤回，旧句柄立即退役。关闭或重开失败时先观察原版窗口状态，再绑定仍在场的文档或打开同一份已保存档案。确认之前可用 `checkpoint_open_worksheet` 另存一份内存状态。

原版依据为 Document 菜单 `documentRefresh:`（0x00433b94）、
`refreshWithNormalShowState`（0x004a349c）和 `fileRevert:`（0x00433bb4）。
撤回沿用原版确认后的关闭、重新打开和控制器更新路径；桥把确认绑定到单次明确请求。
统一验收比较三组：刷新仍保留未保存编辑、取消时窗口不关闭、确认后已保存值恢复且旧句柄失效。
增加第二个带未保存编辑的工作表，核对其身份、窗口和编辑状态。
