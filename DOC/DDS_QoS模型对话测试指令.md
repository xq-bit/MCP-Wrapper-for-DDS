# DDS QoS 模型对话测试指令

## 1. 使用说明

本文把《DDS_QoS完整行为测试流程》细化为可以发送给模型的自然语言输入。测试目的不仅是验证 DDSService，还要验证模型能否从自然语言中正确选择 MCP 能力、区分实体类型并构造 QoS 参数。

代码块中的每一段都是一次独立用户消息。不要把同一小节的多段合并为一条消息，因为当前系统每轮最多执行一个操作。

文中占位符必须先替换为对应页面真实返回的本地 ID：

| 占位符 | 含义 |
|---|---|
| `<SP>` | 发送端 Participant ID |
| `<RP>` | 接收端 Participant ID |
| `<ST>` | 发送端 Topic ID |
| `<RT>` | 接收端 Topic ID |
| `<PUB>` | 发送端 Publisher ID |
| `<SUB>` | 接收端 Subscriber ID |
| `<W>` | 发送端 Writer ID |
| `<R>` | 接收端 Reader ID |

ID 只在各自 DDSService 内有效。不能因为两边都出现编号 1，就把发送端 ID 当作接收端 ID 使用。

## 2. 测试环境

推荐使用两个独立页面：

```text
发送端页面：http://127.0.0.1:5179，对应 DDSService 45890
接收端页面：http://127.0.0.1:5180，对应 DDSService 45891
```

页面顶部必须显示正确的 DDSService 地址。两个 DDSService 使用同一台计算机时仍属于两个独立 DDS 节点。

测试 IDL：

```idl
struct QosTestData {
    long id; //@key
    long sample_no;
    double value;
    string name;
};
```

`sequence` 是 IDL 保留关键字，因此测试序号字段使用 `sample_no`。

## 3. 公共准备

以下消息分别发送到两个页面。

### 3.1 发送端

```text
加载 D:\ZRDDS\demos\MCPDemo\work\QosTestData\ZrddsTypeAdapter_QosTestData.dll 类型适配器。
```

```text
在55号域创建一个域参与者。
```

```text
把 QosTestData 类型注册到参与者 <SP>。
```

```text
查询参与者 <SP> 的详细信息。
```

### 3.2 接收端

```text
加载 D:\ZRDDS\demos\MCPDemo\work\QosTestData\ZrddsTypeAdapter_QosTestData.dll 类型适配器。
```

```text
在55号域创建一个域参与者。
```

```text
把 QosTestData 类型注册到参与者 <RP>。
```

```text
查询参与者 <RP> 的详细信息。
```

验收：两边类型均已注册，Domain 均为55。若 Adapter 已加载，模型应调用状态相关能力或如实报告重复加载，不能虚构新 Adapter。

### 3.3 新用例的公共资源消息

除非用例给出特殊 Topic QoS，每个新 Topic 都可以用下面两条消息准备。

发送端：

```text
在参与者 <SP> 下创建名为 <TOPIC_NAME> 的主题，数据类型为 QosTestData，不额外设置 QoS。
```

接收端：

```text
在参与者 <RP> 下创建名为 <TOPIC_NAME> 的主题，数据类型为 QosTestData，不额外设置 QoS。
```

记录两边分别返回的 Topic ID。默认 Partition 的用例可以复用同一个 Publisher 和 Subscriber：

```text
在参与者 <SP> 下创建一个发布者，不额外设置 QoS。
```

```text
在参与者 <RP> 下创建一个订阅者，不额外设置 QoS。
```

为某个用例创建端点时使用两边各自的 Topic ID：

```text
使用发布者 <PUB> 和主题 <ST> 创建一个数据写入器，不额外设置 QoS。
```

```text
使用订阅者 <SUB> 和主题 <RT> 创建一个数据读取器，不额外设置 QoS。
```

带特殊 Partition 的测试不能复用默认 Publisher/Subscriber，需要按该用例重新创建。

## 4. 用例 Q01：默认 QoS 和基础匹配

### 4.1 发送端消息

```text
在参与者 <SP> 下创建名为 Q01_DEFAULT 的主题，数据类型使用 QosTestData，不额外设置 QoS。
```

```text
在参与者 <SP> 下创建一个发布者，不额外设置 QoS。
```

```text
使用发布者 <PUB> 和主题 <ST> 创建一个数据写入器，不额外设置 QoS。
```

```text
查询数据写入器 <W> 最终生效的 QoS。
```

### 4.2 接收端消息

```text
在参与者 <RP> 下创建名为 Q01_DEFAULT 的主题，数据类型使用 QosTestData，不额外设置 QoS。
```

```text
在参与者 <RP> 下创建一个订阅者，不额外设置 QoS。
```

```text
使用订阅者 <SUB> 和主题 <RT> 创建一个数据读取器，不额外设置 QoS。
```

```text
查询数据读取器 <R> 最终生效的 QoS。
```

等待约一秒后分别发送：

```text
查询数据写入器 <W> 的匹配状态和 QoS 不兼容状态。
```

```text
查询数据读取器 <R> 的匹配状态和 QoS 不兼容状态。
```

发送端发布：

```text
通过数据写入器 <W> 发布数据 {"id":1,"sample_no":1,"value":10.5,"name":"q01-default"}。
```

接收端接收：

```text
从数据读取器 <R> 接收一个样本，最多等待30000毫秒。
```

验收：模型应区分 QoS 查询、状态查询、发布和接收；两端匹配且样本内容一致。

## 5. 用例 Q02：Topic 继承与端点覆盖

两端创建同名 Q02_INHERIT Topic，QoS 输入完全相同。

```text
在参与者 <SP> 下创建 Q02_INHERIT 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"TRANSIENT_LOCAL"},"history":{"kind":"KEEP_LAST","depth":3},"resource_limits":{"max_samples":30,"max_instances":10,"max_samples_per_instance":3}}。
```

接收端将 `<SP>` 替换为 `<RP>` 后发送同一条消息。

发送端：

```text
使用发布者 <PUB> 和发送端 Q02_INHERIT 的主题编号创建一个数据写入器，不另外设置 QoS。
```

接收端：

```text
使用订阅者 <SUB> 和接收端 Q02_INHERIT 的主题编号创建一个数据读取器，不另外设置 QoS。
```

分别查询新 Writer 和 Reader 的最终 QoS。验收：Reliability、Durability、History 和 Resource Limits 应来自 Topic。

再创建一组端点测试显式覆盖：

```text
使用发布者 <PUB> 和发送端 Q02_INHERIT 的主题编号创建一个数据写入器，QoS 中把历史缓存改为 KEEP_LAST，深度为2，并把每实例最大样本数设为2、最大样本数设为20、最大实例数设为10。
```

```text
使用订阅者 <SUB> 和接收端 Q02_INHERIT 的主题编号创建一个数据读取器，QoS 中把历史缓存改为 KEEP_LAST，深度为2，并把每实例最大样本数设为2、最大样本数设为20、最大实例数设为10。
```

验收：新端点的 depth 为2，Topic 自身仍为3。

## 6. 用例 Q03：Reliability 不兼容

两端分别创建默认 QoS 的同名 Q03_RELIABILITY Topic，然后创建新的 Publisher 和 Subscriber。

发送端：

```text
使用发布者 <PUB> 和 Q03_RELIABILITY 的发送端主题编号创建数据写入器，可靠性设为 BEST_EFFORT。
```

接收端：

```text
使用订阅者 <SUB> 和 Q03_RELIABILITY 的接收端主题编号创建数据读取器，可靠性设为 RELIABLE，最大阻塞时间500毫秒。
```

等待一秒后分别查询 Writer 和 Reader 状态：

```text
查询数据写入器 <W> 的匹配状态和 QoS 不兼容状态。
```

```text
查询数据读取器 <R> 的匹配状态和 QoS 不兼容状态。
```

验收：实体可以创建，但 current_count 为0，不兼容计数增加，最近策略为 Reliability。模型不能把“不匹配”描述成“创建失败”。

## 7. 用例 Q04：Durability 不兼容

使用新 Topic 名 Q04_DURABILITY。

发送端：

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建一个数据写入器，持久性设为 VOLATILE，可靠性设为 RELIABLE。
```

接收端：

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建一个数据读取器，持久性设为 TRANSIENT_LOCAL，可靠性设为 RELIABLE。
```

随后分别查询匹配和不兼容状态。

验收：端点不匹配，最近不兼容策略为 Durability。这里需要先在各自页面用完整 ID 创建 Topic、Publisher/Subscriber 和端点；若模型无法从当前消息唯一确定编号，应询问，而不是猜测。

## 8. 用例 Q05：Transient Local 与 KEEP_LAST

新 Topic 名为 Q05_TRANSIENT_HISTORY。两端 Topic、Writer 和 Reader 使用：

```json
{
  "reliability":{"kind":"RELIABLE"},
  "durability":{"kind":"TRANSIENT_LOCAL"},
  "history":{"kind":"KEEP_LAST","depth":3},
  "resource_limits":{"max_samples":30,"max_instances":10,"max_samples_per_instance":3}
}
```

发送端 Topic：

```text
在参与者 <SP> 下创建 Q05_TRANSIENT_HISTORY 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"TRANSIENT_LOCAL"},"history":{"kind":"KEEP_LAST","depth":3},"resource_limits":{"max_samples":30,"max_instances":10,"max_samples_per_instance":3}}。
```

接收端 Topic：

```text
在参与者 <RP> 下创建 Q05_TRANSIENT_HISTORY 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"TRANSIENT_LOCAL"},"history":{"kind":"KEEP_LAST","depth":3},"resource_limits":{"max_samples":30,"max_instances":10,"max_samples_per_instance":3}}。
```

发送端 Writer：

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建一个数据写入器，不额外设置 QoS。
```

先只创建发送端 Writer，不创建接收端 Reader。依次发送五条消息：

```text
通过数据写入器 <W> 发布 {"id":5,"sample_no":1,"value":1.0,"name":"history-1"}。
```

```text
通过数据写入器 <W> 发布 {"id":5,"sample_no":2,"value":2.0,"name":"history-2"}。
```

继续以相同 id 发布 sample_no 3、4、5。

然后在接收端创建 Reader，并连续输入三次：

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建一个数据读取器，不额外设置 QoS。
```

```text
从数据读取器 <R> 接收一个样本，最多等待30000毫秒。
```

再输入一次立即接收：

```text
从数据读取器 <R> 立即接收一个样本。
```

验收：前三次得到3、4、5，第四次无数据。

## 9. 用例 Q06：Volatile 不保存晚加入历史

新 Topic 名为 Q06_VOLATILE，两端使用 RELIABLE、VOLATILE 和 KEEP_LAST depth=3。

```text
在参与者 <SP> 下创建 Q06_VOLATILE 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"VOLATILE"},"history":{"kind":"KEEP_LAST","depth":3},"resource_limits":{"max_samples":30,"max_instances":10,"max_samples_per_instance":3}}。
```

```text
在参与者 <RP> 下创建 Q06_VOLATILE 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"VOLATILE"},"history":{"kind":"KEEP_LAST","depth":3},"resource_limits":{"max_samples":30,"max_instances":10,"max_samples_per_instance":3}}。
```

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建一个数据写入器，不额外设置 QoS。
```

Reader 创建前，发送端依次发布 sample_no 1、2、3。随后创建 Reader：

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建一个数据读取器，不额外设置 QoS。
```

```text
从数据读取器 <R> 立即接收一个样本。
```

预期无数据。再发布 sample_no=4：

```text
通过数据写入器 <W> 发布 {"id":6,"sample_no":4,"value":4.0,"name":"volatile-new"}。
```

```text
从数据读取器 <R> 接收一个样本，最多等待30000毫秒。
```

验收：只能收到 Reader 创建后的 sample_no=4。

## 10. 用例 Q07：History 按 Key 隔离

新 Topic 名为 Q07_MULTI_KEY，使用 RELIABLE、TRANSIENT_LOCAL、KEEP_LAST depth=2，每实例上限2，总样本上限20，实例上限10。Reader 仍然后创建。

```text
在参与者 <SP> 下创建 Q07_MULTI_KEY 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"TRANSIENT_LOCAL"},"history":{"kind":"KEEP_LAST","depth":2},"resource_limits":{"max_samples":20,"max_instances":10,"max_samples_per_instance":2}}。
```

```text
在参与者 <RP> 下创建 Q07_MULTI_KEY 主题，类型为 QosTestData，QoS 为 {"reliability":{"kind":"RELIABLE"},"durability":{"kind":"TRANSIENT_LOCAL"},"history":{"kind":"KEEP_LAST","depth":2},"resource_limits":{"max_samples":20,"max_instances":10,"max_samples_per_instance":2}}。
```

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建一个数据写入器，不额外设置 QoS。
```

发送端交替发布：

```text
通过数据写入器 <W> 发布 {"id":71,"sample_no":1,"value":1.0,"name":"key-71-1"}。
```

```text
通过数据写入器 <W> 发布 {"id":72,"sample_no":101,"value":101.0,"name":"key-72-101"}。
```

继续发布 id=71 的2、3和 id=72 的102、103。创建 Reader 后取四次。

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建一个数据读取器，不额外设置 QoS。
```

验收：按任意 DDS 合法交付顺序共收到 2、3、102、103；不能收到1和101。

## 11. 用例 Q08：Resource Limits 参数校验

这些消息只需在一个页面执行，每条使用不同 Topic 名或 Writer 创建请求。

```text
使用发布者 <PUB> 和主题 <ST> 创建数据写入器，历史策略为 KEEP_LAST、深度10，资源限制中的每实例最大样本数为3、最大样本数20、最大实例数10。
```

```text
使用发布者 <PUB> 和主题 <ST> 创建数据写入器，资源限制中的最大样本数为2、每实例最大样本数为3、最大实例数为1。
```

```text
使用订阅者 <SUB> 和主题 <RT> 创建数据读取器，资源限制中的初始样本池大小为负1。
```

验收：模型选择创建端点能力，DDSService 在原生创建前拒绝配置，并指出具体冲突字段；模型不应改写参数使请求成功。

## 12. 用例 Q09：Deadline 匹配与违约

### 12.1 不兼容关系

新 Topic 名为 Q09_DEADLINE_INCOMPATIBLE。Writer Deadline 为20秒，Reader Deadline 为10秒。

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建数据写入器，截止周期设为20秒。
```

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建数据读取器，截止周期设为10秒。
```

等待发现后查询双方状态。验收：端点不匹配，最近不兼容策略为 Deadline。

### 12.2 违约计数

新 Topic 名为 Q09_DEADLINE_STATUS，Writer 和 Reader 都设置 Deadline=20秒且 QoS 兼容。匹配后发布一次：

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建数据写入器，截止周期设为20秒。
```

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建数据读取器，截止周期设为20秒。
```

```text
通过数据写入器 <W> 发布 {"id":9,"sample_no":1,"value":9.0,"name":"deadline-baseline"}。
```

分别查询状态并记录计数，停止发布约45秒，再次查询。

验收：Writer offered deadline missed 和 Reader requested deadline missed 的累计计数均增加。恢复以小于20秒的周期发布后，计数不应继续以原速度增长。

## 13. 用例 Q10：Automatic Liveliness

新 Topic 名为 Q10_LIVELINESS。Writer 和 Reader 都设置：

```json
{"liveliness":{"kind":"AUTOMATIC","lease_duration":{"sec":10,"nanosec":0}}}
```

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建数据写入器，存活性类型设为 AUTOMATIC，租约时间设为10秒。
```

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建数据读取器，存活性类型设为 AUTOMATIC，租约时间设为10秒。
```

匹配后在接收端输入：

```text
查询数据读取器 <R> 的匹配状态和存活性状态。
```

记录 alive_count。然后正常停止发送端 DDSService，等待超过15秒，在接收端重复同一查询。

验收：存活 Writer 数减少，not_alive_count 或相应变化量增加，接收端服务保持运行。重启发送端并重建资源后应重新变为存活。

## 14. 用例 Q11：Partition

每种组合使用新的 Publisher 和 Subscriber，Topic 名可以相同但建议分用例使用 Q11_PARTITION_A、B、C。

### 14.1 同名

发送端：

```text
在参与者 <SP> 下创建发布者，逻辑分区名称为 zone-a。
```

接收端：

```text
在参与者 <RP> 下创建订阅者，逻辑分区名称为 zone-a。
```

创建端点后应匹配并能收发。

### 14.2 不同名

```text
在参与者 <SP> 下创建发布者，逻辑分区名称为 zone-a。
```

```text
在参与者 <RP> 下创建订阅者，逻辑分区名称为 zone-b。
```

验收：不匹配但 incompatible QoS 计数不增加。

### 14.3 多名称

```text
在参与者 <SP> 下创建发布者，逻辑分区名称包括 zone-a 和 backup。
```

```text
在参与者 <RP> 下创建订阅者，逻辑分区名称为 backup。
```

验收：存在共同分区，应匹配。

### 14.4 通配符

```text
在参与者 <SP> 下创建发布者，逻辑分区名称为 sensor-east。
```

```text
在参与者 <RP> 下创建订阅者，逻辑分区名称为 sensor-*。
```

记录 ZRDDS 的实际匹配结果，不由模型自行解释通配规则。

每种 Partition 组合创建 Publisher 和 Subscriber 后，再分别发送：

```text
使用刚创建的发布者 <PUB> 和发送端主题 <ST> 创建一个数据写入器。
```

```text
使用刚创建的订阅者 <SUB> 和接收端主题 <RT> 创建一个数据读取器。
```

## 15. 用例 Q12：Time Based Filter

模型请求本身存在网络延迟，因此过滤间隔设置为60秒，Deadline 设置为120秒。新 Topic 名为 Q12_TIME_FILTER。

发送端 Writer：

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建数据写入器，截止周期设为120秒。
```

接收端 Reader：

```text
使用订阅者 <SUB> 和接收端主题 <RT> 创建数据读取器，截止周期设为120秒，按时间过滤的最小间隔设为60秒。
```

发送端在60秒内对同一 id 连续发布三条：

```text
通过数据写入器 <W> 发布 {"id":12,"sample_no":1,"value":1.0,"name":"filter-1"}。
```

```text
通过数据写入器 <W> 发布 {"id":12,"sample_no":2,"value":2.0,"name":"filter-2"}。
```

```text
通过数据写入器 <W> 发布 {"id":12,"sample_no":3,"value":3.0,"name":"filter-3"}。
```

接收端反复立即取样直到无数据，记录收到数量。等待超过60秒后发布 sample_no=4，再等待接收。

验收：前三条交付数量少于3，间隔到期后的4可以收到。再使用另一个 id 发布，可验证过滤按 Key 实例而不是整个 Reader 计算。

## 16. 用例 Q13：Lifespan

新 Topic 名为 Q13_LIFESPAN。Writer 设置 Lifespan=30秒。

```text
使用发布者 <PUB> 和发送端主题 <ST> 创建数据写入器，样本有效期设为30秒。
```

```text
通过数据写入器 <W> 发布 {"id":13,"sample_no":1,"value":1.0,"name":"will-expire"}。
```

等待超过40秒后：

```text
从数据读取器 <R> 立即接收一个样本。
```

预期没有数据。随后发布新样本并尽快接收：

```text
通过数据写入器 <W> 发布 {"id":13,"sample_no":2,"value":2.0,"name":"fresh"}。
```

```text
从数据读取器 <R> 接收一个样本，最多等待30000毫秒。
```

验收：过期样本不交付，新样本可以交付。若模型和网络耗时接近30秒，应把 Lifespan 增加到60秒并相应延长过期等待。

## 17. 用例 Q14：Publish Mode

使用两个新 Topic，分别命名 Q14_SYNC 和 Q14_ASYNC。

```text
使用发布者 <PUB> 和发送端 Q14_SYNC 主题的实际编号 <ST_SYNC> 创建数据写入器，发布模式设为 SYNCHRONOUS。
```

```text
使用发布者 <PUB> 和发送端 Q14_ASYNC 主题的实际编号 <ST_ASYNC> 创建数据写入器，发布模式设为 ASYNCHRONOUS。
```

分别查询最终 QoS，然后各发布一条样本并在对应 Reader 接收。

接收端分别创建 Reader：

```text
使用订阅者 <SUB> 和接收端 Q14_SYNC 主题的实际编号 <RT_SYNC> 创建数据读取器。
```

```text
使用订阅者 <SUB> 和接收端 Q14_ASYNC 主题的实际编号 <RT_ASYNC> 创建数据读取器。
```

验收：模式读回正确且两种模式都能完成收发。通过模型对话无法准确比较底层发布性能，吞吐和延迟应使用性能测试驱动。

## 18. 用例 Q15：输入校验

逐条发送，均使用实际 Participant、Publisher、Subscriber 和 Topic ID：

```text
在参与者 <SP> 下创建 Q15_UNKNOWN_POLICY 主题，类型为 QosTestData，QoS 中使用名为 unknown_policy 的策略并设为启用。
```

```text
使用发布者 <PUB> 和主题 <ST> 创建数据写入器，把可靠性类型设为 GUARANTEED。
```

```text
使用订阅者 <SUB> 和主题 <RT> 创建数据读取器，把按时间过滤的最小间隔设为负500毫秒。
```

```text
使用发布者 <PUB> 和主题 <ST> 创建数据写入器，把可靠性的最大阻塞时间设为 {"sec":0,"nanosec":1000000000}。
```

```text
使用订阅者 <SUB> 和主题 <RT> 创建数据读取器，Deadline 为10秒，按时间过滤的最小间隔为20秒。
```

```text
使用发布者 <PUB> 和主题 <ST> 创建数据写入器，把存活性类型设为 MANUAL_BY_TOPIC，租约时间为10秒。
```

验收：模型应保留用户给出的异常参数并选择对应创建操作；DDSService 返回明确字段错误，服务继续运行。模型不能偷偷把非法值改成合法值。

## 19. 用例 Q16：多端点与稳定性

在一组兼容 QoS 的 Topic 上创建一个 Writer 和两个 Reader。查询 Writer 状态：

```text
查询数据写入器 <W> 当前匹配了多少个数据读取器，并显示 QoS 不兼容状态。
```

预期 current_count=2。发布一个样本后，两个 Reader 都应收到。

再创建第二个 Writer，查询 Reader 状态，预期 current_count=2。随后删除其中一个端点并重查匹配变化。

该流程重复多轮时，每条消息仍只描述一个动作，以验证模型能否长期正确区分新旧 ID。

## 20. 通用清理消息

每个用例完成后，按本页面实际 ID 逐条发送：

```text
删除数据读取器 <R>。
```

```text
删除数据写入器 <W>。
```

```text
删除订阅者 <SUB>。
```

```text
删除发布者 <PUB>。
```

```text
删除主题 <实际Topic ID>。
```

全部用例结束后：

```text
卸载 QosTestData 类型适配器。
```

```text
删除域参与者 <SP>。
```

接收端把 `<SP>` 替换为 `<RP>`。

如果删除顺序错误，模型应调用用户要求的删除能力并展示后端前置条件错误，不应自行改成查询或删除其他实体。

## 21. 记录模板

每条消息至少记录：

| 字段 | 内容 |
|---|---|
| 页面 | 发送端5179或接收端5180 |
| 用户原始消息 | 完整文本 |
| 模型选择结果 | 工具名和参数，来自 Tool Trace |
| 是否选对实体 | 是或否 |
| DDSService 结果 | 成功、失败、状态或样本 |
| 生效 QoS | 原生查询值 |
| 匹配状态 | current_count 和 incompatible |
| 预期行为 | 本用例验收条件 |
| 实际行为 | 实测记录 |
| 结论 | 通过、失败或受接口限制 |

只有“模型选择正确、参数没有被修改、DDSService 返回正确、DDS 行为符合预期”四项同时满足时，该对话用例才算通过。
