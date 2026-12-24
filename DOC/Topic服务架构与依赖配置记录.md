# Topic 服务架构与依赖配置记录

本文记录独立 Topic MCP 的代码结构、构建依赖和交付边界。工具语义见 [Topic模块开发说明.md](Topic模块开发说明.md)，运行验证见 [Topic服务运行时测试步骤.md](Topic服务运行时测试步骤.md)。

## 1. 架构

```text
DeepSeek API
    |
    v
client.py
    | FastMCP stdio
    v
server.py
    | TCP 127.0.0.1:45890
    v
native/build/dds_topic_service.exe
    |
    v
ZRDDS DomainParticipant / Topic
```

职责划分：

| 层 | 文件 | 职责 |
|---|---|---|
| 模型客户端 | `client.py`、`deepseek_config.py` | 调用 OpenAI-compatible API，向模型提供 MCP 工具并执行工具调用 |
| MCP Server | `server.py` | 注册四个工具、校验输入、统一响应、转发 TCP 请求 |
| 独立原生服务 | `native/topic_service.cpp` | 持有 DDS 对象、管理 Topic 记录、执行发现查询和清理 |
| 原生构建 | `native/*.vcxproj`、`build.ps1` | 构建服务 EXE 和 TypeAdapter ABI 测试 DLL |
| 自动化测试 | `tests/` | 验证 MCP、DDS、模型调用和真实 Adapter 契约 |

独立服务是开发夹具，不是最终部署架构。正式合并时，Python Topic 工具接入负责人现有 FastMCP Server，C++ Topic 逻辑接入统一 DDSService；不再保留第二个 TCP 端口、Participant 注册表或 Adapter 加载器。

## 2. 原生构建依赖

| 项目 | 配置 |
|---|---|
| 操作系统和平台 | Windows x64 |
| 编译工具 | Visual Studio 2022、MSBuild、Platform Toolset `v143` |
| 语言标准 | C++17 |
| ZRDDS | 工作区根目录中的 `ZRDDS-2.5.0` |
| 编译配置 | `Debug|x64` |
| 运行库 | `MultiThreadedDebugDLL`（`/MDd`） |
| 宏 | `_ZRDDSCPPINTERFACE`、`_CRT_SECURE_NO_WARNINGS` |
| 链接库 | `ZRDDSCppzd_VS2015.lib`；服务另链接 `Ws2_32.lib` |

头文件目录由项目文件从 `$(ZRDDS_HOME)` 解析：

```text
include/ZRDDSCoreInterface
include/CPlusPlusInterface
examples/cpp/src/Common/ShapeType
```

`build.ps1` 使用 `vswhere.exe` 查找已安装的 MSBuild，并按项目相对路径解析 `ZRDDS-2.5.0`。无需在源码中固定开发者工作区绝对路径。

供应商库可能触发 `LNK4075`，提示因 LTCG 忽略增量链接。这是当前已验证的非阻断告警；若出现其他编译或链接错误，应单独处理，不能一并忽略。

## 3. Python 环境

`setup.ps1` 使用 uv 安装 CPython 3.12.14，并将解释器放在工作区根目录的 `.uv-python`，再创建项目内 `.venv`。这样可以避免不同 Windows 用户上下文对 AppData 中 uv 解释器的可见性差异。

Python 依赖：

```text
mcp>=1.20,<2
openai>=2.0,<3
python-dotenv>=1.0,<2
```

模型配置从 `.env` 读取。仓库只应提交 `.env.example`，不得提交带真实密钥的 `.env`。

## 4. 类型来源

独立服务支持两种互斥的测试方式：

### 4.1 内置测试类型

默认构建把 ZRDDS 示例中的 `ShapeType` 生成代码编译进 EXE，并在启动时注册 `ShapeType` 和 `DDS_String`。该模式用于快速验证 Topic，不代表正式系统可以任意创建 IDL 类型。

### 4.2 TypeAdapter DLL

使用 `--no-builtin-test-types --adapter-dll <path>` 时，服务从 DLL 取得类型名并将类型注册到测试 Participant。DLL 必须导出：

```text
zrdds_adapter_type_name
zrdds_adapter_register_type
zrdds_adapter_unregister_type
zrdds_adapter_publish_json
zrdds_adapter_take_json
zrdds_adapter_schema
zrdds_adapter_last_error
```

普通 `zrddsgen` 生成代码或只封装 TypeSupport 的 DLL 不等同于 TypeAdapter。Adapter 不创建或持有 Participant、Topic 等 DDS 实体；它只提供类型注册和类型化数据处理能力。

`native/test_adapter/` 只生成 ABI 回归夹具。真实契约测试使用负责人 IDL 流程生成的新 DLL，确认两侧能够消费同一产物。

## 5. 构建

从项目根目录执行：

```powershell
Set-Location '<workspace>\experiment\zrdds_topic_mcp'
.\setup.ps1
.\build.ps1
```

生成物：

```text
native/build/dds_topic_service.exe
native/build/test_adapter/ZrddsTypeAdapter_TopicAdapterTestType.dll
```

构建脚本会依次构建服务和测试 Adapter，任一项目失败即停止。当前项目只定义 `Debug|x64`；不要把负责人项目的 Release 配置说明直接套用到本独立模块。

## 6. 运行时依赖

服务需要找到 ZRDDS 运行库。当前推荐从 `ZRDDS-2.5.0` 目录启动 EXE；也可以把相应运行库目录正确加入进程 `PATH`。默认独立测试配置为：

| 配置 | 值 |
|---|---|
| TCP 地址 | `127.0.0.1:45890` |
| DDS Domain | `80` |
| 逻辑 Participant ID | `1` |
| MCP 到原生服务超时 | 5 秒 |

这些值只属于独立测试后端。Python 工具本身不把 Participant 或类型集合写死，正式合并后应使用统一 DDSService 的动态注册表。

## 7. 交付内容

应交付：

```text
client.py
server.py
deepseek_config.py
requirements.txt
setup.ps1
build.ps1
stop_service.ps1
.env.example
.gitignore
README.md
docs/
native/                 # 源码和 vcxproj
tests/
```

不应打包或提交：

```text
.env
.venv/
__pycache__/
native/build/
*.pyc
```

这些内容分别包含密钥、本机环境或可重建产物。负责人合并时应优先提取 [Topic模块开发说明.md](Topic模块开发说明.md) 中列出的合并项，不应直接复制整套独立服务。

## 8. 已验证环境

2026-09-01 在工作区 `D:\Program\ZRDDS`、ZRDDS 2.5.0、Visual Studio 2022 v143、MSVC 14.44 和 CPython 3.12.14 下完成构建与测试。该路径是验证记录，不是项目运行约束。
