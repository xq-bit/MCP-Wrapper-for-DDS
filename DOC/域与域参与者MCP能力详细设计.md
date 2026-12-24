# 域与域参与者 MCP 能力详细设计

## 1. 文档目的

本文定义“域 / 域参与者”模块准备向 AI Agent 暴露的 MCP 能力，说明每个 MCP 工具的输入、输出、生命周期约束、DDSService 注册表行为以及对应的 ZRDDS 2.5.0 C++ 原生接口。

本文是实现和联测的契约依据。第一期 6 项能力现已完成代码实现、模块测试和完整 DDSService 编译验证，具体变更、移植方法和受许可证环境限制的待联测项见 `../docs_lbj/第一期域与域参与者MCP实现报告.md`。后续仍不得因为原生头文件中存在某个接口，就默认该接口已经通过当前 SDK 和运行环境验证。

## 2. 模块边界

### 2.1 Domain 与 DomainParticipant 的区别

`Domain` 是由 `DomainId_t` 标识的逻辑通信隔离范围。ZRDDS 没有需要单独创建和删除的 Domain 对象，因此 MCP 层的“域列表”来自当前 DDSService 管理的 Participant 聚合结果，不对应一个原生 `create_domain` 接口。

`DomainParticipant` 是实际加入某个域的 DDS 实体，也是类型注册、Topic、Publisher 和 Subscriber 的上级对象。

```text
DomainParticipantFactory
  └─ DomainParticipant(domain_id)
      ├─ registered TypeSupport / TypeAdapter
      ├─ Topic
      ├─ Publisher
      │   └─ DataWriter
      └─ Subscriber
          └─ DataReader
```

### 2.2 三层职责

| 层 | 负责内容 | 禁止内容 |
|---|---|---|
| Python MCP Server | MCP schema、基本参数校验、调用 DDSService | 保存 DDS 指针、绕过 DDSService 创建实体 |
| DDSService C++ | Participant 注册表、原生调用、生命周期、后置校验、错误码和日志 | 解析自然语言、把裸指针返回给模型 |
| TypeAdapter DLL | 类型注册/注销、类型化读写、JSON 与 sample 转换 | 创建、删除或持有 Participant/Topic/端点 |

### 2.3 资源标识

- `participant_id` 使用 DDSService 分配的正整数，是当前服务进程内的稳定句柄。
- `participant_id` 不是 DDS 指针，也不是 `InstanceHandle_t`。
- DDSService 重启后 ID 可以重新从 1 开始，因此客户端不能把它当成跨进程永久标识。
- 远端发现对象使用单独的 `discovered_participant_id`，不得暴露原始 `InstanceHandle_t` 内部表示。

## 3. ZRDDS 原生接口基线

### 3.1 DomainParticipantFactory

```cpp
static DDS::DomainParticipantFactory* get_instance();
static void finalize_instance();

DDS::DomainParticipant* create_participant(
    const DDS::DomainId_t& domainId,
    const DDS::DomainParticipantQos& qos,
    DDS::DomainParticipantListener* listener,
    const DDS::StatusKindMask& mask);

DDS::ReturnCode_t delete_participant(
    DDS::DomainParticipant* participant);

DDS::DomainParticipant* lookup_participant(
    const DDS::DomainId_t& domainId);

DDS::ReturnCode_t delete_contained_entities();

DDS::ReturnCode_t get_default_participant_qos(
    DDS::DomainParticipantQos& qos);

DDS::ReturnCode_t set_default_participant_qos(
    const DDS::DomainParticipantQos& qos);
```

`finalize_instance()` 只能由 DDSService 在所有 Participant 和下级资源完成清理后调用，不应暴露成 MCP 工具。

### 3.2 DomainParticipant

```cpp
DDS::DomainId_t get_domain_id();
DDS::InstanceHandle_t get_instance_handle();
DDS::ReturnCode_t enable();

DDS::ReturnCode_t get_qos(DDS::DomainParticipantQos& qos);
DDS::ReturnCode_t set_qos(const DDS::DomainParticipantQos& qos);

DDS::DomainParticipantListener* get_listener();
DDS::ReturnCode_t set_listener(
    DDS::DomainParticipantListener* listener,
    const DDS::StatusKindMask& mask);

DDS::ReturnCode_t delete_contained_entities();
DDS::ReturnCode_t contains_entity(
    const DDS::InstanceHandle_t& handle);
DDS::ReturnCode_t get_current_time(DDS::Time_t& current_time);

DDS::ReturnCode_t get_discovered_participants(
    DDS::InstanceHandleSeq& handles);
DDS::ReturnCode_t get_discovered_participant_data(
    DDS::ParticipantBuiltinTopicData& data,
    const DDS::InstanceHandle_t& handle);
DDS::ReturnCode_t ignore_participant(
    const DDS::InstanceHandle_t& handle);
```

## 4. 统一 MCP 契约

### 4.1 成功响应

```json
{
  "ok": true,
  "status": "succeeded",
  "operation": "create_domain_participant",
  "request_id": "req-...",
  "result": {}
}
```

### 4.2 失败响应

```json
{
  "ok": false,
  "status": "failed",
  "operation": "delete_domain_participant",
  "error_code": "PRECONDITION_NOT_MET",
  "error": "Participant 仍然拥有下级实体",
  "retryable": false,
  "request_id": "req-...",
  "details": {}
}
```

### 4.3 基础错误码

| 错误码 | 使用条件 |
|---|---|
| `INVALID_ARGUMENT` | JSON 类型错误、域号越界、ID 非正整数、QoS 字段非法 |
| `NOT_FOUND` | Participant 或远端发现记录不存在 |
| `CONFLICT` | 幂等键冲突、资源名称或创建请求冲突 |
| `PRECONDITION_NOT_MET` | 删除时仍有下级实体、仍有类型引用、状态不允许修改 |
| `DDS_ERROR` | 原生 ZRDDS 返回非 `RETCODE_OK` 或创建返回空指针 |
| `POSTCONDITION_FAILED` | 原生调用成功，但实际域号、状态或归属与请求不一致 |
| `TIMEOUT` | 发现等待等操作超过有限超时 |
| `INTERNAL_ERROR` | 注册表、序列化或未预期异常 |

所有原生返回码在可获得时必须保存在 `return_code` 字段中。

## 5. 第一期：核心域与 Participant 生命周期能力

第一期是 Topic、发布和订阅模块能够可靠引用 `participant_id` 的前置交付，应优先完整实现和联测。

### 5.1 `list_dds_domains`

#### 目的

列举当前 DDSService 管理范围内出现的域，并统计每个域内的 Participant。该工具只描述本服务拥有的本地资源，不代表网络中所有远端 DDS 域。

#### 输入

无参数。

#### 输出示例

```json
{
  "ok": true,
  "status": "succeeded",
  "operation": "list_dds_domains",
  "request_id": "req-1",
  "result": {
    "domains": [
      {
        "domain_id": 80,
        "participant_count": 2,
        "participant_ids": [1, 2]
      }
    ]
  }
}
```

#### 使用的接口和数据

| 类型 | 接口/数据 | 用途 |
|---|---|---|
| DDSService 注册表 | `g_participants` | 按 `ParticipantRecord.domain_id` 聚合 |
| ZRDDS 后置核验 | `DomainParticipant::get_domain_id()` | 验证注册表域号没有漂移 |

Domain 没有原生列举接口，因此不能调用不存在的 `list_domain`。`lookup_participant(domain_id)` 只返回一个本地 Participant，不适合构造完整列表，也不能替代注册表聚合。

### 5.2 `create_domain_participant`

#### 目的

在指定 DDS 域创建由 DDSService 独占管理的 Participant，并返回进程内 `participant_id`。

#### 输入

```json
{
  "domain_id": 80,
  "request_id": "req-2"
}
```

| 参数 | 类型 | 必填 | 约束 |
|---|---|---:|---|
| `domain_id` | integer | 是 | 当前产品约束为 `0..232` |
| `request_id` | string | 建议是 | 用于幂等和日志关联 |

#### 原生接口调用顺序

1. `DomainParticipantFactory::get_instance()` 取得进程级工厂。
2. `DomainParticipantFactory::create_participant(domain_id, DOMAINPARTICIPANT_QOS_DEFAULT, NULL, STATUS_MASK_NONE)` 创建实体。
3. 检查返回指针非空。
4. 调用 `DomainParticipant::get_domain_id()`，确认实际域号等于请求域号。
5. 可调用 `DomainParticipant::get_instance_handle()` 用于内部诊断，但不对 MCP 暴露原始句柄。
6. 后置校验通过后才写入 `g_participants` 并分配 `participant_id`。

#### 成功结果

```json
{
  "participant_id": 1,
  "domain_id": 80,
  "state": "enabled"
}
```

#### 回滚

如果创建成功但 `get_domain_id()` 与请求不一致，调用工厂的 `delete_participant()` 回滚，并返回 `POSTCONDITION_FAILED`。不得把未通过后置校验的指针写入注册表。

### 5.3 `list_domain_participants`

#### 目的

列举 DDSService 创建并仍然持有的 Participant，支持按域过滤。

#### 输入

```json
{
  "domain_id": 80
}
```

`domain_id` 可选；未提供时返回全部本地管理对象。

#### 使用的接口和数据

| 类型 | 接口/数据 | 用途 |
|---|---|---|
| DDSService 注册表 | `g_participants` | 列举稳定的 MCP ID 和创建记录 |
| ZRDDS | `DomainParticipant::get_domain_id()` | 逐项核验所属域 |
| ZRDDS 可选 | `DomainParticipant::get_instance_handle()` | 仅供内部诊断和日志 |

该工具只返回当前 DDSService 所有的 Participant，不把发现到的远端 Participant 混入结果。

### 5.4 `get_domain_participant`

#### 目的

按 `participant_id` 查询基本身份、状态和下级资源数量，供 Agent 在继续创建 Topic 或执行删除前确认上下文。

#### 输入

```json
{
  "participant_id": 1
}
```

#### 输出建议

```json
{
  "participant_id": 1,
  "domain_id": 80,
  "state": "enabled",
  "registered_types": ["DynamicSensor"],
  "topic_count": 1,
  "publisher_count": 1,
  "subscriber_count": 1,
  "writer_count": 1,
  "reader_count": 1
}
```

#### 使用的接口和数据

| 类型 | 接口/数据 | 用途 |
|---|---|---|
| 注册表 | `find_participant(participant_id)` | 找到内部记录和裸指针 |
| ZRDDS | `DomainParticipant::get_domain_id()` | 核验身份 |
| Adapter 注册表 | `LoadedAdapter.registered_participants` | 得到已注册类型列表 |
| 实体注册表 | Topic/Publisher/Subscriber/Writer/Reader maps | 计算下级资源数量 |

第一期的 `state` 可以由服务自己的生命周期状态机维护。原生接口没有一个可以直接返回完整 MCP 生命周期状态的字符串。

### 5.5 `get_domain_participant_entities`

#### 目的

返回 Participant 下的具体实体 ID 和依赖关系，主要用于解释为什么 Participant 当前不能删除，以及指导 Agent 生成正确的逆序清理动作。

#### 输入

```json
{
  "participant_id": 1
}
```

#### 输出建议

```json
{
  "participant_id": 1,
  "topics": [{"topic_id": 1, "topic_name": "SENSOR", "type_name": "Sensor"}],
  "publishers": [{"publisher_id": 1, "writer_ids": [1]}],
  "subscribers": [{"subscriber_id": 1, "reader_ids": [1]}]
}
```

#### 使用的接口和数据

主要使用 DDSService 的实体注册表和父子 ID 关系。可以在调试或一致性检查时调用 `DomainParticipant::contains_entity(handle)` 验证原生实体归属，但 `contains_entity` 不应成为 MCP 客户端提供句柄的入口。

### 5.6 `delete_domain_participant`

#### 目的

删除 DDSService 管理的 Participant。`participant_id` 必须显式提供，不保留默认值 1。

#### 输入

```json
{
  "participant_id": 1,
  "cascade": false,
  "request_id": "req-6"
}
```

#### 默认严格删除流程

1. `find_participant(participant_id)` 查询记录，不存在返回 `NOT_FOUND`。
2. 检查 Topic、Publisher、Subscriber、Writer 和 Reader 注册表。
3. 仍有下级实体时返回 `PRECONDITION_NOT_MET`，并在 `details` 中列举阻塞删除的 ID。
4. 对所有已在该 Participant 注册的 Adapter 类型调用 TypeAdapter 的 `unregister_type` 导出；其内部最终调用生成 TypeSupport 的 `unregister_type(participant, type_name)`。
5. 调用 `DomainParticipantFactory::delete_participant(participant)`。
6. 仅当返回 `RETCODE_OK` 后，才能删除 `g_participants` 中的记录。

#### 级联删除

第一期建议固定 `cascade=false`。后续若实现 `cascade=true`，应在 DDSService 内部按以下顺序删除并记录每一步结果：

```text
DataWriter / DataReader
→ Publisher / Subscriber
→ Topic
→ 注销类型
→ DomainParticipant
```

原生 `DomainParticipant::delete_contained_entities()` 可以作为受控级联清理的一部分，但不能在 MCP 层单独暴露，也不能在调用成功后不更新各实体注册表。级联操作中任何一步失败，都必须返回已完成步骤和剩余资源，不能静默擦除记录。

## 6. 第二期：Participant QoS 与运行信息

### 6.1 `get_domain_participant_qos`

#### 目的

读取一个 Participant 当前 QoS，并转换为经过白名单定义的 JSON。

#### 原生接口

```cpp
DDS::DomainParticipantQos qos;
DDS::ReturnCode_t rc = participant->get_qos(qos);
```

只有 `rc == RETCODE_OK` 才返回 QoS。不得直接对 `DomainParticipantQos` 做二进制序列化；应逐字段转换并注明单位、枚举和值域。

### 6.2 `set_domain_participant_qos`

#### 目的

修改当前 Participant 中允许动态更改的 QoS 白名单字段。

#### 原生接口

```cpp
DDS::ReturnCode_t rc = participant->set_qos(qos);
```

#### 处理要求

1. 先调用 `get_qos()` 读取当前完整 QoS。
2. 只覆盖请求中出现且允许修改的字段，禁止用不完整结构覆盖其他策略。
3. 调用 `set_qos()` 并检查返回码。
4. 再次 `get_qos()`，核验实际值与请求一致。
5. 实体启用后不可修改的策略返回 `PRECONDITION_NOT_MET` 或对应 DDS 错误。

### 6.3 `get_default_domain_participant_qos`

#### 目的

读取 Factory 用于以后创建 Participant 的默认 QoS。

#### 原生接口

```cpp
factory->get_default_participant_qos(qos);
```

该默认值不代表已有 Participant 当前 QoS。

### 6.4 `set_default_domain_participant_qos`

#### 目的

修改以后创建 Participant 时使用的 Factory 默认 QoS。

#### 原生接口

```cpp
factory->get_default_participant_qos(qos);
factory->set_default_participant_qos(qos);
```

同样采用“先读取完整对象、白名单覆盖、设置、再次读取核验”的流程。成功响应必须说明只影响后续创建对象。

### 6.5 `get_domain_participant_time`

#### 目的

读取 ZRDDS 当前使用的时间，主要用于运行诊断和跨节点时间问题排查。

#### 原生接口

```cpp
DDS::Time_t current_time;
participant->get_current_time(current_time);
```

输出应明确秒和纳秒字段，不把 `Time_t` 内存直接暴露为字符串。

### 6.6 `enable_domain_participant`

只有在后续支持关闭自动使能的 Factory QoS 时才需要该工具。原生调用为 `participant->enable()`。当前创建路径使用默认自动使能行为，第一期不建议暴露一个通常无效或重复的工具。

## 7. 第三期：远端 Participant 发现能力

发现相关能力必须在至少两个独立 DDS 进程中完成专项联测后再对 Agent 开放。

### 7.1 `list_discovered_participants`

#### 输入

```json
{
  "participant_id": 1
}
```

#### 原生接口

```cpp
DDS::InstanceHandleSeq handles;
participant->get_discovered_participants(handles);
```

DDSService 为每个远端 `InstanceHandle_t` 建立 `discovered_participant_id` 映射后返回。远端记录与本地 `participant_id` 必须分开命名。

### 7.2 `get_discovered_participant`

#### 输入

```json
{
  "participant_id": 1,
  "discovered_participant_id": "remote-participant-1"
}
```

#### 原生接口

```cpp
DDS::ParticipantBuiltinTopicData data;
participant->get_discovered_participant_data(data, handle);
```

后端先把不透明 ID 解析为曾由同一 `participant_id` 发现的有效 handle，再调用原生接口。禁止客户端提交任意伪造句柄。

### 7.3 `ignore_discovered_participant`

#### 原生接口

```cpp
participant->ignore_participant(handle);
```

该操作会影响本地端点与目标远端 Participant 的后续匹配，属于有明显通信影响的变更。必须显式传入本地和远端两个 ID，记录审计日志，并默认禁止自动重试。

### 7.4 `wait_for_participant_discovery`

这是异步 MCP 能力，不应占用 TCP 接收线程无限等待。

可选实现方式：

1. 使用 `get_discovered_participants()` 有限周期查询；或
2. 安装 `DomainParticipantListener`，通过 `set_listener(listener, mask)` 把发现变化写入事件队列。

无论哪种方式，都必须交给 TaskManager，立即返回 `task_id`，并支持 `timeout_ms`、取消和最终状态查询。

## 8. 不直接封装的原生接口

| 原生接口 | 不直接封装原因 | 正确使用位置 |
|---|---|---|
| `finalize_instance()` | 会终结进程级全局工厂 | DDSService 正常退出清理 |
| Factory `delete_contained_entities()` | 影响所有 Factory 管理对象，范围过大 | 服务退出时的兜底清理 |
| Participant `delete_contained_entities()` | 会批量删除子实体，需同步维护多个注册表 | `cascade=true` 的内部实现 |
| `lookup_participant(domain_id)` | 同域可能有多个 Participant，只返回一个对象会产生歧义 | 后端诊断，不作为列表依据 |
| `get_instance_handle()` | 原始 handle 不适合作为外部资源 ID | 内部日志和一致性校验 |
| `contains_entity(handle)` | MCP 客户端不应提交裸 handle | 后端归属后置校验 |
| `get_listener()/set_listener()` | Listener 是 C++ 回调对象，不能跨 MCP 直接传递 | 发现事件和状态事件内部实现 |
| XML/Security/MultiTopic 条件接口 | 依赖编译宏、配置和未完成专项验证 | 后续独立能力模块 |

## 9. 与其他模块的接口关系

### 9.1 TypeAdapter/IDL 模块

类型注册发生在目标 Participant 内，但具体 `TypeSupport::register_type` 和 `unregister_type` 由 TypeAdapter 执行。域参与者模块负责维护“某类型已在哪些 participant_id 注册”的关系，并在 Participant 删除前发起注销。

### 9.2 Topic 模块

`create_topic` 必须引用存在的 `participant_id`，并确认类型已在该 Participant 注册。Topic 记录必须保存 `participant_id`；删除 Participant 时据此判断依赖。

### 9.3 发布与订阅模块

Publisher 和 Subscriber 直接属于 Participant。DataWriter 通过 Publisher 间接属于 Participant，DataReader 通过 Subscriber 间接属于 Participant。创建 Writer/Reader 时必须保证端点和 Topic 属于同一个 Participant。

## 10. 并发、幂等和日志要求

- Participant 注册表和所有下级实体注册表只能由 DDS worker 串行修改，或受到同一把明确的互斥锁保护。
- `request_id` 相同且参数相同时，重复创建请求应返回原结果；参数不同则返回 `CONFLICT`。
- 只在原生创建成功、后置校验成功并写入注册表后记录 `participant created`。
- 只在原生删除返回 `RETCODE_OK` 并移除注册表记录后记录 `participant deleted`。
- 日志至少包含 `request_id`、操作名、`participant_id`、`domain_id`、原生返回码和耗时。
- 错误日志不得打印 DDS 指针值作为对外诊断信息。

## 11. 建议实施顺序

1. 统一响应 envelope、错误码和 `request_id`。
2. 将现有 `create_domain_participant` 增加创建后域号核验和失败回滚。
3. 实现 `list_dds_domains`、`list_domain_participants` 和 `get_domain_participant`。
4. 实现 `get_domain_participant_entities`，为删除冲突提供准确依赖清单。
5. 修改 `delete_domain_participant`：`participant_id` 必填，第一期严格禁止级联。
6. 完成创建、列表、查询、存在子实体时拒绝删除、正常逆序删除和服务退出清理测试。
7. 核心生命周期稳定后，再按 QoS 白名单实现第二期。
8. 完成双进程发现联测后，再实现第三期远端发现工具。

## 12. 第一期验收清单

- 可以在域号边界内创建多个 Participant，包括同域多个对象。
- 域列表和 Participant 列表与注册表一致。
- 查询结果中的实际 `domain_id` 来自原生后置核验。
- 非法域号、未知 ID 和错误 JSON 类型返回结构化错误。
- 有任意 Topic、Publisher、Subscriber、Writer 或 Reader 时拒绝删除。
- 删除失败时保留原始 Participant 记录。
- 正常逆序清理后 `delete_participant` 返回 `RETCODE_OK`。
- DDSService 退出时完成下级实体、类型、Participant 和 Factory 的有序清理。
- MCP 响应、服务日志和原生返回码可以用同一 `request_id` 关联。
