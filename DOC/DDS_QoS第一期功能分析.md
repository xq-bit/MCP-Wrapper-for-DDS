# DDS QoS 第一期功能分析

## 1. 文档目的

本文分析 DDS/MCP 项目第一期拟支持的 QoS 能力，明确每项策略的语义、适用实体、参数、匹配规则、校验要求、相互依赖和测试目标。

本文只确定第一期的功能范围和设计原则，不代表已经完成 MCP 接口、DDSService 协议或 C++ 实现。

第一期包含以下 10 项 QoS：

1. `RELIABILITY`
2. `DURABILITY`
3. `HISTORY`
4. `RESOURCE_LIMITS`
5. `DEADLINE`
6. `LIVELINESS`
7. `PARTITION`
8. `TIME_BASED_FILTER`
9. `LIFESPAN`
10. `PUBLISH_MODE`（ZRDDS 扩展）

分析依据：

- [OMG DDS 1.4](https://www.omg.org/spec/DDS/1.4/PDF)
- [ZRDDS 2.5.0 用户手册](../../../ZRDDS-2.5.0/doc/ZRDDS用户手册.pdf)
- 本机 `ZRDDSCoreInterface` 中的 QoS 头文件和对应 Doxygen 文档

## 2. 第一期目标

第一期需要实现的不只是“能够传入 QoS 字段”，而是形成以下完整能力：

- 创建 DDS 实体时能够指定与该实体匹配的 QoS；
- 未指定 QoS 时继续使用 ZRDDS 默认值，保持现有接口兼容；
- DDSService 对枚举、数值、时间和组合关系进行严格校验；
- Writer 和 Reader 的 Requested/Offered 策略能够正确影响发现和匹配；
- 能够查询实体最终生效的 QoS，而不是只保存用户提交的原始参数；
- 对 Deadline、Liveliness 等可观察策略提供状态结果，证明策略确实生效；
- 错误返回需要指出具体策略、字段和约束，不能只返回笼统的 `create failed`。

第一期暂不包含：

- DDS-XTypes 的 `DATA_REPRESENTATION`；
- DDS-XTypes 的 `TYPE_CONSISTENCY_ENFORCEMENT`；
- `PRESENTATION`、`OWNERSHIP`、`OWNERSHIP_STRENGTH`；
- `DURABILITY_SERVICE` 和跨进程永久存储管理；
- `TRANSPORT_PRIORITY`、CPU 亲和性、协议级调优等高级能力；
- 任意厂商私有 Property 的透传；
- QoS Profile 文件的完整导入、继承和覆盖体系。

## 3. QoS 所属实体

QoS 必须配置在真正拥有该策略的 DDS 实体上，不能全部放到 Participant 或 Topic 中统一保存。

| QoS | Topic | Publisher | Subscriber | DataWriter | DataReader |
|---|---:|---:|---:|---:|---:|
| `RELIABILITY` | 是 | 否 | 否 | 是 | 是 |
| `DURABILITY` | 是 | 否 | 否 | 是 | 是 |
| `HISTORY` | 是 | 否 | 否 | 是 | 是 |
| `RESOURCE_LIMITS` | 是 | 否 | 否 | 是 | 是 |
| `DEADLINE` | 是 | 否 | 否 | 是 | 是 |
| `LIVELINESS` | 是 | 否 | 否 | 是 | 是 |
| `PARTITION` | 否 | 是 | 是 | 间接继承 | 间接继承 |
| `TIME_BASED_FILTER` | 否 | 否 | 否 | 否 | 是 |
| `LIFESPAN` | 是 | 否 | 否 | 是 | 否 |
| `PUBLISH_MODE` | 否 | 否 | 否 | 是 | 否 |

Topic QoS 可以作为创建 Writer/Reader 时的公共策略来源，但 Topic 不是 Writer/Reader 的运行时 QoS 所有者。Writer 和 Reader 创建完成后拥有各自独立的 QoS。

### 3.1 ZRDDS 当前头文件情况

本机 ZRDDS 2.5.0 头文件表明：

- `DDS_TopicQos`、`DDS_DataWriterQos`、`DDS_DataReaderQos` 都直接包含 Durability、Reliability、History 和 Resource Limits；
- Deadline、Liveliness、Lifespan、Partition、Time Based Filter 等字段受 `_ZRDDS_INCLUDE_*` 编译宏控制；
- `DDS_DataWriterQos` 直接包含 ZRDDS 扩展的 `publish_mode`；
- 因此 DDSService 编译时可见某个类型或枚举，不足以证明对应可选字段已经编入当前 ZRDDS 库；
- 实现前需要基于当前 SDK 编译宏完成能力探测，不支持的策略应返回“当前构建未启用”，不能静默忽略请求。

建议采用以下优先顺序生成最终 QoS：

1. 获取 ZRDDS 对应实体的默认 QoS；
2. 对 Writer/Reader 可调用 `copy_from_topic_qos` 复制 Topic 中的公共策略；
3. 使用本次创建请求中明确指定的字段覆盖默认值；
4. 完成单字段校验和跨策略一致性校验；
5. 调用 ZRDDS 原生 `create_*`；
6. 创建成功后通过原生 `get_qos` 获取并返回最终生效值。

## 4. Requested/Offered 匹配模型

DDS 使用 Requested/Offered 模型判断 DataWriter 和 DataReader 是否能够通信：

- DataWriter 提供 QoS 能力，即 Offered；
- DataReader 请求 QoS 能力，即 Requested；
- Topic 名称和数据类型相同，只是匹配的必要条件之一；
- QoS 不兼容时，端点可以被成功创建，但 Writer 和 Reader 不会建立通信关系；
- 不兼容需要通过 `OFFERED_INCOMPATIBLE_QOS` 和 `REQUESTED_INCOMPATIBLE_QOS` 状态观察。

第一期不能把“原生 create 返回成功”等同于“收发链路已经匹配成功”。创建结果和匹配状态应当分开表达。

## 5. QoS 详细分析

### 5.1 RELIABILITY——可靠性

#### 能力

控制 DDS 是否需要对丢失的样本进行确认和重传：

- `BEST_EFFORT`：尽力发送，允许丢失，不保证重传；
- `RELIABLE`：维护可靠传输状态，对丢失样本进行重传，并尽量将 Writer 历史中的样本交付给匹配 Reader。

#### 参数

| 参数 | 类型 | 含义 |
|---|---|---|
| `kind` | 枚举 | `BEST_EFFORT` 或 `RELIABLE` |
| `max_blocking_time` | Duration | Reliable Writer 因缓存或资源不足时，单次 `write` 最长允许阻塞的时间 |

ZRDDS 文档给出的默认值：

- DataWriter：`RELIABLE`；
- DataReader：`BEST_EFFORT`；
- `max_blocking_time`：100 ms。

#### 匹配与变更

- Writer 的可靠性等级必须大于或等于 Reader 请求等级；
- Reliable Reader 不能与 Best Effort Writer 匹配；
- ZRDDS 文档标记该策略为不可变，应在实体创建前确定。

#### 第一期校验

- `kind` 只能使用明确枚举值；
- `max_blocking_time` 必须是合法、非负 Duration；
- Best Effort 下可接受该字段但应说明其不产生 Reliable 阻塞语义，或直接禁止无意义配置；
- 错误结果应区分“实体创建失败”和“端点因 QoS 不兼容而未匹配”。

### 5.2 DURABILITY——持久性

#### 能力

控制 Reader 加入网络之前已经发布的数据是否还能被获得：

- `VOLATILE`：不为后加入 Reader 保存历史数据；
- `TRANSIENT_LOCAL`：历史数据由仍然存活的 Writer 保存；
- `TRANSIENT`：历史数据不绑定 Writer 生命周期，由服务保存；
- `PERSISTENT`：历史数据可以跨进程或系统会话保存。

ZRDDS 文档中的默认值是 `VOLATILE`。

#### 匹配与变更

能力等级为：

```text
VOLATILE < TRANSIENT_LOCAL < TRANSIENT < PERSISTENT
```

Writer 提供的等级必须大于或等于 Reader 请求等级。该策略不可变，应在 Topic、Writer、Reader 创建时确定。

#### 第一期边界

第一期重点支持：

- `VOLATILE`；
- `TRANSIENT_LOCAL`；
- 后加入 Reader 获取 Writer 历史数据的验证。

`TRANSIENT` 和 `PERSISTENT` 依赖 Durability Service 及其生命周期、存储位置和清理策略。只有确认 ZRDDS 当前部署完整支持后才能开放，不能仅因为枚举存在就宣称可用。

### 5.3 HISTORY——历史缓存

#### 能力

控制每个数据实例在 Writer 和 Reader 中保留多少样本：

- `KEEP_LAST`：只保留最近 `depth` 个样本；
- `KEEP_ALL`：在资源限制范围内尽量保留所有样本。

ZRDDS 默认值为 `KEEP_LAST`，`depth=1`。

#### 参数

| 参数 | 类型 | 含义 |
|---|---|---|
| `kind` | 枚举 | `KEEP_LAST` 或 `KEEP_ALL` |
| `depth` | 正整数 | `KEEP_LAST` 时每个实例保留的样本数量 |

#### 第一期校验

- `depth > 0`；
- `KEEP_LAST` 时必须满足 `depth <= max_samples_per_instance`；
- `KEEP_ALL` 时 `depth` 不生效，但返回结果中仍应明确最终含义；
- 该策略不可变，应在实体创建前确定。

### 5.4 RESOURCE_LIMITS——资源上限

#### 能力

限制 Writer/Reader 为实例和样本分配的缓存资源，避免 `KEEP_ALL` 或高速数据流导致内存无限增长。

#### 参数

| 参数 | 含义 |
|---|---|
| `max_samples` | 单个 Writer/Reader 能够管理的总样本上限 |
| `max_instances` | 能够管理的 Key 实例数量上限 |
| `max_samples_per_instance` | 每个实例的样本上限 |
| `initial_samples` | ZRDDS Reader 样本池预分配数量 |

`LENGTH_UNLIMITED` 表示不主动设置上限。ZRDDS 的 `initial_samples` 默认值为 1。

#### 第一期校验

- 除 `LENGTH_UNLIMITED` 外，各最大值必须大于 0；
- `initial_samples >= 0`；
- `max_samples >= max_samples_per_instance`；
- `HISTORY.depth <= max_samples_per_instance`；
- 有限的 `max_samples`、`max_instances` 和 `max_samples_per_instance` 组合必须能够自洽；
- 该策略不可变，应在实体创建前确定。

#### 可观察结果

资源不足不一定只表现为 API 直接失败，还可能产生 Sample Rejected、阻塞或历史样本淘汰。第一期测试和返回说明需要记录原生返回码及拒绝原因。

### 5.5 DEADLINE——更新周期约束

#### 能力

用于表达每个数据实例预期的更新周期：

- Writer 承诺每个实例至少在 `period` 内更新一次；
- Reader 希望每个实例至少在 `period` 内收到一次更新；
- Writer 违约产生 `OfferedDeadlineMissed`；
- Reader 长时间未收到更新产生 `RequestedDeadlineMissed`。

默认值为无限时间，表示不设置 Deadline。

#### 匹配与变更

- Writer 的 `period` 必须小于或等于 Reader 的 `period`；
- `period` 必须大于或等于 Reader 的 `TIME_BASED_FILTER.minimum_separation`；
- ZRDDS 文档标记 Deadline 为可变策略。

#### 第一期要求

仅允许配置 Deadline 但不能查询 Missed 状态，无法证明功能是否真正生效。因此第一期至少需要提供 Writer/Reader 对应 Deadline 状态的查询能力，Listener 回调可以留到后续阶段。

### 5.6 LIVELINESS——存活性

#### 能力

控制 Reader 如何判断匹配 Writer 是否仍然存活：

- `AUTOMATIC`：由 DDS 自动声明 Writer 存活；
- `MANUAL_BY_PARTICIPANT`：应用为 Participant 声明存活；
- `MANUAL_BY_TOPIC`：应用为具体 Writer 声明存活。

`lease_duration` 表示允许多长时间未声明存活。默认类型是 `AUTOMATIC`，默认租约为无限时间。

#### 匹配与变更

- Writer 提供的 Liveliness 类型必须满足 Reader 请求；
- Writer 的 `lease_duration` 必须小于或等于 Reader 请求值；
- 有限租约必须大于零；
- ZRDDS 文档标记该策略为不可变。

#### 第一期要求

- 支持配置 `AUTOMATIC`；
- 支持有限 `lease_duration`；
- 提供 `LivelinessLost` 和 `LivelinessChanged` 状态查询；
- 如果开放手动模式，还必须同时提供 `assert_liveliness` 操作，否则用户无法履行手动保活约定。

因此，第一期可以先完整实现 Automatic；手动模式应当与声明存活接口一起开放，不能只开放枚举参数。

### 5.7 PARTITION——逻辑分区

#### 能力

Partition 配置在 Publisher 和 Subscriber 上。只有双方至少存在一个匹配的分区名称，Writer 和 Reader 才能通信。

它与 Domain 的区别是：

- 不同 Domain 完全隔离；
- 一个 Publisher/Subscriber 可以加入多个 Partition；
- Partition 不创建新的 Topic，也不改变 Topic 所属 Participant；
- Partition 不匹配不会触发 Incompatible QoS 状态。

ZRDDS 支持字符串和 `*`、`?`、字符范围等通配模式。空序列等价于包含一个空字符串的默认分区。

#### 参数与变更

| 参数 | 类型 | 含义 |
|---|---|---|
| `name` | 字符串数组 | Publisher 或 Subscriber 加入的逻辑分区名称 |

ZRDDS 文档标记该策略为可变。

#### 第一期校验

- 必须是字符串数组，不能用逗号拼接后的单字符串代替；
- 限制单个名称长度、数组长度和控制字符；
- 保留空数组和空字符串的标准语义；
- 不由 MCP 自行实现通配符匹配，匹配结果以 ZRDDS 为准。

### 5.8 TIME_BASED_FILTER——按时间过滤

#### 能力

配置在 DataReader 上，使同一个 Key 实例在 `minimum_separation` 时间内最多向应用保存并通知一个数据样本。

ZRDDS 文档说明该过滤发生在订阅端，因此数据通常已经通过网络到达，不应把它描述为发布端限流或网络带宽控制。

默认值为零，表示不进行时间过滤。

#### 校验与变更

- `minimum_separation >= 0`；
- `minimum_separation <= DEADLINE.period`；
- ZRDDS 文档标记该策略为可变；
- 过滤作用域是单个数据实例，而不是整个 Reader 的全局频率。

### 5.9 LIFESPAN——样本有效期

#### 能力

由 Writer 指定样本有效时间。过期时间通常按以下方式计算：

```text
expiration_time = source_timestamp + lifespan.duration
```

超过有效期的样本即使仍位于 History 或 Durability 缓存中，也不应继续交付给 Reader。

默认值为无限时间。ZRDDS 文档标记该策略为可变，但变更只影响修改后发布的新样本。

#### 第一期校验

- 有限 Duration 必须大于零；
- 接口需要明确支持 `INFINITE`，不能要求用户构造特殊的秒/纳秒魔数；
- 使用源时间戳计算时，测试双方需要时钟同步；
- 第一阶段只验证正常 `write` 产生的系统时间戳，自定义 `write_w_timestamp` 可以后续扩展。

### 5.10 PUBLISH_MODE——ZRDDS 发布模式

#### 能力

该策略是 ZRDDS 的 DataWriter 扩展，不属于 OMG DDS 1.4 核心 QoS：

- `SYNCHRONOUS`：调用 `write` 的用户线程参与发送，调用耗时可能包含底层发送或等待；
- `ASYNCHRONOUS`：数据先进入 DDS 内部队列，由异步线程发送，降低用户线程被长时间占用的风险。

ZRDDS 默认值为 `SYNCHRONOUS`，并标记为不可变。

#### 与任务队列的区别

`PUBLISH_MODE=ASYNCHRONOUS` 和项目中的 DDSService 任务队列不是同一层能力：

- Publish Mode 控制 ZRDDS 内部如何发送样本；
- 任务队列控制 MCP/DDSService 请求是否阻塞控制线程；
- 即使 Writer 使用异步 Publish Mode，MCP 的请求校验和入队仍然需要明确返回结果；
- 即使 MCP 使用异步任务，Writer 也仍然可以是同步 Publish Mode。

#### 第一期要求

- 允许创建 Writer 时选择同步或异步模式；
- 返回最终生效模式；
- 通过大量或较大样本比较 `publish_data` 调用耗时，但不能把单次耗时作为唯一正确性判据；
- 最终仍需由 Reader 收到数据证明异步发送链路完成。

## 6. 建议的接口承载方式

第一期不建议为每一种 QoS 单独增加一组 MCP 工具。更适合在现有实体创建接口中加入可选的结构化 `qos` 参数，例如：

```json
{
  "publisher_id": 1,
  "topic_id": 1,
  "qos": {
    "reliability": {
      "kind": "RELIABLE",
      "max_blocking_time": {"milliseconds": 100}
    },
    "history": {
      "kind": "KEEP_LAST",
      "depth": 10
    },
    "resource_limits": {
      "max_samples": 1000,
      "max_instances": 100,
      "max_samples_per_instance": 10
    },
    "publish_mode": {
      "kind": "ASYNCHRONOUS"
    }
  }
}
```

推荐扩展的现有创建工具：

| 现有工具 | 可接受的第一期 QoS |
|---|---|
| `create_topic` | Reliability、Durability、History、Resource Limits、Deadline、Liveliness、Lifespan |
| `create_publisher` | Partition |
| `create_subscriber` | Partition |
| `create_datawriter` | Reliability、Durability、History、Resource Limits、Deadline、Liveliness、Lifespan、Publish Mode |
| `create_datareader` | Reliability、Durability、History、Resource Limits、Deadline、Liveliness、Time Based Filter |

同时需要考虑通用查询能力：

- 查询指定 Topic、Publisher、Subscriber、Writer、Reader 的最终 QoS；
- 查询 Writer/Reader 的 QoS 不兼容状态；
- 查询 Deadline 和 Liveliness 状态。

是否增加通用 `get_entity_qos`，还是按实体分别提供 `get_*_qos`，需要结合现有模块边界另行确定。无论选择哪种方式，底层都必须由对应 Manager 查询其拥有的原生实体，不能建立第二套 QoS 状态表作为权威结果。

## 7. DDSService 内部职责建议

QoS 功能应继续遵守当前的模块边界：

- `TopicManager`：构造、校验和查询 Topic QoS；
- `PublicationManager`：构造、校验和查询 Publisher/DataWriter QoS；
- `SubscriptionManager`：构造、校验和查询 Subscriber/DataReader QoS；
- Participant 模块只负责提供原生 Participant，不代替下级 Manager 保存 QoS；
- TypeAdapter 只负责类型注册以及 JSON 与 IDL 样本转换，不参与 QoS 管理；
- MCP 层负责输入 Schema 和自然语言工具描述，不判断 DDS 匹配结果；
- DDSService 使用 ZRDDS 原生返回码、`get_qos` 和状态结构作为最终事实来源。

建议抽取共享的 QoS 基础工具，但不建立共享业务状态：

- Duration 解析和范围检查；
- 枚举字符串到 ZRDDS 常量的转换；
- QoS JSON 字段白名单；
- QoS 结果序列化；
- History/Resource Limits、Deadline/Time Based Filter 等跨策略校验。

## 8. 参数和错误返回要求

### 8.1 Duration 表示

自然语言和 MCP 层建议接受可读单位，例如：

```json
{"milliseconds": 500}
```

或明确的 DDS Duration：

```json
{"sec": 0, "nanosec": 500000000}
```

服务端内部必须统一转换并检查：

- `nanosec` 范围；
- 整体值是否非负；
- 是否允许零；
- 是否允许无限时间；
- 转换过程是否溢出。

### 8.2 错误格式

建议错误至少包含：

```json
{
  "ok": false,
  "operation": "create_datareader",
  "error": "inconsistent QoS",
  "qos_policy": "TIME_BASED_FILTER",
  "field": "minimum_separation",
  "detail": "minimum_separation must not exceed deadline.period",
  "return_code": 7
}
```

以下错误必须区分：

- JSON 或字段类型错误；
- 未知 QoS 或未知枚举；
- 单策略参数非法；
- 多策略组合不一致；
- 当前 ZRDDS 构建不支持该策略；
- 原生实体创建失败；
- 实体创建成功但远端 QoS 不兼容；
- QoS 在实体启用后不可修改。

## 9. 最小测试矩阵

| 编号 | 测试 | 预期结果 |
|---|---|---|
| Q01 | 不提供任何 QoS 创建完整链路 | 行为与当前版本保持一致 |
| Q02 | Reliable Writer + Reliable Reader | 正常匹配并可靠收发 |
| Q03 | Best Effort Writer + Reliable Reader | 实体创建成功但不匹配，并产生不兼容状态 |
| Q04 | Transient Local Writer 先发布，Reader 后创建 | 后加入 Reader 能取得保存的历史样本 |
| Q05 | Volatile Writer 先发布，Reader 后创建 | 后加入 Reader 不取得创建前样本 |
| Q06 | `KEEP_LAST depth=3` 连续发布 5 个同 Key 样本 | 缓存行为符合最近 3 个样本语义 |
| Q07 | `depth > max_samples_per_instance` | 创建前被一致性校验拒绝 |
| Q08 | Writer 停止按 Deadline 更新 | Writer 出现 Offered Deadline Missed |
| Q09 | Reader 在 Deadline 内未收到更新 | Reader 出现 Requested Deadline Missed |
| Q10 | Automatic Liveliness 使用有限租约 | Writer 消失后 Reader 能观察 Liveliness 变化 |
| Q11 | Publisher/Subscriber Partition 名称相同 | 正常匹配和收发 |
| Q12 | Partition 名称不同 | 不匹配，但不报告 Incompatible QoS |
| Q13 | Reader 设置 Time Based Filter 后高速发布 | 每个实例的通知频率受到限制 |
| Q14 | `minimum_separation > deadline.period` | 创建前被一致性校验拒绝 |
| Q15 | 样本超过 Lifespan 后再取样 | 过期样本不再交付 |
| Q16 | 同步 Publish Mode | 正常发布并接收 |
| Q17 | 异步 Publish Mode | `write` 入队后最终能够被 Reader 接收 |
| Q18 | 对已启用实体修改不可变 QoS | 返回 Immutable Policy 类错误 |
| Q19 | 查询各实体最终 QoS | 返回值与原生 `get_qos` 一致 |
| Q20 | 当前构建宏关闭某项 QoS | 明确返回“不支持”，不能静默忽略 |

测试应至少包含两个独立 DDSService 进程，分别作为发送端和接收端，以验证真实发现、QoS 匹配和网络收发，而不是只验证同进程对象状态。

## 10. 实施顺序建议

第一阶段内部可按依赖关系分批完成：

1. QoS JSON Schema、Duration、枚举和通用错误结构；
2. History 与 Resource Limits；
3. Reliability；
4. Durability；
5. Publisher/Subscriber Partition；
6. Deadline 与对应状态查询；
7. Liveliness 与对应状态查询；
8. Time Based Filter；
9. Lifespan；
10. ZRDDS Publish Mode；
11. 所有实体的最终 QoS 查询；
12. 两个 DDSService 之间的完整组合测试。

这样安排的原因是 History、Resource Limits、Reliability 和 Durability 共同决定缓存、重传和历史数据行为，应先形成稳定基础，再加入时间约束、存活判断和异步发送。

## 11. 待确认事项

正式实现前需要确认以下内容：

1. 当前使用的 ZRDDS 库编译时启用了哪些 `_ZRDDS_INCLUDE_*_QOS` 宏；
2. `TRANSIENT` 和 `PERSISTENT` 在现有部署中是否具备完整 Durability Service；
3. 第一期是否开放手动 Liveliness；若开放，必须同步增加 `assert_liveliness`；
4. QoS 查询采用一个通用 MCP 工具还是按实体模块分别定义；
5. 可变 QoS 第一期是否支持运行时 `set_qos`，还是先只支持创建时配置；
6. 嵌套 QoS JSON 如何通过当前 DDSService TCP 控制协议传输，不能直接依赖空格分隔解析；
7. 异步 Publish Mode 所需的 Publisher 异步发送配置是否需要同时显式开放；
8. Deadline、Liveliness 和 Incompatible QoS 状态第一期采用主动查询还是事件订阅。
