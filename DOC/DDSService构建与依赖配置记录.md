# DDSService 构建与依赖配置记录

本文记录 `D:\ZRDDS\demos\MCPDemo\DDSService` 的编译环境、已处理的问题和验证结果，避免后续排查时丢失上下文。

## 记录时间

2026-09-01

## 项目与工具链

- 项目：`DDSService\DDSService.vcxproj`
- 编译器：Visual Studio 2022，MSVC 14.44.35207/35211，平台 `x64`
- ZRDDS 版本：`D:\ZRDDS\ZRDDS-2.5.0`
- 头文件目录：
  - `D:\ZRDDS\ZRDDS-2.5.0\include\CPlusPlusInterface`
  - `D:\ZRDDS\ZRDDS-2.5.0\include\ZRDDSCoreInterface`
- 链接库：`ZRDDSCppzd_VS2015.lib`
- 链接库目录：`$(ZRDDS_HOME)\lib`

## 本次发现的问题

### 1. UTF-8 源文件被按系统代码页解析

`idl_pipeline_core.h` 中包含中文字符串。项目未指定源文件编码时，MSVC 按代码页 936 解析，出现：

- `C4819`：文件包含当前代码页无法表示的字符
- `C2001`：常量中有换行符
- 后续连带语法错误

处理方式是在各配置的 `ClCompile` 节点加入：

```text
/utf-8
```

### 2. ZRDDS 外部头文件产生大量 C4828

ZRDDS 安装目录中的部分头文件使用与 UTF-8 不同的编码。启用 `/utf-8` 后，外部头文件会产生大量 `C4828` 编码告警。

这些文件属于安装目录，不修改其内容。在项目编译选项中加入：

```text
/wd4828
```

该选项只抑制外部头文件的编码告警；不得用它替代 `/utf-8`。

### 3. `std::string::data()` 不可写

接收网络数据时，旧代码把 `std::string::data()` 传给需要 `char*` 的函数，在当前 MSVC 下会出现 `C2664`。

当前代码使用可写缓冲区：

```cpp
if (!idl.empty() && !receive_all(client, &idl[0], idl_size)) {
    return false;
}
```

### 4. Release 配置缺少 ZRDDS 依赖

原 `Release|x64` 没有配置 ZRDDS 头文件目录、`_ZRDDSCPPINTERFACE` 宏、库文件和库目录，导致找不到 `DomainParticipantFactory.h`。

已将这些依赖补齐到 `Release|x64`。

### 5. `/GL` 与供应商库 LTCG 版本不一致

Release 原先启用 Whole Program Optimization，链接时出现：

- `C1047`：对象或库文件使用了不同的编译器版本
- `LNK1257`：代码生成失败

当前项目关闭 Release 的 `WholeProgramOptimization`，避免对供应商库强制使用不兼容的 LTCG 设置。供应商库内部仍可能触发链接器自动使用 LTCG，现象是 `LNK4075`，不影响生成。

### 6. 供应商库是 Debug CRT 构建版本

如果 Release 使用默认的 `/MD` 和 `_ITERATOR_DEBUG_LEVEL=0`，链接时会出现大量 `LNK2038`：

- `RuntimeLibrary`：`MDd_DynamicDebug` 与 `MD_DynamicRelease` 不匹配
- `_ITERATOR_DEBUG_LEVEL`：`2` 与 `0` 不匹配

当前安装包未提供可确认匹配的 Release 库，因此 `Release|x64` 显式设置为：

```text
RuntimeLibrary = MultiThreadedDebugDLL   (/MDd)
_ITERATOR_DEBUG_LEVEL = 2
```

同时保留 Release 的 `NDEBUG` 和 `/O2` 优化。若以后取得真正的 Release 版 ZRDDS 库，应根据该库的编译选项重新调整这两项，不要混用 CRT。

## 当前项目配置约定

`Debug|x64` 和 `Release|x64` 都必须包含：

- `/utf-8 /wd4828`
- ZRDDS 两个头文件目录
- `_ZRDDSCPPINTERFACE`
- `ZRDDSCppzd_VS2015.lib`
- `$(ZRDDS_HOME)\lib`

Release 还必须与当前供应商库匹配：

- 不启用 Whole Program Optimization
- `/MDd`
- `_ITERATOR_DEBUG_LEVEL=2`

## 验证命令与结果

在 Visual Studio 2022 Developer Command Prompt 中执行：

```powershell
$msbuild='C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe'
& $msbuild 'D:\ZRDDS\demos\MCPDemo\DDSService\DDSService.vcxproj' /t:Rebuild /p:Configuration=Debug /p:Platform=x64 /m
& $msbuild 'D:\ZRDDS\demos\MCPDemo\DDSService\DDSService.vcxproj' /t:Rebuild /p:Configuration=Release /p:Platform=x64 /m
```

结果：

- `Debug|x64`：成功，0 个错误；有 1 个 `LNK4075` 性能告警。
- `Release|x64`：成功，0 个错误，0 个告警。

生成文件：

- `DDSService\x64\Debug\DDSService.exe`
- `DDSService\x64\Release\DDSService.exe`

本次只做了编译/链接验证，没有启动或停止 DDSService，也没有验证运行时 DLL 加载、DDS 实体创建或网络通信。

## 日志完整性补充（2026-09-01）

为便于按服务标准输出审计实体生命周期，`DDSService/main.cpp` 已补充以下成功日志：

```text
publisher created, id=<id>, participant=<participant_id>
subscriber created, id=<id>, participant=<participant_id>
topic deleted, id=<id>, name=<topic_name>, type=<type_name>
publisher deleted, id=<id>, participant=<participant_id>
subscriber deleted, id=<id>, participant=<participant_id>
```

日志只在对应 ZRDDS 删除调用返回 `RETCODE_OK` 且注册表记录已移除后输出，避免把失败操作记录成成功。Topic 删除日志在擦除注册表前复制名称和类型，避免访问已失效记录。

本次修改未停止正在运行的 DDSService。由于原 Debug 输出目录的可执行文件被运行中的服务占用，Debug 编译验证使用了项目目录内的临时输出目录：

```text
D:\ZRDDS\demos\MCPDemo\DDSService\build-check\Debug\DDSService.exe
```

该验证构建成功，0 个错误，只有供应商库触发的既有 `LNK4075` 性能告警；Release|x64 也已重新构建成功，0 个错误、0 个警告。

## 移除 Participant Runtime 转发层（2026-09-07）

`ZrddsDomainParticipantRuntime` 和 `IDomainParticipantRuntime` 只对 ZRDDS 的创建、删除、域号读取及返回码判断进行原样转发，项目也没有第二套实现，因此已移除这层抽象。`DomainParticipantManager` 现在直接接收 `DDS::DomainParticipantFactory*` 并调用原生 ZRDDS API。

同步完成：

- 删除 `zrdds_domain_participant_runtime.h/.cpp`；
- 删除 `g_participant_runtime` 全局状态；
- 从 `main.cpp`、`.vcxproj` 和 `.vcxproj.filters` 移除相关初始化、清理和工程条目；
- 删除依赖 `FakeRuntime` 的过时独立 C++ 测试；
- 跨模块实体依赖和类型注销后来统一迁移到 `DdsServiceCoordinator`，不再保留 `IParticipantIntegration`。

## 统一跨模块协调层（2026-09-08）

为避免 Participant Integration、Topic EndpointChecker 和 TypeAdapter ParticipantLookup
采用三套不同的跨模块桥接方式，新增 `dds_service_coordinator.h/.cpp`：

- `DomainParticipantManager` 只维护 Participant 和原生 Factory 调用；
- `TopicManager` 通过构造函数引用 Participant 与 Adapter Manager；
- `TypeAdapterManager` 通过构造函数引用 Participant Manager；
- Participant 聚合查询、严格删除、Topic 删除前端点检查及 Adapter 卸载前引用检查统一由 Coordinator 完成；
- Coordinator 不保存 DDS 实体 Map，不形成重复全局状态。

修改后使用 MSBuild 执行 `Debug|x64` 全解决方案构建，DDSService 和 TaskQueueDemo 均构建成功；未启动 DDSService。

使用 MSBuild 执行 `Debug|x64` 构建验证，结果为 0 个错误、1 个供应商库触发的既有 `LNK4075` 性能告警，成功生成 `DDSService\x64\Debug\DDSService.exe`。本次没有启动 DDSService。

## 接入异步任务队列（2026-09-08）

DDSService 新增 `task_manager.h/.cpp`，采用有界 FIFO、单 worker、进程内结果保存和 `request_id` 幂等。IDL 生成/编译与 `take_data(timeout_ms>0)` 已迁移到任务队列；同步 `take_data(timeout_ms=0)` 只进行一次非阻塞取样，不再保留另一套同步等待循环。新增任务状态查询、有限等待、取消和列表协议。

后续接收并发改造（2026-09-15）：TaskManager 扩展为 16 worker，`take_data(timeout_ms>0)` 改用 Reader 的 ReadCondition + WaitSet 等待，不再定时轮询。持续接收也改为每个 Reader 独立 WaitSet 线程；不同 Reader 可同时等待和响应。上段“单 worker”保留为 2026-09-08 初次接入时的历史记录。

本次验证结果：

- Python 文件通过 `py_compile`；
- Python 单元测试 14 项全部通过；
- 独立 `TaskManager` C++ 测试通过，覆盖成功、失败、幂等冲突和排队/运行取消；
- `Debug|x64` 全解决方案构建成功，0 个错误，只有供应商库触发的既有 `LNK4075`；
- `Release|x64` 全解决方案构建成功，0 个错误；
- `git diff --check` 通过，仅报告 Git 的 LF/CRLF 转换提示。

验证期间没有启动、停止或连接 DDSService，因此异步 PREPARE、后台收数和客户端主动播报仍需按 `DDSService运行时测试步骤.md` 由人工完成运行时验证。
