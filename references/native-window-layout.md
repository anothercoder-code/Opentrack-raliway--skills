# 原版窗口置前、居中和最小化

RuntimeBridgeClient.native_window_layout 在桥持有的原版编辑会话读取原版窗口。默认 inspect 返回窗口编号、所属类型、可见状态、最小化状态、窗口坐标、文档未保存标记和当前活动窗口编号。

- arrange_in_front 使用原版程序的 AppKit Arrange in Front 动作。
- center_current 与 minimize_current 需要刚读到的 expected_key_window_number。
- center_documents、center_panels、minimize_worksheets、minimize_diagrams、minimize_documents 使用对应原版 Windows 菜单动作。
- bring_to_front 接受一个原版 window_numbers 成员。minimize_selected 接受一个或多个基础设施、运行图或机车库窗口编号，并逐个通过原版最小化动作执行。

窗口结果读取当前图面边框、实际活动编号和最小化状态。原版在最小化或恢复时可能重新分配编号，回执通过原版对象验证身份并附上 `previous_window_number`，之后使用新编号。原版 Center all Windows 面向基础设施和运行图，其他面板可用 Center all Panels。后台进程若尚无原版键窗口，置前可能改变 Windows 堆叠，调用仍会报无法验证聚焦。原版验收覆盖四类窗口并存、最小化与恢复、活动窗口操作和 Windows 堆叠回读，未保存的工作表状态持续保留。证据见验收台账 #89。
