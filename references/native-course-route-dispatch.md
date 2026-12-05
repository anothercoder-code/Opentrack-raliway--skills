# 原版单车进路菜单

使用白名单桥所持有的原版 GUI 仿真会话。原版仿真已经开始，并且停在一项明确的暂停步。选取同一次工程中已加载的工作表、已存在的车次和该车预留前端的活动信号。把单车调度切成手动是一项独立命令，宜在读取进路前完成并回读。

调用 RuntimeBridgeClient.course_route_dispatch，先设置 action="inspect"。参数包括工作表绝对路径 document、精确 course_id、信号的原版图元 ID signal_id。回执包含当前仿真秒、clock_f32_bits、手动调度状态、信号所处物理资源是否归该车、下游是否已经预留，以及原版两张有序名单。

- reserve_route_names 对应 Reserve Route。原版取当前预留前端可选的进路。
- set_route_names 对应 Set Route。原版进一步调用 allElementsFreeForSimCourse: 限定可用名单。
- 两张名单沿车次交路列表的原有顺序，条目是原版 arrayName。另有路线名字时，以此名单为准。

应用 set_route 或 reserve_route 时，额外提供来自当步回执的 route_array_name 和 expected_clock_f32_bits。桥在施加前重新核对该步、车次、图档、信号和对应菜单资格，并检查指定名字同时解析到信号所在端的进路及原版调用会采用的同一进路。原版回调可能跨过一个仿真步。每次应用前重新读取，调用后看回执中的实际时钟和原版状态。

## 本机 Windows 构建的菜单行为

1.7 发布说明第 24 项区分择路后择机预留和尽快预留。本机原版 Windows 的两个菜单确实用不同资格筛选。静态函数同时表明，两者的子项共用 OTSimCourse contextMenuSetRoutePressed:，只取子项标题和当前信号。两者都调用 OTSim otd_setRouteWithName:forSignal:，后者调用同一车次的原版预留尝试和仿真 step。该动作没有返回接受或获权结果。

桥沿用这个构建的行为。original_action_invoked 表示已经执行原版调用。defined_before 和 defined_after 是原版词典中该进路名的存在性，可能为空。reserved_to_course_id_after 是原版进路对象的当前拥有者，若回执无法稳定回读则 reservation_after_readable 为 false。它们与仿真时钟共同留证。要证明获权、释放和另一列车接管，还需用白名单观察同一次仿真的物理安全单元及 SignalView 灯面。

## 原版证据与验收

对照 OTSimCourse 0x00655718 和 0x00655cac、OTSim 0x005ff5e4 和 0x005ff6ec、OTDestGroup 0x0047aca0 以及 OTSimCourse 0x00654598。用同一原始工程分别准备可立即取得保护资源和资源被互斥列车持有的暂停步。分别从原版菜单及桥读取两张名单，并验证调用前后原版步长、选择项、定义和真实资源归属。每条命令都用一次独立同种起始状态的原版运行对照。统一原版验收前，菜单通路和两种命令的实际时序仍待原版核实。

