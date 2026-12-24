# MCP 模块开发协作模板

本文是新增或修改 MCP 工具时的统一模板。每个模块复制本文结构后填写，未涉及的内容写“无”，不要自行改变章节名称、返回结构或命名规则。

## 0. 模块元数据

| 项目 | 内容 |
|---|---|
| 模块编号 | `01`-`05` 或其他已分配编号 |
| 模块名称 | 例如：Topic、发布、订阅 |
| 负责人 | 姓名/小组 |
| 文档版本 | `v0.1.0` |
| 关联 DDS 对象 | DomainParticipant / Topic / Publisher / DataWriter 等 |
| 依赖模块 | 已注册类型、Participant、Topic、Adapter 等 |
| 修改范围 | 文件和函数列表 |

## 1. 工具清单

| MCP 工具名 | 操作目的 | 同步/异步 | 是否幂等 | 当前状态 |
|---|---|---|---|---|
| `verb_noun` | 一句话说明 | `sync`/`async` | 是/否 | 未实现/测试中/完成 |

工具名使用小写 `snake_case`，一个工具只负责一个明确动作。已有工具名不因个人习惯改名；需要兼容旧名时，必须在变更记录中说明。

## 2. 工具契约

### 2.1 输入参数

```json
{
  "field_name": "value"
}
```

| 参数 | 类型 | 必填 | 约束 | 说明 |
|---|---|---:|---|---|
| `field_name` | `string`/`integer`/`object` | 是/否 | 长度、范围、枚举或格式 | 参数语义 |

必须明确区分“未提供”“空字符串”“数值 0”和 `null`。涉及实体的工具必须使用明确的 `participant_id`、`topic_id`、`writer_id` 或 `reader_id`，不要依赖未记录的默认 ID。

### 2.2 输出结构

成功响应统一至少包含：

```json
{
  "ok": true,
  "operation": "operation_name",
  "request_id": "..."
}
```

异步请求还必须包含：

```json
{
  "ok": true,
  "status": "accepted",
  "task_id": "task-...",
  "operation": "operation_name",
  "request_id": "..."
}
```

失败响应统一至少包含：

```json
{
  "ok": false,
  "status": "failed",
  "operation": "operation_name",
  "error_code": "INVALID_ARGUMENT",
  "error": "可读的中文错误",
  "retryable": false,
  "request_id": "..."
}
```

涉及 ZRDDS 原生调用时，在可获得的情况下同时返回 `return_code`；不得只返回“调用失败”而丢失字段、前置条件和原生返回码。

## 3. DDS 映射

| 项目 | 内容 |
|---|---|
| 原生类/接口 | 完整的 C++ 类名和函数签名 |
| 调用对象来源 | 哪个记录或父实体提供对象指针 |
| 前置条件 | 类型已注册、父实体存在、无未归还 loan 等 |
| 调用后置条件 | 返回指针/返回码及属性必须满足什么条件 |
| 所有权 | 对象由谁创建、谁删除、何时可以释放 |
| 并发规则 | 是否必须在 DDS 工作线程串行执行 |

工具层只保存稳定的整数 ID 和必要的关联关系，不把 DDS 指针暴露给 MCP，也不让 Adapter 越权创建或删除 DDS 实体。

## 4. 校验清单

### 4.1 输入层

- JSON 类型、必填字段、数值范围和字符串长度。
- UTF-8 合法性、禁止换行/控制字符、路径边界和文件扩展名。
- ID 是否为正整数，超时是否在允许范围内。

### 4.2 状态层

- 所有引用的 ID 是否存在且属于正确父实体。
- Topic、类型名、Participant、Publisher、Subscriber 的关系是否一致。
- Adapter 是否已加载，类型是否已在目标 Participant 注册。
- 删除前是否仍有子实体、回调、条件或 loan。

### 4.3 DDS 语义层

- 调用原生 API 前确认类型名、Topic 名和 QoS 组合有效。
- 原生 API 成功返回后再次读取对象属性，核对名称、类型名和关联对象。
- 属性与请求不一致时，返回 `POSTCONDITION_FAILED`，并执行可回滚的清理。

### 4.4 数据层

- 字段名、字段类型、Key、string/sequence bound 与 IDL/Adapter 元数据一致。
- 明确未知字段、缺失字段和 `null` 的处理策略。
- 禁止把 JSON 解析成功误认为 DDS 类型校验成功。

## 5. 同步、异步和任务

| 情况 | 约定 |
|---|---|
| 创建/删除等短操作 | 可以同步，但必须有服务端超时和明确返回码 |
| IDL 生成、编译、发现等待、历史数据等待、确认等待 | 默认异步，立即返回 `task_id` |
| 可能受 QoS 阻塞的写入/读取 | 提供有限超时；超过阈值转为异步或返回 `TIMEOUT` |
| 取消 | 说明是否支持取消、取消的边界和清理动作 |

任务必须记录 `task_id`、`request_id`、操作名、创建时间、开始时间、结束时间、状态、进度、结果和错误。任务状态至少包括 `queued`、`running`、`succeeded`、`failed`、`cancelled`、`expired`。

## 6. 日志规范

每个请求至少记录以下事件：

```text
request accepted, request_id=..., operation=...
task queued, task_id=..., operation=...
task started, task_id=...
task succeeded/failed/cancelled, task_id=..., duration_ms=...
```

实体创建、删除、Adapter 绑定、原生返回码和校验失败必须带关联 ID。日志不得输出完整 IDL、敏感路径内容或未经截断的大型数据 payload。

## 7. 生命周期和错误处理

先写清楚正常清理顺序，再实现删除接口。删除失败时保留实体记录和失败原因，不得静默擦除状态。错误码至少从以下集合选择：

| 错误码 | 含义 |
|---|---|
| `INVALID_ARGUMENT` | 参数格式或范围错误 |
| `NOT_FOUND` | 请求的 ID/类型不存在 |
| `PRECONDITION_NOT_MET` | DDS 生命周期前置条件不满足 |
| `TYPE_NOT_REGISTERED` | 类型未加载或未注册 |
| `CONFLICT` | 重复名称、重复任务或资源冲突 |
| `TIMEOUT` | 在限定时间内未完成 |
| `DDS_ERROR` | 原生 DDS 返回失败码 |
| `POSTCONDITION_FAILED` | 原生调用成功但结果属性不符合请求 |
| `INTERNAL_ERROR` | 服务内部异常 |

## 8. 测试记录

| 编号 | 场景 | 输入 | 预期响应 | 服务日志 | 结果 |
|---|---|---|---|---|---|
| T01 | 正常路径 |  |  |  |  |
| T02 | 缺少必填参数 |  | `INVALID_ARGUMENT` |  |  |
| T03 | 未知 ID/类型 |  | `NOT_FOUND` 或 `TYPE_NOT_REGISTERED` |  |  |
| T04 | 生命周期冲突 |  | `PRECONDITION_NOT_MET` |  |  |
| T05 | 超时/异步完成 |  | `task_id` 及最终结果 |  |  |
| T06 | 原生成功但属性不符 |  | `POSTCONDITION_FAILED` |  |  |

## 9. 变更记录

| 日期 | 变更人 | 内容 | 兼容性影响 | 是否需要联测 |
|---|---|---|---|---|
|  |  |  | 无/有（说明） | 是/否 |

提交前检查：工具名和参数已登记、输入和后置校验已实现、同步/异步语义已写明、成功/失败/超时日志齐全、正常和异常测试均有记录、未修改其他模块的既有契约。

## 10. 最小示例代码

以下代码用于说明三层之间的职责和数据流，是模板片段，不保证可以直接编译。实际开发时应替换为项目已有的 MCP、协议和 ZRDDS 封装函数，不要复制出第二套命名或响应格式。

### 10.1 Python MCP Server

Server 负责暴露工具、做边界校验和转发请求，不直接保存 DDS 指针，也不自行创建 DDS 实体。

```python
import json
from mcp.server.fastmcp import FastMCP

mcp = FastMCP("dds-tools")


def service_request(operation: str, arguments: dict) -> dict:
    # 项目实际实现应通过统一 DDSService 客户端发送 JSON 请求。
    return dds_service.request_json(operation, arguments)


@mcp.tool()
def create_topic(participant_id: int, type_name: str, topic_name: str) -> dict:
    """在指定 Participant 中创建 Topic。"""
    if not isinstance(participant_id, int) or participant_id <= 0:
        return {
            "ok": False, "status": "failed",
            "operation": "create_topic",
            "error_code": "INVALID_ARGUMENT",
            "error": "participant_id 必须是正整数",
            "retryable": False,
        }
    for field_name, value in (("type_name", type_name), ("topic_name", topic_name)):
        if not isinstance(value, str) or not value.strip() or any(ch.isspace() for ch in value):
            return {
                "ok": False, "status": "failed",
                "operation": "create_topic",
                "error_code": "INVALID_ARGUMENT",
                "error": f"{field_name} 必须是单行非空字符串",
                "field": field_name,
                "retryable": False,
            }
    return service_request("create_topic", {
        "participant_id": participant_id,
        "type_name": type_name,
        "topic_name": topic_name,
    })
```

校验失败必须在工具返回中保留 `operation`、`error_code` 和 `retryable`。服务端仍需再次校验，因为 MCP Server 不是可信边界。

### 10.2 Python MCP Client

Client 负责把工具结果交给模型，并处理异步任务。下面的 `get_task_status` 是任务队列设计中的示例工具名，接入前必须先登记到工具清单。

```python
import asyncio
import json


async def call_tool_and_wait(session, name: str, arguments: dict) -> dict:
    result = await session.call_tool(name, arguments)
    payload = json.loads(tool_result_text(result))
    if payload.get("status") != "accepted":
        return payload

    task_id = payload["task_id"]
    while True:
        await asyncio.sleep(0.2)
        status_result = await session.call_tool(
            "get_task_status", {"task_id": task_id}
        )
        status = json.loads(tool_result_text(status_result))
        if status.get("status") in {
            "succeeded", "failed", "cancelled", "expired"
        }:
            return status
```

客户端只对 `retryable=true` 的临时错误进行有限重试；`INVALID_ARGUMENT`、`TYPE_NOT_REGISTERED`、`PRECONDITION_NOT_MET` 和 `POSTCONDITION_FAILED` 不得自动重试。

### 10.3 DDSService C++ 后端

后端负责任务队列、实体注册表、DDS 原生调用和后置校验。以下示例省略 JSON 库和线程退出细节，仅展示统一结构。

```cpp
struct TaskResult {
    std::string task_id;
    std::string request_id;
    std::string status;       // queued/running/succeeded/failed
    std::string result_json;
    std::string error_code;
    bool retryable = false;
};

TaskResult create_topic_task(const CreateTopicArgs& args)
{
    TaskResult result;
    result.task_id = current_task_id();
    result.request_id = args.request_id;
    result.status = "running";

    ParticipantRecord* participant = find_participant(args.participant_id);
    if (participant == NULL) {
        return failed(result, "NOT_FOUND", "participant 不存在", false);
    }

    LoadedAdapter* adapter = find_adapter(args.type_name);
    if (adapter == NULL ||
        adapter->registered_participants.count(args.participant_id) == 0) {
        return failed(result, "TYPE_NOT_REGISTERED",
                      "类型未加载或未在 Participant 注册", false);
    }

    Topic* topic = participant->participant->create_topic(
        args.topic_name.c_str(), adapter->api.type_name(),
        TOPIC_QOS_DEFAULT, NULL, STATUS_MASK_NONE);
    if (topic == NULL) {
        return failed(result, "DDS_ERROR", "create_topic 返回空指针", false);
    }

    // 原生调用成功后仍需核对实际属性，不能只看返回指针。
    const char* actual_name = topic->get_name();
    const char* actual_type = topic->get_type_name();
    if (actual_name == NULL || actual_type == NULL ||
        args.topic_name != actual_name ||
        std::string(adapter->api.type_name()) != actual_type) {
        participant->participant->delete_topic(topic);
        return failed(result, "POSTCONDITION_FAILED",
                      "Topic 实际名称或类型与请求不一致", false);
    }

    const int topic_id = save_topic_record(
        args.participant_id, topic, args.topic_name, args.type_name);
    result.status = "succeeded";
    result.result_json = topic_created_json(topic_id, args);
    log_message("task succeeded, task_id=" + result.task_id +
                ", operation=create_topic");
    return result;
}

// 可能阻塞的操作只提交到有界队列，不在网络接收线程中执行。
std::string handle_request(const Request& request)
{
    if (is_long_running(request.operation)) {
        const std::string task_id = task_manager.enqueue(request);
        return accepted_json(request.request_id, task_id, request.operation);
    }
    return execute_short_operation(request);
}
```

后端必须在 `task_manager.enqueue` 前完成协议级校验，并在 worker 执行时再次完成注册表和 DDS 语义校验。任务结果要先保存，再发送完成事件；事件丢失不能导致任务结果丢失。

### 10.4 三层职责对照

| 层 | 负责 | 不负责 |
|---|---|---|
| MCP Server | 工具 schema、边界校验、协议转发 | 保存 DDS 指针、决定 DDS 生命周期 |
| MCP Client | 用户交互、模型上下文、任务轮询/播报 | 绕过 MCP 直接操作 DDS |
| DDSService C++ | 任务队列、注册表、DDS 调用、后置校验、日志 | 解析自然语言或自行生成模型回答 |
