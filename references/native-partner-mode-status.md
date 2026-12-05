# PSM、OpenPowerNet 与 PULS 原版本机模式回读

`native_partner_mode_status` 在桥管理且通过原版 `isLicensed` 检查的 OpenTrack 进程中接收空参数对象。返回当前进程号、原版模式与本机启用状态，供后续联机验收定位启动模式差异。传入 `check_rtse_otd_startup: true` 可额外读取原版共用启动检查的布尔结果。

| 回执字段 | 原版证据与含义 |
| --- | --- |
| `psm_mode`、`opn_mode`、`puls_mode` | `OTController.psmMode`（`0x41e454`）、`opnMode`（`0x41e46c`）和 `isPULSVersion`（`0x41e578`）分别直接返回进程的模式字段。 |
| `server_is_running` | `OTController.serverIsRunning`（`0x41d2f8`）读取应用的原生状态标志。`serverWasStarted`（`0x41d2c0`）在原版生成器通告启用时置位。此字段表达原版控制器的本机标志。 |
| `partner_controller_state` | `OTController.psmController`（`0x422598`）直接借用主 NIB 的应用 outlet。存在且属于原版准确类时返回 `present`，缺少对象时为 `absent`，运行时类不匹配为 `unexpected_class`。后两种情况下，三个合作端开关返回 `null`。 |
| `psm_use_opn` | `OTPSMController.psmUseOPN`（`0x583a48`）直接返回活动控制器保存的 OpenPowerNet 启用位。 |
| `psm_use_opn_in_simulation` | `OTPSMController.psmUseOPNInSimulation`（`0x583a58`）在启用位与当前原版 OPN 模式同时为真时返回真。 |
| `puls_use_puls` | `OTPSMController.pulsUsePuls`（`0x5948f4`）直接返回活动控制器的 PULS 启用位，须结合 `puls_mode` 判断本机模式。 |
| `rtse_otd_startup_entitled` | 原版 `OTController.checkRTSEandOTDLicenses`（`0x41fe78`）的布尔返回值。接入前核对原版方法地址和签名，回执只保留检查结果。 |
| `peer_status` | 固定为 `not_observed`。实际对端身份、授权、连接、双端请求与响应、仿真影响属于后续正向验收。 |

缺少原版应用控制器时返回 `NATIVE_PARTNER_MODE_UNAVAILABLE`。原版许可门返回假时返回 `NATIVE_OPERATION_UNLICENSED`。读取过程只调用上表审定的原版 getter 和桥的身份检查，适用于已经按正式方式启动的原版进程。真实对端所需证据见 [本机预检与验收范围](native-partner-preflight.md)。

普通授权原版已回读三种模式和服务器标志，均为假。原版 RTSE／OTD 共用许可判断为否，日常首选项散列复查一致。台账的联机项仍需实际合作端验证。 [原版只读回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/partner-preflight-46-72-74-9qun0kio/receipt.json)

## PULS 面板观察

`RuntimeBridgeSession(..., inspect_puls=True)` 单独启动原版 PULS 模式。会话要求原版许可通过，并在原版中核对回环主机、通信关闭、保持连接关闭和本机服务未运行。`native_puls_panels()` 读取当前状态。`settings` 和 `control` 通过原版 `Info` 菜单打开对应面板，`close` 隐藏由本次会话打开的面板。一次只允许一个 PULS 面板。会话内可额外读取 `health` 和空参数的 `native_partner_mode_status`。

已在原版依次核对 Settings 的端口、超时、通信开关与服务状态，以及 Control Panel 的车次和速度栏。两面板分别截图并关闭，首选项散列复查一致。其余联动验收需要兼容的授权对端及共同仿真工程。 [回执](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/puls-inspection-74-bw5ge7hg/receipt.json) · [设置截图](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/puls-inspection-74-bw5ge7hg/settings.png) · [控制截图](D:/opentrack/OTAI/workspaces/batch3-live-bridge-20261202/evidence/puls-inspection-74-bw5ge7hg/control.png)
