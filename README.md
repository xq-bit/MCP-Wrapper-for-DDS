# 硅基流动 + MCP + ZRDDS 最小闭环 Demo

## 创建独立 ZRDDS 服务

手动创建一个 Visual Studio x64 C++ 空项目，例如命名为 `DdsService`，加入：

```text
D:\ZRDDS\demos\MCPDemo\dds_service.cpp
```

复制 `PublisherDemo` 的 ZRDDS 配置：

```text
预处理器：_ZRDDSCPPINTERFACE
头文件：D:\ZRDDS\ZRDDS-2.5.0\include\ZRDDSCoreInterface
        D:\ZRDDS\ZRDDS-2.5.0\include\CPlusPlusInterface
库目录：$(ZRDDS_HOME)\lib
库文件：ZRDDSCppzd_VS2015.lib
```

生成 `dds_service.exe` 后，在 `D:\ZRDDS\ZRDDS-2.5.0` 作为工作目录启动它：

```powershell
cd D:\ZRDDS\ZRDDS-2.5.0
& "D:\ZRDDS\demos\MCPDemo\DdsService\x64\Debug\DdsService.exe"
```

服务监听：`127.0.0.1:45890`。保持该窗口运行，再启动 MCP Client。

## 安装

```cmd
python -m pip install --force-reinstall -r requirements.txt
```

## 运行

确保 `DDSService.exe` 正在运行，并准备硅基流动 API Key。模型请求直接发往硅基流动，
不再需要启动本地模型服务。请在启动客户端或 Web 服务的同一个 PowerShell 窗口设置：

```powershell
$env:SILICONFLOW_API_KEY = '你的 API Key'
$env:SILICONFLOW_MODEL = 'Pro/zai-org/GLM-5.1'
$env:SILICONFLOW_BASE_URL = 'https://api.siliconflow.cn/v1'
```

`SILICONFLOW_MODEL`、`SILICONFLOW_BASE_URL` 和 `SILICONFLOW_TIMEOUT` 可选；默认模型为
`Pro/zai-org/GLM-5.1`，默认请求超时为 120 秒。API Key 只从环境变量读取，不要写入代码
或提交到 Git。

排查模型选错工具时，可以临时设置 `$env:SILICONFLOW_DEBUG = '1'`。客户端或
`web_api.py` 所在终端会打印实际发送的消息、工具 Schema 和模型返回的 tool call，
但不会打印 API Key。日志包含用户输入和工具参数，排查完成后应取消该变量。

在本目录中运行：

```cmd
python client.py
```

## Vue 可视化 Demo

`frontend` 提供硅基流动/MCP 自然语言对话、DDSService 运行总览、IDL 异步构建、
任务队列、实体创建和 JSON 收发操作台。浏览器通过根目录的 `web_api.py` 访问；
对话层维护一个真实 MCP ClientSession，并从 `server.py` 动态读取工具 Schema。
HTTP 桥接不保存 DDS 实体，也不会启动 DDSService。

页面最多可建立 6 个独立对话。各对话的模型历史和 MCP 会话隔离，但共享同一个
DDSService 资源空间，可用一个对话等待接收、另一个对话发布样本。

首次使用先安装项目内前端依赖：

```powershell
Set-Location 'D:\ZRDDS\demos\MCPDemo\frontend'
npm install
```

开发模式需要两个终端：

```powershell
# 终端 1：HTTP 桥接，默认连接 DDSService 127.0.0.1:45890
Set-Location 'D:\ZRDDS\demos\MCPDemo'
python web_api.py

# 终端 2：Vue/Vite
Set-Location 'D:\ZRDDS\demos\MCPDemo\frontend'
npm run dev
```

浏览器打开 `http://127.0.0.1:5173`。也可以执行 `npm run build`，然后只运行
`python web_api.py`，由它在 `http://127.0.0.1:5179` 托管构建后的页面。
详细说明见 `frontend/README.md`。

输入：

```text
查询 1 号传感器状态
```

测试真实 ZRDDS Participant：

```text
请在 DDS 域 80 创建一个域参与者
```

预期看到：

```text
MCP tools: create_domain_participant, delete_domain_participant,
           load_type_adapter, get_type_adapter_status, unload_type_adapter,
           register_type_adapter, create_topic, create_publisher,
           create_subscriber, create_datawriter, list_datawriters,
           create_datareader, list_datareaders,
           publish_data, take_data, get_task_status, wait_task,
           cancel_task, list_tasks, ...
调用 MCP 工具: get_sensor_status({"sensor_id": 1})
最终回答：...
```

## 动态 TypeAdapter DLL 最小测试

先准备一个 IDL 文件或使用自然语言描述类型。现在 IDL 生成、`zrddsgen`、
DLL 编译和 DDS 运行时都由同一个 `DDSService.exe` 完成。运行
`MCPDemo\client.py` 后输入：

```text
定义一个传感器类型，包含 long sensor_id（主键）、double value、string name
```

也可以上传 `D:\ZRDDS\demos\MCPDemo\uploads` 下的文件：

```text
/upload uploads/DynamicSensor.idl
```

提交后先返回 `accepted` 和 `task_id`；客户端会在后台轮询，不阻塞继续对话。
任务成功完成时会主动显示最终 `result`，其中包含 `artifact_dir` 和 DLL 路径。
确认最终状态为 `succeeded` 后再输入：

```text
加载类型适配器 DLL：D:\ZRDDS\demos\MCPDemo\work\SensorDirectCheck\ZrddsTypeAdapter_SensorDirectCheck.dll
```

DDSService 会完成以下检查：

1. DLL 必须位于 `D:\ZRDDS\demos\MCPDemo\work` 下。
2. DLL 必须存在，并且扩展名为 `.dll`。
3. `LoadLibraryW` 必须成功。
4. TypeAdapter 的固定 ABI 导出必须全部存在。
5. 类型名必须可以读取。

成功时，DDSService 窗口会显示类似日志：

```text
received load_adapter
adapter loaded, type=SensorDirectCheck
```

随后可以输入：

```text
查询当前加载的类型适配器
```

应返回 `loaded=true`、类型名、DLL 路径和已注册 Participant 数量。

最后输入：

```text
卸载当前类型适配器
```

应返回 `operation=unload_adapter`。这个阶段只验证动态加载和固定 ABI，
不会创建 Participant、Topic、Writer 或 Reader。

## DDSService 创建 DDS 实体

加载 DLL 后依次输入：

```text
在 DDS 域 80 创建一个域参与者
注册 SensorDirectCheck 类型到 participant_id=1
创建 SENSOR_DIRECT_CHECK Topic，使用 SensorDirectCheck 类型
创建 Publisher
创建 Subscriber
创建 DataWriter
创建 DataReader
```

DDSService 会创建并保存所有 DDS 实体，TypeAdapter 只参与类型注册和后续
类型化数据操作。成功时服务日志会记录 Participant、Topic、DataWriter
和 DataReader 的 ID。一个 Participant 可以继续创建其他类型的 Topic 和端点。

```text
participant created, id=1, domain=80
registered type=SensorDirectCheck, participant=1
topic created, id=1, name=SENSOR_DIRECT_CHECK, type=SensorDirectCheck
datawriter created, id=1, topic=1, adapter=SensorDirectCheck
datareader created, id=1, topic=1, adapter=SensorDirectCheck
```

发布请求会由 DDSService 根据 Writer 记录选择 Adapter，再把外部
`DataWriter*` 传入 DLL：

```text
发布 writer_id=1 的数据：{"sensor_id":1,"value":23.5,"name":"sensor-001"}
```

重新生成的 TypeAdapter DLL 会将 `publish_data` 的 JSON 字段映射到 IDL
生成样本，并在 `take_data` 中将接收到的 IDL 样本转换回 JSON。`take_data`
支持可选等待时间：`timeout_ms=0` 同步立即取样；大于 0（例如 30000）时
立即返回 `task_id`，由 DDSService worker 在后台等待。`prepare_idl_for_dll`
和 `prepare_uploaded_idl` 的生成、`zrddsgen` 与 DLL 编译也使用同一任务队列。
客户端收到异步任务的 `accepted` 后会后台轮询，并在任务完成时主动显示最终结果。

当前 Adapter 可映射 ZRDDS IDL 的全部标量类型、`string`、`enum`、嵌套
`struct`、struct 继承、定长/多维数组、`sequence` 和 `typedef`。JSON 数值
范围、字符串与 sequence 上界、数组维度以及对象字段都会严格校验。`union`、
`module`、`#include`、`@shared` 和 `@bitwidth` 当前会在生成前返回明确错误，
不会生成语义不完整的 DLL。详细类型规则见 `DOC/MCP接口说明.md`。

销毁时按相反的依赖顺序输入：

```text
删除 DataWriter
删除 DataReader
删除 Publisher
删除 Subscriber
删除 Topic
卸载 SensorDirectCheck 类型适配器
删除域参与者
```

当前阶段还需重新生成 TypeAdapter DLL 后，再验证 JSON 字段映射和跨进程接收。
DDSService 已提供 `publish_json`、立即 `take_json`、异步等待任务，以及
`get_task_status`、`wait_task`、`cancel_task`、`list_tasks` 任务管理接口。
