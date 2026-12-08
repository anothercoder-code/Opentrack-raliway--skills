# 能力范围与证据 / Capability Scope and Evidence

本 Skill 面向 **OpenTrack 1.7** 工程的检查、编辑、编排和验收。铁路仿真由原版 OpenTrack 执行。业务操作需要任务与数据权限，原版 OTD 联调还需要原版接受对应的模块授权。

## 选择入口

| 任务 | 可用入口 | 输入和边界 |
| --- | --- | --- |
| 检查工程和编排任务 | `ai` profile 的工程、存档与拓扑检查工具，以及 `opentrack_get_railway_capabilities`、计划编译、预览、执行和发布入口 | 核对实际图档、目录、对象 ID、方向与依赖。运行时以发现结果和输入 schema 为准。 |
| 编辑原生存档与创建候选 | 受控工程初始化、几何和设施编辑、Route/Path/Itinerary、信号、编组、车辆、时刻表、联锁资源和运行配置工具 | 支持各入口声明的对象及字段。使用经授权的输入，绑定源哈希，写入后回读。通用实站编译和任意复杂图形自动推断仍有缺口。八个旧几何入口保持封存。 |
| 原版建造咽喉和搜路 | `opentrack_build_native_throat`、`opentrack_search_native_routes` 和可选的白名单运行时桥 | 支持菱形交叉、单交分、双交分、交叉渡线和四股道梯线。适用于受指纹约束的原版 Windows x86 运行时，使用 SHA 绑定的非空种子与新目标。搜路需指定有向始端 End，结果可按保存的 Route 选择器接入 Path 和 Itinerary。 |
| 运行和核验 | 原版仿真任务控制、运行输出核验、白名单桥的暂停读数及单步推进 | 实跑绑定运行配置、图档和输入哈希。暂停读数可核对指定安全单元所有者、占用状态和请求队列。采样分辨率取决于仿真步长，步内的顺序需要相应原版事件佐证。 |
| 实时 SOAP/OTD | 独立的 `native_otd` 客户端、回调记录器和菱形交叉联合验收脚本 | 专用候选脚本依赖经授权的指定种子工程和图形资源。受控路径绑定候选图档、始端及原版 Route ID，按同次运行保存报文、回调与桥读数。离线测试已覆盖命令结构与判定条件。受测安装在 OTD 专项授权时退出，原版预留、取消、释放回调和接管均待验收。 |

[工具快照](coverage/ai-toolbox-status.json) · [详细任务族与缺口](advanced-original-function-gaps.md) · [白名单桥](../native-runtime-bridge/README.md) · [实时 OTD](native-otd-live-control.md)

## 已有原版证据

- 五种咽喉模板均有原版加载及图形核查记录，选定运动通过原版仿真。受控案例验证了原版搜路、保存、重新打开及将搜出的 Route 接入既有 Itinerary。覆盖限于已核验的种子、图形和运动。
- 南京南站示范模型同图档双向 **56/56** 趟通过原版核验，每方向覆盖 28 个站台面。站台面按指定位置停车、发车和终到核对，两个方向使用不重叠时段。轨道拓扑来自公开资料，若干运营参数为示范值。实际配线、联锁、纵坡和运营参数须以运营或设计资料另行确认。
- 南京南东咽喉菱形交叉的有互斥及隔离对照记录了首次获权、物理出清、释放和后车接管。有互斥场景中后车在先车释放后 **0.18 秒**获权。桥读数约每 **0.2 秒**采样。补充场景观察到 A 绿、B 红及 A 回红，B 接管时的绿灯缺直接画面。此处运行使用原版正常仿真，SOAP 实际控制和回调另行验收。

## 验收口径

静态检查、候选发布与存档回读、原版加载与保存后的重开、仿真输出、GUI 灯色和实时 SOAP 效果分别判定。HTTP 200 表示传输确认。SOAP 取消根据未执行的预留请求在激活前从队列移除来核对，走行释放根据列车出清、原版释放回调及随后获权来核对。回调记录需结合受控原版进程与同次运行状态。离线回读已补齐此前静态复核指出的四项缺口：启动握手须与封存的版本、看门狗应答及受控监听进程一致；完整输入清单须与候选源、重定位回执和冻结输入逐项吻合；每条原版控制命令须为 HTTP 200 空响应体且无漏记请求；取消用例要求从取消前读数到激活后读数逐步连续由 A 持有、无观测缺口且被取消请求不再出现。以上仅为离线判定规则，尚无原版 OTD 实跑证据。[验收层次](acceptance-levels.md)

## English summary

The Skill covers project inspection, semantic planning, reviewed archive edits, candidate publication and original-application verification. The optional Windows x86 bridge supports five bounded throat templates, route discovery from explicit directional Ends, native saves and paused simulation observations. The Nanjing South demonstration verified all 56 bidirectional runs across 28 platform faces in non-overlapping direction windows. A selected diamond-crossing case recorded exclusive authority and a 0.18 s handover. The tested installation rejected OTD startup during its module authorization check. Live SOAP reservation, cancellation, release callbacks and handover remain pending. See each linked reference for the input contract and evidence requirements.
