# 原版 Balise 新建和编辑

## 新建

在当前工作表中选择一对普通本地双顶点。目标方向端必须接轨，且尚未附着信号或仪器、没有起始进路。指定该方向的 End ID 及其配对端 ID。触发信号工具后，图形位置和朝向由原版 End 视图决定。

调用 opentrack_create_native_balise，提供 seed_archive、seed_sha256、output_archive、allow_native_launch=true、end_id、related_end_id 和 signal_name。名称须使用本工作表未使用的 ASCII 文本。release_speed_kmh 为原版有符号整数参数，输入 0 时原版存为 40 km/h。release_at_balise_position 默认 false，distant_signal_balise 和 control_all_braking_actions 默认 true，三项均可显式指定。

工具在隔离原版进程里打开源档副本，用原版信号工具创建视图及模型，调用原版模型 setter 写入类型 7、显示制式 2 和参数。保存到新档后用原版新进程重开，并独立核对 Signal11、图元号、指示组所有者、释放参数和 End 回指。冷读时从图元图中去掉新建 Balise 及对应 End 引用，再和源图元图的指纹比较。已存进路及其对象未改变时才发布。

原版依据为 OTSignalModel 类方法 mouseDownAt:::（0x005ccfcc）、原版构造器 init::（0x005ce45c）、OTSignalModel.setEnd:（0x005ce9ac）、OTGraphicModel.init::（0x004dbfb8）、OTDocument.addObject:（0x0049cbc4）和 OTSignalModel.updateModelFromInspector:（0x005d0134）。统一验收时，先对照原版手工创建与工具创建的两个副本，核对类型、方向、40 km/h 默认和显式参数，再用原版开行核对车次经过应答器后两种释放位置及制动范围选择的实际效果。


## 编辑既有 Balise

`opentrack_edit_native_balise` 使用与新建相同的 `seed_archive`、`seed_sha256`、
`output_archive` 和 `allow_native_launch=true`。在这四项外提供现有信号与两半端的身份，
并在 `changes` 填写至少一项可产生实际变化的参数。例如：

```json
{
  "signal_id": 88,
  "end_id": 40,
  "related_end_id": 41,
  "signal_name": "B88",
  "changes": {
    "release_speed_kmh": 0,
    "release_at_balise_position": true,
    "distant_signal_balise": false,
    "control_all_braking_actions": true
  }
}
```

`signal_name` 核对原版名称，未命名的信号用空串。信号须是既有 type 7，附着于
普通且连接轨段的本地方向端，保有原显示制式与本地指示组。源 End 没有仪器或起始进路。
有额外 Signal 对象所有者或未知端引用时，候选拒绝写入。同一工作表中已有进路经过
该方向端时，已保存进路及其关联随图元图一并核对。

原版 `OTSignalModel.updateModelFromInspector:`（0x005d0134）的 type 7 分支读取
整数释放速度，得到 0 时保存 40 km/h。该规则也适用于原有释放速度为 0 而本次只编辑开关
的场景。原版的 Release、Distant Balise 和加速开关控件分别写入释放位置、预告应答器
及控制全部制动动作的对象字段。原版进入 type 7 分支前会清零历史加速禁止位。
桥按归档前值准确绑定此位，复用原版 setter 和图标刷新，在隔离副本中核对同一信号、
方向端配对、制式、图元位置和指示组。独立归档冷读核对三个开关、速度及加速禁止位，
再比较整张工作表的图元对象图。候选保留原址及其他已存进路。

回执 `edited_balise` 给出原版编辑前后值。`default_release_speed_applied` 记录
是否触发 0→40 km/h。`historical_acceleration_forbidden_cleared` 记录是否清理了已有
历史位。候选按既有工具进行原版第二进程重开及静态轨网比对。
Inspector 面板对照和列车经过应答器的实际制动效果留待统一验收。
