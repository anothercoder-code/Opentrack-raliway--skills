# 在用跨图咽喉新增支线并改接进路

`patch_in_use_cross_document_junction` 在一次工作表候选中处理跨图支线和既有运动。选择
已由相互连接的原版 `OTConnModel` 相连的 A、B 两张工作表。在其中一张或两张工作表的
普通方向端之间新建支线。使用空闲轨腿时，支线在抵达连接器边界前汇回，并保留原线路。
腾满腿、退役旧轨和更换连接器使用下文的明确审查字段。所有改接在发布前校验候选冷读。

1. 在 `patches` 按图档登记已有方向端、精确配对端和有序占用轨腿，再给出新双端顶点、
   原生轨段、方向速度、受影响双分岔的有序轨腿、默认腿和正行程时间。新轨段用局部键，
   同名键以各自图档为作用域。补片 `shapes` 使用经绑定的原生图元模板。
2. 在 `crossing` 填写起始方向端、原正向跨图轨段序列、同一终端的新轨段序列和准确替代
   距离。旧轨使用图档名加 ID，新轨使用图档名加补片键。替代序列须经过每一条本次新增
   轨段，由同一对连接器完成唯一一次跨图。为受到影响的释放组或限速范围锚点，按所属
   Route 片段填 `route_anchor_rebindings`。保留的直接排他链接按原生边 ID 填
   `retained_exclusion_links`。
3. 用 `crossing.route` 精确绑定一条已有主 Route，提供图档、名称、数组 ID、起始端 ID。
   `witness_itineraries` 指定真实依赖这条 Route 的既有交路及新距离。还须有另一条未改
   Route 使用原走行中的至少一个旧专用轨段，作为旧线仍可使用的归档证据。

构图完成后先核对原 Route、Path、Itinerary、保护字段和 continuation 所属图档。随后复用
现有跨图改接入口写入选中 Route 实际变化的主片段或接续片段。Path 与 Itinerary 使用
其原有原生引用解析出新走行，图档未改写这些引用的身份。最终对新旧两条物理链分别按
两个运行方向冷读，复核连接器、信号和端点归属约束、轨段长度与速度、Safety Element
及新各岔腿编号。回执中的 `historical_original_crossing` 对应增建前的旧线，
`retained_original_crossing` 对应增建后的旧线和实际保留岔腿，`patched_worksheets`
记录每张图的新增图元 ID。

## 腾满腿并退役旧轨

在至少一张补片图档的 `release_occupied_edge_ids` 列出要腾出的满腿轨段。每条轨段必须
仍在原路线内、占用所选的满腿方向端，且同时列入顶层 `retire_edges`。退役名单用图档名
和原生 Edge ID；它可另含同侧已审的旧专用轨段。需要删除已完全出清的原有双端时，在
`retire_isolated_ends` 指定原生方向端。未增建的另一侧保留原有有序轨段和跨图边界。

`crossing.route` 加 `crossing.additional_routes` 列出所有需要改变走行的精确主 Route。
原位置的每条未选运动仍须有完整走行。对于保留的 Route、Path、Itinerary 或 Shunting，
只要还有一项使用待退役旧轨，事务就会停止并给出该运动身份。只走部分旧线的纯本地
Route 或调车可用下文的 `local_alignments` 一并迁移。每次仍要求由既有交路
`witness_itineraries` 核对本次改接后的准确距离。腾满腿后从候选归档移除所选旧专用轨段。

有原生排他链接、占用组、仪器或已启用轨阻引用时，以 `exclusion_link_rebindings`、
`occupation_group_rebindings`、`instrument_edge_rebindings` 或
`track_incident_rebindings` 明确原身份及新成员。新增图元用所属图档里的补片键。
监测仪器会核对原方向端、原有序观测列表、新方向端的原版约束、保留的方向码和显示参数。
未失效的排他链接仍用 `retained_exclusion_links`。未获审核的直接引用会阻止轨段或双端退役。

事务用原图核对旧链的两向走行，用内存候选图腾腿建轨、写 Route 主片段和接续片段、核对
Path／Itinerary 及附属依赖，再删除旧轨。腾腿产生的临时未连通图不会写入归档。最终冷读
复核原连接器或明确选中的替代对、保留的原轨和新岔腿、业务引用、已迁移的依赖和实际退役 ID。
`released_occupied_edges` 给出先腾出的轨段，`retirement` 给出从候选删除的原生对象。

## 同一候选中迁移多条本地走行

腾满腿时用 `local_alignments` 填写最多 11 项局部改接。原有的 `local_alignment`
仍可提交单项，每次选择其中一个字段。局部旧、新子段分别属于跨图旧、新序列在同一补片图档的
同向连续片段，且都到达同一原方向末端。不同局部项的旧轨之间及新轨之间各自互不重叠，可共用
端点。每个旧子段至少经过一条明确退役的轨段。新轨可用同图的补片键或既有 ID。

每项用 `document` 与 `start_end_id` 确定补片图档及原方向端，再按走行顺序填写
`old_edge_ids`、`replacement_edges` 和 `expected_replacement_length_m`。在 `routes`
或 `shuntings` 填至少一条精确运动，逐条用 `document`、`name`、`array_id`、`start_id`
绑定。多条普通 Route 和自动 Shunting 共用同一物理子段时，放在同一项，替代轨只建一次。
Route 须完全在该图档内。Shunting 填已有调车的自动 Path 标识。作为具名 Route Overlap
时，须按下节另行核对它的全部原版引用和保护资源。
同一运动在一项内重复选择会中止。它可以在原走行的不同位置各改一段，前提是两段的旧、新
范围各自互不重叠。若原 Route 的局部释放边界或慢行区锚点需要迁移，用本项
`route_anchor_rebindings` 指定。重复审核同一个原锚点或新锚点会中止。

在 `witness_itineraries` 提供确实经过完整跨图改接和各局部项的既有交路与改接后准确里程。
回执把完整跨图项记为索引 0，局部项按输入列表从索引 1 开始。每项至少有一条保存的交路证明
实际走行。一项内有多条运动时，实际运营中的每条须由准确引用它的保存交路见证。
一个交路可以为其实际经过的多条运动提供见证。原版引用经 Itinerary、Path 与 Route 或
自动调车逐级核对。只用作防护的具名 Overlap 由下节的精确原版引用闭包见证。位于不同
工作表的调车原生记录各自在其所有者图档中重绑。

同一原图检查旧走行，同一内存候选检查新走行、逐轨安全单元和原停站位置，再重绑运动、
核对原有保护字段及运营异常。回执 `retirement_movement_closure` 逐条列出原先使用待退
役轨的 Route、Path、Itinerary 或 Shunting 及对应审核索引。候选中任何保存动线仍使用已选
退役轨时停止。最终冷读核对完整动线、保护、续接、排他、占用、监测与退役。回执的
`local_alignments` 列两向几何，`local_rewritten_routes` 或 `local_rewritten_shuntings` 列
实际重绑的运动。共享子段时 `movement_references` 同时列逐条身份与见证，原单运动
回执继续使用 `movement_kind` 和 `movement_reference`。既有跨图 Route 的接收片段可以按下节
单独审核。同一站台区内部迁移仍需独立审核。原版再开与联锁行为仍待验收。

### 保留另一条跨图 Route 的既有接收连接器

当另一条已用跨图 Route 在接收工作表走过同一个局部子段时，将它列在该项的
`receiving_routes`。可以与同项普通 Route、自动 Shunting 共同分享同一替代物理轨段。

| 字段 | 审核内容 |
| --- | --- |
| `route` | 主 Route 的原工作表、名称、数组 ID 和始端 ID。它由原引用进入完整保存交路。 |
| `source_connector` | 该 Route 的原发送连接器，用工作表和方向端 ID 定位。 |
| `fragment_owner` | 原接收连接器及其工作表，也是所选局部子段所在图档。 |
| `expected_receiving_end_ids` | 原接收片段的完整保存方向端序列，按行车方向列出。 |

全局 `witness_itineraries` 至少有一条实际引用该主 Route 的保存交路，给改接后准确里程。
需要随轨迁移的接收释放组或慢行区锚点，仍在该局部项的 `route_anchor_rebindings` 下按
`fragment_owner` 明确选择。候选保留主片段保存端序、说明、保护字段、显示码和
续接索引，保留原双向连接器对。只有接收片段的端序和经审核的释放／慢行锚点可以改动。
`receiving_fragment_revisions` 回执列出原主片段、收段前后数据及使用的局部项索引。

原版 `OTRoute.continuingArray`（`0x005a5594`）从相对连接器的 RouteList 按数组 ID 和
主始端 ID 定位片段。候选要求标识和原名同时匹配。原版 `appendObjectsOfContinuation`
（`0x005a575c`）把接收走行、释放组和区域附入主 Route。冷读逐级核对原 Path、Itinerary
和两个片段。已有整条跨图对照与重定接收连接器的 Route 由顶级 `crossing` 审核。
原版重开及实际运行待统一验收。

#### 保留原同步预约链

对同步预约链中的每条改接 Route，在它的 `receiving_routes` 项里填 `synchronized_chains`。
每项给 `itinerary: {document, name}` 和从头到尾的 `routes`。`routes` 中的每个标识均用
主 Route 的工作表、名称、数组 ID 和始端 ID。要覆盖这条改接 Route 出现的每条完整同步链，
从未设置旗标的头段开始，接上所有连续设置旗标的主 Route。同一条链可以有多个经独立审核的
接收片段参与改接。调用同一 Route 的其他保存交路也要纳入审核。例行的交路距离见证和局部释放／
慢行锚点审核照常提供。

原版 `OTRoute.reservationWithPrevious`（`0x005a64c8`）读取主 Route 编码旗标的 bit 0。
原版 `OTDest.fillElementLists`（`0x00476138`）和
`OTDestGroup.routeForDestIndex:andRouteIndex:`（`0x0047aea4`）使用 Path 引用的 Route 对象。
`addFurtherReservationsFrom:and:forSimCourse:inRouteSequenceArray:`（`0x0047f058`）
从未设置旗标的头段开始，沿原版顺序把连续设置旗标的后续段加入。接收片段的端序列、释放群和区域
由 `appendObjectsOfContinuation`（`0x005a575c`）附到该主 Route。接收片段的保存旗标会原样保留。

候选从同一 Run 的 CourseFile 核对全部相关保存车次的交路选择，并记录目录 SHA-256。相关车次有
多个有序备选时，按下节审核共用的同步走行。存在额外未见证的有向 Path 邻接、完全相同的预约链
重复、缺少普通头段，或链成员另含自动调车头段、隐式终端 Slip 时拒绝。链内共用的实际轨段和
安全单元以及相互排他交集必须保持。链中其余成员的整段走行、保护及锁闭足迹必须保持。
冷读独立重建成员顺序、头尾角色、各主／收片段的保护字段和逐段释放锚点。只有明确映射的
接收锚点可移动，每段释放群数和行车顺序须保持。`synchronized_reservation_chains` 回执按
实际链顺序列出前后内容、关联车次和资源交集，`native_dispatch_verified=false` 标明原版实际
获权、释放触发时刻及动态切换待单独验收。

#### 同一 Course 的多个保存备选交路

同一 Course 的多个选择共用改接段时，在补片顶层填 `reservation_course_alternatives`。
每项列 `course_id` 和按原保存顺序排列的 `ordered_itineraries`，每条给
`{document, name}`。每个涉及的真实同步链仍分别在 `receiving_routes[].synchronized_chains`
明确审核。一个多备选 Course 填一项，涵盖其全部保存选项。

当前支持从同一起点按同一组普通 Route 经过全部已审核同步链，紧接同一条未设置
`Reserve with Previous` 的普通 Route，然后再分叉。所有备选都须保留这段逐条 Route 的完整前缀。
分叉后可走不同线路。候选会查每个备选的始端和完整端序，避免后续路线重新进入已审前缀。
本次改接只动已经审核的接收片段。两个同始端、各自从不同链头开始的备选按下节审核。
自动调车、逆向行车或原版已建立链后在非末段再次择路需要独立核对。

原版 `OTSim.handleDestGroupPreparationOfSimCourse:forDest:`（`0x005e16c4`）按
`OTCourse.destNameArray` 下标加入交路。`OTDestGroup.produceChangeLists`（`0x00478eb0`）
寻找同起端走行（`0x00476c3c`），若为同一 Route 且下一条的同步旗标相同则跳过切换项。
原版还会检查备选末端的临时换向路径。`OTRouteChange.comparePriority:`（`0x005a7bf8`）
比较目标交路下标。实际预约时，`0x0047f058` 和 `0x0047f6a4` 还读当前车次序列、开放／
可达性和 OTD 冲突等条件。

回执 `reservation_course_alternatives` 列原保存顺序、共享链、分叉后继、Course 运行参数及
其对象指纹。冷读逐备选重建已审链和共用前缀。若同次事务迁移了故障定位，发布前再核对最终
CourseFile 中的全部车次对象与原目录一致。原版实际选择、获权和动态切换待实跑，回执记录
`native_switching_verified=false`。

#### 在同一出发端选择两条不同的同步预约链

同一 Course 恰有两个有序备选时，可在 `reservation_course_alternatives` 的该项增加
`branch_at_chain_head: {fork: {document, end_id}, rejoin: {document, end_id}}`。
两个选择沿相同原有 Route 到达 `fork`，由不同的主 Route 开始各自的同步预约链。
两个头段的 `Reserve with Previous` 均关闭，其后每个链成员均启用该旗标。两支经过各自的
轨段后在 `rejoin` 接入同一个同步链尾部。待改接的接收片段须位于这个共同链尾部，之后须是
同一条未设同步旗标的普通 Route。两条真实链仍各自在 `receiving_routes[].synchronized_chains`
明确审核。

原版 `OTDestGroup.produceChangeLists`（`0x00478eb0`）按完全相同的方向始端找到两个不同主
Route 的切换项。`tryToReserveRouteAtPosAndPreventBraking…`（`0x0047e8f0`）和
`tryToReserveDistanceAtRouteBeginning…`（`0x0047e51c`）在未确定车次进路时调用候选名单，
分别把可达候选的交路和头段索引交给原版联锁。进入每条已选同步链后，
`0x0047f058`／`0x0047f6a4` 按原旗标和事件条件逐段处理；递归过程中另一路径的候选分支受
当前位置接近选项末端等条件约束。这里实现的是在同一始端选链。

候选分别核对两套完整同步链、各成员的释放组、走行和保护。同次改接须保留两支独立走行的
原有向端序、实际轨段、安全单元和排他足迹，只有共同链尾部可按本工作流改接。分支只能共用
原样保留的起止边界安全单元。其他分支共用轨段、回入已审区段、分支本身另有具名 Overlap
或增加分叉超出覆盖。共同尾部的具名保护仍可按下节独立审核。

Course 回执的 `branch_at_chain_head` 列出两支、共用尾部、资源交集和原版候选所用的
零起算交路／进路索引。两套 `synchronized_reservation_chains` 各自列原图和冷读结果。
`native_switching_verified=false` 表示当次原版实际尝试顺序、获权和动态切换待实跑。

#### 在同步预约链保留尾段原具名 Overlap

在对应的 `synchronized_chains` 项填 `retained_tail_overlap`。字段沿用下面的
`shunting`、`route_bindings`、`expected_old_end_ids`、`expected_old_edge_ids` 和
`expected_old_safety_element_ids`。用 `route_bindings` 指向链尾主 Route 和原保存锚点。
同一条链可由多个接收片段声明，保护审核填一次即可。重复填写须完全一致。尾段可参加接收
改接，也可在改接链前部时原样保留。保护 Route 的全部同步引用都须以同一保护尾段审核。

原版 `OTSecurityArray.getOverlap`（`0x005c20b4`）在主 Route 上取保存名及起点。
`getOverlapWithName:andOverlapArrayStartEndID:`（`0x005c213c`）使用展开后的末端，或在
该末端所属工作表按保存 ID 定位锚点。原版 `OTDest.fillElementLists`（`0x00476138`）
将保护边和释放延迟放入该 Route 的 `OTSlipInfo`。`testFurtherReservations…`（`0x0047f6a4`）
对同步参与 Route 执行 `checkSlipEdgesAndXLinksForRoute:forSimCourse:`（`0x0047719c`）。
`OTDest.unreserveSlipEdgesOfRoute:ofSimCourse:show:timeAfterStep:`（`0x004771fc`）
根据保护释放延迟立即释放或安排原版的 `OTSimProcessOverlapUnreserve`。主 Route
释放群与保护延迟分别校核。接收片段单独保存的具名引用保留其独立归档用途。

候选要求一处固定、主片段实际引用的尾部保护。保护锚点、边序、计时、完整锁闭成员和排他链接
均须保持。保护走行不得回入链中既有物理顶点，或与任一普通链成员共用轨段、安全单元及
排他资源。回执 `synchronized_reservation_chains[].retained_tail_overlap` 报告原和冷读后的
保护证据及锁闭资源，并记录 `native_reservation_observed=false`。

#### 在同步预约链保留中段具名预查

若第二条到倒数第二条 Route 的主片段原已保存具名 Overlap，可在
`synchronized_chains[].retained_precheck_overlaps` 按原 Route 确认。每项使用相同的
`shunting`、`route_bindings`、`expected_old_end_ids`、`expected_old_edge_ids` 和
`expected_old_safety_element_ids`。每项的 `route_bindings` 给唯一主 Route、原片段所有者和
原保存锚点。同一声明中的中段与尾部可同时保留。候选按保存 Path 和 Itinerary 核对同一保护作为
中段或链尾出现的完整范围。改变同一引用在不同链中的角色需独立审核。

原版 `OTDestGroup.testFurtherReservationsFrom:and:forSimCourse:inRouteSequenceArray:`
（`0x0047f6a4`）构建同步预约候选时，在追加各 Route 前调用
`checkSlipEdgesAndXLinksForRoute:forSimCourse:`（`0x0047719c`）。真正提交保护的
`OTInterlock` 入口（`0x0050de4c`、`0x0050d0d8`）读取临时提交序列的
`lastObject`，由它取得保护边并设置对应安全单元的车次所有者和 `occState=3`。
`OTSimProcessOverlapUnreserve.run`（`0x0066142c`）对指定 Route 调
`tryToFreeSlipEdgesOfRoute:ofSimCourse:show:`（`0x00477308`）。后者要求同车所有权及
`occState=3`，因此该释放入口也不能证明完整同步提交中间成员独立获权。
回执将中段列为 `synchronized_primary_reservation_precheck_overlap`，表示它参与
可用性检查。原版动态获权及释放仍待验证。

保护走行须固定。中段仅可与紧随 Route 在原出发方向端共用首个安全单元，两条实际轨段须各自
独立。冷读核对共用单元身份与全体原成员、所有其他链内轨段及资源、相互排他关系，以及正常
Route 的有序释放群。多条具名保护之间须各自使用独立的轨段、安全单元和排他资源。
所有保护回执均保留原声明和冷读证据。递归保护、隐式终端 Slip、仅在接收片段归档的具名引用及
中段独立获权超出本支覆盖。

#### 保留原具名 Overlap

当具名 Overlap 保存于主片段时，在 `receiving_routes` 的该 Route 中提供
`retained_named_overlap`。选择原 `shunting`、全部 `route_bindings`，以及
`expected_old_end_ids`、`expected_old_edge_ids`、`expected_old_safety_element_ids`。
字段与下节的原保护走行相同。接收片段改接后，Route 的实际终端、保存锚点和原自动调车身份须一致。
核对原有向走行、逐轨坡曲和速度、排他链接、锁闭安全单元的成员和轨槽，以及调车保护与计时参数。
候选重新计算所有引用 Route 同保护段的占用及排他交集，发现物理回入或资源相交会拒绝。

原具名引用若仅保存在接收片段，使用独立 `retained_receiving_archive_overlap`。
只接受该调车由这一个接收片段引用、主片段具名字段为空的保存态。它按原末端和锚点绑定
同一调车，回执将用途标为 `receiving_fragment_archival_reference`，并记录
`native_reservation_observed=false`。这个回执表示原图档引用的保留结果。

原版 `OTDest.fillElementLists`（`0x00476138`）向模拟 Route 读取 `hasOverlap` 和
`getOverlap`，并取得具名保护的释放时间。`OTSecurityArray.getOverlapWithName:andOverlapArrayStartEndID:`
（`0x005c213c`）从展开后的末端或明确锚点查询调车表。续接组装
`appendObjectsOfContinuation`（`0x005a575c`）附入接收走行、释放组和区域。
此处支持同一保护段原样保留。同步预约链的固定尾部保护和中段预查按前两节审核。
移动保护走行、改变锚点和合并隐式 Slip 需另行审核。

### 保留具名 Overlap 的本地调车改接

在 `local_alignment` 或 `local_alignments` 的 `shuntings` 选择确切自动 Path，再用顶级
`named_overlap_reviews` 逐项核对。同一个自动调车走行可以有多个经审核的局部片段。

| 字段 | 审核内容 |
| --- | --- |
| `shunting` | 原 Shunting 自动 Path 的工作表、名称、数组 ID 和首端。该身份和所有者原样保留。 |
| `route_bindings` | 完整列出直接引用它的主 Route。每项给确切 `route`、保存引用的 `fragment_owner` 和 `expected_stored_anchor_id`。`-1` 表示原版按末端解析。 |
| `expected_old_end_ids`、`expected_old_edge_ids`、`expected_old_safety_element_ids` | 原完整 Overlap 的有序方向端、实际轨段和逐轨安全单元。 |
| `expected_new_ends`、`expected_new_edges` | 改接后完整 Overlap 的有序方向端和轨段。可使用同图既有 ID 和本次补片键。 |
| `expected_new_safety_representative_edges` | 每条新走行轨段对应一个代表轨段。每个安全单元的代表是该单元在新边序中首次出现的轨段。共享同一单元的多边使用同一个代表。冷读会返回实际分配的逐轨安全单元 ID。 |

每个 Route 的全长走行须仍在 Overlap 首端终止。候选分别核对两段不存在物理回入、共用轨段、
共用安全单元或经排他链接相交的锁闭资源。可核对普通主 Route 和原主片段保存具名引用的
既有跨图 Route。具名引用仅存于接收片段、锚点实质变化、递归保护以及同步预约链仍需独立审核。
保护用调车若也由 Itinerary 实际走行，须提供准确里程的交路见证。只承担保护的调车用
`route_bindings` 闭包见证，并在回执标出。`named_overlap_revisions` 列原、新完整边序、
安全单元、排他足迹、释放及预约时间和原版调车速度。

原版 `OTSecurityArray.getOverlap`（`0x005c20b4`）和
`getOverlapWithName:andOverlapArrayStartEndID:`（`0x005c213c`）从末端图档及锚点的
调车表解析具名保护。`OTRoute.appendObjectsOfContinuation`（`0x005a575c`）将接收端走行、
释放组和区域附入主 Route。原版保存重开及仿真中实际预约、释放待统一验收。

## 同一候选中同时更换连接器

在腾满腿请求的 `crossing.connector_replacement` 提供下列字段。两对端点都按
`crossing.start_end` 的行车方向填写，`a` 为原出发图档，`b` 为原接收图档。

| 字段 | 内容 |
| --- | --- |
| `old.a`、`old.b` | 旧互反连接器的 `{document,end_id}` |
| `replacement.a`、`replacement.b` | 替代连接器半端的 `{document,end}`。已有半端用方向端 ID，补片新半端用 `{vertex,half}` |
| `release_boundary_rebindings` | 原边界释放组需移位时，逐侧填写 `{old:{document,end_id},new:{document,end}}`。这里填写的是与连接器成对的普通方向端 |

可使用完全属于原工程的另一对互反连接器，也可将两个明确审核的空闲普通半端转成原生
连接器。新建的连接器半端自身无轨腿，配对半端须接补片中新建的轨段。这样的单侧补片
可由一个旧轨附件端与一个新图界端组成。替代后的两向走行必须经过同一对新连接器，
到达原方向端，并匹配 `expected_replacement_length_m`。

`retire_edges` 必须明确包含旧连接器两侧的全部原入腿。其中确实占满选定附件端且需
腾出的轨段写入相应补片的 `release_occupied_edge_ids`。若该轨段直接接到待退役
连接器的配对端，也可在本事务先腾出。旧连接器的相邻轨段退役后，旧连接器和配对半端
一并移除。接收侧早已有替代线时，只需对实际需要铺新线的一侧提供补片。

移除旧边界前先按所选主 Route 迁移接收端 continuation，以及明确审定的占用组、排他
链接、测量仪器和事件绑定。其他释放组和慢行区锚点使用原有
`crossing.route_anchor_rebindings`。剩余运动如仍经过被替换图界或退役轨，会阻断整个
候选。冷读逐项核对新旧连接器、续接所有者、正反走行、保留轨道、有关依赖和已退役 ID。
查看 `connector_pair_replaced`、`retired_connector_pairs` 和 `crossing_rewritten_routes`
核对这次更换。

## 保留在用站区边界

腾满腿时，可以在 `station_boundary_reviews` 审核并保留一侧的原生站区附件端，接入站区
以外的新轨。在每张补片图档最多写一项，也可与连接器更换同用。字段如下。

| 字段 | 审核对象 |
| --- | --- |
| `document`、`station_id` | 图档及其实际原生 StationModel |
| `attachment_end_id` | 本次选区外端的普通 type-1 方向端，作为补片已有附件端 |
| `released_boundary_edge_ids` | 本附件端确实腾出并退役的旧出入区轨腿 |
| `expected_reference_end_ids`、`expected_area_end_ids` | 该 StationModel 全部既有 type-2 参考端及 type-1 区内端 |
| `expected_platform_edge_ids` | 两个存储方向端均引用同一 StationModel 的全部既有区内 Edge |
| `expected_stopping_itineraries` | 经过此站参考的全部保存交路。至少一条选中改线交路须有可核对的实际停车区段 |

旧腾腿轨和新接入轨都按在用站场轨道集合的 `boundary_approach` 规则审核，恰有一端
属于此站、另一端为空站区。保留相同的已有方向端、配对、原站区及内部轨段。冷读一并
核对已保存的停车信号、停车轨段、站台范围和有效长度。换线后的走行累计里程另列。
回执 `retained_station_boundaries` 给出保留的站区图元、退役和替代的区界轨，以及逐交路
停车几何。

## 同次发布切到已有备用股道

在完整项目发布入口 `opentrack_prepare_geometry_edit_candidate` 选
`profile: in_use_reconnection`，并提供可选的 `platform_switch`。几何 bundle 使用上述
单次跨图、腾满腿、旧轨退役流程。两条 Itinerary 均须在原图已经保存并在补片后保留。
使用者以已有 Path／Route 设计明确选定备用股道。

| 字段 | 审核对象 |
| --- | --- |
| `station_document`、`station_id`、`station_sign` | 两个普通站参考端所属的同一工作表及原生 StationModel |
| `source_itinerary`、`target_itinerary` | 原交路与备用股道交路的准确名称 |
| `source_berth`、`target_berth` | 分别给出 `{reference_end: [document,end_id],track_id,stop_edge_id,stop_signal_id}`。停车 Edge 取按该车编组解析后的实际车头停车边 |
| `courses` | 逐车填写 `{course_id,visit_index,expected_timetable_track_id}`。原时刻表行未限制股道时填写空字符串 |
| `retained_course_ids` | 明确列出仍引用原 Itinerary 的全部其余 Course，包含停用或多选交路。没有则填写空数组 |
| 外层 `witnesses` | 为每个换股车次给出以原 Itinerary 命名的见证，`before_edges` 和 `after_edges` 为本次补片对应同一方向的完整旧链和新链 |

所选车次须启用并原先只用该原交路。每车可切换一个中途有计划停车的时刻表行。工具
按编组实际长度和原生停标规则计算两股道的停车位置，核对完整停止范围、股道 ID 和
有效长度。两股停车区须不相交，且其站区图元和停车几何在补片前后均一致。
交路经过的其他停车位置、计划时刻和既有连接由常规 Course 股道切换校核。需要同时改变
物理联挂／解编占用或编组方案的场景会中止发布。

候选只将选中车次绑定到目标 Itinerary，并把准确时刻表行固定到目标股道。
冷读对照 Course 与 Timetable 的其余各行各字段，重新核对最终图档中实际跨越新咽喉
的方向腿，随后完整工程一次发布。回执 `platform_switch` 记录实际参考端、停标、
停车 Edge、停车区和车次，`reconnection_witnesses` 同时记录换股前后交路。
执行方可以用最终候选哈希及 `native_directed_passage_legs` 做原版行车验收。

该流程处理两张原已连接的工作表、一次跨图跨度及所选普通岔腿。选择更换连接器时，
旧连接器随本次候选退役。新建备用站台、搬迁站参考、拆改内部站台区段或移动停标仍需
相应独立的几何编辑流程。当前完成源码与静态审查，原版图面和行车结果待统一验收。
