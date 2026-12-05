# 用原版时刻表搜交路

调用 opentrack_search_native_course_itineraries，提交 project_directory、run_file、该次运行引用的完整 source_sha256、course_ids 和新的 output_courses。显式启用 allow_native_launch。工程以运行配置绑定，工作表、时刻表和课程目录都由隔离副本提供。原版使用开档形成的交路池，按原版本的时刻表匹配规则为所选车次追加交路。

回执记录每个车次的站序记录数、原有交路、原版追加顺序和输出 SHA-256。发布前冷读新目录，核对交路存在性和顺序、全部原有车次及其字段、课程类别及其他目录结构，以及源工程的完整哈希。输出路径为本机 ASCII 路径下的新 .courses 文件，可复制到下一阶段的独立候选工程。原版验收应覆盖无匹配、完整匹配、部分匹配和分段图档，并检查所选车次在实际开行时使用的交路。

