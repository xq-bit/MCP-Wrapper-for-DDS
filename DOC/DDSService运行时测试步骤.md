# DDSService 运行时测试步骤

本文用于验证 `D:\ZRDDS\demos\MCPDemo` 当前合并后的 DDSService、TypeAdapter DLL、MCP Server 和硅基流动模型 API 链路。

本文只描述测试步骤，不会自动启动或停止任何服务。测试前请确认已经完成 DDSService 编译，并准备好一个由当前 v2 流程编译出的 TypeAdapter DLL。

## 一、测试范围

本轮测试验证：

1. DDSService 能启动并监听 TCP 端口。
2. TypeAdapter DLL 能加载、查询和卸载。
3. DDSService 能独立管理 Participant、Topic、Publisher、Subscriber、DataWriter 和 DataReader。
4. Writer/Reader 能保存正确的 Adapter 路由。
5. DDSService 能把发布请求转交给对应 Adapter。
6. 实体能按依赖逆序销毁，不发生访问冲突。
7. MCP Client 能通过自然语言调用上述操作。
8. IDL 构建和带等待时间的接收能进入任务队列，客户端可继续对话并在完成后主动播报。

当前不作为“必须成功”的功能：

- DDS Listener 回调、长连接事件推送和跨 DDSService 重启恢复任务结果尚未实现；当前客户端通过后台轮询查询任务完成状态。

## 二、测试前准备

### 2.1 编译产物

确认以下文件存在：

```text
D:\ZRDDS\demos\MCPDemo\DDSService\x64\Debug\DDSService.exe
D:\ZRDDS\demos\MCPDemo\DDSService\x64\Release\DDSService.exe
```

同一轮测试只启动其中一个版本，不要同时启动 Debug 和 Release 服务。

### 2.2 TypeAdapter DLL

准备当前流程生成的 DLL，例如：

```text
D:\ZRDDS\demos\MCPDemo\work\SensorDirectCheck\ZrddsTypeAdapter_SensorDirectCheck.dll
```

要求：DLL 位于 `D:\ZRDDS\demos\MCPDemo\work` 内，并包含当前固定 ABI 的全部导出函数。不要继续使用旧的 `DynamicSensor` DLL；修改生成器后必须重新调用 `prepare_uploaded_idl` 或 `prepare_idl_for_dll` 生成新 DLL，否则仍会得到旧的默认样本/不支持接收行为。

### 2.3 服务和客户端窗口

建议准备两个终端窗口：窗口 A 运行 DDSService 并保留标准输出，窗口 B 配置硅基流动 API Key 并运行 MCP Client。测试过程不要关闭窗口 A。

## 三、启动服务验证

在窗口 A 中进入 ZRDDS 安装目录后启动服务。工作目录用于保证 ZRDDS 运行时依赖能够被找到：

```powershell
Set-Location 'D:\ZRDDS\ZRDDS-2.5.0'
& 'D:\ZRDDS\demos\MCPDemo\DDSService\x64\Debug\DDSService.exe'
```

也可以使用 Release 版本：

```powershell
Set-Location 'D:\ZRDDS\ZRDDS-2.5.0'
& 'D:\ZRDDS\demos\MCPDemo\DDSService\x64\Release\DDSService.exe'
```

如需启动第二个本地 DDSService 作为发送端，使用不同的控制端口：

```powershell
Set-Location 'D:\ZRDDS\ZRDDS-2.5.0'
& 'D:\ZRDDS\demos\MCPDemo\DDSService\x64\Debug\DDSService.exe' --port 45891
```

发送端客户端连接该实例前设置：

```powershell
$env:DDS_SERVICE_PORT = '45891'
```

预期：服务保持运行，标准输出显示监听 `127.0.0.1:45890`，没有立即退出或运行库弹窗。如果启动即退出，先保存窗口 A 的完整输出，不要继续 MCP 测试。

## 四、MCP Client 连通性验证

在窗口 B 中执行：

```powershell
Set-Location 'D:\ZRDDS\demos\MCPDemo'
$env:SILICONFLOW_API_KEY = '你的 API Key'
python client.py
```

输入一个不涉及 DDS 的问题：

```text
2 加 3
```

预期：客户端显示 MCP 工具列表并得到模型回答，不出现 `Connection closed` 或硅基流动 API 错误。模型 API 的鉴权、限流或网络错误应先单独排查，不要判断为 DDSService 故障。

## 五、TypeAdapter DLL 测试

每次只输入一个请求，等待上一请求完成后再继续。

### 5.0 异步生成 DLL

可以先用自然语言生成一个类型，或使用 `uploads` 内已有 IDL：

```text
定义 SensorDirectCheck 类型，包含 long sensor_id（主键）、double value、string name，并生成类型适配器
```

```text
根据 D:\ZRDDS\demos\MCPDemo\uploads\SensorDirectCheck.idl 生成类型适配器
```

预期第一次工具返回为 `status=accepted`，同时包含 `task_id` 和 `request_id`，而不是直接报告 `built`。任务运行期间可继续输入“列出当前任务”或其他查询，确认客户端未被构建过程阻塞。任务完成后客户端应主动显示 `succeeded`，其 `result` 中包含：

```text
type_name=SensorDirectCheck
artifact_dir=D:\ZRDDS\demos\MCPDemo\work\SensorDirectCheck
dll_path=...\ZrddsTypeAdapter_SensorDirectCheck.dll
build_log_path=...\build.log
status=built
```

服务日志应依次包含 `task queued`、`task started` 和 `task succeeded`。如果失败，必须以任务最终 `result` 中的 `stage`、`error` 和 `log_path` 为准，不能把 `accepted` 当作生成成功。

### 5.1 加载 DLL

```text
加载类型适配器 DLL：D:\ZRDDS\demos\MCPDemo\work\SensorDirectCheck\ZrddsTypeAdapter_SensorDirectCheck.dll
```

预期 MCP 返回 `ok=true`、`operation=load_adapter` 和类型名 `SensorDirectCheck`。服务窗口应出现类似日志：

```text
received load_adapter
adapter loaded, type=SensorDirectCheck
```

### 5.2 查询状态

```text
查询当前加载的类型适配器
```

预期显示 `loaded=true`、类型名、DLL 路径和已加载信息。

### 5.3 卸载 DLL

尚未创建 Topic 时输入：

```text
卸载当前类型适配器
```

预期返回 `operation=unload_adapter` 且 `ok=true`，再次查询状态为 `loaded=false`。完成后重新加载 DLL 才能继续后续测试。

### 5.4 DLL 负例

可选输入不在 `work` 目录内的 DLL，或缺少固定导出函数的 DLL。预期加载失败并返回路径或导出函数错误，服务进程不能崩溃。

## 六、DDS 实体创建测试

重新加载 DLL 后，按顺序逐项执行，并记录每次返回的 ID。

### 6.1 创建 Participant

```text
在 DDS 域 80 创建一个域参与者
```

预期返回 `participant_id`，例如 `1`。

### 6.2 注册类型

```text
把 SensorDirectCheck 类型注册到 participant_id=1
```

预期返回注册成功。若 `create_topic` 自动注册类型，也要记录实际返回结果。

### 6.3 创建 Topic

```text
创建 SENSOR_DIRECT_CHECK Topic，使用 SensorDirectCheck 类型，participant_id=1
```

预期返回 `topic_id`，并记录类型名 `SensorDirectCheck` 和主题名 `SENSOR_DIRECT_CHECK`。

### 6.4 创建 Publisher 和 Subscriber

```text
在 participant_id=1 创建 Publisher
在 participant_id=1 创建 Subscriber
```

分别记录 `publisher_id` 和 `subscriber_id`。

### 6.5 创建 DataWriter 和 DataReader

使用实际返回的 ID：

```text
为 publisher_id=1、topic_id=1 创建 DataWriter
为 subscriber_id=1、topic_id=1 创建 DataReader
```

预期分别返回 `writer_id` 和 `reader_id`。服务日志应能看到类似信息：

```text
datawriter created, id=1, topic=1, adapter=SensorDirectCheck
datareader created, id=1, topic=1, adapter=SensorDirectCheck
```

重点确认 Writer/Reader 保存的是 Adapter 路由，DDS 实体仍由 DDSService 创建和拥有。

## 七、发布和接收路由测试

### 7.1 发布测试

使用实际 Writer 句柄：

```text
发布 writer_id=1 的数据：{"sensor_id":1,"value":23.5,"name":"sensor-001"}
```

预期 MCP 返回 `ok=true` 和 `operation=publish_json`，服务日志显示 `publish_json routed`、Writer ID 和 Adapter 类型，服务进程不崩溃。

要求使用重新生成的 TypeAdapter DLL。成功表示 Adapter 已将 JSON 字段映射到 IDL 生成样本，并完成类型化 `DataWriter::write()`。

### 7.2 接收测试

```text
从 reader_id=1 接收数据，最多等待 30000 毫秒
```

如果 30 秒内收到数据，任务最终 `result` 应包含 `has_data=true` 和 JSON `data`；没有数据时包含 `has_data=false`、`return_code=TIMEOUT`。发送端和接收端必须使用相同 Domain、Topic、类型名和兼容 QoS。

此调用应先立即返回 `accepted/task_id`，DDSService worker 再在后台等待。等待期间继续输入“查询当前加载的类型适配器”或“列出当前任务”，应可正常执行；客户端在收到样本或超时后主动播报最终结果。还应测试：

- `查询 task_id=... 的任务状态`；
- `等待 task_id=... 最多 1000 毫秒`，确认有限等待不会取消任务；
- 对一个仍在等待的任务输入 `取消 task_id=...`，确认最终为 `cancelled`；
- 使用同一个 `request_id` 重复提交相同请求，确认返回原 `task_id` 而不是创建重复任务。

## 八、依赖关系和异常路径测试

以下测试应返回明确错误，且服务继续运行。

### 8.1 有子实体时删除 Participant

```text
删除 participant_id=1 的域参与者
```

预期拒绝删除，并提示仍存在依赖实体。

### 8.2 有 Writer 时删除 Publisher

```text
删除 publisher_id=1
```

预期拒绝删除，提示先删除 Writer。

### 8.3 有 Reader 时删除 Subscriber

```text
删除 subscriber_id=1
```

预期拒绝删除，提示先删除 Reader。

### 8.4 有端点时删除 Topic

```text
删除 topic_id=1
```

预期拒绝删除，提示先删除 DataWriter 和 DataReader。

### 8.5 有 Topic 使用时卸载 Adapter

```text
卸载 SensorDirectCheck 类型适配器
```

预期拒绝卸载，因为仍有 Topic 使用该类型。

## 九、正常销毁测试

测试结束后必须按依赖逆序销毁：

```text
删除 writer_id=1 的 DataWriter
删除 reader_id=1 的 DataReader
删除 publisher_id=1 的 Publisher
删除 subscriber_id=1 的 Subscriber
删除 topic_id=1 的 Topic
卸载 SensorDirectCheck 类型适配器
删除 participant_id=1 的域参与者
```

每一步应返回 `ok=true`。服务窗口不应出现访问冲突、`abort()`、`0xC0000005` 或运行库调试弹窗。销毁后查询 Adapter 状态，预期为 `loaded=false`。

## 十、多实体、多类型扩展测试（可选）

基础链路通过后，再验证多个实体和多个类型并存：

1. 加载第二个不同类型的 Adapter。
2. 在同一个 Participant 中为第二个类型创建另一个 Topic。
3. 分别创建两个 Topic 的 Publisher、Subscriber、Writer 和 Reader。
4. 分别调用两个 Writer 的 `publish_data`，确认日志中的 Adapter 类型不同。
5. 先清理第二个类型的所有实体，再清理第一个类型的实体。
6. 最后卸载两个 Adapter 并删除 Participant。

此项重点是验证同一 Participant 可以承载多个类型，且 Writer/Reader 通过 Topic 和 Adapter 路由隔离。

## 十一、结果记录模板

| 编号 | 测试项 | 实际结果 | 是否通过 | 日志/错误位置 |
|---|---|---|---|---|
| T01 | DDSService 启动和监听 | 1 | 1 | / |
| T02 | MCP/硅基流动 API 连通性 | 1 | 1 | / |
| T03 | 加载 TypeAdapter DLL | 1 | 1 | / |
| T04 | 查询/卸载 TypeAdapter | 1 | 1 | / |
| T05 | 创建 Participant | 1 | 1 | / |
| T06 | 注册类型和创建 Topic | 1 | 1 | / |
| T07 | 创建 Publisher/Subscriber | 1 | 1 | / |
| T08 | 创建 DataWriter/DataReader | 1 | 1 | / |
| T09 | `publish_data` 路由 | 1 | 1 | / |
| T10 | `take_data(timeout_ms>0)` 入队并异步返回 JSON/超时 | 1 | 1 | / |
| T11 | 依赖关系删除保护 | 1 | 1 | / |
| T12 | 正常逆序销毁 | 1 | 1 | / |
| T13 | 多实体/多类型扩展 | / | / | / |

记录问题时至少保留：使用的 Debug/Release 版本、DLL 完整路径和类型名、MCP 输入原文、MCP 完整返回、DDSService 对应时间段的标准输出，以及是否出现异常代码、弹窗或进程退出。

## 十二、已执行记录（2026-09-01）

本次使用 `DynamicSensor` 类型适配器完成了一轮完整链路验证：

| 测试项 | 实际结果 |
|---|---|
| DDSService 启动 | 成功监听 `127.0.0.1:45890`，进程保持运行 |
| MCP Client 退出/重启 | 输入 `exit` 能正常结束会话；重新启动后工具列表正常 |
| 硅基流动 API/MCP 基础调用 | `add_numbers(2, 3)` 返回 5 |
| 上传 IDL 生成 DLL | `DynamicSensor.idl` 生成成功，状态为 `built` |
| DLL 路径校验 | 仅提供文件名时按预期拒绝；提供 `work` 下完整路径后加载成功 |
| Adapter 状态 | 类型名为 `DynamicSensor`，初始注册 Participant 数为 0 |
| Participant | 域 80 创建成功，`participant_id=1` |
| 类型注册 | `DynamicSensor` 注册到 Participant 1 成功 |
| Topic | `SENSOR_DIRECT_CHECK` 创建成功，`topic_id=1` |
| Publisher/Subscriber | 分别创建成功，ID 均为 1 |
| DataWriter/DataReader | 创建成功，ID 均为 1，日志显示路由到 `DynamicSensor` |
| 发布 | `publish_json routed`，MCP 返回成功 |
| 接收 | 待重新生成 DLL 后验证 `has_data=true` 和 JSON 字段 |
| 删除依赖保护 | 未按顺序删除时正确拒绝 Participant、Publisher、Subscriber、Topic 和 Adapter |
| 逆序清理 | Writer、Reader、Publisher、Subscriber、Topic、Adapter、Participant 最终全部删除成功 |

服务日志中已确认的关键事件：

```text
adapter loaded, type=DynamicSensor
participant created, id=1, domain=80
registered type=DynamicSensor, participant=1
topic created, id=1, name=SENSOR_DIRECT_CHECK, type=DynamicSensor
datawriter created, id=1, topic=1, adapter=DynamicSensor
datareader created, id=1, topic=1, adapter=DynamicSensor
publish_json routed, writer=1, adapter=DynamicSensor
datawriter deleted, id=1
datareader deleted, id=1
adapter unloaded, type=DynamicSensor
participant deleted, id=1
```

### 本轮观察项

1. 输入“同时创建 Publisher 和 Subscriber”时，模型一次提出了两个工具调用；客户端按保护逻辑只执行第一个，随后由用户单独创建 Subscriber。该行为属于模型规划结果，不是 DDSService 创建失败。
2. `unload_type_adapter({})` 在只有一个 Adapter 时，DDSService 支持自动推断类型；本轮模型没有调用工具，而是要求补充 `type_name`。这是模型参数选择行为，后端能力未验证到该分支。
3. DDSService 当前只对部分实体删除操作打印标准输出日志；Publisher、Subscriber 和 Topic 的删除虽已由 MCP 返回成功，但本轮日志中没有对应的成功日志行。后续若需要逐实体审计，应补充这些日志后再测试。
4. 本轮没有验证真实接收数据、JSON 字段映射、Listener 回调、WaitSet 或跨进程发布订阅匹配。
