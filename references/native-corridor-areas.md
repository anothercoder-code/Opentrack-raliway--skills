
# 原版运行图区块与图例

使用 `opentrack_inspect_native_corridor_areas` 读取已有 `.otsimcor`。
以相对于数据根的 `source.path` 和源文件 `source.sha256` 指定目标。回执包含
图例选项、区块顺序、零基索引、每行 SHA-256、边界与原生样式。已有档案的颜色
保留原生格式，读值包含已审查颜色空间及分量。

用 `opentrack_edit_native_corridor_areas` 预览或发布。`operations` 按顺序执行。
`create` 追加新区块，`edit` 修改现有区块，`duplicate` 复制所选区块及样式并
用显式名称追加，`delete` 删除该区块。已有区块的 `selection` 使用读取结果的
`index` 和 `area_sha256`，请求字段名为 `expected_area_sha256`。索引绑定原档，
同批删除或追加其他条目不会改变选择身份。

| 字段 | 原版含义 |
|---|---|
| `name`、`enabled` | 图例名称与区块启用状态 |
| `from_distance_m`、`to_distance_m` | 沿运行图的物理米数。原版面板以千米显示。两端填反时按原版规则调换。显式 `null` 清空单侧 |
| `from_time_s`、`to_time_s` | 带日偏移的绝对仿真秒。显式 `null` 清空单侧 |
| `filled`、`patterned`、`fill_rgb`、`pattern_rgb` | 填充和斜纹显示开关及 RGB 颜色，通道为 0–255 |
| `fill_alpha`、`pattern_alpha` | 可选不透明度 0–1。应用到已有校准灰阶或 RGB，其他颜色空间改不透明度时需同时提供 RGB |
| `show_legend` | 运行图原版 Legend 开关，省略即沿用源值 |

本例预览新增跨午夜区块并开启图例。

```json
{
  "source": {
    "path": "OTAI/workspaces/example/OTDocuments/Original.otsimcor",
    "sha256": "<原文件的 64 位十六进制 SHA-256>"
  },
  "operations": [{
    "action": "create",
    "area": {
      "name": "Night work",
      "enabled": true,
      "from_distance_m": 1250,
      "to_distance_m": 6500,
      "from_time_s": 85800,
      "to_time_s": 87600,
      "filled": true,
      "patterned": true,
      "fill_rgb": [220, 218, 190]
    }
  }],
  "show_legend": true,
  "preview_only": true
}
```

以 `preview_only: false` 和显式新 `target_path` 发布单份运行图文件。
使用该文件作为原版运行输入时，应使 `.run` 的 Train Diagram Document 指向新文件。
区块存档以 `OTCorridorArea0` 原版编码顺序写入，保留仿真事件、拓扑、既有绘图参数
和未触及的记录。原档版本 11 或 12 加区块时，按原版解码默认值迁移到版本 13。
版本 11 的实际时刻表显示沿用原版默认开启。图例独立保存，可只改图例。存档中的 `areaType` 既有数值会保留，新记录使用原版
默认的 `-1`。原版区块检查器提供启用、边界、名称、填充和图案这些编辑项。

原版编码依据 `OTCorridorArea.encodeWithCoder:` 0x713884、解码 0x71375c、
`OTCorridorDocument` 编码 0x4446f0、图例位 0x4456c4 和 `OTTInspector`
区块字段处理 0x6b768c。图例根据已启用区块的顺序和名称绘制（0x44741c）。
原版验收覆盖区块编辑前后的时间和里程轴裁切、图例顺序、填充和图案、Save Picture 的 EPS 与 TIFF、原版重存及新进程重开。重存时原版可能改写 `areaPattern` 整数字段的高位字节，图案开关由低字节决定。证据见验收台账 #44。

