# 原版信号显示制式

在具备原版许可的已审查工作表上，`opentrack_configure_native_signal_display` 接收
`seed_archive`、`seed_sha256`、`output_archive`、`allow_native_launch`，
以及确切的 `signal_id`、`end_id`、`signal_name`。
`expected_signal_type` 和 `expected_show_type` 绑定原存档和运行时的当前值。
`show_type` 支持原版显示标签 1、2、4、5、6。原版检查器要求标签 4、5、6 通过原版授权检查。

可附带 `signal_type`，在原版主信号和组合信号族（1、2、24、25、26）内切换，
或在预告信号族（3、27）内切换。信号和进路各自使用原版显示码转换及去重逻辑。
回执列出原版修改前后的原始显示码、进路数组 ID 与 End 序列。候选文件冷读核对每组
显示码的原版所有者、顺序，以及排除受控字段后的存档图元图。普通主／组合与预告信号的
互换使用同一入口，边界详见[既有信号的原版跨族换型](native-signal-cross-family.md)。

用存储信号参数入口编辑确切的现有专用信号。降速信号 12、13、14 和请求速度信号 41、42
使用各自的速率参数，13、41 的原版输入 0 存为 100。性能信号 43 使用百分比。
风速信号 47 限制在 −200 至 200 km/h，附加阻力信号 48 限制在 −300 至 300 kN。
惰行信号 49 的两项速度各自保存，低于 1 时原版分别取 100 和 160 km/h。
未提供的参数从原文件保留，冷读验证受控值及其他图元字段。

依据原版 `OTInspector.changeSignalShowType:`（0x5051A8）、
`OTSignalModel.updateModelFromInspector:`（0x5D0134）、
`OTSignalModel.setSignalShowType:`（0x5CF3AC）和
`OTRouteList.signalShowTypeChangedFrom:to:`（0x5B9D50）。
通过白名单桥运行实际原版图元模型，再读回保存文件。统一原版验收还需核对现场画面、
跨族类型变更、专用图元创建和专用信号的原版运行语义。
[原版 Balise 新建和编辑](native-balise-creation.md)覆盖 type 7 的释放位置、释放速度、
预告应答器及控制全部制动动作。释放速度输入 0 时原版保存 40 km/h。
车型性能和惰行类别数组另见[存储信号参数](signal-operating-fields.md)。

## 在方向端新建专用信号

`opentrack_create_native_specialty_signal` 接收 `seed_archive`、`seed_sha256`、
`output_archive`、`allow_native_launch=true`、`end_id`、`related_end_id`、
`signal_name`、`signal_type` 和 `parameters`。源 End 必须是确切接轨的本地
方向端，有互指的配对端，且无既有信号、仪器及始发进路。名称采用本图内未使用的 ASCII。
授权原版隔离编辑进程调用原版信号工具按 End 的位置和朝向创建，再按 Inspector 的规则提交。

| 类型 | `parameters` 字段 | 原版有效值 |
|---|---|---|
| 12、13、14 降速 | `reduction_speed_kmh` | 类型 13 的 0 保存为 100 |
| 41、42 请求速度 | `requested_speed_kmh` | 类型 41 的 0 保存为 100 |
| 43 性能 | `performance_percent`、`acceleration_forbidden` | 显式百分比和加速禁止开关 |
| 47 风速 | `wind_speed_kmh` | 夹限 −200～200 km/h |
| 48 附加阻力 | `resistance_kn` | 夹限 −300～300 kN |
| 49 惰行 | `coasting_lower_speed_kmh`、`coasting_upper_speed_kmh`、`coasting_delay_s` | 速度低于 1 时分别写入 100 或 160 km/h，延迟按原版 float32 保存 |

保存后独立核对新图元 ID、方向端互指、指示组、原版字段和既有对象图，
再用独立原版进程重开并对照拓扑。惰行延迟和图面位置以首次活体回执与归档的二进制浮点字段交叉校验。
手工对照依据为原版信号工具 `mouseDownAt:::`（0x005ccfcc）、参数编辑
`updateModelFromInspector:`（0x005d0134）和惰行的 `setWarningSpeed_kmh:`／
`setSignalDelay:`（0x005cf750／0x005cf86c）。进路信号显示制式仍用上文入口，
按车种的性能和惰行数组用已有工具。原版图面及运行中的减速、性能和惰行效果留到统一验收。
