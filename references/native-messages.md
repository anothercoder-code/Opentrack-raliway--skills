# 原版 Messages 查找和定位

在白名单桥持有的原版 GUI 仿真中启用 **Show Messages** 或 **Output Messages (Text)**。先暂停或等该次仿真结束，再调用 `native_messages`。工具重新打开同一原版 Messages 面板，使用原有级别及筛选控件读取表格。正常运行中的变化需要暂停后再采集。

## 查找消息

```json
{
  "action": "search",
  "minimum_level": "warning",
  "filter_kind": "course_exact",
  "filter_value": "D101",
  "text_contains": "Signal"
}
```

- `minimum_level` 接受 `normal`、`warning`、`error`，默认为 `normal`。对应原版中全部、警告及错误、仅错误三个选项。
- `filter_kind` 接受 `none`、`course_substring`、`station_substring`、`course_exact`、`station_exact`。除 `none` 外，填写在原版代码页中可无损表示的 `filter_value`。站码过滤保留原版消息的站点匹配条件。
- 可选 `text_contains` 对原版窗口中格式化后的消息正文做区分大小写的子串查找。它与级别、车次或站码条件同时应用。
- `offset` 是原版过滤表中的零起算行号。每次最多返回 32 条匹配。可用 `scan_limit` 每次检查 1–128 行，默认检查 32 行。`next_offset` 非空时可继续扫描，即使当前页为空。
- `native_message_count` 是原版会话的全部消息数，`native_filtered_row_count` 是原版级别和车次／站码筛选后的行数。正文筛选命中见 `messages`。每行返回原版消息时刻、级别、正文、规格、标签、车次 ID、是否携带关联对象及该行回执。

## 定位已找到的一行

在同一个停止或暂停步使用搜索结果里的 `row`、`receipt`，沿用本次搜索采用的筛选参数。另填 `target`。

- `graphic` 在 Messages 表中选中该行，再由消息本身关联的对象确定原生工作表和图元 ID。验证该对象仍在本次原版加载的工作表中，随后用原版滚动到图元并绘制临时标记。回执列出完整工作表路径、图元 ID 和是否轨段。
- `course` 按该消息记录的精确 Course ID 打开原版车次仪表。核对实际显示的 ID。在暂停的仿真中，仍在线的车辆会在原版仪表显示状态。仿真结束后也可按车次身份打开仪表。

定位不会改写图档、归档或列车控制。当仿真步、原版消息数量、筛选、消息索引或已选行发生变化时，重新搜索并使用新回执。消息可以只有车次或只有图元，也可以没有可定位对象。

原版静态依据包括 `OTMessageController.messages:`（`0x524790`）、`numberOfShownMessages`（`0x52499c`）、`shownMessageAtIndex:`（`0x524af0`）、`messageStringForMessage:`（`0x524db0`）、`showObject:`（`0x527e6c`）、`OTDocument.mark:::`（`0x49fc30`）和 `OTCourseController.inspectCourseID:`（`0x461148`）。实际消息行、图面标记和车次仪表待同次原版验收。
