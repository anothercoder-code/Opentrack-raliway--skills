# PSM、OpenPowerNet 与 PULS 本机预检

适用范围为 2026-11-30 的本机与 `D:\opentrack` 工作区。使用原版 PE、资源、授权记录、目录与可读注册表做静态核对。没有启动原版或合作软件，也没有连接任何端口。

## 本机观察

- Windows 卸载清单列出 OpenTrack 1.7。`OpenTrack.app\OpenTrack.exe` 的 SHA-256 为 `f1274d5c03ac7fe07196c999eb088e6de7414a1da55b0276d3956513c866f104`，与当前已审原版对应。`OTAI\software-authorization.json` 记录 OpenTrack 为 `full`、`active`，已确认一般完整版授权。该记录没有 PSM 对端、OpenPowerNet 或 PULS 的独立权属或许可信息。
- 在普通卸载项、Program Files 顶层厂商目录，以及工作区的 `integrations`、`OTAI\workspaces`、`skills`、`OTData`、`OTProjects` 中，按伙伴名称未发现可确认身份的对端安装包、执行文件、原生伙伴工程或双端验收记录。原版应用目录命中的是自带 `OTPSMController.nib`。其对象资源哈希与 [GUI 静态控件清单](coverage/ui-control-inventory.json) 一致。搜索覆盖上述路径和命名范围，其他位置的安装或远端伙伴状态仍未知。
- 用户目录与工作区中的两个 `Library\OpenTrack\OpenTrack.pref` 都可读。针对原版已识别的 `OT_PSMHostName`、`OT_PSMPSCHostName`、`OT_PSMUsePSC`、`OT_PulsHostName`、`OT_PulsUsePuls` 等键，原始字节及 UTF-16 扫描均无匹配。该结果只说明这两份文件没有直接可识别键。用户级 NeXT 注册表分支读取受限，当前启用状态与实际对端绑定无法从此次预检得出。

## 原版入口和正向验收证据

| 项目 | 已核实的原版行为 | 下一次正向验证须保留的证据 |
| --- | --- | --- |
| #72 PSM 联机编辑与仿真交换 | 原版同时含 PSM 客户端与服务器。`startPSMServer:`（`0x0041d2a8`）调用原版服务器，`psmServerGotRequestWithString:`（`0x0041cf50`）将请求交给本机原版 `OTPSMController`（`0x00590ff0`）。`psmTestRequestToOpenTrack`（`0x0041db58`）与 `psmTestRequestFromOpenTrack`（`0x0041dd6c`）是两个方向的原版测试入口。PSM 是原版自带的角色和协议，两端仍需有真实、授权、可辨认的实例。 | 明确原版和对端各自的角色、版本、授权及工程身份。先取得原版测试请求与对应应答，再用同一工程取得基础设施或时刻表的版本、可用及可编辑状态，最后核对一次受控开始／暂停／停止及双方实际状态。两个原版实例只能为各自的双端组合取证，第三方互通须有相应第三方端的证据。 |
| #73 OpenPowerNet 联合仿真 | `psmUseOPNInSimulation`（`0x00583a58`）同时要求原版 OPN 模式和启用配置。牵引力请求入口 `0x00588bec` 读入车次、仿真时刻、速度、机车、请求牵引力、线路、股道和位置，再根据合作端回传的牵引力计算结果。 | 取得合作软件及共同工程的明确原生身份。对同一仿真步保留原版与合作端共同的车次、位置、请求值和回传有效牵引力，核对原版实际使用的值。至少包含有效牵引请求和受供电限制发生变化的对照，单独观察本地供电图元不计联合仿真。 |
| #74 PULS 速度控制与联动 | `isPULSVersion`（`0x0041e578`）返回原版模式字段。`pulsControlSpeedSetPressed:`（`0x00594494`）和 `pulsControlSpeedResetPressed:`（`0x00594924`）从原版控制面板读取车次和速度，并向 PULS 端发送 SOAP／DIME。原版 `OTSim` 有同一运行的开始、到发及列车位置通知。 | 取得已授权的真实 PULS 对端和同一车次身份。分别保留原版设置、重置的请求与对应对端处理证据，按同一仿真时钟核对速度约束实际生效和撤除。面板内容只能证明输入状态。 |

普通授权原版只读回执确认 PSM、OpenPowerNet 和 PULS 模式均未启用，本机服务器未运行。回执另记录 RTSE／OTD 共用许可判断为否，并复查日常偏好散列。伙伴或绑定仍未知时，保留“条件未证实”状态。 [原版只读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/partner-preflight-46-72-74-9qun0kio/receipt.json)

#72 的回环候选已通过隔离编译。原版 `-psmdebug` 抑制服务自动启动，Foundation 的早期名称解析可能先于桥挂接。因此预检在创建原版进程前停止。回环实测仍需从进程创建时生效的网络隔离和已授权独立域。 [预检说明](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/psm-preflight-72/README.md) · [阻断回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/psm-private-loopback-72-a8fa5p3p/receipt.json)

#72 的原版 SOAP 解析和应答构造已在普通授权原版实测。临时原版对象在内存中处理三条固定输入，两次 watchdog 分别从 `41` 到 `42`、从 `137` 到 `138`，版本应答为 `1.7.6`。单个进程内重复执行得到相同原始应答。探针在应答构造结束，原版服务始终关闭，日常首选项散列一致。工程交换仍等候获授权的对端。 [内存应答回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/psm-memory-response-72-tvp0jb3m/receipt.json)

普通授权会话启动后，桥建立一条双方均为 `127.0.0.1` 的专用 TCP 连接，并在调用 `psmServerRequestFromSocket:` 前关闭临时监听。原版从固定的 393 字节请求读出 watchdog `41`，回包 669 字节，含 `HTTP/1.1 200 OK` 及一条 556 字节的 DIME 记录。独立验收解码 SOAP 得到 watchdog `42` 和模块 `OT`。原版处理器重置临时套接字对象，桥关闭两个 Winsock 句柄。原版服务器始终关闭，日常首选项散列一致。同一工程的联机编辑及仿真交换仍需获授权的对端。 [原版回环收发回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/psm-loopback-response-72-9w2b624y/receipt.json) · [原版套接字处理方法](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/005c44f8_OTServerGenerator____instance__psmServerRequestFromSocket___5c44f8.c:185)

#73 联调前还要核对启动握手。OpenPowerNet 的 1.9.2 发布说明记录，OpenTrack 从 1.9.5 起不再等候 `ready4Simulation`，旧版与新版合作端混用可能需要额外的暂停和开始步骤。OpenPowerNet 1.15.2 的发布说明列出的实测 OpenTrack 是 1.10.6。本台账使用 1.7，仍需匹配版本的授权合作端与双端实测。 [握手变更说明](https://www.openpowernet.de/downloads/RN_OPN_01.09.02.pdf#page=8) · [1.15.2 实测版本](https://openpowernet.de/downloads/RN_OPN_01.15.02.pdf#page=6)

本机原版二进制包含版本串 1.7.6 和日期 2015-04-10，PE 时间为同日。旧版厂商记录将 OpenPowerNet 1.5.5 对应到 OpenTrack 1.7.6 的 2015-03-16 构建，将 1.5.6 对应到 2015-04-27 构建。对照本机构建还需要合作端的明确版本确认。1.5.6 另记录了仿真步长兼容问题，初始双端对照可用其建议的 1 秒步长。 [1.5.5 说明](https://www.openpowernet.de/downloads/RN_OPN_01.05.05.pdf#page=4) · [1.5.6 说明](https://www.openpowernet.de/downloads/RN_OPN_01.05.06.pdf#page=4)

IFB 的公开档案在 1.5.5 和 1.5.6 之间无其他版本条目，1.5.7 明确配套 OpenTrack 1.8.1。IFB 公开客户名单列有北京交通大学，校内可用版本、使用权限和同一工程的双端样本尚待确认。 [IFB 版本档案](https://www.openpowernet.de/documentation.html) · [1.5.7 版本限制](https://www.openpowernet.de/downloads/RN_OPN_01.05.07.pdf#page=4) · [IFB 客户名单](https://www.openpowernet.de/references.html)

IFB 1.5.3 手册第 103 页指出，默认工作区包含教程工程，程序帮助中的 `OpenPowerNet User Guide → PDF-Documents` 提供教程配置及数据库备份 ZIP。该位置可用于核对取得的 1.5.5 或 1.5.6 发行介质是否带有双端样本。当前公开版本目录列出发布说明，尚未取得同期安装包。 [IFB 1.5.3 用户手册第 103 页](https://manualzilla.com/doc/5865402/openpowernet-user-manual?page=103)

本机原版在 `-opn` 分支构建 OpenPowerNet Settings 菜单。启动路径可能同时启动 PSM 服务计时器，`-psmdebug` 抑制该计时器。当前普通授权会话只读回了模式字段。 [原版菜单构造](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/00412cb4_OTController____instance__awakeFromNib__412cb4.c:587) · [原版启动路径](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/00436360_OTController____instance__applicationDidFinishLaunching___436360.c:169)

#74 的历史工程线索为 SBB 与 ETH 的 PULS 90 和 Lucerne 调度研究。2015 年 OpenTrack 研讨会资料分别记录按时间和按位置发送速度建议的 RTSE I 与 RTSE II，供核对当时不同接口的能力范围。PULS 专用对端、协议版本和共同工程仍待确认。 [PULS 90 与 Lucerne 研究](https://archiv.ivt.ethz.ch/oev/research/rescheduling/index.html) · [2015 年速度接口演示第 2 页](https://www.opentrack.ch/opentrack/downloads/IT15rail.OpenTrack.Wuest.pdf#page=2)

本机原版在 `-puls` 分支构建 PULS Settings 和 PULS Control 菜单。打开控制面板加载 NIB，启用开关保存偏好，速度设置和重置由各自回调向合作端发出。 [原版控制面板](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/00594448_OTPSMController____instance__pulsControl___594448.c:19) · [原版启用开关](D:/opentrack/OTUndo/out/decompiled/opentrack/whole-program/functions/00594c04_OTPSMController____instance__pulsUsePulsSwitchChanged___594c04.c:19)

已在专用会话中核对原版 PULS 模式启用、服务未运行和通信未启用。Settings 与 Control Panel 从原版菜单依次打开、截图和关闭。速度设置、重置及其仿真影响仍需已授权的实际对端。 [面板观察和回执](native-partner-mode-status.md#puls-面板观察)
