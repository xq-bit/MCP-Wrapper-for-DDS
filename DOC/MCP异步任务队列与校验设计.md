# MCP 异步任务队列与输入校验设计

本文说明 MCP 与 DDSService 之间的异步任务队列、当前实现范围和后续扩展原则。第一阶段的“提交任务 + 状态查询/轮询”已经接入统一 DDSService；持久事件通道仍属于后续设计。

可运行的最小队列示例见 [TaskQueueDemo](../TaskQueueDemo/README.md)。正式实现位于 `DDSService/task_manager.h/.cpp`；示例只用于单独讲解状态机和 worker，不直接调用 DDS。

当前已经异步化的操作：

- IDL 校验、`zrddsgen`、Adapter 代码生成和 DLL 编译；
- `take_data` 且 `timeout_ms > 0` 的等待接收。

`take_data(timeout_ms=0)`、实体生命周期、查询、Adapter 管理和 `publish_data` 仍为短同步调用。这样既避免编译和等数据长时间占用 MCP 请求，也不为当前能立即返回的操作增加不必要的任务步骤。

## 1. 现状和限制

当前 Python MCP Server 向 DDSService 建立一次 TCP 连接，发送一条命令并等待一条 JSON 响应，然后关闭连接。连接关闭后，DDSService 无法把稍后完成的结果直接写回原请求。因此“后端完成时返回消息”必须采用以下一种机制：

1. 保持长连接并按 `request_id` 推送事件；或
2. 立即返回 `task_id`，由 MCP Client 查询/等待任务结果。

MCP Server 本身不能主动调用大模型。真正的模型调用者是 Python Client，所以主动播报必须由 Client 接收完成事件后更新对话或发起新的模型轮次。

## 2. 推荐的分阶段方案

### 阶段一：任务提交加轮询

DDSService 收到可能耗时的操作后，把任务放入队列，立即返回：

```json
{
  "ok": true,
  "status": "accepted",
  "task_id": "task-00001",
  "request_id": "req-...",
  "operation": "prepare_idl"
}
```

客户端随后通过任务状态查询或有限等待取得：

```json
{
  "ok": true,
  "status": "succeeded",
  "task_id": "task-00001",
  "result": {}
}
```

这是当前已经采用的第一阶段实现。任务结果保存在 DDSService 进程内；单次 MCP/TCP 请求断开不会丢失结果，但 DDSService 重启后不会恢复旧任务。

### 阶段二：事件推送

在阶段一稳定后，再增加独立的事件通道或持久双向连接。事件必须包含 `task_id` 和 `request_id`，并允许客户端重连后按序号补取，不能只依赖一次性 TCP 推送。

事件处理流程为：

```text
DDSService worker 完成任务
  -> 持久化 task result
  -> 写入 event queue
  -> MCP Client 收到 task.completed
  -> Client 将结果加入对话并向用户显示
  -> 用户看到主动生成的说明
```

事件处理、用户输入和模型调用必须串行化，避免多个请求同时修改同一对话上下文。

## 3. 服务端任务模型

### 3.1 组件

- `TaskManager`：生成 ID、内置有界 FIFO 队列、保存状态、处理有限等待、取消和结果保留。
- worker pool：当前使用 16 个 worker；队列最多保留 16 个尚未开始的任务，不同 Reader 的等待任务可以并行运行。
- DDS 操作互斥锁：只覆盖 Reader 状态获取和短同步 DDS 操作；ReadCondition + WaitSet 的阻塞等待不持有该锁，因此实体查询和发布仍可执行。
- Result store：保存成功结果或结构化错误，至少保留到客户端确认读取之后。
- Event queue：阶段二使用，事件不得替代结果持久化。

### 3.2 状态和幂等

当前任务状态为：`queued`、`running`、`succeeded`、`failed`、`cancelled`。每个任务关联 `request_id`；客户端重试时携带同一请求 ID，服务端返回已有任务，而不是重复执行。同一个 `request_id` 如果对应不同的操作或参数签名，会返回 `CONFLICT`。当前最多保留 256 个任务；达到上限时先清理最早的终态任务，没有可清理任务时返回 `QUEUE_FULL`。`expired` 可在以后加入持久化和过期策略时扩展。

### 3.3 操作分类

| 操作类型 | 默认策略 | 说明 |
|---|---|---|
| Participant/Topic/Publisher/Subscriber/Writer/Reader 创建 | 当前同步 | 成功后立即返回实体 ID |
| 实体删除 | 当前同步 | 必须检查子实体、回调和 loan |
| IDL 生成与编译 | 已异步 | 报告进度，最终结果包含生成目录、DLL 和日志路径 |
| `write` | 当前同步 | 受 Reliability、History 和资源限制影响，后续如出现长阻塞再迁移 |
| `take(timeout_ms=0)` | 当前同步 | 立即区分有数据和无数据 |
| `take(timeout_ms>0)` | 已异步 | 后台等待，明确区分样本、超时、取消和内部错误 |
| 历史数据、确认等待、发现等待 | 尚未接入 | 新增这些接口时按异步任务实现 |

同步不是“永不阻塞”，而是“服务端有明确上限并在上限内返回”。

## 4. 客户端行为

### 4.1 普通对话

工具返回 `succeeded` 时，客户端把结构化结果转换为固定的自然语言说明。返回 `accepted` 时，客户端显示任务已受理，并自动等待或轮询；任务完成后直接显示最终结果，不要求用户重复输入。

### 4.2 主动播报

当前 `client.py` 后台轮询到终态后，使用固定格式显示“后台任务完成事件”，不再为结果润色额外调用模型。用户请求通过模型锁串行执行，后台完成事件通过历史锁安全更新上下文。以后接入服务端事件通道时仍沿用这一并发规则。

### 4.3 错误和重试

只有 `retryable=true` 且错误属于临时连接、服务忙或超时的结果才允许有限重试。参数错误、类型不存在、生命周期冲突和后置校验失败必须禁止模型盲目重复调用。

## 5. 多层校验原则

DDS 原生接口接受字符串并不代表字符串有业务意义。例如未知类型名有时仍能创建 Topic，但它无法与正确类型的 Writer/Reader 匹配。因此校验不能只看 DDS 返回码。

### 5.1 协议校验

校验 JSON schema、字段类型、必填项、范围、UTF-8、长度、换行和控制字符。路径必须限制在允许根目录内；整数 ID 不接受浮点、负数或溢出值。

### 5.2 注册表校验

在调用 DDS 前检查 Participant、Topic、Publisher、Subscriber、Writer、Reader 和 Adapter 记录是否存在、是否属于正确父对象、是否处于允许状态。类型名必须来自已加载 Adapter，且该 Adapter 已在目标 Participant 注册。

### 5.3 DDS 语义校验

调用前检查 Topic 名和类型名格式、名称冲突、类型注册关系和端点关联关系。调用成功后读取 `Topic::get_name()`、`Topic::get_type_name()`、端点关联对象等属性，确认实际结果与请求一致；不一致时返回 `POSTCONDITION_FAILED` 并按可回滚顺序清理。

### 5.4 数据校验

`publish_data` 的 JSON 必须按 Adapter/IDL 元数据校验字段名、字段类型、Key、string bound、sequence bound、缺失字段和未知字段。解析 JSON 成功不能替代类型校验；不合格数据不得进入 `write`。

## 6. 统一错误结构

```json
{
  "ok": false,
  "status": "failed",
  "operation": "create_topic",
  "error_code": "TYPE_NOT_REGISTERED",
  "error": "类型 DynamicSensor 尚未在 participant_id=1 注册",
  "field": "type_name",
  "expected": "已加载且已注册的类型",
  "actual": "DynamicSensor",
  "retryable": false,
  "request_id": "req-..."
}
```

建议错误码：`INVALID_ARGUMENT`、`NOT_FOUND`、`TYPE_NOT_REGISTERED`、`PRECONDITION_NOT_MET`、`CONFLICT`、`QUEUE_FULL`、`TIMEOUT`、`DDS_ERROR`、`POSTCONDITION_FAILED`、`INTERNAL_ERROR`。

## 7. 日志和可观测性

每个请求记录 `request accepted`；异步任务再记录 `task queued`、`task started` 和 `task succeeded/failed/cancelled`。日志必须带 `request_id`、`task_id`、操作名、实体 ID、Adapter 类型、原生返回码和耗时。长任务应记录阶段，例如 `validate`、`zrddsgen`、`compile`、`load`。

## 8. 当前接口

- `get_task_status(task_id)`：非阻塞查询状态、进度和最终 `result`；
- `wait_task(task_id, timeout_ms)`：有限等待终态，最多等待 60000 毫秒，不取消任务；
- `cancel_task(task_id)`：取消排队任务，或通知运行任务在安全检查点取消；
- `list_tasks()`：查询当前 DDSService 进程保留的任务快照。

IDL Pipeline 会在校验、生成代码和编译阶段之间检查取消。若 `zrddsgen` 或 `cl/link` 已经启动，当前实现不会强制杀死外部程序，而是在该阶段自然返回后结束任务，避免留下不可预测的半成品和孤立进程。

## 9. 后续实施顺序

1. 继续统一响应 envelope、错误码和日志字段。
2. 新增发现等待、历史数据和确认等待接口时，将它们直接接入任务队列。
3. 根据压力测试调整 worker 数量，必要时再按 IDL 构建、数据等待等任务类型拆分队列。
4. 增加任务结果落盘、过期清理和 DDSService 重启恢复。
5. 最后增加持久事件通道；事件推送只负责通知，任务结果存储仍是事实来源。
