# Topic 服务运行时测试步骤

本文用于复现独立 Topic MCP 的手动链路和自动化测试。构建环境见 [Topic服务架构与依赖配置记录.md](Topic服务架构与依赖配置记录.md)，工具契约见 [Topic模块开发说明.md](Topic模块开发说明.md)。

## 1. 测试范围

验证以下能力：

1. 原生服务能够启动并访问 ZRDDS；
2. 四个 Topic MCP 工具能够经 FastMCP 和 TCP 调用原生服务；
3. 本地 Topic 能够创建、列出、查询和删除；
4. 远端 Topic 能够被发现和查询，并标记为不可管理；
5. 未知 Participant、未注册类型和非法参数返回结构化错误；
6. TypeAdapter 测试 DLL 及负责人流程生成的真实 DLL 都能支持 Topic 创建；
7. DeepSeek 能根据自然语言选择 Topic 工具。

测试不验证 Publisher、Subscriber、Writer、Reader 或数据收发，这些不属于当前 Topic 模块。

## 2. 前置条件

- 已安装 uv 和带 C++ 桌面开发组件的 Visual Studio 2022；
- 工作区包含 `ZRDDS-2.5.0`、`DDSMCP` 和 `experiment/zrdds_topic_mcp`；
- 如测试模型链路，项目 `.env` 已配置有效的 API 参数；
- 端口 `45890` 没有被其他 DDSService 占用。

首次执行：

```powershell
Set-Location '<workspace>\experiment\zrdds_topic_mcp'
.\setup.ps1
.\build.ps1
```

## 3. 手动完整链路

### 3.1 启动原生服务

终端 A：

```powershell
Set-Location '<workspace>\ZRDDS-2.5.0'
& '..\experiment\zrdds_topic_mcp\native\build\dds_topic_service.exe'
```

预期输出包含：

```text
DDS Topic service listening on 127.0.0.1:45890, participant_id=1, domain=80
```

默认模式会为 Participant 1 注册测试类型 `ShapeType` 和 `DDS_String`。

### 3.2 启动自然语言客户端

终端 B：

```powershell
Set-Location '<workspace>\experiment\zrdds_topic_mcp'
& '.\.venv\Scripts\python.exe' '.\client.py'
```

依次输入：

```text
列出 participant_id=1 当前能看到的 Topic
使用 participant_id=1 和 ShapeType 创建名为 STUDENT_DEMO 的 Topic
查询 participant_id=1 中 STUDENT_DEMO 的信息
再次列出 participant_id=1 当前能看到的 Topic
删除 topic_id=刚才返回的编号
```

预期：

- 模型分别调用 `list_topics`、`create_topic`、`get_topic_info` 和 `delete_topic`；
- 创建返回正整数 `topic_id`；
- 本地列表项包含 `scope=local`、`manageable=true`；
- 删除必须使用创建时返回的 `topic_id`，不能用 Topic 名称代替。

输入 `exit` 或 `退出` 结束客户端。

### 3.3 正常停止服务

终端 B 或新终端：

```powershell
Set-Location '<workspace>\experiment\zrdds_topic_mcp'
.\stop_service.ps1
```

应优先使用正常停止，确保 Topic、类型和 Participant 按顺序释放。直接终止进程可能使其他 Participant 在发现租约到期前继续看到旧 Topic。

## 4. 结构化负例

通过客户端或测试脚本验证：

| 场景 | 示例 | 预期错误码 |
|---|---|---|
| Participant 不存在 | `participant_id=99` | `NOT_FOUND` |
| 类型未注册 | `type_name=UnknownType` | `TYPE_NOT_REGISTERED` |
| ID 非正整数 | `topic_id=0` | `INVALID_ARGUMENT` |
| Topic 重名 | 在同一 Participant 创建同名 Topic | `CONFLICT` |
| Topic 已删除 | 再次删除同一 `topic_id` | `NOT_FOUND` |

失败响应必须包含 `ok=false`、`status=failed`、`operation`、`error_code`、`error` 和 `retryable`，服务进程不能因单次错误退出。

## 5. 发现范围测试

测试脚本会启动另一个 Participant 并创建 fixture Topic。调用 `list_topics(1)` 和 `get_topic_info(1, fixture_name)` 时，预期远端项为：

```json
{
  "topic_id": null,
  "scope": "remote",
  "manageable": false,
  "queryable": true
}
```

远端项不能传给 `delete_topic`。如果远端进程被强制结束，发现项可能在约一个默认租约周期后才消失；这属于 DDS 发现语义，不是 Topic 模块保存了历史缓存。

## 6. TypeAdapter 模式

先通过 `build.ps1` 生成 ABI 测试 DLL，再从 ZRDDS 安装目录启动：

```powershell
Set-Location '<workspace>\ZRDDS-2.5.0'
& '..\experiment\zrdds_topic_mcp\native\build\dds_topic_service.exe' `
  --no-builtin-test-types `
  --adapter-dll '<workspace>\experiment\zrdds_topic_mcp\native\build\test_adapter\ZrddsTypeAdapter_TopicAdapterTestType.dll'
```

预期服务报告内置类型已禁用，动态类型来源为 `type_adapter_dll`。随后使用 DLL 返回的类型名创建和删除 Topic；此时用 `ShapeType` 创建应返回未注册错误。

该 DLL 只验证 TypeAdapter 固定 ABI。它不能替代真实 IDL 生成物契约测试。

## 7. 自动化测试

测试会自行启动和停止独立 DDSService，不要预先手动启动服务。三个脚本共用端口 `45890`，必须顺序执行，不能并行：

```powershell
Set-Location '<workspace>\experiment\zrdds_topic_mcp'
& '.\.venv\Scripts\python.exe' '.\tests\test_mcp_tools.py'
& '.\.venv\Scripts\python.exe' '.\tests\test_model_chain.py'
& '.\.venv\Scripts\python.exe' '.\tests\test_real_adapter_contract.py'
```

| 脚本 | 覆盖范围 | 外部条件 |
|---|---|---|
| `test_mcp_tools.py` | 四个工具、负例、Topic 生命周期、远端发现、ABI 测试 DLL | 已完成本项目原生构建 |
| `test_model_chain.py` | DeepSeek 自然语言到 `list_topics` 的模型工具链 | `.env` 中 API 可用；会产生真实 API 调用 |
| `test_real_adapter_contract.py` | 负责人 IDL MCP 生成真实 TypeAdapter；统一服务和本服务依次消费同一 DLL | 负责人 `DDSService.exe` 已按本机实际路径构建 |

所有脚本应以退出码 0 结束。测试失败时先保留脚本完整输出和对应 DDSService 日志，不要只记录模型最终回答。

## 8. 真实 Adapter 跨模块契约

`test_real_adapter_contract.py` 执行以下链路：

```text
负责人 prepare_idl_for_dll
  -> 生成全新 TypeAdapter DLL
  -> 负责人统一 DDSService 加载、注册、创建/删除 Topic
  -> 本独立 Topic 服务加载同一 DLL
  -> 本项目 MCP 创建/删除 Topic
```

这项测试证明双方消费的是同一种动态类型契约，不代表已经完成源代码合并。负责人 DDSService 当前构建流程仍包含本机路径约束；如果 EXE 不存在或路径与源码配置不符，应先修正并重建负责人项目。

## 9. 常见问题

### 9.1 端口已占用

现象是服务无法监听或自动化测试连接到错误的旧进程。先执行：

```powershell
Set-Location '<workspace>\experiment\zrdds_topic_mcp'
.\stop_service.ps1
```

确认旧进程退出后再顺序运行测试。

### 9.2 找不到 ZRDDS 运行库

从 `ZRDDS-2.5.0` 目录启动服务，或确保 ZRDDS 运行库目录在当前进程的 `PATH` 中。不要仅因为 EXE 文件存在就假定运行时依赖已满足。

### 9.3 `.venv` 指向不可见的 AppData 解释器

重新执行 `setup.ps1`。脚本会把 CPython 安装到工作区 `.uv-python` 并重建 `.venv`，避免虚拟环境继续引用另一个 Windows 执行上下文下的 uv Python。

### 9.4 GUI Demo 看不到 Topic

先确认双方 Domain ID 一致，再检查 VPN 或虚拟网卡是否改变 DDS 选择的网络接口。网络地址不一致会影响跨进程发现，但不等同于 MCP 到本机 TCP 服务失败。

### 9.5 列表暂时仍有已退出进程的 Topic

先确认远端进程是否被强制结束。DDS 可能保留发现信息直到租约到期；使用正常 shutdown 可以缩短该现象。若条目超过预期租约仍存在，再记录 Topic 名称、来源进程和时间进行排查。

## 10. 结果记录

| 测试项 | 结果 | 关键返回或日志 | 问题位置 |
|---|---|---|---|
| 原生服务启动 |  |  |  |
| 四个 MCP 工具 |  |  |  |
| 结构化负例 |  |  |  |
| 远端发现 |  |  |  |
| ABI 测试 Adapter |  |  |  |
| DeepSeek 模型链路 |  |  |  |
| 真实 Adapter 跨模块契约 |  |  |  |
| 正常清理 |  |  |  |

出现问题时至少保留：执行命令、使用的 EXE/DLL 路径、输入参数、完整 JSON 响应、服务日志和进程退出码。
