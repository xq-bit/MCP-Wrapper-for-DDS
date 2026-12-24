# Topic 模块开发说明

本文定义 Topic MCP 的工具契约、DDS 语义和合并边界。构建依赖见 [Topic服务架构与依赖配置记录.md](Topic服务架构与依赖配置记录.md)，执行方法见 [Topic服务运行时测试步骤.md](Topic服务运行时测试步骤.md)。

## 1. 模块定位

| 项目 | 内容 |
|---|---|
| 模块编号 | `02` |
| 模块名称 | Topic |
| 负责小组 | Topic 模块小组 |
| 关联 DDS 对象 | `DDS::DomainParticipant`、`DDS::Topic` |
| 依赖能力 | Participant 注册表、类型注册状态、ZRDDS Topic API |
| 当前交付形态 | 可独立运行、等待负责人合并的同步 MCP 模块 |

Topic 模块只管理 Topic，不负责创建 Participant、生成 IDL、加载 Adapter 或注册类型。独立服务提供的默认 Participant 和测试类型仅用于在其他模块尚未接入时验证本模块。

## 2. MCP 工具

| 工具 | 作用 | 幂等性 |
|---|---|---|
| `create_topic` | 使用目标 Participant 中已注册的类型创建 Topic，返回本地 `topic_id` | 否 |
| `list_topics` | 列出当前 DDSService 本地管理的 Topic | 是 |
| `get_topic_info` | 按 Participant 和名称查询本地或远端 Topic | 是 |
| `delete_topic` | 按 `topic_id` 删除本服务管理的 Topic | 否 |

四个工具均为同步短操作。当前不引入任务队列、取消接口或异步发现等待。

### 2.1 输入契约

| 工具 | 参数 | 约束 |
|---|---|---|
| `create_topic` | `participant_id: int`、`type_name: str`、`topic_name: str`、`request_id?: str` | Participant 必须存在；类型必须已注册到该 Participant；名称在该 Participant 内不得冲突 |
| `list_topics` | `participant_id: int`、`request_id?: str` | Participant 必须存在 |
| `get_topic_info` | `participant_id: int`、`topic_name: str`、`request_id?: str` | Participant 必须存在；Topic 必须在本地注册表或发现数据库中可见 |
| `delete_topic` | `topic_id: int`、`request_id?: str` | `topic_id` 必须属于本服务管理的本地 Topic |

ID 参数必须是正整数，布尔值不按整数接受。`topic_name` 长度为 1–200，仅允许 ASCII 字母、数字、下划线、连字符、点和冒号。`request_id` 为可选单行字符串，最长 128 个字符。

Python 层只校验参数格式。Participant 是否存在、类型是否已注册等运行时状态由 C++ DDSService 判断，避免在 MCP 层复制其他模块的注册表。

### 2.2 输出契约

成功响应至少包含：

```json
{
  "ok": true,
  "status": "succeeded",
  "operation": "create_topic",
  "request_id": "req-...",
  "topic_id": 1,
  "participant_id": 1,
  "topic_name": "EXAMPLE",
  "type_name": "ShapeType"
}
```

失败响应至少包含：

```json
{
  "ok": false,
  "status": "failed",
  "operation": "create_topic",
  "error_code": "TYPE_NOT_REGISTERED",
  "error": "type is not registered for participant",
  "retryable": false,
  "request_id": "req-..."
}
```

原生调用提供更多信息时，可附带 `return_code` 和 `native_stage`。当前错误码集合为：

- `INVALID_ARGUMENT`
- `NOT_FOUND`
- `TYPE_NOT_REGISTERED`
- `CONFLICT`
- `PRECONDITION_NOT_MET`
- `TIMEOUT`
- `DDS_ERROR`
- `POSTCONDITION_FAILED`
- `INTERNAL_ERROR`

## 3. Topic 范围与可管理性

`list_topics` 只返回当前 DDSService 本地 `TopicRecord` 中属于指定 Participant 的 Topic，不包含其他 DDSService 或其他进程发现到的远端 Topic。

| 来源（适用于 `get_topic_info`） | `topic_id` | `scope` | `manageable` | `queryable` |
|---|---:|---|---:|---:|
| 当前服务创建并持有 | 整数 | `local` | `true` | `true` |
| 其他 Participant 创建、经 DDS 发现 | `null` | `remote` | `false` | `true` |

远端 Topic 是只读发现信息。DDS 不允许当前 Participant 删除另一个 Participant 拥有的 Topic，因此远端项不会获得本地 `topic_id`，也不能传给 `delete_topic`。

`list_topics` 直接读取本地注册表，因此刚创建的本地 Topic 可以立即返回，不受 DDS 发现延迟或远端租约影响。`get_topic_info` 仍可按名称查询远端发现信息；远端进程被强制结束后，旧发现项可能保留到 DDS 租约到期。

## 4. DDS 映射和生命周期

| 操作 | ZRDDS 能力 |
|---|---|
| 创建 | `DomainParticipant::create_topic(...)` |
| 删除 | `DomainParticipant::delete_topic(Topic*)` |
| 列表发现 | `get_discovered_topics(...)`、`get_discovered_topic_data(...)` |
| 本地信息 | `Topic::get_name()`、`get_type_name()`、`get_qos(...)` |

C++ 服务拥有 DDS 指针并为本地 Topic 分配稳定整数句柄；Python 层不保存 DDS 对象。创建后会核对实际名称和类型，后置校验失败时回滚并返回 `POSTCONDITION_FAILED`。删除失败时保留注册表记录，避免丢失仍然存活的 DDS 实体。

类型注册不是 Topic 的职责。正式合并后，Topic 应使用统一 DDSService 中已有的 Participant 和 Adapter 注册状态；未注册类型返回 `TYPE_NOT_REGISTERED`。负责人当前 Demo 的 `create_topic` 含自动注册分支，合并时需要在“显式注册”与“创建时自动注册”之间统一策略，不能同时保留两套不一致语义。

本模块记录至少需要保存 `topic_id`、`participant_id`、`Topic*`、Topic 名称和类型路由信息。负责人 DDSService 当前使用 `adapter_type` 维持 Writer/Reader 到 TypeAdapter 的路由；合并时应保留该字段，不应直接用独立模块的简化记录覆盖。

## 5. 日志与安全

MCP Server 在 stderr 记录 `request_id`、操作名、成功或失败、错误码和耗时；C++ 服务记录 Topic 创建和删除结果。日志不得输出 API 密钥、`.env` 内容或完整模型请求认证信息。

## 6. 合并边界

建议合并到负责人统一项目的内容：

- 四个 Topic MCP 工具及其参数校验、响应和错误契约；
- `list_topics` 的本地查询语义，以及 `get_topic_info` 的本地/远端查询语义；
- Topic 创建、删除的后置校验和失败保留规则；
- 相关工具、发现、负例和生命周期测试。

以下内容只为独立开发与验证服务，不应原样合并：

- 独立 TCP 监听和服务循环；
- 默认 Participant 1、Domain 80；
- 内置 `ShapeType` / `DDS_String` 测试模式；
- `--adapter-dll` 启动参数和独立 Adapter 加载器；
- 独立服务自己的全局 `cleanup_all`。

合并时由统一 DDSService 提供 Participant 注册表、Adapter 注册表、实体销毁顺序和网络服务入口。Topic 代码应嵌入现有命令分发和记录结构，不新增第二套服务生命周期。

## 7. 验收条件

- 四个 MCP 工具名称、参数和返回结构保持稳定；
- Participant 与类型均由运行时状态判定，不在 Python 中维护固定白名单；
- 本地 Topic 可创建、立即列出、查询并按 `topic_id` 删除；
- 远端 Topic 可列出和查询，但明确标记为不可管理；
- 错误输入、未知 Participant、未注册类型和重复 Topic 返回结构化错误；
 - 动态 TypeAdapter 生成物能完成类型注册后的 Topic 创建/删除；
- 服务能够按依赖顺序正常清理，不遗留本地实体记录。

具体命令、预期结果和排障方法见 [Topic服务运行时测试步骤.md](Topic服务运行时测试步骤.md)。
