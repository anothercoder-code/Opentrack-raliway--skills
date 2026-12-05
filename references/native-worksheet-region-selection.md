# 原版工作表框选

RuntimeBridgeClient.worksheet_region_selection 绑定活动原版工作表的 doc_handle。mode 为 replace、add、remove、all 或 clear。矩形模式用 rectangle=[x0, y0, x1, y1]，坐标属于原版活动画布，可用 worksheet_display 回读的 visible_rect 确认坐标范围。坐标可以反向给出两个对角点。

先 inspect。矩形模式以原版 dragSelect 使用的视图 frame 与框的非空交集查找命中，按原版逆向绘制对象数组顺序返回 hit_graphic_ids。apply 一律回传 expected_selected_graphic_ids，矩形模式再回传 expected_hit_graphic_ids。发生已选对象或命中变化时重新检查。all 和 clear 调用原版整张图选择动作。

add 与 replace 使用各图元的原版 select。方向端按原版动作带入配对端、信号、轨段和仪器。remove 使用同一个原版视图的 deselect，方向端带动配对端、信号和仪器，对相邻轨段保持单独选择。回执回读真实有序选区及各视图的原版选择旗标，核对铁路拓扑和未保存状态不变。

统一验收要覆盖反向画框、缩放或滚动后的画布、边界相切、同位图元、配对方向端、预先选中后扩选和删除，以及应用前更改选区导致的拒绝。
