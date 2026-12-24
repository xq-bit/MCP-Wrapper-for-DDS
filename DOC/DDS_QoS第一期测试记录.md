# DDS QoS 第一期测试记录

## 1. 测试概要

- 测试日期：2026-09-10 至 2026-09-11
- DDS 产品：ZRDDS 2.5.0
- 平台：Windows x64，Visual Studio 2022 v143
- 主工程：`D:\ZRDDS\demos\MCPDemo`
- 动态类型：`uploads/TestA.idl` 中的 `struct TestA`
- 跨进程测试端口：45920 和 45921

本记录只描述已执行的构建和测试，不代替 API 设计。接口参数和策略语义见
`MCP接口说明.md` 和 `DDS_QoS第一期功能分析.md`。

## 2. 构建与静态测试

### 2.1 C++ 构建

`DDSService.sln` 的以下配置均构建成功：

- Debug | x64；
- Release | x64；
- `DDSService.exe`；
- `TaskQueueDemo.exe`。

Debug 链接时仅有 ZRDDS 库使用 `/LTCG` 导致 `/INCREMENTAL` 被忽略的
`LNK4075` 警告，无编译或链接错误。Release 构建无警告、无错误。

### 2.2 Python 和 FastMCP

- `compileall` 通过；
- `unittest discover -s tests -v` 共 44 项测试全部通过；
- 覆盖 MCP 参数转发、QoS JSON 编码、任务队列工具、模型工具回答、Web API
  和多会话隔离。

### 2.3 Vue 前端与 Web API

- `npm run build` 成功；
- Vite 生产构建成功生成 `frontend/dist`；
- Web API `/api/health` 返回 HTTP 200；
- Web API `/api/snapshot` 能正确读取空的本地 DDS 实体快照和已完成任务。

### 2.4 远程模型对话链路

使用仅存在于测试进程环境变量中的 SiliconFlow API Key 发起一次真实对话请求。模型
成功取得 FastMCP 工具列表，随后产生工具调用，MCP `CallToolRequest` 被执行，并返回
固定自然语言结果。API Key 未写入源码、配置、测试记录或日志，测试进程结束后已清除。

## 3. IDL 与 TypeAdapter 测试

1. 通过 `PREPARE` 提交 `uploads/TestA.idl`；
2. 后端立即返回 `task_id`；
3. `wait_task` 最终返回 `succeeded`；
4. 类型名从 IDL 内部 `struct TestA` 读取；
5. 返回中不包含 Topic 参数；
6. 产物目录为 `work\TestA`，没有后缀随机字符串；
7. 已有 `work\TestA` 时重新生成成功，旧产物被新产物替换；
8. `ZrddsTypeAdapter_TestA.dll` 可加载、注册、收发数据和卸载。

本次实际构建耗时约 2.1 秒。

## 4. QoS 运行时矩阵

| 编号 | 场景 | 结果 |
|---|---|---|
| Q01 | 不传 QoS 创建完整链路 | 通过 |
| Q02 | Reliable Writer + Reliable Reader | 正常匹配和跨进程收发 |
| Q03 | Best Effort Writer + Reliable Reader | 不匹配，不兼容计数增加 |
| Q04 | Transient Local Writer 先发布，Reader 后创建 | 晚加入 Reader 收到历史样本 |
| Q05 | Volatile Writer 先发布，Reader 后创建 | Reader 不会收到创建前的样本 |
| Q06 | KEEP_LAST depth=3，同 Key 发布 5 个样本 | 晚加入 Reader 仅收到 `[3, 4, 5]` |
| Q07 | `depth > max_samples_per_instance` | 创建前被校验拒绝 |
| Q08 | Writer 停止按 Deadline 更新 | Offered Deadline Missed 计数增加 |
| Q09 | Reader 在 Deadline 内未收到更新 | Requested Deadline Missed 计数增加 |
| Q10 | Automatic Liveliness 有限租约 | 原生 QoS 读回 300 ms，Reader 观察到 alive Writer |
| Q11 | Publisher/Subscriber Partition 同名 | 正常匹配和收发 |
| Q12 | Publisher/Subscriber Partition 不同名 | 不匹配，且不计为 QoS 不兼容 |
| Q13 | Reader Time Based Filter=500 ms，快速发布 5 个同 Key 样本 | Reader 仅交付 1 个样本 |
| Q14 | Time Based Filter 大于 Deadline | 创建前被校验拒绝 |

额外验证：

- 未知 QoS 字段会被拒绝；
- 第一期未开放的手动 Liveliness 会返回明确错误；
- `ASYNCHRONOUS` Publish Mode 从原生 Writer QoS 读回成功，且样本可正常收到；
- Lifespan=200 ms 时，延迟 600 ms 后不再取到过期样本，新发布样本仍可收到；
- 带超时的 `take_data` 在任务 worker 中等待时，同一 DDSService 仍能处理后续发布，
  等待任务最终成功返回样本。

Q04 按 ZRDDS 官方 `DurabilityQos` 示例同时将 Reliability 设为 Reliable。仅设置
Transient Local、保留默认 Reliability 的组合未取到历史数据，因此示例和后续用例
应显式配置两项策略。

## 5. 稳定性与清理

测试期间曾有一次 45921 进程在进入原生 `create_participant` 后异常退出，Windows
WER 记录的异常码为 `0xC0000005`。保留现场后，在 CDB 调试器下重复相同步骤未复现。
随后使用重新构建的二进制，对两个 DDSService 并发执行 30 轮 Participant 创建/删除，
共 60 次创建和 60 次删除，全部成功。

该单次异常尚无法稳定复现，不在本次测试中推断原因；后续若再发生，应在调试器下保留
异常线程栈和 dump。

测试结束时：

- 所有 Writer、Reader、Publisher、Subscriber、Topic 和 Participant 均按依赖顺序删除；
- TypeAdapter 均已卸载；
- 45920、45921 和 5189 端口均已停止监听；
- DDSService 和 Web API 测试进程均已关闭。
