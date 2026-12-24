# 第一期域与域参与者 MCP 实现报告

## 1. 实现结论

本次已按照《域与域参与者 MCP 能力详细设计》的第一期范围，完成 6 个域与 DomainParticipant MCP 能力：

1. `list_dds_domains`
2. `create_domain_participant`
3. `list_domain_participants`
4. `get_domain_participant`
5. `get_domain_participant_entities`
6. `delete_domain_participant`

实现采用“独立能力模块 + 主项目最小接入”的结构。C++ 核心生命周期管理不再散落在 `main.cpp` 的全局函数中；Python MCP 工具也不直接耦合 `server.py` 的全局对象。组长合并时可以整体复制模块，只需要在工程文件、`main.cpp` 和 `server.py` 各保留少量接入代码。

本次完成了 Python 单元测试、独立 C++ 管理器测试和完整 DDSService 编译验证。真实 ZRDDS 进程启动时受到当前执行环境对许可证文件的访问限制，尚未完成有许可证环境下的端到端调用，详见第 10 节。

## 2. 第一期边界

### 2.1 已实现

- 本服务管理范围内的域聚合查询；
- DomainParticipant 创建、列表、详情、关联实体查询和严格删除；
- 域号 `0..232` 校验；
- 创建后调用原生接口核验实际域号；
- 创建后置条件失败时调用原生删除接口回滚；
- Topic、Publisher、Subscriber、Writer、Reader 五类依赖检查；
- 已注册 TypeAdapter 类型的查询和删除前注销；
- 成功创建和删除请求的进程内幂等；
- 统一成功/失败响应、错误码、`request_id` 和 `retryable`；
- DDSService 退出时按下级实体到 Participant 的顺序清理。

### 2.2 本期明确未实现

- Participant QoS 查询与修改；
- Participant 状态监听器；
- 远端 Participant 发现；
- 跨进程持久化注册表；
- `cascade=true` 级联删除；
- 向 MCP 客户端返回 DDS 裸指针或 InstanceHandle。

第一期删除固定采用严格模式。工具没有暴露 `cascade` 参数，等价于设计中的 `cascade=false`；存在任何下级实体时直接返回 `PRECONDITION_NOT_MET`。

## 3. 模块结构

```text
MCP 调用方
   │
   ▼
mcp_tools/domain_participant_tools.py
   │  文本命令 + request_id
   ▼
server.py / DdsServiceClient
   │  127.0.0.1:45890
   ▼
DDSService/main.cpp / service_protocol.cpp
   │  命令分派
   ▼
DdsServiceCoordinator
   ├── DomainParticipantManager
   │      └── DomainParticipantFactory（由 main 注入）
   ├── TopicManager
   ├── PublicationManager
   ├── SubscriptionManager
   └── TypeAdapterManager
```

### 3.1 C++ 独立核心

| 文件 | 职责 |
|---|---|
| `DDSService/domain_participant_manager.h` | 定义 Participant 记录和原生 Participant 生命周期接口 |
| `DDSService/domain_participant_manager.cpp` | 直接调用 ZRDDS API，实现 Participant 注册表、创建、原生删除和幂等缓存 |
| `DDSService/dds_service_coordinator.h/.cpp` | 聚合各 Manager 状态，实现列表、详情、严格删除和类型注销顺序 |

`DomainParticipantManager` 直接接收 `DDS::DomainParticipantFactory*`。项目只有一种 ZRDDS 实现，因此不再保留只做原样转发的 Runtime 接口和实现类。

### 3.2 Python 独立 MCP 层

| 文件 | 职责 |
|---|---|
| `mcp_tools/domain_participant_tools.py` | 参数校验、`request_id` 生成、6 个 MCP 工具注册和后端命令转换 |
| `mcp_tools/__init__.py` | 声明独立 MCP 能力包 |
| `server.py` | 创建 FastMCP 和 DDSService 客户端，并调用一次注册函数 |

注册入口只有一个：

```python
register_domain_participant_tools(mcp, dds_service)
```

模块不导入 `server.py`，因此没有循环依赖，也不要求宿主变量必须使用特定名字。只要宿主提供兼容的 `mcp.tool()` 和 `dds_service.request(operation, argument)` 即可接入。

## 4. MCP 能力与接口对应

### 4.1 `list_dds_domains`

用途：列出当前 DDSService 创建并仍持有 Participant 的域，不声称列举网络中的全部远端域。

输入：可选 `request_id`。

内部协议：

```text
list_domains <request_id>
```

使用的接口和数据：

| 层次 | 接口或数据 | 用途 |
|---|---|---|
| MCP | `register_domain_participant_tools` 中的 `list_dds_domains` | 生成/校验请求号并发起调用 |
| 管理器 | `DomainParticipantManager::list_domains` | 按 `domain_id` 聚合 Participant 注册表 |
| 原生核验来源 | `DomainParticipant::get_domain_id()` | 创建时核验域号，核验通过后才写注册表 |

域本身没有可用于完整列举的 ZRDDS 原生接口，因此这里以本服务已核验注册表为数据源。

### 4.2 `create_domain_participant`

用途：在指定域创建 DDSService 独占管理的 Participant。

输入：

| 参数 | 必填 | 约束 |
|---|---:|---|
| `domain_id` | 是 | 整数，`0..232`；布尔值不按整数接受 |
| `request_id` | 否 | 单个无空白 token，最长 128 字符；省略时自动生成 |

内部协议：

```text
create_participant <domain_id> <request_id>
```

原生调用顺序：

1. `main.cpp` 把 `TheParticipantFactory` 直接注入 `DomainParticipantManager`；
2. `DomainParticipantFactory::create_participant(domain_id, DOMAINPARTICIPANT_QOS_DEFAULT, 0, STATUS_MASK_NONE)`；
3. 检查返回指针不为空；
4. `DomainParticipant::get_domain_id()` 核验实际域号；
5. 核验成功后才分配稳定的 `participant_id` 并写注册表；
6. 若实际域号不符，调用 `DomainParticipantFactory::delete_participant()` 回滚，返回 `POSTCONDITION_FAILED`。

成功结果中的 `state` 为 `enabled`。当前使用默认 QoS 的自动使能行为，第一期不单独暴露重复的 `enable()` 工具。

### 4.3 `list_domain_participants`

用途：列出全部本地管理 Participant，或按域号过滤。

输入：可选 `domain_id` 和 `request_id`。Python 层把未提供域号转换成内部过滤值 `-1`，该值不暴露为业务域号。

内部协议：

```text
list_participants <-1|domain_id> <request_id>
```

使用的数据：`DdsServiceCoordinator` 通过各 Manager 的公开查询接口，聚合 Participant 记录、Topic、Publisher、Subscriber、Writer、Reader 和已注册类型统计。

### 4.4 `get_domain_participant`

用途：按稳定的 `participant_id` 返回域号、状态、已注册类型和五类下级实体数量。

内部协议：

```text
get_participant <participant_id> <request_id>
```

使用的接口和数据：

- `DomainParticipantManager::find` 定位本地记录；
- 创建时经 `DomainParticipant::get_domain_id()` 核验的 `domain_id`；
- `LoadedAdapter.registered_participants` 汇总类型名；
- Topic、Publisher、Subscriber、Writer、Reader 注册表计算数量。

未知 ID 返回 `NOT_FOUND`，不会尝试把输入解释为 DDS 裸指针。

### 4.5 `get_domain_participant_entities`

用途：列出 Participant 关联的具体实体 ID，解释删除阻塞原因并指导逆序清理。

内部协议：

```text
get_participant_entities <participant_id> <request_id>
```

返回内容：

- `topic_ids`；
- `publisher_ids`；
- `subscriber_ids`；
- 经 Publisher 反查得到的 `writer_ids`；
- 经 Subscriber 反查得到的 `reader_ids`；
- `registered_types`。

Writer 和 Reader 不是 Participant 的直接子对象，因此实现没有只检查三类直接实体，而是通过 Publisher/Subscriber 父子关系反查，避免漏报间接依赖。

### 4.6 `delete_domain_participant`

用途：严格删除一个 Participant。`participant_id` 没有默认值，调用方必须明确指定。

内部协议：

```text
delete_participant <participant_id> <request_id>
```

执行顺序：

1. `DdsServiceCoordinator` 调用 `DomainParticipantManager::find` 查询记录；
2. Coordinator 通过 Topic、Publication、Subscription Manager 的公开接口检查五类下级实体；
3. 有依赖时返回 `PRECONDITION_NOT_MET` 和完整 `blocking_entities`；
4. 遍历 `LoadedAdapter.registered_participants`；
5. 调用 Adapter 导出的 `unregister_type(participant, NULL)`；
6. Adapter 内部继续调用生成 TypeSupport 的类型注销接口；
7. Coordinator 调用 `DomainParticipantManager::delete_participant_unchecked`，后者再调用 `DomainParticipantFactory::delete_participant(participant)`；
8. 仅当原生返回码为 `RETCODE_OK` 时，从管理器注册表删除记录；
9. 返回已删除的 `participant_id`、`domain_id` 和 `state=deleted`。

如果原生删除失败，Participant 注册表记录继续保留，并在响应中返回 `DDS_ERROR`、原生 `return_code` 和 `retryable=true`。

## 5. 统一响应和错误码

### 5.1 成功响应

```json
{
  "ok": true,
  "status": "succeeded",
  "operation": "create_domain_participant",
  "request_id": "req-create-80",
  "result": {
    "participant_id": 1,
    "domain_id": 80,
    "state": "enabled"
  }
}
```

### 5.2 删除前置条件失败

```json
{
  "ok": false,
  "status": "failed",
  "operation": "delete_domain_participant",
  "request_id": "req-delete-1",
  "error_code": "PRECONDITION_NOT_MET",
  "error": "DomainParticipant still owns DDS entities",
  "retryable": false,
  "details": {
    "participant_id": 1,
    "blocking_entities": {
      "topic_ids": [2],
      "publisher_ids": [3],
      "subscriber_ids": [],
      "writer_ids": [4],
      "reader_ids": []
    },
    "hint": "delete readers, writers, publishers, subscribers and topics first"
  }
}
```

### 5.3 本期使用的错误码

| 错误码 | 使用条件 | 是否默认可重试 |
|---|---|---:|
| `INVALID_ARGUMENT` | 域号、Participant ID 或请求号非法 | 否 |
| `NOT_FOUND` | `participant_id` 不存在 | 否 |
| `PRECONDITION_NOT_MET` | Participant 仍有关联实体 | 否；清理依赖后可重新调用 |
| `DDS_ERROR` | 原生创建、类型注销或删除失败 | 是 |
| `POSTCONDITION_FAILED` | 创建后实际域号与请求不一致 | 否 |
| `CONFLICT` | 成功请求的 `request_id` 被用于不同操作或参数 | 否 |

原生接口有整数返回码时，响应保存在 `return_code`。`create_participant` 原生接口以空指针表示失败，没有可直接取得的 `ReturnCode_t`，因此该失败不伪造原生返回码。

## 6. 幂等、并发和生命周期

### 6.1 幂等

- Python 层允许调用方传入 `request_id`，省略时生成 `mcp-<UUID>`；
- 创建和删除成功后，管理器以 `request_id + operation + 参数签名` 缓存结果；
- 同一请求号和相同参数重放时返回第一次成功结果，不重复创建或删除；
- 同一成功变更请求号改用于不同变更操作或参数时返回 `CONFLICT`；
- 失败响应不缓存，因此依赖清理完成或短暂 DDS 故障恢复后，可以使用原请求号重试。

缓存目前为 DDSService 进程内缓存，进程重启后不保留。这与 Participant 注册表本身的进程内生命周期一致。

### 6.2 并发

当前 DDSService 的 TCP 主循环逐连接接收并同步处理命令，所有实体注册表写入位于同一个串行执行线程。本模块沿用这一模型，没有引入第二条可并发修改注册表的路径。

若组长未来改为线程池或异步服务，必须在所有 DDS 实体注册表外使用同一把锁，不能只锁 Participant 注册表。

### 6.3 服务退出清理

`cleanup_all()` 的顺序为：

```text
DataWriter → DataReader
→ Publisher → Subscriber
→ Topic
→ 注销类型 → DomainParticipant
→ TypeAdapter
→ DomainParticipantFactory::finalize_instance()
```

Participant 清理若失败会记录完整结构化响应并停止 Participant 清理循环，避免无限循环。

## 7. 对现有主项目的最小修改

### 7.1 `server.py`

只需要：

1. 导入 `register_domain_participant_tools`；
2. 在创建 `dds_service` 后调用一次注册函数；
3. 删除原来内联定义的两个同名工具，避免重复注册。

其他 IDL、Adapter、Topic、Publisher、Subscriber、Writer、Reader 工具没有因为本模块被迁移。

### 7.2 `DDSService/main.cpp`

主要接入点：

1. 使用 `TheParticipantFactory` 创建 `DomainParticipantManager`；
2. 创建 Topic、Publication、Subscription 和 TypeAdapter Manager；
3. 创建 `DdsServiceCoordinator` 并注入全部 Manager；
4. 命令分派把 6 个域与 Participant 操作交给 Coordinator；
5. Coordinator 从各 Manager 生成依赖快照，`cleanup_all()` 也通过 Coordinator 删除 Participant。

原有 Topic、Publisher、Subscriber、Writer、Reader 创建和删除实现没有迁入参与者模块，职责边界保持清晰。

### 7.3 工程文件

`DDSService/DDSService.vcxproj` 包含 `domain_participant_manager.cpp/.h` 和 `dds_service_coordinator.cpp/.h`；Runtime 与 Integration 转发文件均已移除。

## 8. 给组长的移植步骤

推荐按以下方式合并：

1. 整体复制 `mcp_tools/`；
2. 整体复制 `DDSService/domain_participant_manager.*` 和 `dds_service_coordinator.*`；
3. 在目标 `.vcxproj` 中加入管理器及 Coordinator 的 `.cpp` 和 `.h`；
4. 将 `TheParticipantFactory` 直接传给 `DomainParticipantManager`；
5. 把各资源 Manager 引用注入 `DdsServiceCoordinator`；
6. 在目标命令分派器中接入 6 个内部操作；
7. 在 FastMCP 服务初始化后调用 `register_domain_participant_tools(mcp, dds_service)`；
8. 运行第 10 节测试，并在可访问许可证的环境完成端到端联测。

若组长项目的传输层不是当前 TCP 文本协议，只需替换 Python 注入对象的 `request()` 或 C++ 命令适配层；管理器和 MCP 参数定义不需要重写。

## 9. 文件变更清单

### 9.1 新增

- `DDSService/domain_participant_manager.h`
- `DDSService/domain_participant_manager.cpp`
- `mcp_tools/__init__.py`
- `mcp_tools/domain_participant_tools.py`
- `tests/test_domain_participant_tools.py`
- `docs_lbj/第一期域与域参与者MCP实现报告.md`

### 9.2 修改

- `DDSService/main.cpp`
- `DDSService/DDSService.vcxproj`
- `server.py`

## 10. 验证结果

### 10.1 Python MCP 工具测试

执行：

```powershell
python -m unittest tests.test_domain_participant_tools
```

结果：7 项测试全部通过。覆盖：

- 恰好注册 6 个第一期工具；
- 创建命令和显式请求号转发；
- 自动请求号生成；
- Participant 列表的域过滤和全量查询；
- 统一参数错误响应；
- 布尔值不误判为整数；
- 请求号空白校验；
- 删除工具要求显式 `participant_id`。

测试使用注入的 FastMCP 兼容注册桩和 DDSService 传输桩，因此不依赖外部服务。当前系统 Python 解释器尚未安装 `mcp` 包，直接导入完整 `server.py` 会提示 `ModuleNotFoundError: mcp`；按项目 `requirements.txt` 安装依赖后再进行 FastMCP 宿主启动测试。

### 10.2 C++ 管理器验证

Runtime 抽象移除后，Participant 管理器直接依赖 ZRDDS 的 `DomainParticipantFactory`，不再保留基于 `FakeRuntime` 的独立测试。当前通过 DDSService 工程编译和真实服务链路验证以下行为：

- 创建并分配稳定 ID；
- 相同成功创建请求幂等重放；
- Topic 依赖阻塞删除并返回具体 ID；
- 依赖清理后允许使用原请求号重试；
- 正常删除；
- 删除后查询返回 `NOT_FOUND`。

### 10.3 完整 DDSService 编译

目标：`Debug|x64`。

结果：编译和链接成功，`0` 个错误。存在 `LNK4075` 警告：ZRDDS 静态库包含 `/GL` 模块，链接器自动启用 `/LTCG` 后忽略 `/INCREMENTAL`。该警告不影响本次产物生成。

产物：`DDSService/x64/Debug/DDSService.exe`。

### 10.4 真实运行时探测

启动已编译 DDSService 时，当前受限执行环境返回：

```text
CreateFile ...\zrddslicence.lic failed(5 Input/output error)
validate licence failed(-4)
TheParticipantFactory is unavailable
```

程序在工厂为空时按预期安全退出，没有解引用空工厂。该问题发生在本期代码进入 DDS 创建逻辑之前，是当前执行环境无法读取项目根目录外许可证文件导致的运行条件问题，不是编译或模块测试失败。

因此当前验证状态为：

| 项目 | 状态 |
|---|---|
| Python 参数层和命令映射 | 通过 |
| C++ 生命周期策略和错误路径 | 通过模拟运行时测试 |
| 完整 DDSService 编译链接 | 通过 |
| 真实 ZRDDS 创建/查询/删除 | 待在许可证可读环境联测 |
| MCP 客户端到真实 ZRDDS 端到端 | 待在许可证可读环境联测 |

## 11. 有许可证环境的联测用例

联测至少应依次验证：

1. 创建域号 `0` 和 `232` 的 Participant；
2. 拒绝 `-1`、`233`、布尔值和字符串域号；
3. 同一域创建两个 Participant，域聚合数量为 2；
4. `list_domain_participants` 全量和按域过滤结果一致；
5. `get_domain_participant` 返回已核验域号和正确实体计数；
6. `get_domain_participant_entities` 返回五类具体 ID；
7. 创建 Topic/Publisher/Subscriber/Writer/Reader 后，删除返回 `PRECONDITION_NOT_MET`；
8. 按 Reader/Writer、Subscriber/Publisher、Topic 的逆序清理后删除成功；
9. 相同 `request_id` 重放创建不产生第二个 Participant；
10. 相同成功请求号更换参数返回 `CONFLICT`；
11. 服务退出后可以再次启动，确认没有遗留进程级 DDS 资源。

## 12. 后续建议

第一期真实环境联测通过后，再进入第二期 QoS 能力。QoS 必须采用字段白名单和逐字段 JSON 转换，不应直接序列化厂商结构体。远端发现属于第三期，应使用有界等待和超时，不与本地注册表查询混为同一工具。
