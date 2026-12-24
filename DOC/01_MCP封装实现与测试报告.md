# 第三阶段：域与域参与者 MCP 封装实现与测试报告

## 1. 交付范围

本次在现有 `MCPdemo` 中新增“域 / 域参与者”管理能力；原有 `dds_send_command`、`dds_wait_reply`、`dds_get_status` 保持可用。

新增实现文件：

- `src/domain_participant_manager.hpp/.cpp`：参与者资源目录和真实 ZRDDS 生命周期调用。
- `src/mcp_server.cpp`：新增 MCP 工具定义与请求处理。
- `tests/test_domain_participant_mcp.py`：真实 ZRDDS 参与者生命周期测试。

实现使用 ZRDDS 2.5.0 的 `DomainParticipantFactory::get_instance`、`create_participant`、`delete_participant` 以及 `DomainParticipant::get_domain_id`、`delete_contained_entities`。所有 MCP 创建的对象由 `participant_id` 管理，不向客户端暴露指针。

## 2. 接口实现情况与参数

| 工具 | 必填参数 | 成功返回 | 错误行为 | 实现状态 |
|---|---|---|---|---|
| `dds_domain_list` | 无 | `domains[]`，元素为 `domain_id`、`participant_count` | 无 | 已实现并测试 |
| `dds_participant_create` | `domain_id`：整数，范围 0–2147483647 | `created: true`、`participant_id`、`domain_id` | 参数不是整数或越界时 `isError: true` | 已实现并测试 |
| `dds_participant_list` | 无 | `participants[]`，元素为 `participant_id`、`domain_id` | 无 | 已实现并测试 |
| `dds_participant_get` | `participant_id`：字符串 | `found: true`、`participant_id`、`domain_id` | 不存在时 `found: false` 且 `isError: true` | 已实现并测试 |
| `dds_participant_delete` | `participant_id`：字符串 | `deleted: true`、`participant_id`、`domain_id` | ID 不存在或 SDK 删除失败时 `isError: true` | 已实现并测试 |

说明：现有命令收发模块启动时会建立一个服务默认参与者，它用于命令 / 回包 Topic，不允许通过上述删除工具删除。`dds_domain_list` 将它作为当前服务域内的一个参与者计数。

## 3. 自动化测试

### 执行命令

```powershell
Set-Location D:\soft\ZRDDS\MCPdemo
.\scripts\build.ps1
.\scripts\test.ps1
```

统一测试脚本依次执行：

1. `tests.test_agent`：既有 Agent 工具调用循环单元测试。
2. `tests.test_domain_participant_mcp`：新建的真实 ZRDDS 域参与者测试。
3. `tests\mcp_smoke.py`：既有 Python → MCP → ZRDDS → Echo → ZRDDS 端到端收发测试。

### 新增测试覆盖点

`test_domain_and_participant_lifecycle` 覆盖工具公开、初始空列表、在域 81 创建参与者、按 ID 查询、域计数、删除、删除后查询失败。

`test_rejects_invalid_domain_id` 覆盖 `domain_id = -1` 的输入校验。

### 本次运行结果

| 测试 | 实际结果 |
|---|---|
| CMake / Ninja 构建 | 成功，生成 `build/bin/dds_mcp_server.exe` 与 `dds_echo.exe` |
| 新增参与者管理测试 | 2 项通过 |
| 既有 Agent 测试 | 1 项通过 |
| 既有 DDS Echo 冒烟测试 | 通过；收到 `ack: hello DDS` |

合计 3 个 `unittest` 用例通过，端到端冒烟测试通过。

## 4. 手动 JSON-RPC 测试

### 前置条件

先执行构建；`build/bin` 下应有 `dds_mcp_server.exe`、`ZRDDSCpp_VS2015.dll` 和 `zrddslicence.lic`。

在 PowerShell 中进入项目根目录后执行：

```powershell
Set-Location D:\soft\ZRDDS\MCPdemo
$env:ZRDDS_HOME = (Resolve-Path .\build\bin).Path
@(
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18"}}',
  '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"dds_domain_list","arguments":{}}}',
  '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"dds_participant_create","arguments":{"domain_id":81}}}',
  '{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"dds_participant_list","arguments":{}}}',
  '{"jsonrpc":"2.0","id":5,"method":"tools/call","params":{"name":"dds_participant_get","arguments":{"participant_id":"participant-1"}}}',
  '{"jsonrpc":"2.0","id":6,"method":"tools/call","params":{"name":"dds_participant_delete","arguments":{"participant_id":"participant-1"}}}',
  '{"jsonrpc":"2.0","id":7,"method":"tools/call","params":{"name":"dds_participant_get","arguments":{"participant_id":"participant-1"}}}',
  '{"jsonrpc":"2.0","id":8,"method":"tools/call","params":{"name":"dds_participant_create","arguments":{"domain_id":-1}}}'
) | & .\build\bin\dds_mcp_server.exe --domain 80
```

`participant-1` 是新启动服务中的第一个管理对象；若在交互式长连接中已创建过其他对象，应改用 `dds_participant_create` 返回的实际 ID。

### 本次手工测试实际返回

| JSON-RPC id | 操作 | 关键返回 | 结论 |
|---|---|---|---|
| 2 | 域列表 | `domain_id: 80`、`participant_count: 1` | 服务默认参与者正确存在。 |
| 3 | 创建域 81 参与者 | `created: true`、`participant_id: participant-1` | 真实 `create_participant` 成功。 |
| 4 | 列表 | 包含 `participant-1`、`domain_id: 81` | MCP 资源目录正确记录。 |
| 5 | 查询 | `found: true`、`domain_id: 81` | 查询正确。 |
| 6 | 删除 | `deleted: true` | 已先递归清理再删除参与者。 |
| 7 | 再次查询 | `found: false`、`isError: true` | 删除状态正确。 |
| 8 | 创建非法域 ID -1 | `domain_id must be between 0 and 2147483647`、`isError: true` | 输入校验正确。 |

## 5. 结论与限制

首期域参与者接口已完成并验证了创建、列举、查询、删除与非法参数处理，同时没有破坏原有 DDS 消息收发闭环。

当前只管理本 MCP Server 进程创建的参与者；尚未实现跨进程发现、XML QoS Profile、参与者 QoS JSON 映射和监听事件推送。这些能力应在后续 Topic / Type / 发布订阅模块的资源模型稳定后再按白名单方式加入。

## 6. 使用 Agent 通过自然语言创建参与者

当前 Agent 已动态取得 MCP Server 的工具列表，并能调用 `dds_participant_create`。交互式启动：

```powershell
Set-Location D:\soft\ZRDDS\MCPdemo
.\scripts\run-demo.ps1
```

启动后可输入：

```text
请在 DDS 域 81 中创建一个域参与者，并告诉我参与者 ID。
列出当前管理的所有域参与者。
查询 participant-1。
删除 participant-1。
```

本次真实模型与 MCP 链路测试中，第一条指令返回 `created: true`、`domain_id: 81`、`participant_id: participant-1`，进程退出码为 0。该参与者不是模拟数据，而是 MCP Server 调用 ZRDDS `create_participant` 创建的对象。

参与者资源的生命周期属于当前 MCP Server 进程：在交互式 Agent 中，它会一直存在到显式删除或退出 Agent；使用 `--prompt` 单次模式时，回答完成后进程退出，参与者会在退出清理中删除。因此需要连续创建、查询和继续创建下级实体时，应使用 `run-demo.ps1` 的交互模式。
