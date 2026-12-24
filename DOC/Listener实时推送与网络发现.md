# WaitSet 实时接收与网络发现

## 1. 功能与入口

新增三个 FastMCP 工具：

| 工具 | 参数 | 行为 |
|---|---|---|
| set_reader_streaming | reader_id：正整数，本地读者编号；enabled：布尔值 | 开启或停止持续接收，返回 ok、operation、reader_id、enabled |
| list_discovered_participants | participant_id：正整数，本地观察者编号 | 查询观察者发现的外部参与者，排除本服务拥有的参与者 |
| list_discovered_topics | participant_id：正整数，本地观察者编号；request_id：可选，MCP 自动生成 | 查询发现缓存中的 Topic，排除与本地已管理 Topic 原生句柄相同的记录 |

运行总览增加“实时接收”和“网络发现”。点击拓扑 Reader 也可以开启/停止持续接收。
实时接收列表显示本 DDSService 事件；读者下拉框使用当前观察参与者的 Reader。
list_topics 继续查询本地资源，不受网络发现结果影响。

## 2. 数据到达路径

    DDS Writer → DDS Reader → ReadCondition 变为可触发
        → WaitSet 唤醒对应 Reader 线程 → Adapter take_json → 有界事件缓冲
        → DDSService 持久事件连接主动发送 → Web API 转发 SSE → 浏览器显示

每个 Reader 创建一个 `NOT_READ_SAMPLE_STATE` ReadCondition。持续接收线程和带超时的
`take_data` 任务各自用 WaitSet 等待条件，不在 DDS Listener 回调中执行项目代码，也不
通过定时 `take` 轮询数据。WaitSet 被触发后才进入 Adapter 转换；持续接收一次最多处理
16 个样本。不同 Reader 使用独立 WaitSet，TaskManager 也配置多个 worker，因此多个
Reader 可以同时等待。全局 DDS 操作锁只用于取得稳定的 Reader 状态，不覆盖等待时间。

Web API 与 DDSService 通过 `subscribe_events <after>` 建立持久 TCP 事件连接。
DDSService 在事件管理器被 Listener 写入新事件时唤醒对应连接并主动发送 JSON 批次；
没有事件时最多等待 30 秒后发送一次心跳。浏览器侧继续使用 SSE，Web API 只负责转发，
不再每 200ms 建立事件短连接，事件链路只使用持续连接。

## 3. 接收语义

- Reader 默认手动模式。`take_data(timeout_ms=0)` 立即取样；超时大于 0 时由任务
  worker 使用 WaitSet 等待，不产生额外的 `data_available` 通知事件。
- 开启持续接收后根据 ReadCondition 唤醒取样。成功样本以 sample
  事件发送；样本已从原生 Reader 缓存取出。
- 持续接收期间同一 Reader 的 take_data 返回 PRECONDITION_NOT_MET。
  Reader 存在等待任务时也不允许切换为持续接收，切换前应完成或取消等待任务。
- 停止后恢复手动接收，此前已取出的样本不会放回 DDS 缓存。
- 转换失败产生 stream_error 并停止该 Reader 的持续接收，避免重复报错。
- 关闭浏览器、切换页面或关闭对话不会撤销服务级持续接收设置，需显式停止。
- 删除 Reader 时先停止持续接收并等待该 Reader 的异步等待任务退出，再删除
  ReadCondition 和原生 Reader，避免 WaitSet 继续访问已释放对象。
- 服务正常退出时，先停止任务和事件线程，再按依赖逆序释放实体。

## 4. 事件协议与容量

内部命令：`subscribe_events <after>` 建立持续事件连接。after 是非负事件序号。
响应包含 stream_id、next_cursor、lost_events、events。
每个事件包含 event_id、Unix 毫秒时间戳 timestamp_ms 和 event。

| type | 数据 | 含义 |
|---|---|---|
| sample | 上述字段及 data | 持续接收取得的 JSON 样本 |
| stream_error | 上述字段及 result | Adapter 取样或转换失败 |

事件缓存最多保留 512 条且总计不超过 4MB，超过时淘汰最旧事件。
读取不删除事件，每个浏览器独立维护游标，多个浏览器不会互相争抢。
前端只显示最近 100 条事件，不提供无限历史消息查询。

GET /api/events 返回 SSE。Last-Event-ID 格式为 stream_id:event_id。
断线后自动重连并尝试重放，缓冲已淘汰的事件用 gap 报告数量。
服务重启通过新的 stream_id 检测并发出 reset。事件不持久化到磁盘，
不提供永久存储或恰好一次投递保证。

## 5. 网络发现范围

使用原生 get_discovered_participants、get_discovered_participant_data、
get_discovered_topics、get_discovered_topic_data。
观察者必须已创建且位于目标域。发现缓存最终一致，上下线存在检测延迟。
枚举后对象可能消失，此时跳过并返回 skipped_count；原生接口失败时返回错误
和返回码，不将失败当作“没有发现”。

参与者返回 handle、观察域号、scope=remote、manageable=false。
主题返回 handle、topic_name、type_name、scope=discovered 和只读标记。
按原生句柄区分实体，不按名称排除或合并，所以同名远端 Topic 仍可见。
外部参与者可能来自同机其他进程，不能仅凭这些结果断言它属于另一台机器。
Topic 发现记录不推断所属远端参与者，也不构造未经原生数据确认的拓扑关系。

发现成功不等于可以通信：收发仍需要匹配的域、主题、兼容类型与 QoS。
发现类型名不会自动生成本地 TypeAdapter，仍需接入匹配 IDL 类型。
远端网络标识不能传给本地删除实体或创建端点接口。

## 6. 更新与演示

停止占用输出 EXE 的 DDSService，在 VS 生成 Debug/x64，手动启动新 DDSService。
重启 Web API 和模型对话客户端，让 MCP 会话重新获取工具列表。
开发模式等待 Vite 更新；静态模式在 frontend 执行 npm run build。
本次未修改 Adapter ABI，已支持真实 JSON 收发的 DLL 无需因为 WaitSet 重新生成。

### 6.1 实时接收

准备匹配的 Writer 和 Reader。编号按实际返回替换，向模型输入：

    开启1号数据读者的持续接收。

打开运行总览，在另一个对话发布符合类型的样本，例如 DialogueSensor：

    通过1号数据写者发布 {"id":101,"value":23.5,"name":"listener-first"}。
    通过1号数据写者发布 {"id":102,"value":24.5,"name":"listener-second"}。

无需接收命令，实时接收区域应出现两个样本。然后验证模式切换：

    从1号数据读者立即接收一个样本。
    停止1号数据读者的持续接收。
    通过1号数据写者发布 {"id":103,"value":25.5,"name":"manual-again"}。
    从1号数据读者立即接收一个样本。

第一次手动接收应报模式冲突，停止后新发样本应能手动接收。
打开两个浏览器标签页的运行总览，它们应看到同一批事件。
临时断开浏览器连接后恢复，检查重放或明确的缓存缺口提示。

### 6.2 双服务或双机发现

在 A、B 两个 DDSService 中分别创建同域参与者（例如域 80）。
同机时使用不同控制端口，两个 Web API 分别配置相应 DDS_SERVICE_PORT。
跨机器时每台机器各自运行 DDSService 与 Web API，确认 DDS 发现/数据网络可达。

在 B 接入类型并创建 REMOTE_SENSOR Topic，然后在 A 输入：

    查询1号参与者发现的外部参与者。
    查询1号参与者发现的网络主题。

检查 A 返回 B 的网络标识、主题名、类型名；“刷新发现”应显示一致信息。
在 A 创建同名 Topic，再刷新，B 的记录仍应保留；本地拓扑只显示 A 管理的对象。
删除 B 原参与者，再在不同域创建，验证 A 不会发现新域实体；旧记录按 DDS
离线检测规则消失。最后在 A 建兼容 Reader、B 建 Writer，开启 A 持续接收，
在 B 发布并核对真实样本。

## 7. 本次验证记录（2026-09-14）

| 检查 | 结果 |
|---|---|
| Python 单元测试 | 56/56 通过，含 MCP 参数、SSE 游标和重启处理 |
| Vue/Vite 构建 | 通过 |
| DDSService Debug/x64 C++ 编译 | 通过 |
| 替换当前 DDSService.exe | 链接被运行中的 EXE 占用阻止，未替换或停止现有服务 |
| 原生集成检查 | tests/listener_discovery_native.cpp 编译、链接、运行通过 |
| 两个 Reader 同时 WaitSet 等待 | 通过，一次发布分别唤醒并向两个 Reader 交付样本 |
| 连续三个推送样本、手动接收互斥 | 通过 |
| 停止后恢复手动接收 | 通过 |
| 独立游标、缓存溢出提示 | 通过 |
| 外部 Participant 发现 | 原生同进程外部 Participant 测试通过 |
| 外部 Participant 发现 | 通过 |
| 外部 Topic 发现 | 同一测试曾返回 REMOTE_CHECK 与 LISTENER_CHECK，也曾在等待后仍为空；该厂商接口仍需单独稳定性验证 |
| 持续接收时删除 Reader、逆序清理 | 通过 |
| 双机、浏览器端到端、模型自然语言调用 | 尚需上述流程验收，未将单机原生测试当作双机通过 |

原生检查直接调用生产 Manager 和已有 TypeAdapter DLL，使用测试域 224，
不启动 TCP/Web 服务，不操作现有服务资源，结束时清理本次对象。
测试前设置 DDSMCP_SERVICE_ROOT 为项目根目录，避免测试程序目录影响产物路径校验。
