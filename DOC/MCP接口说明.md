# MCP 接口说明

## 新增：持续接收与网络发现

| 工具 | 参数 | 功能 |
|---|---|---|
| set_reader_streaming | reader_id：本地正整数 ID；enabled：布尔值 | 开启/停止 Listener 持续取样与 Web 事件推送；开启时不能对同一 Reader 手动 take |
| list_discovered_participants | participant_id：本地观察者正整数 ID | 查询同域 DDS 发现缓存中的外部参与者，返回只读网络标识 |
| list_discovered_topics | participant_id：本地观察者正整数 ID；request_id：可选 | 查询发现的 Topic 名称、类型和网络标识，与 list_topics 本地管理列表独立 |

网络标识不是本地资源编号，不授予远端删除或控制能力。持续接收是服务级设置，
关闭浏览器不会自动停止。完整协议、生命周期和验证步骤见
[Listener 实时推送与网络发现](Listener实时推送与网络发现.md)。

## 1. 当前架构

MCP Client 通过 `server.py` 调用 DDSService。DDSService 是 DDS 实体的唯一所有者；TypeAdapter DLL 只提供某个 IDL 数据类型的运行时函数。

```text
MCP Client
   | stdio
   v
MCPDemo/server.py
   | TCP 127.0.0.1:45890
   v
DDSService
   ├── DomainParticipant
   ├── Topic / Publisher / Subscriber
   ├── DataWriter / DataReader
   └── Writer/Reader -> TypeAdapter 路由

TypeAdapter DLL
   ├── TypeSupport 注册/注销
   ├── JSON 与生成类型 sample 转换
   └── 类型化 write/read/take 函数
```

TypeAdapter 不是 Topic，也不是 Participant。它不创建、不拥有、不销毁 DDS 实体。一个 Adapter 可以被同一 Participant 下的多个同类型 Writer/Reader 使用。

当前唯一注册 MCP 工具的文件是：

```text
D:\ZRDDS\demos\MCPDemo\server.py
```

## 2. 工具总览

| 分类 | MCP 工具 |
|---|---|
| IDL/DLL 生成 | `prepare_idl_for_dll`、`prepare_uploaded_idl` |
| Participant | `list_dds_domains`、`create_domain_participant`、`list_domain_participants`、`get_domain_participant`、`get_domain_participant_entities`、`list_discovered_participants`、`delete_domain_participant` |
| 数据类型 | `load_type_adapter`、`get_type_adapter_status`、`get_type_adapter_schema`、`unload_type_adapter` |
| Topic | `create_topic`、`get_topic_info`、`set_topic_qos`、`delete_topic` |
| Publisher | `create_publisher`、`get_publisher_qos`、`set_publisher_qos`、`list_datawriters`、`delete_publisher` |
| Subscriber | `create_subscriber`、`get_subscriber_qos`、`set_subscriber_qos`、`list_datareaders`、`delete_subscriber` |
| Writer | `create_datawriter`、`get_datawriter_qos`、`set_datawriter_qos`、`get_datawriter_status`、`delete_datawriter` |
| Reader | `create_datareader`、`get_datareader_qos`、`set_datareader_qos`、`get_datareader_status`、`delete_datareader` |
| 数据路由 | `publish_data`、`take_data` |
| 异步任务 | `get_task_status`、`wait_task`、`cancel_task`、`list_tasks` |
| 示例 | `get_sensor_status`、`add_numbers` |

## 3. 通用约定

- DDSService 必须先启动并监听 `127.0.0.1:45890`。
- `domain_id` 必须在 `0` 到 `232` 之间。
- 返回对象一般包含 `ok`；`false` 时查看 `error`、`hint`、`return_code`。
- IDL 构建失败还可能包含 `stage`、`exit_code`、`log_path`。
- `stage` 可能为 `request`、`validate`、`zrddsgen` 或 `compile`。
- DDSService 返回的 `participant_id`、`topic_id`、`publisher_id`、`subscriber_id`、`writer_id`、`reader_id` 是后续工具使用的句柄。
- 当前命令协议要求类型名和 Topic 名为单行、无空白字符的 token。
- 耗时操作先返回 `status: "accepted"` 和 `task_id`。`accepted` 只表示成功入队，不代表操作已经成功；最终状态和结果必须通过任务接口取得。
- `request_id` 用于异步提交幂等。相同 `request_id`、操作和参数不会重复创建任务；相同 `request_id` 携带不同操作或参数会返回冲突错误。

## 4. IDL 与 DLL 生成

当前版本中，TypeAdapter 生成与 Topic 创建已经解耦。两个 IDL 生成工具不再需要 Topic 参数；TypeAdapter 的类型名始终来自 IDL 内部的 `struct` 名称，Topic 名称应在后续 `create_topic` 时单独指定。上传文件名不覆盖 IDL 内部类型名。

TCP PREPARE 请求使用 `PREPARE <idl_size> <request_id>`，后面直接发送 IDL 字节，不发送 Topic 字节。旧的双长度请求格式不再支持。

### 4.1 `prepare_idl_for_dll`

把原生 IDL 交给 DDSService，执行 IDL 校验、`zrddsgen`、生成适配器入口代码和 `cl/link` DLL 编译。

参数：

| 参数 | 类型 | 必填 | 默认值 | 说明 |
|---|---|---:|---|---|
| `idl_text` | `str` | 是 | 无 | UTF-8 IDL 文本，最大 128 KB；类型范围见下表。 |
| `request_id` | `str` | 否 | 自动生成 | 本次异步构建的幂等标识；最长 128 字符且不能包含空白。 |

类型名称由 IDL 内部的 `struct` 名称确定，不使用文件名或 Topic 名称。生成目录固定为 `work\<type_name>`；同名类型再次生成时会清理并覆盖该目录中的旧产物。此阶段不创建或绑定 Topic。

Adapter 的类型名取 IDL 中最后一个未标记 `@Nested` 的 `struct`。同一份 IDL 可以先定义它依赖的 enum、typedef、嵌套 struct 和基类；最后定义要生成 TypeAdapter 的顶层 struct。

当前 Adapter 的 JSON 双向映射能力：

| IDL 能力 | 当前状态 | JSON 表示和校验 |
|---|---|---|
| `boolean` | 支持 | JSON `true` / `false` |
| `octet` | 支持 | 0～255 的 JSON 整数 |
| `char` | 支持 | 只包含一个字节的 JSON 字符串 |
| `short` / `unsigned short` | 支持 | 对应 16 位有符号/无符号整数范围 |
| `long` / `unsigned long` | 支持 | 对应 32 位有符号/无符号整数范围 |
| `long long` / `unsigned long long` | 支持 | 对应 64 位有符号/无符号整数范围；JSON 数字必须能被精确解析为整数 |
| `float` / `double` | 支持 | 有限 JSON 数字，并检查目标类型范围 |
| `string` / `string<N>` | 支持 | UTF-8 JSON 字符串，支持 `\\uXXXX` 转义；省略上界时按 ZRDDSGen 默认上界 255 校验 |
| `enum` | 支持 | 输入可用枚举名称或其整数值；输出使用枚举名称 |
| 嵌套 `struct` | 支持 | JSON 嵌套对象；可使用多个辅助 struct |
| struct 继承 | 支持 | 基类字段和派生类字段展开到同一个 JSON 对象 |
| 定长数组、多维数组 | 支持 | JSON 数组，各维长度必须与 IDL 完全一致 |
| `sequence<T>` / `sequence<T,N>` | 支持 | JSON 数组；省略上界时按 ZRDDSGen 默认上界 255 校验 |
| `typedef` | 支持 | 支持标量、字符串、struct、enum、sequence 和数组别名 |
| `@Nested` | 支持 | 用于辅助 struct，不会被选为顶层 TypeAdapter 类型 |
| `@Key`、`@ID`、`@spare`、`@Extensibility` | 透传 | 由 ZRDDSGen 处理；Adapter 按生成后的成员访问，不改变其 DDS 语义 |
| `union` | 暂不支持 | 判别字段和 case 分支尚未实现 JSON 映射 |
| `@shared` | 暂不支持 | 会改变生成成员的指针及所有权语义 |
| `@bitwidth` | 暂不支持 | 需要按有效位宽校验整数范围 |
| `module`、`#include` | 暂不支持 | 尚未生成命名空间限定类型，也不展开外部 IDL 依赖 |
| `int` | 不支持 | 不是本版 ZRDDSGen 手册列出的 IDL 基础类型，请使用 `short`、`long` 或 `long long` |

输入 JSON 必须包含目标 struct 的全部字段，不能包含额外字段；字段类型、整数范围、字符串/sequence 上界和数组维度都会在 DLL 内校验。Key 示例：

```idl
struct Sensor {
    long sensor_id; //@key
    double value;
    string name;
};
```

工具提交成功时立即返回 `status: "accepted"`、`task_id` 和 `request_id`。构建在 DDSService worker 中执行；任务最终为 `succeeded` 时，其 `result` 才包含 `type_name`、`artifact_dir`、`dll_path`、`build_log_path` 和 `status: "built"`。DLL 位于 `D:\ZRDDS\demos\MCPDemo\work\<type_name>` 下，并导出固定的 TypeAdapter C ABI。

### 4.2 `prepare_uploaded_idl`

读取上传目录中的 IDL，再执行与 `prepare_idl_for_dll` 相同的流程。

| 参数 | 类型 | 必填 | 默认值 | 说明 |
|---|---|---:|---|---|
| `path` | `str` | 是 | 无 | 必须是 `D:\ZRDDS\demos\MCPDemo\uploads` 内存在的 `.idl` 文件，按 UTF-8 读取。 |
| `request_id` | `str` | 否 | 自动生成 | 本次异步构建的幂等标识；最长 128 字符且不能包含空白。 |

文件名只用于定位输入文件；类型名称仍取自文件内部的 `struct` 名称。该工具同样只生成 TypeAdapter 产物，不创建 Topic。

## 5. Participant 工具

Participant 工具都是同步资源操作，不接收 `request_id`。`DomainParticipantManager`
只保存 Participant 记录并管理原生实体生命周期；跨模块实体统计和删除前依赖检查由
`DdsServiceCoordinator` 完成。异步任务的 `request_id` 只由 `TaskManager` 管理。

### 5.1 查询工具

| 工具 | 参数 | 说明 |
|---|---|---|
| `list_dds_domains` | 无 | 按 Domain ID 汇总本服务管理的本地 Participant。 |
| `list_domain_participants` | `domain_id`：可选，`0..232` | 查询全部本地 Participant，或按域号筛选。 |
| `get_domain_participant` | `participant_id`：必填正整数 | 查询一个 Participant 的域号、状态及各类下游实体数量。 |
| `get_domain_participant_entities` | `participant_id`：必填正整数 | 查询一个 Participant 拥有的 Topic、Publisher、Subscriber、Writer、Reader ID 和已注册类型。 |
| `list_discovered_participants` | `participant_id`：必填正整数 | 以本地 Participant 为观察者查询同域远端 Participant；结果只读，不属于本地生命周期管理。 |

### 5.2 `create_domain_participant`

由 DDSService 创建并持有一个 Participant。Participant 可以同时承载多个 Adapter 类型、Topic、Publisher、Subscriber、Writer 和 Reader。

参数：

| 参数 | 类型 | 必填 |
|---|---|---:|
| `domain_id` | `int` | 是 |

成功返回：

```json
{"ok":true,"operation":"create_domain_participant","participant_id":1,"domain_id":80,"state":"enabled"}
```

### 5.3 `delete_domain_participant`

删除 DDSService 持有的 Participant。

| 参数 | 类型 | 必填 |
|---|---|---:|
| `participant_id` | `int` | 是 |

Participant 仍有 Topic、Publisher 或 Subscriber 时会拒绝删除。应先删除 Reader/Writer、Publisher/Subscriber 和 Topic。

## 6. TypeAdapter 工具

### 6.1 `load_type_adapter`

按数据类型名称加载工作目录中已经生成的 DLL。当前支持多个不同类型同时接入；
用户不需要填写 DLL 路径，也不需要了解 TypeAdapter 的内部实现。

| 参数 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `type_name` | `str` | 是 | IDL 内部顶层 `struct` 名称。服务自动查找 `work\\<type_name>\\ZrddsTypeAdapter_<type_name>.dll`。 |

当前生成的 DLL 必须导出以下固定函数：

```text
zrdds_adapter_type_name
zrdds_adapter_register_type
zrdds_adapter_unregister_type
zrdds_adapter_publish_json
zrdds_adapter_take_json
zrdds_adapter_schema
zrdds_adapter_last_error
```

加载成功只表示 DLL 已加载并通过固定 ABI 检查，不会创建 Participant 或其他 DDS 实体。

### 6.2 `get_type_adapter_status`

无参数。返回当前所有已加载 Adapter 的类型名、DLL 路径和已注册 Participant 数量：

```json
{
  "ok": true,
  "operation": "adapter_status",
  "loaded": true,
  "adapters": [
    {"type_name":"Sensor","dll_path":"...","registered_participant_count":1}
  ]
}
```

### 6.3 `get_type_adapter_schema`

查询已加载 TypeAdapter 的字段元数据，用于生成与实际 IDL 类型匹配的 JSON 样本。参数 `type_name` 可省略；仅加载一个 Adapter 时自动选择该类型。

| 参数 | 类型 | 必填 | 默认值 | 说明 |
|---|---|---:|---:|---|
| `type_name` | `str` | 否 | 空字符串 | 已加载的 IDL 类型名；同时加载多个 Adapter 时必须指定。 |

返回的 `schema` 包含顶层类型名和字段结构。字段结构会标明基础类型、枚举、嵌套结构、固定数组或 sequence，以及相应的长度/维度信息。当前生成的 DLL 都导出 `zrdds_adapter_schema`；该入口只提供字段元数据，不参与 DDS 实体生命周期管理。

示例：

```json
{
  "ok": true,
  "operation": "adapter_schema",
  "schema": {
    "version": 1,
    "type_name": "Sensor",
    "fields": [
      {"name": "id", "schema": {"kind": "long", "type": "long"}},
      {"name": "value", "schema": {"kind": "double", "type": "double"}},
      {"name": "name", "schema": {"kind": "string", "type": "string"}}
    ]
  }
}
```

### 6.4 `unload_type_adapter`

卸载 Adapter DLL。参数 `type_name` 可选；只加载一个 Adapter 时可以省略。

| 参数 | 类型 | 必填 | 默认值 |
|---|---|---:|---:|
| `type_name` | `str` | 否 | 空字符串 |

如果仍有 Topic 使用该类型，DDSService 会拒绝卸载。卸载前必须删除对应的 DataWriter、DataReader 和 Topic，并注销类型。Adapter 卸载后不能再调用其函数。

## 7. Topic、Publisher、Subscriber 工具

### 7.1 `create_topic`

在指定 Participant 中创建 Topic。Topic 的类型来自已加载 Adapter 的 `type_name`。如果类型尚未注册，DDSService 会先自动注册。

| 参数 | 类型 | 必填 |
|---|---|---:|
| `participant_id` | `int` | 是 |
| `type_name` | `str` | 是 |
| `topic_name` | `str` | 是 |
| `qos` | `dict` | 否 |

成功返回 `topic_id`。同一个 Participant 可以创建多个不同 Topic，即使它们使用同一个类型。可选 `qos` 支持 Reliability、Durability、History、Resource Limits、Deadline、Liveliness 和 Lifespan；`get_topic_info` 会返回原生 Topic 最终生效的 QoS。

### 7.2 `delete_topic`

参数：`topic_id: int`。Topic 仍有 DataWriter 或 DataReader 时不能删除。

### 7.3 `set_topic_qos`

修改已存在 Topic 的 QoS。参数为 `topic_id: int` 和必填的 `qos: dict`。`qos` 可以只包含需要修改的策略，服务端会先读取当前原生 QoS，再应用提交的字段，未提交的字段保持不变。成功响应中的 `qos` 是 `Topic::get_qos` 返回的实际值；如果策略在 ZRDDS 中不可变或当前状态不允许修改，会返回 `set_qos` 阶段及原生返回码。Topic 修改不会回写已经创建的 Writer/Reader，只影响之后创建并从 Topic 继承配置的端点。

### 7.4 `create_publisher` / `delete_publisher`

`create_publisher` 参数为必填的 `participant_id` 和可选 `qos`，返回 `publisher_id`。Publisher 的 `qos` 当前支持 `partition.names` 字符串数组。Publisher 仍有 Writer 时不能删除。

`delete_publisher` 参数为 `publisher_id`。

`get_publisher_qos(publisher_id)` 从原生 Publisher 读取最终生效的 Partition，而不是返回 MCP 请求副本。

`set_publisher_qos(publisher_id, qos)` 修改 Publisher QoS，目前支持 `partition.names`。该操作不会修改已有 DataWriter 的 QoS。

### 7.5 `create_subscriber` / `delete_subscriber`

`create_subscriber` 参数为必填的 `participant_id` 和可选 `qos`，返回 `subscriber_id`。Subscriber 的 `qos` 当前支持 `partition.names` 字符串数组。Subscriber 仍有 Reader 时不能删除。

`delete_subscriber` 参数为 `subscriber_id`。

`get_subscriber_qos(subscriber_id)` 从原生 Subscriber 读取最终生效的 Partition。

`set_subscriber_qos(subscriber_id, qos)` 修改 Subscriber QoS，目前支持 `partition.names`。该操作不会修改已有 DataReader 的 QoS。

## 8. DataWriter 和 DataReader 工具

### 8.1 `create_datawriter`

由 DDSService 使用 Publisher 和 Topic 创建通用 `DDS::DataWriter*`。DDSService 根据 Topic 的类型记录该 Writer 应调用的 Adapter。

| 参数 | 类型 | 必填 |
|---|---|---:|
| `publisher_id` | `int` | 是 |
| `topic_id` | `int` | 是 |
| `qos` | `dict` | 否 |

成功返回 `writer_id`。Publisher 和 Topic 必须属于同一个 Participant。

`qos` 支持 Reliability、Durability、History、Resource Limits、Deadline、Liveliness、Lifespan 和 Publish Mode。Topic 显式配置过 QoS 时，DDSService 先复制 Topic 的共有策略，再以 Writer 的 `qos` 覆盖。

### 8.2 `list_datawriters`

查询指定 Publisher 当前直接拥有、且由本 DDSService 创建和管理的 DataWriter。

| 参数 | 类型 | 必填 |
|---|---|---:|
| `publisher_id` | `int` | 是 |

返回每个 DataWriter 的 `writer_id`、`publisher_id`、`topic_id` 和 `type_name`。该接口查询实时本地状态，不从 Participant 汇总结果推断。

### 8.3 `delete_datawriter`

参数：`writer_id: int`。由 DDSService 调用所属 Publisher 的 `delete_datawriter`，不是由 Adapter 删除。

`get_datawriter_qos(writer_id)` 返回原生 Writer 最终生效的 QoS。`get_datawriter_status(writer_id)` 返回当前匹配数量、Offered Incompatible QoS、Offered Deadline Missed 和 Liveliness Lost 状态。状态中的 `*_change` 是自上次读取以来的变化量。

`set_datawriter_qos(writer_id, qos)` 修改现有 DataWriter 的 QoS。只提交需要修改的策略；当前支持的字段与 `create_datawriter.qos` 相同。某些 DDS 策略在实体启用后不可变，服务端会保留原值并返回 ZRDDS 的失败码，不会伪造成功。

### 8.4 `create_datareader`

由 DDSService 使用 Subscriber 和 Topic 创建通用 `DDS::DataReader*`，并记录对应 Adapter 路由。

| 参数 | 类型 | 必填 |
|---|---|---:|
| `subscriber_id` | `int` | 是 |
| `topic_id` | `int` | 是 |
| `qos` | `dict` | 否 |

成功返回 `reader_id`。Subscriber 和 Topic 必须属于同一个 Participant。

`qos` 支持 Reliability、Durability、History、Resource Limits、Deadline、Liveliness 和 Time Based Filter。Topic 显式配置过 QoS 时，DDSService 先复制 Topic 的共有策略，再以 Reader 的 `qos` 覆盖。

### 8.5 `list_datareaders`

查询指定 Subscriber 当前直接拥有、且由本 DDSService 创建和管理的 DataReader。

| 参数 | 类型 | 必填 |
|---|---|---:|
| `subscriber_id` | `int` | 是 |

返回每个 DataReader 的 `reader_id`、`subscriber_id`、`topic_id` 和 `type_name`。该接口查询实时本地状态，不使用历史对话中的旧结果。

### 8.6 `delete_datareader`

参数：`reader_id: int`。由 DDSService 调用所属 Subscriber 的 `delete_datareader`，不是由 Adapter 删除。

`get_datareader_qos(reader_id)` 返回原生 Reader 最终生效的 QoS。`get_datareader_status(reader_id)` 返回当前匹配数量、Requested Incompatible QoS、Requested Deadline Missed 和 Liveliness Changed 状态。

`set_datareader_qos(reader_id, qos)` 修改现有 DataReader 的 QoS。只提交需要修改的策略；当前支持的字段与 `create_datareader.qos` 相同。策略不可变或参数组合非法时返回明确失败响应。

### 8.7 QoS 参数公共格式

创建接口未传 `qos` 时使用 ZRDDS 默认值。Duration 可写为 `{"milliseconds": 500}`、`{"sec": 0, "nanosec": 500000000}` 或字符串 `"INFINITE"`。资源无限值使用字符串 `"UNLIMITED"`。

第一期开放的枚举值如下：

- Reliability：`BEST_EFFORT`、`RELIABLE`；
- Durability：`VOLATILE`、`TRANSIENT_LOCAL`；
- History：`KEEP_LAST`、`KEEP_ALL`；
- Liveliness：当前只开放 `AUTOMATIC`，手动模式会明确拒绝；
- Publish Mode：`SYNCHRONOUS`、`ASYNCHRONOUS`。

DDSService 会拒绝未知字段、重复 JSON 字段、非法 Duration，以及 History/Resource Limits、Deadline/Time Based Filter 之间不一致的组合。创建成功响应中的 `qos` 是通过原生 `get_qos` 读回的最终值。

## 8.8 本地实体拓扑中的 QoS

Web API 的 `/api/snapshot?participant_id=<id>` 会在本地拓扑快照中附带 Topic、Publisher、Subscriber、DataWriter 和 DataReader 的实际 QoS。拓扑图点击节点后，在节点详情的“QoS 配置”字段中显示对应实体通过 `get_qos` 读取的配置。该展示只反映当前 DDSService 管理的本地实体，不包含远端发现实体，也不缓存历史值。

## 9. 数据路由工具

### 9.1 `publish_data`

把 JSON 对象交给 Writer 对应的 TypeAdapter。DDSService 根据 `writer_id` 找到 `DataWriter*` 和 Adapter，再调用 DLL 的 `zrdds_adapter_publish_json`。

| 参数 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `writer_id` | `int` | 是 | `create_datawriter` 返回的 Writer 句柄。 |
| `data` | `dict` | 是 | 要发布的 JSON 对象。 |

TypeAdapter 会按 IDL 字段定义校验并把 `data` 映射到生成的样本，之后调用类型化 `DataWriter::write()`。字段缺失、类型错误、超出范围或字符串超界时，发布失败且不会写入。

### 9.2 `take_data`

把接收请求交给 Reader 对应的 TypeAdapter。

| 参数 | 类型 | 必填 | 说明 |
|---|---|---:|---|
| `reader_id` | `int` | 是 | `create_datareader` 返回的 Reader 句柄。 |
| `timeout_ms` | `int` | 否 | `0` 表示同步立即取样；大于 0 时提交异步等待任务，最大 600000 毫秒。 |
| `request_id` | `str` | 否 | 异步等待的幂等标识；`timeout_ms=0` 时不使用。 |

`take_data` 调用 Reader 对应 TypeAdapter 的 `zrdds_adapter_take_json`，将接收到的 IDL 生成样本转换为 JSON。`timeout_ms=0` 时当前 MCP 请求同步取得“有数据/无数据”结果；大于 0 时立即返回 `accepted` 和 `task_id`，worker 使用 Reader 的 ReadCondition + WaitSet 等待 DDS 数据到达，最终 `result` 明确区分收到样本、等待超时、取消和执行失败。

## 10. 异步任务工具

DDSService 当前使用一个有界 FIFO 任务队列。队列最多容纳 16 个待执行任务，并最多保留 256 个任务状态与结果。当前进入队列的操作是 IDL 生成/编译，以及 `timeout_ms>0` 的 `take_data`；其余现有 DDS 操作仍是短同步调用。

### 10.1 `get_task_status`

参数：`task_id: str`。非阻塞返回任务的 `status`、`progress`、`duration_ms`；任务结束后还包含原始工具返回对象 `result`。状态为 `queued`、`running`、`succeeded`、`failed` 或 `cancelled`。

### 10.2 `wait_task`

参数为 `task_id: str` 和 `timeout_ms: int = 5000`。本次查询最多等待 60000 毫秒，但不会取消后台任务。等待到期而任务仍未结束时返回当前状态并带 `wait_timed_out: true`。

### 10.3 `cancel_task`

参数：`task_id: str`。排队中的任务可立即取消；运行中的任务设置取消标志，并在下一个安全检查点结束。`zrddsgen` 或编译器已经启动时不会强制终止外部工具，而会在该阶段返回后响应取消，避免留下半写入产物。

### 10.4 `list_tasks`

无参数。返回 DDSService 当前保留的全部任务快照。任务结果只保存在当前 DDSService 进程内，服务重启后不会恢复。

交互式 `client.py` 收到 `accepted` 后会在后台调用 `get_task_status`。用户可以继续输入其他问题；任务结束后，客户端启动一个不允许工具调用的新模型轮次，主动显示真实最终结果。该机制当前采用轮询，不是 DDSService 主动推送。

## 11. 资源监控工具

### 11.1 `get_resource_metrics`

无参数。返回 DDSService 本次启动周期内的统一资源快照，包含：

- 进程 CPU、工作集、私有内存、运行时间、线程和句柄数量；
- 本地域、Participant、Topic、Publisher、Subscriber、Writer、Reader、数据类型和类型注册关系数量；
- 持续接收 Reader 与正在等待数据的 Reader 数量；
- 任务队列容量、Worker 数和各状态任务数量；
- Listener 事件缓存容量、字节数、累计写入和淘汰数量；
- 每种控制面操作的请求、成功、失败、平均/最大耗时和传输字节数。

监控只读取各 Manager 的权威状态，不保存第二套实体表。远端发现对象不属于本地生命周期，因此不计入本地 DDS 资源数量。完整字段语义与验证步骤见《资源监控能力说明》。

## 12. 推荐调用顺序

```text
1. create_domain_participant(domain_id)
2. prepare_idl_for_dll(...) 或 prepare_uploaded_idl(...) -> accepted/task_id
3. get_task_status(task_id) 或等待客户端后台播报，确认 succeeded
4. load_type_adapter(type_name)
5. create_topic(participant_id, type_name, topic_name)
6. create_topic(participant_id, type_name, topic_name)
7. create_publisher(participant_id)
8. create_subscriber(participant_id)
9. create_datawriter(publisher_id, topic_id)
10. create_datareader(subscriber_id, topic_id)
11. publish_data(writer_id, data) 或 take_data(reader_id)
```

Writer/Reader 创建后，DDSService 会将其记录为：

```text
DataWriter* / DataReader* + 对应 Adapter
```

后续发布或接收操作应把外部实体句柄交给对应 Adapter，而不需要 Adapter 保存实体上下文。

销毁顺序：

```text
delete_datawriter
delete_datareader
delete_publisher
delete_subscriber
delete_topic
unload_type_adapter
delete_domain_participant
```

## 13. 当前未实现能力

TypeAdapter 固定 ABI 已预留：

```cpp
zrdds_adapter_publish_json(void*, const char*)
zrdds_adapter_take_json(void*, char*, size_t)
```

当前 MCP 层已经提供 `publish_data` 和 `take_data` 工具。重新生成的 DLL 会执行
JSON 与 IDL 样本的双向转换；`take_data(timeout_ms>0)` 已进入 DDSService 异步任务队列。
当前接收等待使用 ReadCondition + WaitSet，持续接收结果通过 DDSService 事件缓存、Web API 的 SSE 通道推送到浏览器。任务结果持久化和跨服务重启恢复尚未实现；命令行客户端的后台任务完成播报仍由 `client.py` 查询任务状态实现。

所以当前改造可验证的是：

- 一个 Participant 管理多个类型和多个 Topic；
- 多个 Adapter 同时加载；
- 类型在指定 Participant 中注册；
- DDSService 创建和销毁 Topic、Publisher、Subscriber、Writer、Reader；
- Writer/Reader 保存正确的 Adapter 路由；
- Adapter DLL 不拥有 DDS 实体。

## 14. 非 MCP 接口

以下内容不是可直接给模型调用的 MCP 工具：

- DDSService 内部 TCP 命令，如 `create_topic`、`create_datawriter`；
- TypeAdapter DLL 的 C ABI 导出函数；
- ZRDDS 原生 C++ API，如 `create_topic`、`create_publisher`、`delete_contained_entities`。

它们分别由 `server.py` 和 DDSService 内部使用。
