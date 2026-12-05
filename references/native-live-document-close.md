# 在用原版文档的保存、放弃与取消关闭

`close_live_document` 面向白名单桥持有的原版编辑会话。支持正在打开的基础设施工作表、机车库和走廊运行图，分别用 `worksheet`、`depot`、`corridor` 指定。调用 `{"action":"list"}` 查询三类窗口的号码、标题、路径和未保存状态。某次仿真输出的 `OTSimDocument` 具有独立对象和关闭语义，当前请求范围是上述三类可见或已缩小的编辑窗口。

1. 调用 `{"action":"inspect","family":"worksheet","window_number":17}`。检查原版返回的 `expected_title`、`expected_path`、`expected_dirty`、`requires_name` 与 `source_sha256`，保留回执中的 `close_token`。该凭据绑定同一会话的原版文档和窗口对象，一次有效。再次检查会替换上一次绑定。
2. 调用 `action:"close"`，带回相同的 `family`、`window_number`、`close_token`、`expected_title`、`expected_path`、`expected_dirty`。检查返回实际 `source_sha256` 时按原值带回。检查返回空值时省略该字段。随后明确给出 `decision`。

| `decision` | 应用的原版行为 |
|---|---|
| `save` | 脏文档先经过原版保存许可和对应的保存方法。需要首次命名时提供同类扩展名的新 `target_path`。已有名字时保存到检查绑定的原址。桥复核当前文件关联、原版未保存标记和磁盘摘要，成功后才继续关闭。工作表沿用原版普通保存的备份偏好。文档干净时直接关闭。 |
| `discard` | 关闭请求必须与刚检查的活体文档、窗口、原址及未保存标志相符。对有名档锁定已保存文件的读取，共同核对关闭前后的摘要。将这个文档的未保存标记置清后才调用原版关闭，未关成且对象仍在场时恢复该标记。 |
| `cancel` | 接受本次检查绑定，保留窗口和未保存状态。回执包含此时的当前路径和未保存标记。 |

原版关闭通过文档窗口的 `performClose:` 进入各自委托。基础设施工作表经 `OTDocView windowShouldClose:` 和 `OTController docClose:ask:`，机车库经 `OTEngineDocument windowShouldClose:`，运行图经 `OTTController tryToRemoveDocument:`，保留各自的控制器通知、清理和释放步骤。关闭确认只由该次绑定的请求决定。原版文件保存失败时，回执给出在场检查结果，操作停在关闭之前。如果窗口已经关闭，回执清楚给出 `closed`，并退役桥此前持有的同一工作表句柄。

原版调用成功并完成回读时，状态为 `saved_and_closed`、`discarded_and_closed`、`closed_clean` 或 `cancelled`。出现 `save_unverified`、`saved_close_unverified`、`close_unverified` 等状态时，先检查 `closed`、`current_path`、`dirty_after`、`saved_path`、`verified_sha256` 和原版告警，再重新检查窗口和磁盘。这些回执用于区分已经保存、仍然在场或已经退出的部分结果。

统一验收逐类比较确认保存、明确放弃及取消，包含首次命名、原址保存、保存失败留窗、变更预期状态被拒绝、放弃后原址哈希不变和其他打开文档的状态。当前实现候选待统一构建、测试和原版验收。
