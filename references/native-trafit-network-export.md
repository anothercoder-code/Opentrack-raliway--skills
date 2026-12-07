# 原版 trafIT 网络导出

原版公开动作是 `OTController.exportNetworkDataTrafit:`（`0x4306d8`），由 `OTOutputController.exportNetworkDataTrafit`（`0x5332a4`）打开原版另存窗口并写入网络 XML。菜单受原版可保存版本状态检查约束。原版文件使用 UTF-8 声明和 `<!DOCTYPE trafit SYSTEM "trafit.dtd">`，根元素大小写为 `trafIT`。网络导出生成一件 XML。

## 原版另存和独立冷读

1. 在合法授权覆盖的白名单桥会话中，只打开一张已保存、未改动的本地闭合工作表。记录磁盘 SHA-256。原版导出会扫描会话全部工作表，当前桥限制为单张，排除跨档连接器。
2. 调用 `native_trafit_network_export`，传 `action="start"`、`doc_handle`、`source_sha256` 和在本地现存目录中的全新 `target_path`。目标扩展名为 `.xml`。预约回执的 `native_save_path` 是本次唯一暂存文件。
3. 在原版另存窗口保存到 `native_save_path`。再以 `action="status"` 和同一 `job_id` 获取状态。原版写出、格式前缀和摘要核对后，桥将文件移至预约目标，回报 `native_file_written` 及 `xml_sha256`。取消或另选路径时，预约处报告无产物。桥通过唯一暂存文件核对本次产物，保存窗口内填写的路径由操作员确认。
4. 将 `source_path`、`source_sha256`、`target_path` 和 `xml_sha256` 交给 `opentrack_verify_native_trafit_network_export`。独立读取这两份文件并核对六个集合。解析过程去掉已识别的外部 DTD 声明，避免读取外部文件或访问网络。

| 集合 | 冷读核对 |
| --- | --- |
| `itineraries` | 交路名称、描述及有序径路引用。 |
| `paths` | 普通径路名称、描述、首半端、连续进路引用，以及原版单体调车径路的调车体引用。 |
| `routes` | 名称、描述、第一半端、按序的原版信号 aspect 短码和方向半端。回执另列档案的 `array_id`。 |
| `shuntings` | 原版实际导出的调车体、首半端和有序顶点。 |
| `vertices` | 工作表主体、方向半端 ID、顶点名称、站码、伙伴半端及两条可选的轨段引用。 |
| `edges` | 源轨段 ID、原版 `end1`／`end2` 顺序、物理长度和图档主体。 |

原版运动对象 XML 的 `id` 为首半端 `identification`，因此引用按图档主体、首半端和名称核对。独立冷读用存档内的真正局部 `array_id` 解析原引用，再与对应的 XML 三元身份核对。信号 aspect 对照目前覆盖已复核的原版显示分支，显示类型 5／6 的非零码需要补充静态映射。跨档、调车多体径路和未解析本地引用超出本次候选范围。

原版 Save 与 Cancel 已验证，独立冷读核对网络、路径、交路及原版 ID。原版两遍导入也已使用隔离夹具验证，厂商样本及外部系统互通仍待核对。对照见验收台账第 14 项。
