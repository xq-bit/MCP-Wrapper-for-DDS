# Topic（主题）模块接口梳理（正式版）

> 文档状态：正式接口依据稿，供 MCP 封装工作直接引用
> 最近更新：2026-08-30
> 接口基准：**SDK 官方 API 文档** `ZRDDS-2.5.0/doc/cppdoc/html`（CppTopic 分组 + DomainParticipant/Topic 成员清单），完整性核对与全量性论证见测试报告
> 实测依据：每个接口标注 CASE 编号，对应 [Topic模块接口测试报告.md](Topic模块接口测试报告.md) 的测试明细；Demo 代码在 `experiment/zrdds_topic_api_demo/`
> 结构说明：第 3 节为官方基准内的正式接口（MCP 可依赖）；第 4 节为官方未收录但实测可用、建议保留的补充接口；第 5 节为不可用接口及原因

## 0. 接口总览（速查表）

图例：✅ 可用（已实测）｜⚠ 可用但有必须注意的坑｜❌ 不可用/不应使用。详情见"详见"列对应章节。

| 接口 | 所属 | 功能 | 状态 | 详见 |
|---|---|---|---|---|
| `register_type(dp, name)` | TypeSupport | 向参与者注册数据类型（建题前置） | ✅ | 3.1 |
| `get_type_name()` | TypeSupport | 取类型默认注册名 | ✅ | 3.1 |
| `unregister_type(dp, name)` | TypeSupport | 注销类型（须无 Topic 引用） | ⚠ 两类失败返回码相同 | 3.1 |
| `create_topic(name, type, qos, listener, mask)` | DomainParticipant | 创建主题 | ⚠ 失败只返回 NULL 无错误码 | 3.2 |
| `create_topic_w_type_support(name, ts, ...)` | DomainParticipant | 创建主题并自动注册类型 | ✅ MCP 推荐 | 3.2 |
| `create_topic_with_qos_profile(name, type, lib, profile, qos)` | DomainParticipant | 按 QoS 仓库 profile 创建主题 | ✅ | 3.2 |
| `delete_topic(topic)` | DomainParticipant | 删除主题 | ⚠ 须先删读写者/CFT、引用清零 | 3.2 |
| `find_topic(name, timeout)` | DomainParticipant | 阻塞查找本地主题 | ⚠ 成功引用+1 需配对删除 | 3.2 |
| `lookup_topicdescription(name)` | DomainParticipant | 非阻塞查找本地主题（含 CFT） | ✅ 重名预探测用 | 3.2 |
| `get/set_default_topic_qos(qos)` | DomainParticipant | 读/写默认 TopicQos | ✅ | 3.3 |
| `set_default_topic_qos_with_profile(lib, profile, qos)` | DomainParticipant | 按 profile 设默认 QoS | ✅ | 3.3 |
| `get_name()` / `get_type_name()` / `get_participant()` | TopicDescription | 主题名 / 类型名 / 所属参与者 | ✅ | 3.4 |
| `get_qos(qos)` | Topic | 读 QoS | ✅ | 3.4 |
| `set_qos(qos)` | Topic | 改 QoS | ⚠ history/durability 使能后不可改 | 3.4 |
| `set_qos_with_profile(lib, profile, qos)` | Topic | 按 profile 改 QoS | ✅ | 3.4 |
| `set_listener(l, mask)` / `get_listener()` | Topic | 设/取监听器（覆盖式） | ✅ | 3.4 |
| `get_inconsistent_topic_status(st)` | Topic | 读"同名异类型"冲突计数 | ✅ | 3.4 |
| `enable()` / `get_statuscondition()` / `get_status_changes()` / `get_instance_handle()` | Entity | 实体通用方法 | ✅ | 3.4 |
| `create_contentfilteredtopic(name, topic, exp, params)` | DomainParticipant | 创建内容过滤主题 | ✅ 过滤在订阅端 | 3.5 |
| `delete_contentfilteredtopic(cft)` | DomainParticipant | 删除内容过滤主题 | ✅ | 3.5 |
| `get_filter_expression()` / `get_related_topic()` | ContentFilteredTopic | 取过滤表达式 / 基础主题 | ✅ | 3.5 |
| `get/set_expression_parameters(params)` | ContentFilteredTopic | 读/改过滤参数 | ⚠ 参数过多不校验 | 3.5 |
| `on_inconsistent_topic(topic, st)` | TopicListener | 同名异类型冲突回调（~200ms） | ✅ | 3.7 |
| `get_discovered_topics(handles)` | DomainParticipant | 枚举全域已发现主题句柄 | ⚠ 头文件误标"未实现"，实测可用 | 3.6 |
| `get_discovered_topic_data(data, handle)` | DomainParticipant | 取句柄的主题名/类型名 | ⚠ 官方文档漏列，实测可用，按风控保留 | 4 |
| `lookup_topic_by_name` / `lookup_named_topics` | DomainParticipant | 按名/通配查主题 | ❌ 库无实现 | 5.1 |
| `create_topic_from_xml_string` | DomainParticipant | XML 字符串建题 | ❌ 库无实现 | 5.1 |
| `register_type_from_type_library` 等 XML 类型注册 ×3 | DomainParticipant | XML 类型注册 | ❌ 库无实现 | 5.1 |
| `to_xml()` / `get_factory()` | Entity | 实体转 XML / 取工厂 | ❌ 库无实现 | 5.1 |
| `ignore_topic(handle)` | DomainParticipant | 忽略指定主题的匹配 | ❌ 桩，恒 UNSUPPORTED | 5.2 |
| `create_multitopic` / `delete_multitopic` | DomainParticipant | 合并主题 | ❌ 未实现，恒 NULL/ERROR | 5.2 |
| `register_type(name, TypePlugin*)` / `unregister_type(name)` | DomainParticipant | 底层类型插件注册 | ❌ 内部接口勿用 | 5.3 |

## 1. 模块定位

Topic 由**主题名（域内唯一）+ 关联类型名**共同定义，是 DataWriter/DataReader 匹配通信的前提。Topic 是 DomainParticipant 的子实体：**随参与者存亡，所有生命周期操作从参与者发起**——这是 MCP 封装必须使用常驻参与者进程的根本原因。

类关系：`Topic` 继承 `DomainEntity`（实体能力）与 `TopicDescription`（名字+类型+归属）；`ContentFilteredTopic` 只继承 `TopicDescription`。官方文档将 `TypeSupport` 也归入 Topic 组（类型注册是建题前置）。

## 2. 通用约定（所有接口共用的事实）

- **运行环境**：进程工作目录须为 `ZRDDS-2.5.0`（许可证按工作目录解析），`PATH` 加入 `ZRDDS-2.5.0\lib`；编译宏用厂商默认（仅 `_ZRDDSCPPINTERFACE`，其余由 `ZROSDefine.h` 决定）。
- **创建类接口失败一律返回 NULL、不给错误码**，具体原因只打印在 stdout 的 ZRDDS 错误日志和 `.ddslog` 中。MCP 层必须**调用前预校验**（重名探测、类型已注册、参数非空）才能向模型返回可读的失败原因。
- **返回码**（`DDS_ReturnCode_t`，实测出现过的）：OK=0，ERROR=1，UNSUPPORTED=2，BAD_PARAMETER=3，PRECONDITION_NOT_MET=4，IMMUTABLE_POLICY=7。
- 特殊值 `TOPIC_QOS_DEFAULT`：创建时表示"取当前默认 TopicQos"；传给 `set_default_topic_qos` 表示"恢复出厂默认"。
- CFT 与普通 Topic **共享域参与者内的命名空间**，名字互相排斥。
- **主题名底层零校验**（边界实测 E01/E02/E11）：任意长度（1000 字符实测可建）、空串、空格、换行、通配符、中文均可创建并经发现协议原样传播——**主题名合法性校验完全是 MCP 层的责任**（写路径白名单 + 读路径 JSON 转义，试封装均已实现）。
- **发现列表是最终一致视图**（E10/E03）：本地新建主题约 100ms 后才出现在 `get_discovered_topics`，create 后立即 list 可能缺项；优雅退出的远端主题/参与者条目 0-100ms 内清除，**崩溃退出的清除时机未实测**（等 liveliness 租约）。

## 3. 正式接口清单（官方 API 文档基准内）

### 3.1 类型注册（TypeSupport，官方归入 CppTopic 组）

#### `FooTypeSupport::get_instance()->register_type(DomainParticipant* dp, const Char* type_name)`

- 参数：`type_name` 传 NULL 使用类型默认名（ShapeType→`"ShapeType"`，内置 String→`"DDS_String"`）。
- 实测：**幂等**（同名重复注册返回 OK）；同一类型可注册**多个名字**并分别建题（CASE 00a、20f、21a-21d）。
- 建题前置：`create_topic` 的 `type_name` 必须是**已注册名**。

#### `FooTypeSupport::get_instance()->get_type_name()`

- 返回类型默认注册名，建题时作 `type_name` 用（CASE 00b、05c）。

#### `FooTypeSupport::get_instance()->unregister_type(DomainParticipant* dp, const Char* type_name)`

- 实测（CASE 20a-20f）：类型仍被 Topic 引用 → PRECONDITION_NOT_MET(4)；`type_name` 从未注册 → **同样 PRECONDITION_NOT_MET(4)**（不是 BAD_PARAMETER）；无引用时 → OK，此后用该类型名建题返回 NULL，可重新注册恢复。

### 3.2 Topic 生命周期与查找（DomainParticipant 上）

#### `Topic* create_topic(const Char* topic_name, const Char* type_name, const TopicQos& qos, TopicListener* listener, const StatusKindMask& mask)`

- `topic_name`：域参与者内唯一，不可 NULL；`type_name`：已注册名；`qos` 常用 `TOPIC_QOS_DEFAULT`；`listener` 可 NULL；`mask` 常用 `STATUS_MASK_NONE` 或 `INCONSISTENT_TOPIC_STATUS`。
- 实测失败路径（均返回 NULL，CASE 02/03/04）：重名（日志 `repetitive topic name`）、类型未注册（日志 `unregistered typename`）、`topic_name==NULL`（日志 `bad parameter`）。
- 正常路径（CASE 01a-01d）：返回的对象 `get_name`/`get_type_name`/`get_participant` 与入参一致。

#### `Topic* create_topic_w_type_support(const Char* topic_name, TypeSupport* ts, const TopicQos& qos, TopicListener* listener, const StatusKindMask& mask)`

- 与 `create_topic` 等价，但内部自动以默认类型名注册，省一步（CASE 05a/05b）。MCP 封装推荐用它减少调用链。

#### `Topic* create_topic_with_qos_profile(const Char* topic_name, const Char* type_name, const Char* library_name, const Char* profile_name, const Char* qos_name, TopicListener* listener, StatusKindMask mask)`

- 从 QoS 仓库按 `库/配置/名字` 取 TopicQos 建题；`qos_name` 传 NULL 转为 `"default"`。
- QoS 仓库来源：工作目录 `ZRDDS_QOS_PROFILES.xml` 隐式加载，或 `factory->add_qos_library(xml字符串)` 运行时注入（后者实测 OK，CASE 19a）。
- 实测（CASE 19b/19c/19f）：profile 存在 → 成功且 QoS 真正生效（RELIABLE + KEEP_LAST(8) 回读确认）；库不存在 → NULL。

#### `ReturnCode_t delete_topic(Topic* a_topic)`

- 前置条件：该主题的 DataWriter、DataReader、CFT 已全部删除，且引用计数为 0（`find_topic` 每成功一次 +1）。
- 实测（CASE 11h/13/14a-14c）：挂着 DataWriter → PRECONDITION_NOT_MET(4)（日志 `1 entity still related with this topic`）；挂着 CFT → 同上；`NULL` 入参 → BAD_PARAMETER(3)，安全不崩溃；条件满足 → OK。
- 兜底清理：`dp->delete_contained_entities()` 级联删除全部子实体，实测 OK（CASE 17a）。

#### `Topic* find_topic(const Char* topic_name, const Duration_t& timeout)`

- **阻塞**查找本参与者内主题，不存在则等待创建或超时。
- 实测（CASE 12a-12e、24a/24b）：已存在 → 立即（0ms）返回**同一对象指针**；成功会使引用计数 +1，**必须多调一次 `delete_topic`**；不存在 → 阻塞满超时返回 NULL（设 2s 实测 ~2005ms）；**阻塞期间主题被创建 → 精确唤醒**（另一线程 800ms 后创建，802ms 返回）。
- 注意：只查本地参与者，不做跨进程发现（跨进程用 3.6 的发现接口）。

#### `TopicDescription* lookup_topicdescription(const Char* name)`

- 非阻塞查本地主题，**含 ContentFilteredTopic**，不增加引用；返回父类指针（`dynamic_cast<Topic*>` 区分种类）。
- 实测（CASE 10a/10b/11g）：存在返回同一对象；不存在返回 NULL。MCP 层做"重名预探测"用它。

### 3.3 默认 TopicQos（DomainParticipant 上）

#### `ReturnCode_t get_default_topic_qos(TopicQos&)` / `ReturnCode_t set_default_topic_qos(const TopicQos&)`

- 出厂默认实测值（CASE 06b）：reliability=**BEST_EFFORT(1)**、durability=VOLATILE(0)、history=KEEP_LAST(0) depth=1、deadline=无限。
- 实测（CASE 06c-06e）：set 后用 `TOPIC_QOS_DEFAULT` 建的新题确实继承新默认（deadline=5s 回读验证）；set 传 `TOPIC_QOS_DEFAULT` 恢复出厂默认。

#### `ReturnCode_t set_default_topic_qos_with_profile(const Char* library, const Char* profile, const Char* qos_name)`

- 实测 OK，默认 QoS 变为 profile 内容（CASE 19g/19h）。

### 3.4 Topic 对象方法

来自 `TopicDescription`（只读，CASE 01b-01d）：

| 接口 | 说明 |
|---|---|
| `const Char* get_name()` | 主题名 |
| `const Char* get_type_name()` | 关联类型的注册名 |
| `DomainParticipant* get_participant()` | 所属参与者 |

来自 `Topic`：

| 接口 | 实测行为 |
|---|---|
| `get_qos(TopicQos&)` | OK（CASE 07a） |
| `set_qos(const TopicQos&)` | **deadline 使能后可改（OK）；history、durability 使能后不可改（IMMUTABLE_POLICY(7)）**——若 MCP 暴露这两项必须作为创建参数（CASE 07b-07d）。传特殊值 `TOPIC_QOS_DEFAULT` 可把可变项恢复默认（CASE 25） |
| `set_qos_with_profile(lib, profile, qos_name)` | 同 profile 重设 OK（值未变不触发 IMMUTABLE，CASE 19d） |
| `set_listener(TopicListener*, StatusKindMask)` | 覆盖式；传 NULL 清除；**mask 只抑制回调、不影响状态计数**（mask=NONE 时回调 0 次但 total_count 照涨，CASE 08a/08c/15d） |
| `TopicListener* get_listener()` | 返回所设指针（CASE 08b） |
| `get_inconsistent_topic_status(InconsistentTopicStatus&)` | OK；`total_count` 累计，`total_count_change` 读后清零（CASE 09、15b） |

继承自 `Entity`（CASE 18a-18d）：`get_statuscondition()` 非空、`get_status_changes()`、`enable()`（已使能时幂等 OK）、`get_instance_handle()` 均正常。

### 3.5 ContentFilteredTopic

#### `ContentFilteredTopic* create_contentfilteredtopic(const Char* name, const Topic* related_topic, const Char* filter_exp, const StringSeq& exp_para)`

- `name` 仅本地使用但与普通主题共命名空间；`filter_exp` 类 SQL WHERE，参数占位 `%0 %1 ...`；`exp_para` 提供参数值。
- 实测正常创建 OK（表达式 `x > %0`、参数 `["10"]`，CASE 11a）。
- **本版本过滤在订阅端应用**（头文件明示）：不省带宽、增加接收端负载；CFT 只能建 DataReader。过滤语义是否正确作用于数据流，属订阅者模块联测项，本模块未验证。

#### `ReturnCode_t delete_contentfilteredtopic(ContentFilteredTopic*)`

- 实测 OK（CASE 11i）；删除顺序链已完整证实：**先删 CFT 上的 Reader → 删 CFT → 才能删基础 Topic**，每一步违反都返回 PRECONDITION_NOT_MET（CASE 27a-27e、11h）。
- CFT **不进入发现列表**（`get_discovered_topics` 查不到，CASE 28）——`list_topics` 结果天然只含真正的 Topic。
- 创建时校验严格：表达式语法错、引用不存在的字段、占位符超出参数个数均直接返回 NULL（CASE E06a-E06c）。

#### 对象方法（CASE 11b-11f2）

| 接口 | 实测行为 |
|---|---|
| `get_filter_expression()` | 返回创建入参 |
| `get_related_topic()` | 返回基础 Topic 指针 |
| `get_expression_parameters(StringSeq&)` | 返回当前参数 |
| `set_expression_parameters(const StringSeq&)` | 运行时改参数 OK。⚠ **只校验参数不足（BAD_PARAMETER），不校验过多（OK 且多余参数被存储）**——封装层必须自行校验个数与 `%n` 占位符一致 |

### 3.6 域内主题发现

#### `ReturnCode_t get_discovered_topics(InstanceHandleSeq& handles)`

- 官方文档**收录**该接口，但头文件注释称"总是返回 UNSUPPORTED/未实现"——**注释错误**，实测已实现：返回 OK 与真实句柄列表（含本参与者及远端参与者的主题，CASE 16a；跨独立进程亦验证）。
- 与 3.7 之外的 `get_discovered_topic_data`（见第 4 节）配合使用取主题名/类型名。

### 3.7 监听器与状态结构

- **`TopicListener::on_inconsistent_topic(Topic*, const InconsistentTopicStatus&)`**：同域出现同名不同类型主题时触发（经发现对端读写者间接判定）。实测双方参与者各建一侧读/写者后 **约 200ms 内双方回调均触发**（CASE 15a）。掩码用 `INCONSISTENT_TOPIC_STATUS`。
- **`DDS_InconsistentTopicStatus`**：`total_count`（累计）、`total_count_change`（读后清零）。
- **`DDS_TopicQos` 构成**（本质是读写者 QoS 模板集合 + topic_data）：topic_data、durability、durability_service、deadline、latency_budget、liveliness、reliability、destination_order、history、resource_limits、transport_priority（标注暂未使用）、lifespan、ownership。MCP 第一轮建议只暴露 reliability/history/durability（创建时）+ deadline（可后改）。
- 内置主题名常量（`Topic.h` 声明）：`BUILTIN_PARTICIPANT/PUBLICATION/SUBSCRIPTION_TOPIC_NAME`，值即其宏名字符串（CASE 18f）。

## 4. 官方文档未收录、实测可用、建议保留的补充接口

#### `ReturnCode_t get_discovered_topic_data(TopicBuiltinTopicData& data, const InstanceHandle_t& handle)`

- **状态**：头文件注释称未实现；官方 API 文档漏列（其所在的 `_ZRDDS_INCLUDE_TOPIC_BUILTIN_TOPIC_DATA` 宏在文档生成时关闭、发行头文件默认开启）。**实测完全可用**：对每个发现句柄返回 OK 及真实 `topic_name`/`type_name`（含远端参与者与独立进程的主题）；无效句柄（HANDLE_NIL）返回 BAD_PARAMETER(3)（CASE 16b/16e）。库（.lib 与 .dll）中均有实现符号。
- **为什么保留**：与 `get_discovered_topics` 组合是实现全域 `list_topics` 的唯一直接途径，替代方案（自行订阅内置 Publication/Subscription 主题汇总）复杂得多。已在 MCP 试封装中作为 `list_topics` 的实现基础跑通。
- **使用注意**：出参 `TopicBuiltinTopicData` 含无默认构造函数的序列成员，栈上 `{}` 构造编译不过（C2512），需用零初始化堆内存（`calloc`）承接。
- **风控要求（按"未文档化行为"管理）**：① 调用收敛在适配层单点（topic_agent 的 `list_topics` 命令）；② agent 启动时自检一次，若返回 UNSUPPORTED 则将 `list_topics` 工具降级为明确报错；③ ZRDDS 升级时必须重跑 Demo 的 CASE 16a/16b 回归；④ 有渠道时向厂商确认接口状态。

## 5. 不可用接口清单及原因

以下接口在头文件中有声明，但在本发行包（2.5.0-rfa1d4a8）中不可用或不应使用，MCP 设计**不得依赖**：

### 5.1 `_ZRXMLENTITYINTERFACE` 系列——编译不可见且库中无实现

| 接口 | 声明位置 |
|---|---|
| `DomainParticipant::lookup_topic_by_name` | DomainParticipant.h:81 |
| `DomainParticipant::lookup_named_topics` | DomainParticipant.h:178 |
| `DomainParticipant::create_topic_from_xml_string` | DomainParticipant.h:232 |
| `DomainParticipant::register_type_from_type_library` / `unregister_type_from_type_library` / `register_type_from_xml_string` | DomainParticipant.h:97/113/130 |
| `Entity::get_factory` / `Entity::to_xml`（Topic 继承） | Entity.h:94/108 |

不可用的三重证据：① `ZROSDefine.h:55` 默认注释掉 `_ZRXMLENTITYINTERFACE`，直接调用编译报 C2039；② 静态库与动态库中均**无这些函数的实现符号**（dumpbin 验证）；③ 强行开宏会使应用侧虚表比库多出槽位、后续所有虚调用错位（未定义行为）。官方 API 文档也不收录它们——厂商未把它们当作本发行包公开 API。**结论：此路不通，非配置可解。**

### 5.2 桩接口——可调用但恒返回"不支持/失败"（头文件标注属实）

| 接口 | 实测 |
|---|---|
| `ignore_topic(handle)` | UNSUPPORTED(2)（CASE 16d，库中符号为桩） |
| `create_multitopic(...)` | 恒 NULL（CASE 16c） |
| `delete_multitopic(...)` | 恒 ERROR(1)（CASE 16f）；MultiTopic 对象方法因无法创建实例而无从使用 |

### 5.3 内部接口——可见可链但不应使用

`DomainParticipant::register_type(const Char*, ZRDDSTypePlugin*)` / `unregister_type(const Char*)`（DomainParticipant.h:1173-1178）：类末尾**无任何 Doxygen 注释**、官方文档不收录（Doxygen 不收无注释成员），是 IDL 生成代码内部使用的 TypePlugin 机制。类型注册一律走 `FooTypeSupport::register_type` 正门（3.1）。

## 6. MCP 工具映射建议（基于以上依据）

| 候选 MCP 工具 | 底层接口 | 要点 |
|---|---|---|
| `create_topic(topic_name, type_name, qos?)` | `create_topic_w_type_support`（或先 `register_type` + `create_topic`） | 先 `lookup_topicdescription` 探测重名；QoS 中 reliability/history/durability 只能创建时定 |
| `list_topics()` | `get_discovered_topics` + `get_discovered_topic_data` | 全域枚举（含其他进程）；按第 4 节风控管理；已在试封装跑通 |
| `get_topic_info(topic_name)` | `lookup_topicdescription` + `get_qos` + `get_inconsistent_topic_status` | 只读诊断 |
| `delete_topic(topic_name)` | `lookup_topicdescription` + `dynamic_cast` + `delete_topic` | 把 PRECONDITION_NOT_MET 翻译为"先删读写者/过滤主题" |
| `wait_topic(topic_name, timeout)` | `find_topic` | 封装内部必须配对补一次 `delete_topic` |
| （诊断）主题类型冲突上报 | TopicListener / `get_inconsistent_topic_status` | 实测 200ms 级触发，适合做健康检查 |

前提架构：MCP Server 持有**常驻 DomainParticipant**（试封装已按"Python MCP Server + 常驻 topic_agent 进程 + 行协议"跑通，见 `experiment/zrdds_topic_api_demo/README.md`）；与域参与者模块的常驻方案需在整合时统一。
