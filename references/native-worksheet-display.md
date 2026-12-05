# 原版工作表网格、缩放与显示选项

在桥持有的原版编辑会话，用 RuntimeBridgeClient.worksheet_display 绑定活动工作表的 doc_handle。默认 inspect 读取当前缩放、原版菜单倍率、可见矩形、网格和图面显示状态。

apply 的 settings 支持 grid_visible、grid_spacing_x、grid_spacing_y、show_edge_direction、show_big_ends，以及一项 zoom_percent 或 zoom_step。zoom_percent 从 inspect 回执的 zoom_options_percent 选取，zoom_step 为 in 或 out。原版达到倍率端点时保持当前倍率。网格间距采用原版画布的正整数点值。

原版 Grid 面板的唯一间距输入同时写 X/Y，工作表的底层原版网格结构和渲染器分别保存和使用两个间距。桥由原版 takeGridParamsFrom: 应用该结构，保留原有颜色对象。这个 Windows 构建的 OTDocView.drawGrid: 在 0x004adeb0 使用固定浅灰，drawRect: 在 0x004ae4f4 填白色背景。文件内的颜色字段不能改变这两项原版渲染表现。

应用后回读相同窗口、缩放控件、网格、图面开关、可见矩形、未保存标记及既有铁路拓扑。原版缩放和图面开关可标记工作表已改。统一验收需核对非同间距的网格与吸附、倍率切换中心、箭头和顶点的可见变化、保存重开及进路不变。

`inspect` 回执的 `native_cut_grid` 读取原版 `OTController.gridController` 的两个
整数网格参数，供原版默认网格批切核对。当前图档的网格显示和间距另有回读字段。
无法获得原版控制器参数时，`native_cut_grid` 为 `null`。

