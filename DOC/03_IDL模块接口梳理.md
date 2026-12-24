# IDL 模块接口梳理

> 文档状态：接口分析稿，不包含 MCP 工具、DDSService 或网络协议实现。
> 
> 接口基准：ZRDDS-2.5.0 `bin/ZRDDSGen/zrddsgen.exe`、生成模板头文件及 `doc/cppdoc/html`。

## 1. 模块边界

IDL 模块负责定义 DDS Topic 的数据类型，并使用 `zrddsgen` 生成 C/C++/C#/Java 类型代码。生成代码随后被 DomainParticipant 的 TypeSupport、发布模块的 DataWriter 和订阅模块的 DataReader 使用。

本模块不负责：

- DomainParticipant、Topic、Publisher、Subscriber 的运行时创建；
- 数据发送和接收；
- MCP 工具、DDSService 或跨进程协议；
- 把任意 JSON 在运行时自动转换成未知 IDL 类型。

IDL 文件是编译期输入，生成的类型代码是运行时通信的类型契约。发布端和订阅端必须使用兼容的 IDL、生成代码和类型注册名。

## 2. IDL 语法范围

### 2.1 结构体和基础字段

```idl
struct McpDemoMessage
{
    long request_id; //@key
    string content;
};
```

常见基础类型包括 `short`、`long`、`long long`、`unsigned short`、`unsigned long`、`unsigned long long`、`float`、`double`、`char`、`boolean`、`octet` 和 `string`。结构体可以包含基础类型、嵌套结构体、数组和 sequence；字段名在同一个结构体内必须唯一。

### 2.2 Key 标记

在字段声明后使用 `//@key` 把字段定义为 Topic 实例 Key，例如：

```idl
long request_id; //@key
```

Key 用于区分同一 Topic 中的实例，并被 DataWriter 的 `register_instance/lookup_instance` 与 DataReader 的实例接口使用。`//@key` 后不要继续追加其他注释；没有 Key 的类型仍可以传输，但不能按业务 Key 管理实例。

### 2.3 sequence、数组和边界

```idl
sequence<long, 128> values;
long fixed_values[8];
```

`sequence<T, N>` 是长度可变、最大长度为 `N` 的序列；未写上限时使用生成器默认 bound。数组是固定长度，生成代码中的内存和序列操作规则不同。边界会影响序列分配、序列化大小和资源限制，应优先使用有限 bound。

### 2.4 string

```idl
string name;
string<64> bounded_name;
```

未指定长度的 `string` 使用生成器的默认 string bound；`string<N>` 指定最大字符数。使用 `-u/-enable_unbounded` 可启用无界 string/sequence，但无界数据会增加内存和资源风险，不建议作为首期通信契约。

## 3. zrddsgen 命令行接口

工具路径：`ZRDDS-2.5.0/bin/ZRDDSGen/zrddsgen.exe`。

基本命令：

```powershell
zrddsgen -input_idl <path> -output_dir <directory> -language C++
```

### 3.1 参数清单

| 参数 | 完整形式 | 说明 |
|---|---|---|
| `-d` | `-output_dir <directory>` | 生成文件输出目录；目录不存在时由调用脚本创建。 |
| `-i` | `-input_idl <path>` | 输入 IDL 文件路径；必须是可读取的 `.idl` 文件。 |
| `-l` | `-language <language>` | 目标语言，当前支持 `C`、`C++`、`C#`、`Java`。 |
| `-e` | `-example <example_type>` | 生成示例工程/代码；支持 `normal`、`xml-ex`、`xml-sim` 等模式，具体能力取决于发行版。 |
| `-p` | `-project <project>` | 配合 `-e` 指定示例工程类型，如 `Win64VS2015`、`LinuxMakefile`。 |
| `-java_package` | `-java_package <package_name>` | Java 生成代码的包名，仅 Java 语言有效。 |
| `-type_name_style` | `-type_name_style <style>` | 类型名风格；支持 `dds_standard` 和 `zr_style`。默认使用 DDS 标准风格。 |
| `-string_bound` | `-string_bound <bound>` | 未显式指定上限的 string 默认 bound。 |
| `-sequence_bound` | `-sequence_bound <bound>` | 未显式指定上限的 sequence 默认 bound。 |
| `-u` | `-enable_unbounded` | 启用无界 string/sequence。 |
| `-h` | `-help` | 打印帮助信息并退出。 |

参数错误、IDL 语法错误或输出失败时，工具返回非零进程退出码；自动化脚本应检查 `$LASTEXITCODE`，不能只判断输出目录是否存在。

### 3.2 当前工程的生成脚本

```powershell
$generator = Join-Path $env:ZRDDS_HOME "bin\ZRDDSGen\zrddsgen.exe"
$idl = Join-Path $projectRoot "idl\McpDemoMessage.idl"
$output = Join-Path $projectRoot "generated"
& $generator -input_idl $idl -output_dir $output -language "C++"
```

`ZRDDS_HOME` 应指向 ZRDDS 安装根目录；脚本应在调用前验证生成器存在，并在退出码非零时终止构建。

## 4. 生成文件及职责

以 `McpDemoMessage.idl` 为例，C++ 生成结果通常包括：

| 文件 | 职责 |
|---|---|
| `McpDemoMessage.h/.cpp` | 数据结构、初始化、释放、复制、打印、TypeCode 和样本辅助函数。 |
| `McpDemoMessageTypeSupport.h/.cpp` | TypeSupport 类、单例获取、类型名称、注册/注销类型。 |
| `McpDemoMessageDataReader.h` | `DDS::ZRDDSDataReader<McpDemoMessage, McpDemoMessageSeq>` 类型别名。 |
| `McpDemoMessageDataWriter.h` | `DDS::ZRDDSDataWriter<McpDemoMessage>` 类型别名。 |

生成文件必须整体来自同一次生成；不要只替换一个头文件，也不要手工修改生成的实现来改变类型布局。IDL 变更后应重新生成并让发布端、订阅端同时重新编译。

## 5. 生成数据类型 API

以下声明来自生成的 `McpDemoMessage.h`；将 `McpDemoMessage` 替换为实际类型名即可。

```cpp
DDS_Boolean McpDemoMessageInitialize(McpDemoMessage* self);
DDS_Boolean McpDemoMessageInitializeEx(
    McpDemoMessage* self, ZRMemPool* pool, DDS_Boolean allocateMemory);
void McpDemoMessageFinalize(McpDemoMessage* self);
void McpDemoMessageFinalizeEx(
    McpDemoMessage* self, ZRMemPool* pool, DDS_Boolean deletePointers);
DDS_Boolean McpDemoMessageCopy(
    McpDemoMessage* dst, const McpDemoMessage* src);
DDS_Boolean McpDemoMessageCopyEx(
    McpDemoMessage* dst, const McpDemoMessage* src, ZRMemPool* pool);
void McpDemoMessagePrintData(const McpDemoMessage* sample);
DDS::TypeCode* McpDemoMessageGetTypeCode();
McpDemoMessage* McpDemoMessageCreateSample(
    ZRMemPool* pool, DDS_Boolean allocMutable);
void McpDemoMessageDestroySample(
    ZRMemPool* pool, McpDemoMessage* sample);
DDS_Boolean McpDemoMessageHasKey();
```

### 5.1 参数和返回值

| API | 参数说明 | 返回值/行为 |
|---|---|---|
| `Initialize` | `self`：待初始化的样本指针，不能为 `NULL`。 | 成功返回 `DDS_TRUE`；为字符串、sequence 等成员建立初始状态。 |
| `InitializeEx` | `self`：样本；`pool`：可选 ZRMemPool；`allocateMemory`：是否为指针成员分配内存。 | 成功返回 `DDS_TRUE`；自定义内存池和分配策略由调用方负责保持一致。 |
| `Finalize` | `self`：已初始化样本。 | 释放样本内部成员；调用后不要继续访问成员。 |
| `FinalizeEx` | `self`：样本；`pool`：创建时使用的内存池；`deletePointers`：是否释放指针成员。 | 无返回值；必须与初始化/创建方式匹配。 |
| `Copy` | `dst`：已初始化的目标样本；`src`：源样本。 | 成功返回 `DDS_TRUE`，执行深拷贝。 |
| `CopyEx` | `dst`、`src`：同上；`pool`：目标内存池。 | 成功返回 `DDS_TRUE`。 |
| `PrintData` | `sample`：待打印样本，可为 `NULL` 时由实现决定处理方式。 | 无返回值，输出调试信息。 |
| `GetTypeCode` | 无参数。 | 返回该类型的 TypeCode 指针，由 DDS 管理。 |
| `CreateSample` | `pool`：分配内存池；`allocMutable`：是否分配可变成员。 | 返回已分配并初始化的样本指针，失败返回 `NULL`。 |
| `DestroySample` | `pool`：创建时内存池；`sample`：由 `CreateSample` 返回的样本。 | 无返回值；只能销毁匹配的样本。 |
| `HasKey` | 无参数。 | 有 `//@key` 时返回 `DDS_TRUE`，否则返回 `DDS_FALSE`。 |

`Initialize/Finalize` 适合栈上样本；`CreateSample/DestroySample` 适合需要由生成器统一分配和释放的堆样本。对已经初始化的字符串指针直接重新赋值会丢失原内存，应使用生成的 Copy、初始化后的缓冲区拷贝或先 Finalize。

## 6. TypeSupport API

生成的 `FooTypeSupport` 由 `DDSTypeSupport(FooTypeSupport, Foo)` 宏声明，核心接口为：

```cpp
static FooTypeSupport* get_instance();
const DDS::Char* get_type_name();
DDS::ReturnCode_t register_type(
    DDS::DomainParticipant* participant,
    const DDS::Char* type_name);
DDS::ReturnCode_t unregister_type(
    DDS::DomainParticipant* participant,
    const DDS::Char* type_name);
```

| 参数 | 说明 |
|---|---|
| `participant` | 要注册/注销类型的 DomainParticipant，必须是有效、已使能的参与者。 |
| `type_name` | 注册名；传 `NULL` 使用生成类型的默认名称。注册名必须与 `create_topic` 使用的名称完全一致。 |

`get_instance()` 无参数，返回进程内 TypeSupport 单例，不应由调用方 `delete`。`get_type_name()` 无参数，返回默认类型注册名。`register_type` 成功返回 `RETCODE_OK`；重复注册同一类型名通常幂等。`unregister_type` 只有在没有 Topic 等对象引用该类型时才可成功，仍有引用时返回 `RETCODE_PRECONDITION_NOT_MET`。

类型注册通常发生在 `create_topic` 之前：

```cpp
FooTypeSupport* ts = FooTypeSupport::get_instance();
ts->register_type(participant, NULL);
const char* type_name = ts->get_type_name();
```

## 7. Sequence API

生成器会为每个结构体生成 `FooSeq`，例如：

```cpp
DDS_USER_SEQUENCE_CPP(McpDemoMessageSeq, McpDemoMessage);
```

`FooSeq` 用作 `DataReader::read/take` 的样本序列和 `DataWriter` 的批量数据容器。具体 `length`、`maximum`、所有权和 loan 行为由 ZRDDS 序列实现决定；批量读取返回的序列必须在同一个 Reader 上调用 `return_loan`。不要把序列底层指针跨越 `return_loan` 保存或异步使用。

## 8. 类型与 Topic 的兼容前提

1. 发布端和订阅端的 Topic 名必须相同。
2. `create_topic` 的 `type_name` 必须是当前 Participant 已注册的名称。
3. 两端使用的 IDL 字段、Key、边界和嵌套结构必须兼容；仅 C++ 类名相同不能保证 DDS 类型兼容。
4. 修改 Key、字段类型、字段顺序或 bound 后，应视为新的通信契约，重新生成两端代码并重新验证 QoS/序列化。
5. 类型是非零拷贝类型时，字符串、sequence 等成员需要生成代码负责的初始化和释放；不能把未初始化的裸指针交给 Writer。

## 9. 内存和样本生命周期

栈样本典型流程：

```cpp
Foo sample;
if (!FooInitialize(&sample)) { /* handle error */ }
// fill fields, write/read sample
FooFinalize(&sample);
```

堆样本典型流程：

```cpp
Foo* sample = FooCreateSample(NULL, DDS_TRUE);
// use sample
FooDestroySample(NULL, sample);
```

`Initialize` 失败时不能调用未定义状态下的字段；`Finalize` 必须与初始化配对。使用自定义 `ZRMemPool` 时，`InitializeEx/FinalizeEx` 或 `CreateSample/DestroySample` 的 pool 参数必须一致。收到的 DataReader loan 样本不应直接交给 `DestroySample`，应先 `return_loan`，由 Reader 管理其存储。

## 10. 可选生成模式和编译宏

- `-language C++` 生成 C++ 类型和强类型 DataReader/DataWriter 适配头。
- `-type_name_style dds_standard` 或 `zr_style` 会影响生成类型名和接口风格，发布端与订阅端必须统一。
- `-e normal` 是标准接口示例模式；`xml-ex`、`xml-sim` 涉及 XML/QoS 扩展，应先确认发行版宏和库实现。
- `-u`、`-string_bound`、`-sequence_bound` 会改变生成类型的内存/边界特征，不能只在一端使用。
- 运行时 TypeSupport、XML Entity 或 QueryCondition 的宏开关属于 ZRDDS C++ 接口配置，不能为了让某个声明可见而单独在应用侧强行开启；应用宏必须与对应库 ABI 和发行版配置一致。

## 11. 类型名未知时的后端处理

生成代码的类型名、TypeSupport 类名、DataReader/DataWriter 别名都来自 IDL，不能在通用 DDS 后端中写死。例如后端不应直接包含 `McpDemoMessageTypeSupport.h`，也不应把 `McpDemoMessageDataReader` 作为公共接口类型。

应把“类型描述”和“类型操作”从具体 C++ 类型中抽象出来：

```text
IDL 文件 / 类型描述
        |
        +-- TypeRegistry：类型名、Key、成员元数据、边界
        |
        +-- TypeAdapter：注册、创建样本、读写、释放、JSON 转换
        |
        +-- DDS 后端：只持有不透明 TypeAdapter/Entity 句柄
```

### 11.1 运行时生成并加载 TypeAdapter

对用户提供的 IDL 调用 `zrddsgen`，把生成的 `.cpp` 编译为独立 DLL/共享库。每个库只导出稳定的 C ABI，例如（仅表示适配层形态，不是 ZRDDS 官方 ABI）：

```cpp
extern "C" const char* dds_type_name();
extern "C" DDS::TypeSupport* dds_type_support();
extern "C" void* dds_create_reader_sample();
extern "C" void dds_destroy_reader_sample(void* sample);
extern "C" bool dds_sample_to_json(const void* sample, char** json);
```

后端加载该库并保存 `TypeAdapter` 记录。Participant、Topic、Publisher、Subscriber、Reader 和 Writer 均由 DDS 后端创建和销毁；Writer/Reader 记录自己应使用的 Adapter。Adapter 只执行生成类型的 `register_type`、强类型 `read/take`、`Initialize/Finalize` 和 JSON 映射，调用时接收后端传入的 DDS 实体句柄，不拥有这些实体。卸载 Adapter 前必须删除所有引用它的 Reader/Writer/Topic，并注销类型，不能让 DDS 回调或 loan 样本继续指向已卸载库。

这条路线保留完整 IDL 语义，后端主程序不需要重新编译。代价是需要编译器工具链、DLL 安全校验、版本管理和加载失败回滚。

### 11.1.1 大模型与后端代码的边界

采用原生 IDL + TypeAdapter DLL 时，大模型不应生成或修改 DDS 后端 C++ 代码，也不应直接调用 `zrddsgen`、编译器、`LoadLibrary` 或 ZRDDS 裸指针。推荐的调用链是：

```text
大模型
  -> 声明式请求：IDL 标识、topic、操作和 JSON 字段
  -> 控制层校验并选择已注册 TypeAdapter
  -> 固定构建/加载流水线生成或加载 DLL
  -> 通用 DDS 后端通过稳定 Adapter ABI 执行操作
```

DLL 内部的生成代码仍然是原生 IDL TypeSupport，因此与其他原生 DDS 程序保持线协议兼容；DLL 只是把类型相关的 C++ 符号隔离在适配层中。大模型看到的是 `type_id`、`topic_name`、成员元数据和 JSON，不是 `FooDataReader` 等具体类名。

安全上应区分两种模式：

- **预注册模式**：管理员提前审核 IDL、生成并签名 DLL，运行时只允许加载白名单 DLL。适合第一版，风险最低。
- **运行时生成模式**：收到新 IDL 后由受限构建器运行 `zrddsgen` 和编译器，输出经过校验/签名后才能加载。编译过程和 DLL 加载不能直接交给大模型控制，也不应在 DDS 主进程中执行不受信任的构建命令。

因此，使用 DLL 不会把大模型变成“代码修改器”；大模型只负责提出结构化意图，后端负责类型注册、资源生命周期和具体 DDS 调用。

### 11.2 ZRDynamicData 动态类型

ZRDDS 头文件提供 `ZRDynamicData`、`ZRDynamicDataTypeSupport`、`ZRDynamicDataDataReader/Writer`，以及按成员访问的 `ZRDynamicDataGet/Set*`、`GetMemberInfo`、`GetMemberType` 等接口。动态路径的基本思想是：先获得 `TypeCode`，创建动态 TypeSupport，注册类型，再使用动态 Reader/Writer 和成员名读写字段，后端无需知道用户的 C++ 结构体名称。

从现有声明推导出的 C++ 类型描述转换步骤是：`lookup_type_by_name` 返回 `TypeCodeHeader*`，再通过 `TypeCodeFactory::getInstance().wrapperTypeCode(header)` 包装为 C++ `TypeCode*`，供 `ZRDynamicDataTypeSupport::create` 使用。动态 TypeSupport 注册成功后，理论上可以使用普通 `create_topic(topic_name, type_name, ...)` 按已注册名称建题，而不是调用要求 `DDS::TypeSupport*` 的 `create_topic_w_type_support`；这一点仍需最小 Demo 验证。

相关 TypeLibrary/XML 入口包括 `add_to_type_library_from_xml_string`、`lookup_type_by_name` 和 `gen_dynamic_data`。但是：

1. `ZRDynamicDataTypeSupport` 在当前 C++ 头文件中不是 `DDS::TypeSupport` 的公开继承类，不能未经验证直接转换后传给普通 `create_topic_w_type_support`；应优先验证“动态 TypeSupport 注册 + 普通 `create_topic`”路径。
2. TypeLibrary/XML 入口受 `_ZRXMLENTITYINTERFACE` 等宏控制；默认 `ZROSDefine.h` 并非所有 XML Entity 接口都开启。
3. 头文件存在不等于当前 DLL 已实现并通过通信验证，必须单独验证 TypeCode 获取、注册、Topic/Reader/Writer 匹配、动态读写和销毁。

因此，`ZRDynamicData` 应先封装在 `DynamicTypeAdapter` 内，对外仍只暴露不透明句柄和标准 C++ 数据；确认当前发行版完整可用后，再作为运行时 IDL 的首选路线。

C 接口头文件还提供了更明确的动态 TypeSupport 注册入口：

```c
DDS_ReturnCode_t ZRDynamicDataTypeSupportRegisterType(
    ZRDynamicDataTypeSupport* self,
    DDS_DomainParticipant* participant,
    const char* type_name,
    TypePluginCreateDataWriterFunction create_dw,
    TypePluginDestroyDataWriterFunction destroy_dw,
    TypePluginCreateDataReaderFunction create_dr,
    TypePluginDestroyDataReaderFunction destroy_dr);
```

这里的 `self` 是动态 TypeSupport；`participant` 是目标参与者；`type_name` 是注册名；后四个参数是创建/销毁动态 DataWriter 和 DataReader 的插件回调。这个签名说明动态类型并不是简单把 `ZRDynamicDataTypeSupport*` 转成 `DDS::TypeSupport*`，而是通过 `ZRDDSTypePlugin` 回调表接入 DDS。C++ 和 C 两套动态接口的实际组合方式需要以当前库的导出符号和最小联测为准。

本次检查没有在 `examples/cpp` 或 `examples/c` 中找到完整的 `ZRDynamicData` 端到端示例；官方 Doxygen 主要提供头文件声明和参数注释。因此目前可以确认“接口存在”和“设计意图”，但不能仅凭官方示例证明当前发行包已经跑通动态 IDL 的完整链路。

### 11.3 Bytes/ZeroCopyBytes 兜底

如果动态 TypeCode 链路不可用，可统一使用 ZRDDS 内置 `Bytes` 或 `ZeroCopyBytes` TypeSupport。此时 DDS 只负责传输字节，IDL 解析、JSON 映射和 Key 计算由上层协议负责。

该路线部署简单，但它不再是原生 IDL Topic；使用标准 IDL TypeSupport 的外部 Writer/Reader 无法与 Bytes Topic 匹配。只有通信双方都约定同一字节封装格式时才能使用，适合作为兼容性兜底。

### 11.4 路线选择

| 路线 | 后端是否写死类型 | 是否保留原生 IDL | 建议 |
|---|---:|---:|---|
| 生成 TypeAdapter DLL | 否 | 是 | 首选，工程风险可控 |
| `ZRDynamicData` | 否 | 是 | 先做版本能力验证 |
| `Bytes/ZeroCopyBytes` | 否 | 否 | 动态链路不可用时兜底 |

无论选择哪条路线，资源目录都应使用字符串 `type_name`、`topic_name` 和不透明句柄；类型元数据应包含成员名、IDL 类型、Key 标记、bound 和序列化版本。不要把 C++ 生成类名作为跨模块协议字段。

## 12. 当前支持范围和限制

当前分析确认可作为基础能力的范围：有限 bound 的 `struct`、基础字段、`string`、sequence、`//@key`、C++ 代码生成、TypeSupport 注册/注销、生成 DataReader/DataWriter 类型别名以及样本初始化/释放/复制 API。

需要单独验证或谨慎使用的范围：无界 string/sequence、XML 示例生成、XML Entity/QoS 扩展、QueryCondition、`ZRDynamicData` 的完整注册链路和跨语言类型兼容。生成器帮助中列出的参数表示命令行接受该选项，不等同于每种模式在当前库版本中都已实现并经过通信验证。

## 13. 与发布/订阅模块的对接约定

IDL 模块向发布和订阅模块提供四项稳定产物：类型名、TypeSupport、数据结构/序列以及强类型 Reader/Writer 别名。运行时顺序应是：`get_instance -> register_type -> create_topic -> create_datawriter/create_datareader`。发布和订阅双方使用同一 IDL 生成目录或同一版本生成产物，避免头文件与实现文件来自不同版本。

## 14. 当前阶段范围

本文只记录 IDL 语法边界、`zrddsgen` 命令参数、生成文件职责和生成 API 的参数/生命周期语义。当前不把 IDL 动态注册包装成 MCP 工具，不设计运行时上传 IDL 的安全策略，也不实现自动生成、编译和加载 DDSService 的流水线。
