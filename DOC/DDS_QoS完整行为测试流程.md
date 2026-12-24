# DDS QoS 完整行为测试流程

## 1. 测试目标

本流程用于补充基础收发测试，验证 QoS 不只是能够写入和查询，而且确实影响了端点匹配、历史缓存、样本交付和运行状态。

可复制到模型对话框逐步执行的自然语言脚本见
`DOC/DDS_QoS模型对话测试指令.md`。本文保留测试原理、覆盖矩阵和验收依据，
对话脚本文档负责给出发送端与接收端的具体输入。

测试分为四层：

1. 参数校验：非法配置在创建 DDS 实体前被拒绝。
2. 生效值：通过原生 `get_qos` 查询最终生效配置。
3. 匹配关系：通过 Writer/Reader 状态确认 Requested/Offered 是否兼容。
4. 运行行为：通过真实跨进程收发确认策略产生了预期效果。

只看到 `create_*` 成功不能证明 QoS 正确；只看到 `get_*_qos` 返回配置，也不能证明运行行为正确。

## 2. 测试前提

- 使用两个独立 DDSService 进程，分别作为发送端和接收端。
- 两端使用相同 Domain、Topic 名称和 IDL 类型。
- 每个测试用例使用独立 Topic，避免历史样本和状态计数干扰后续用例。
- 每次记录工具实际返回的 Participant、Topic、Publisher、Subscriber、Writer 和 Reader 编号，不要假定编号一定为 1。
- 测试类型必须包含 Key，例如：

```idl
struct QosTestData {
    long id; //@key
    long sample_no;
    double value;
    string name;
};
```

- 需要比较同一实例历史时保持 `id` 相同，只改变 `sample_no`。
- 需要比较不同实例资源时使用不同 `id`。
- 创建后等待约 1 秒再查询匹配状态，给 DDS 发现过程留出时间。

## 3. 覆盖矩阵

| 编号 | 策略 | 核心验证 | 当前接口可否完整验证 |
|---|---|---|---|
| V01 | 默认值 | 不传 QoS 时读取原生默认值并完成收发 | 可以 |
| V02 | 继承与覆盖 | Writer/Reader 继承 Topic，共有策略可被端点参数覆盖 | 可以 |
| V03 | Reliability | 兼容组合匹配，不兼容组合不匹配并产生状态 | 可以 |
| V04 | Durability | 后加入 Reader 在 Transient Local 下收到历史，在 Volatile 下收不到 | 可以 |
| V05 | History | KEEP_LAST 只保留同一 Key 最近 N 个样本 | 可以 |
| V06 | 多 Key History | History 深度按实例分别生效 | 可以 |
| V07 | Resource Limits 校验 | History 与资源限制矛盾时拒绝创建 | 可以 |
| V08 | Resource Limits 运行行为 | 达到实例或样本上限后的拒绝、阻塞或淘汰原因 | 部分可以，缺少 SampleRejected/SampleLost 状态查询 |
| V09 | Deadline | 停止更新后 Writer/Reader 违约计数增加 | 可以 |
| V10 | Liveliness | Writer 正常时存活，发送进程停止后转为非存活 | 可以 |
| V11 | Partition | 同名分区匹配，不同分区不匹配且不计为 QoS 不兼容 | 可以 |
| V12 | Time Based Filter | 同一 Key 高频样本被 Reader 按最小间隔过滤 | 可以 |
| V13 | Lifespan | 过期样本不再交付，新样本仍能交付 | 可以 |
| V14 | Publish Mode | 同步、异步 Writer 都能完成真实收发且读回值正确 | 可以；性能结论需要压力工具 |
| V15 | Duration 与枚举校验 | 非法时间、未知字段、未知枚举被明确拒绝 | 可以 |
| V16 | 稳定性组合 | 多 Writer、多 Reader、多 Key、重复创建删除 | 可以 |

## 4. 基线用例：默认值与继承

### 4.1 默认值

Topic、Publisher、Subscriber、Writer 和 Reader 创建时都不传 `qos`。

分别查询：

```text
查询 topic_id=<实际编号> 的详细信息和最终 QoS。
查询 publisher_id=<实际编号> 的最终 QoS。
查询 subscriber_id=<实际编号> 的最终 QoS。
查询 writer_id=<实际编号> 的最终 QoS。
查询 reader_id=<实际编号> 的最终 QoS。
```

验收条件：

- 查询结果来自 ZRDDS 原生 `get_qos`，不是请求参数回显；
- Writer 和 Reader 能匹配并完成一次真实收发；
- 不传 QoS 的旧调用方式仍然可用。

### 4.2 Topic 继承和端点覆盖

Topic 设置 `RELIABLE`、`TRANSIENT_LOCAL`、`KEEP_LAST depth=3`。创建 Writer/Reader 时不传这三项并查询最终 QoS，确认它们继承 Topic。

再创建第二组 Writer/Reader，在端点参数中显式指定允许覆盖的值，查询最终 QoS，确认优先级为：

```text
ZRDDS 实体默认值 < Topic 公共 QoS < Writer/Reader 显式 QoS
```

## 5. Requested/Offered 匹配测试

### 5.1 Reliability 兼容

创建 `RELIABLE` Writer 和 `RELIABLE` Reader。

验收条件：

- Writer `current_count > 0`；
- Reader `current_count > 0`；
- 双方 incompatible QoS 的 `total_count = 0`；
- 样本可以收到。

### 5.2 Reliability 不兼容

使用新 Topic 创建：

- Writer：`BEST_EFFORT`；
- Reader：`RELIABLE`。

验收条件：

- 两个实体本身都创建成功；
- Writer 和 Reader 不匹配；
- Writer/Reader 至少一侧不兼容计数增加；
- 最近不兼容策略应指向 Reliability；
- 发布样本后 Reader 收不到。

### 5.3 Durability 不兼容

使用新 Topic 创建：

- Writer：`VOLATILE`；
- Reader：`TRANSIENT_LOCAL`。

验收条件与 Reliability 不兼容测试相同，但最近不兼容策略应指向 Durability。

### 5.4 Deadline 兼容关系

分别验证：

- Writer period=1 秒，Reader period=2 秒：应匹配；
- Writer period=2 秒，Reader period=1 秒：应不匹配，并报告 Deadline 不兼容。

## 6. Durability 与 History 行为

### 6.1 Transient Local 后加入 Reader

Writer 使用 `RELIABLE + TRANSIENT_LOCAL + KEEP_LAST depth=3`。Reader 尚未创建时，对同一 `id` 依次发布 sample_no 1 到 5，然后创建同配置 Reader。

验收条件：Reader 依次获得 sample_no 3、4、5，不获得 1、2。

### 6.2 Volatile 后加入 Reader

Writer 使用 `VOLATILE`，在 Reader 创建前发布 sample_no 1 到 3，然后创建 Reader。

验收条件：Reader 不获得创建前的 1、2、3；Reader 创建后发布 sequence 4，可以正常获得 4。

### 6.3 History 按 Key 隔离

使用 `TRANSIENT_LOCAL + KEEP_LAST depth=2`，Reader 尚未创建时交替发布：

```text
id=1: sample_no=1,2,3
id=2: sample_no=101,102,103
```

验收条件：后加入 Reader 获得每个 Key 最近两个样本，即 2、3、102、103。样本在不同 Key 之间不能共用一个 depth 配额。

## 7. Resource Limits

### 7.1 创建前一致性校验

依次测试：

- `KEEP_LAST depth=10`，但 `max_samples_per_instance=3`；
- `max_samples=2`，但 `max_samples_per_instance=3`；
- `max_samples=0`；
- `max_instances=0`；
- `initial_samples=-1`。

验收条件：全部在原生实体创建前被拒绝，错误需指出具体字段或组合约束。

### 7.2 运行时边界

设置较小的 `max_instances` 和 `max_samples`，使用多个不同 `id` 连续发布。

当前阶段记录以下事实：

- 每次 `publish_data` 的原生返回码；
- Reader 最终收到哪些样本；
- DDSService 是否保持运行；
- Writer/Reader 是否仍保持匹配。

由于当前状态接口没有暴露 `SampleRejected` 和 `SampleLost`，不能仅凭少收样本断言具体拒绝原因。若需要把该项作为严格自动化验收，应先补充对应状态查询接口。

## 8. Deadline

Writer 和 Reader 都设置 Deadline=2 秒。

1. 建立匹配后先发布一次样本。
2. 查询双方状态并记录基线计数。
3. 停止发布约 5 秒。
4. 再次查询状态。

验收条件：

- Writer `offered_deadline_missed.total_count` 增加；
- Reader `requested_deadline_missed.total_count` 增加；
- 恢复周期性发布后，累计计数不会倒退；
- 后续持续按小于 2 秒的间隔发布时，不应继续按原速度增加。

状态中的 `total_count_change` 是相对上次读取状态后的变化值，不应当被当作永久累计值。

## 9. Automatic Liveliness

两端设置 `AUTOMATIC`，lease duration=2 秒。

1. Writer 服务正常运行时查询 Reader 状态。
2. 记录 `alive_count` 和 `not_alive_count`。
3. 正常停止发送端 DDSService，等待超过 2 秒。
4. 在仍运行的接收端重新查询 Reader 状态。

验收条件：

- 停止前 `alive_count > 0`；
- 停止后存活 Writer 数减少，非存活计数或对应变化量增加；
- 接收端 DDSService 不应退出；
- 发送端重新启动并重建同名端点后，Reader 能重新观察到存活 Writer。

第一期没有开放手动 Liveliness，因此不要测试 `MANUAL_BY_PARTICIPANT` 或 `MANUAL_BY_TOPIC`。

## 10. Partition

### 10.1 同名 Partition

Publisher 和 Subscriber 都使用 `qos.partition.names=["zone-a"]`。

验收条件：端点匹配并能收发。

### 10.2 不同 Partition

Publisher 使用 `zone-a`，Subscriber 使用 `zone-b`。

验收条件：

- 端点不匹配，样本收不到；
- incompatible QoS 计数不增加，因为 Partition 不匹配不属于 Requested/Offered QoS 不兼容。

### 10.3 多名称与通配符

增加以下组合：

- Publisher `["zone-a", "backup"]`，Subscriber `["backup"]`：应匹配；
- Publisher `["sensor-east"]`，Subscriber `["sensor-*"]`：结果以 ZRDDS 原生匹配为准并记录；
- 双方均不设置 Partition：应在默认空分区中匹配。

## 11. Time Based Filter

Reader 设置 `minimum_separation=500 ms`，Deadline 至少大于等于 500 ms。

对同一 `id` 在 500 ms 内快速发布 sample_no 1 到 5，然后取完 Reader 中可用样本。

验收条件：交付数量明显少于 5，并符合 ZRDDS 的过滤行为。随后等待超过 500 ms 再发布 sample_no 6，Reader 应能获得 6。

再使用两个不同 `id` 交替发布，验证过滤周期按实例计算，而不是整个 Reader 共享一个周期。

## 12. Lifespan

Writer 设置 Lifespan=500 ms。

1. 发布 sample_no 1。
2. 等待 1 秒后再取样，预期没有数据。
3. 发布 sample_no 2 并立即取样，预期收到 sample_no 2。

若同时使用 Transient Local，再创建后加入 Reader，已经超过 Lifespan 的历史样本也不应交付。

## 13. Publish Mode

分别建立 `SYNCHRONOUS` 和 `ASYNCHRONOUS` Writer：

- 查询最终 QoS，确认模式读回正确；
- 各发布至少 100 个带连续 sample_no 的样本；
- Reader 取样并检查不存在 JSON 损坏、类型转换错误或 DDSService 崩溃；
- Reliable 模式下结合 History/Resource Limits 解释最终收到的样本数量。

单次 `publish_data` 耗时不能作为异步模式正确的唯一证据。若要比较吞吐量，应使用不经过大模型的固定压力测试程序，避免网络 API 和模型延迟污染结果。

## 14. 输入校验

至少覆盖：

- 未知策略名；
- 未知策略字段；
- 未知枚举值；
- Duration 为负数；
- `nanosec >= 1000000000`；
- Duration 对象同时使用不兼容的表示方式；
- Lifespan 为零；
- Liveliness lease 为零；
- Time Based Filter 大于 Deadline；
- QoS 参数不是 JSON 对象。

验收条件：错误必须指向策略和字段，DDSService 不崩溃，也不能静默忽略未知配置。

## 15. 组合与稳定性

完成单策略测试后，再执行：

1. 一个 Writer 对两个 Reader；
2. 两个 Writer 对一个 Reader；
3. 同一 Participant 下多个 Topic 使用不同 QoS；
4. 同一类型在两个 Participant 中分别注册；
5. 连续创建、匹配、收发和按依赖顺序删除 20 轮；
6. 等待型 `take_data` 任务运行时继续执行发布和状态查询；
7. 删除 Reader 或停止服务时，等待任务能够明确结束，不永久停留在 running。

每轮至少检查：

- 实体数量与本地管理器记录一致；
- Writer/Reader 指向正确 Topic；
- 匹配计数符合当前拓扑；
- 删除后旧 ID 不再可用；
- 没有访问冲突、窗口弹错或 DDSService 异常退出。

## 16. 验收结论格式

每个用例记录：

| 字段 | 内容 |
|---|---|
| 用例编号 | 例如 V03 |
| 两端端口 | 发送端和接收端 DDSService 端口 |
| Domain/Topic/Type | 实际名称 |
| 实体编号 | Participant、Writer、Reader 等实际编号 |
| 请求 QoS | 创建时输入 |
| 生效 QoS | 原生查询结果 |
| 匹配前后状态 | matched 和 incompatible 状态 |
| 发布序列 | Key、sample_no 和时间间隔 |
| 接收序列 | 实际收到的样本 |
| 预期与实际 | 通过、失败或受当前接口限制 |
| 服务日志 | 关键时间点和原生返回码 |

只有参数校验、生效值、匹配状态和运行行为都符合预期时，才把对应 QoS 标记为完整通过。
