# Topic（主题）模块接口测试报告

> 报告日期：2026-08-31（覆盖 2026-08-30 至 08-31 共三轮测试与两次全量复核）
> 结构：第 1 章总览（环境、方法、可信度、统计）；第 2 章逐接口测试明细（后续工作的直接依据）；第 3 章总结（结论汇总、文档不符项、风险点、遗留项）
> 配套：接口条目速查见 [Topic模块接口梳理.md](Topic模块接口梳理.md)

## 0. 关键注意事项（先读这里）

全部测试的结论浓缩为一句话：**底层"宽进严出"——名字什么都收、失败不给原因；生命周期"强约束"——顺序错一步就 PRECONDITION_NOT_MET；发现是"最终一致"——别假设立即可见。MCP 层的价值就是把这三件事挡在模型看不见的地方。**

按重要程度，后续工作需要额外注意：

**必须由 MCP 层兜底（底层不会帮你）**

1. **主题名校验是我们的责任**：底层零校验，超长名/空串/空格/换行/通配符/中文全能建且全域传播。写路径白名单 + 读路径 JSON 转义（试封装已实现）。→ 2.2、R1
2. **创建失败只返回 NULL 无错误码**：可读的失败原因靠调用前预校验（重名探测、类型记账）。→ 2.2
3. **CFT 运行时改参数不校验"参数过多"**（创建时反而严格），个数校验自己做。→ 2.9、R4

**语义上容易踩的坑**

4. **`list_topics` 是最终一致视图**：本地刚建的主题约 100ms 后才可见，create 后立即 list 可能缺项——agent 合并本地登记表或文档注明。→ 2.10、R2
5. **`find_topic` 成功引用 +1**，必须配对多删一次，否则主题永远删不掉。→ 2.5
6. **history/durability 创建后不可改**（deadline 可改）——要暴露就必须作为 create_topic 的参数。→ 2.7
7. **删除顺序链**：Writer/Reader → CFT → Topic → `delete_contained_entities` → `delete_participant`，跳步即 PRECONDITION_NOT_MET。→ 2.4、2.9
8. **`unregister_type` 两类失败返回码相同**，需自维护已注册类型表区分。→ 2.1

**依赖管理**

9. **`list_topics` 建立在"头文件称未实现、实测已实现"的发现接口上**：可用但按未文档化行为管理——单点收敛、启动自检降级、**升级 ZRDDS 后必须重跑两个回归程序**。→ 2.10、3.4
10. **头文件注释与官方文档均不可全信**（4 处不符已确认），其他模块照搬本报告方法：官方 cppdoc 核对全集、实测定可用性。→ 3.2、3.6
11. **禁用清单**：`lookup_named_topics`/`lookup_topic_by_name`/`create_topic_from_xml_string`（库无实现）、`ignore_topic`/MultiTopic（桩）、`register_type(TypePlugin)`（内部接口）。→ 2.11、2.12

**遗留待验证（整合阶段）**

12. 远端进程**崩溃**时发现条目等租约到期才清，可能短暂僵尸（优雅退出实测 0-100ms 清除正常）。→ R3
13. CFT 过滤对数据流的实际作用，待订阅者模块联测。→ 3.5

## 1. 总览

### 1.1 目的与范围

对 Topic 模块的全部可达接口做参数与返回值实测：每个接口覆盖正常路径、失败路径、参数变体与交互约束，把"文档怎么说"与"实际怎么跑"逐一对齐，为 MCP 封装提供可靠依据。范围为官方 API 文档 CppTopic 分组（Topic、TopicDescription、ContentFilteredTopic、MultiTopic、TypeSupport）+ DomainParticipant 的全部 Topic 相关方法（17 个）+ Topic 继承的 Entity 方法。

### 1.2 测试载体

| 载体 | 内容 | 结果 |
|---|---|---|
| `native/topic_api_demo.cpp`（主回归） | 逐接口正常/失败/变体路径，CASE 00-29 | **68 PASS / 0 FAIL / 38 INFO** |
| `native/topic_edge_probe.cpp`（边界探测） | 名字边界、批量、churn、非法 QoS/表达式、发现时效性，CASE E01-E11 | **8 PASS / 0 FAIL / 17 INFO** |
| `test_topic_mcp.py`（MCP 端到端） | 4 个 MCP 工具 + 跨独立进程发现验证 | 全部断言通过，exit=0 |

完整输出存档：`experiment/zrdds_topic_api_demo/last_run_cases.txt`、`last_edge_cases.txt`。

### 1.3 环境与复核记录

| 项 | 值 |
|---|---|
| ZRDDS | 2.5.0（运行时自报 `2.5.0-rfa1d4a8 for SEU-26`，2026-08-22 构建，源自 `2.2.7-Developing` 分支，见 `version.md`） |
| 构建 | Visual Studio 2022 (v143)，x64 Debug，链接 `ZRDDSCppzd_VS2015.lib` |
| 编译宏 | 仅 `_ZRDDSCPPINTERFACE`（与厂商示例工程一致），其余取 `ZROSDefine.h` 默认 |
| 拓扑 | 单进程、Domain 80；主参与者跑主流程，第二参与者制造类型冲突与跨参与者场景；MCP 端到端另验证跨独立进程 |
| 复核 | 三个载体各完整运行 ≥2 次：主回归两次逐行一致（仅阻塞时长毫秒级抖动，如 2005↔2007ms、802↔808ms）；边界探测两次 SUMMARY 一致；MCP 端到端两次 exit=0 |

### 1.4 结果可信度（要点）

1. **配置与厂商一致**：编译宏与厂商示例工程（`examples/cpp/ide/FindTopic/*.vcxproj:105`）逐项相同；特性宏全部来自 SDK 公共头默认值（`_ZRXMLQOSINTERFACE` 开、`_ZRXMLENTITYINTERFACE` 关，`ZROSDefine.h:54-55`）。
2. **与库二进制互证**：dumpbin 确认库的编译配置与头文件默认视图逐块一致（QoS-profile 虚函数在库中、entity-XML 函数不在）——纯虚接口按虚表槽位调用，全部测试行为正确即虚表对齐的直接证据。
3. **桩与实现可区分**：`get_discovered_topics` 返回含远端参与者/独立进程主题的真实数据（桩做不到）；对照组 `ignore_topic` 实测确为 UNSUPPORTED 桩，方法能正确识别两类。

### 1.5 完整性核对（确认无遗漏）

以官方 API 文档 `doc/cppdoc/html` 为基准机械对照三个机器可读清单（`group___cpp_topic.js`、DomainParticipant 与 Topic 的 `*-members.html`），官方清单与测试覆盖一一对应。官方文档的全量性已论证：DomainParticipant 头文件 64 个虚函数 vs 官方 53 个成员，差集 100% 可解释（11 个在关闭的 `_ZRXMLENTITYINTERFACE` 块、1 个为文档生成配置漂移的 `get_discovered_topic_data`、2 个为无注释内部接口、反向 4 个为继承成员）；官方文档连未实现接口都收录，非"精选"。

### 1.6 复现

```powershell
cd experiment\zrdds_topic_api_demo
.\build.ps1                                    # 构建三个可执行文件
.\run.ps1                                      # 主回归，预期 SUMMARY pass=68 fail=0 info=38
# 边界探测（工作目录须为 ZRDDS-2.5.0）：
#   .\native\build\dds_topic_edge_probe.exe    # 预期 SUMMARY pass=8 fail=0 info=17
..\zrdds_mcp_publish_demo\.venv\Scripts\python.exe .\test_topic_mcp.py   # MCP 端到端
```

## 2. 逐接口测试明细

各表列：场景 → 预期 → 实际 → CASE。⚠ 标注与 SDK 文档不符处（汇总见 3.2）。

### 2.1 类型注册（TypeSupport::register_type / get_type_name / unregister_type）

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| `register_type(dp, NULL)`（默认名） | OK | OK(0)，默认名 `"ShapeType"` / 内置 String 为 `"DDS_String"` | 00a/00b/05c |
| `register_type(dp, "CustomShape")`（同一类型第二个注册名） | OK | OK(0)；用该名建题成功且 `get_type_name()=="CustomShape"` | 21a/21b |
| 同名重复注册（自定义名/默认名各一次） | — | **均 OK(0)，幂等** | 21c/21d |
| `unregister_type`：类型仍被 Topic 引用 | 失败 | PRECONDITION_NOT_MET(4) | 20a |
| `unregister_type`：名字从未注册 | 失败 | PRECONDITION_NOT_MET(4)（注意：非 BAD_PARAMETER） | 20b |
| `unregister_type`：无引用 | OK | OK(0)；此后该名建题 NULL；可重新注册；注销自定义名不影响默认名 | 20c-20f/21f |

结论：注册幂等、多注册名可用；"未注册名"与"仍被引用"两类失败**返回码相同**，MCP 层需自维护已注册类型表才能区分。

### 2.2 create_topic / create_topic_w_type_support

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| 正常创建（TOPIC_QOS_DEFAULT） | 非 NULL | 非 NULL；`get_name`/`get_type_name`/`get_participant` 与入参一致 | 01a-01d |
| 同名重复创建 | NULL | NULL（日志 `repetitive topic name`） | 02 |
| 类型未注册 | NULL | NULL（日志 `unregistered typename`） | 03 |
| `topic_name=NULL` / `type_name=NULL` / `ts=NULL` | NULL | 均 NULL | 04/22a/22b |
| `create_topic_w_type_support`（自动注册） | 非 NULL | 非 NULL；对内置 StringTypeSupport 同样成功 | 05a/05b |
| 名字长度 63~**1000** 字符 | — | **全部创建成功**（含超出 RTPS 惯例 256 的） | E01 |
| 空串、空格、换行、`*`、`/`、UTF-8 中文名 | — | **全部创建成功且原样往返**；300 字符名与含空格名经发现协议**原样传播**到另一参与者 | E02/E11 |
| 非法 QoS：depth=0 / depth=-3 / depth=5>max_samples_per_instance=1 | 拒绝 | 均 NULL（前两者 `invalid QoS`，后者 `inconsistent QoS`） | E05a-E05c |

结论：失败一律 NULL 无错误码，原因只在日志；QoS 数值有校验，但**主题名完全零校验**（风险 R1）——名字合法性是 MCP 层的责任。

### 2.3 create_topic_with_qos_profile 与 QoS 仓库

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| `factory->add_qos_library(内联 topic_qos XML)` | OK | OK(0)，无需 XML 文件 | 19a |
| 按存在的 profile 建题 | 非 NULL | 非 NULL；`get_qos` 回读 reliability=RELIABLE(2)、history.depth=8，**profile 真正生效** | 19b/19c |
| 不存在的 library | NULL | NULL | 19f |
| `qos_name=NULL`（转 `"default"`）但 profile 中无该名 | — | **NULL（拒绝，不会静默回退到出厂默认）** | 19i |
| `Topic::set_qos_with_profile`（已使能、同 profile） | — | OK(0)（值未变不触发 IMMUTABLE） | 19d |
| `set_default_topic_qos_with_profile` | OK | OK(0)，默认 QoS 回读为 profile 值 | 19g/19h |

结论：QoS-profile 系列**默认可用且生效**（`_ZRXMLQOSINTERFACE` 默认开、库有实现）——注意与不可用的 entity-XML 系列（2.12）区分。

### 2.4 delete_topic 与生命周期约束

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| 主题上还有 DataWriter | PRECONDITION_NOT_MET | PRECONDITION_NOT_MET(4)（日志 `1 entity still related`）；删 Writer 后 OK | 14a-14c |
| 主题上还有 CFT | PRECONDITION_NOT_MET | PRECONDITION_NOT_MET(4) | 11h |
| `delete_topic(NULL)` | 安全报错 | BAD_PARAMETER(3)，不崩溃 | 13 |
| **删除另一参与者创建的主题** | PRECONDITION_NOT_MET（头文件承诺） | PRECONDITION_NOT_MET(4)，**承诺兑现** | 15f |
| `delete_contained_entities()` 级联清理 | OK | OK(0) | 17a |
| `delete_participant` 在子实体未删时 | 失败 | PRECONDITION_NOT_MET(4)；先 `delete_contained_entities` 再删则 OK | E08a/E08b |

### 2.5 find_topic / lookup_topicdescription

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| `find_topic`（已存在，1s） | 立即返回同对象 | 同一指针，0ms | 12a |
| 引用计数：删两次 / find×2 后删三次 | 全 OK | 均 OK，之后 lookup 为 NULL——引用语义在多重引用下成立 | 12b-12d/E07 |
| `find_topic`（不存在，2s） | 阻塞后 NULL | NULL，2005-2007ms（超时精确） | 12e |
| **`find_topic` 阻塞中被另一线程创建唤醒**（官方 FindTopic 示例场景） | ~800ms 返回 | 非 NULL，802-808ms，**唤醒精确**；配对双删 OK | 24a/24b |
| `lookup_topicdescription`（存在/不存在/CFT/NULL） | — | 同对象 / NULL / 能找到 CFT / **NULL 入参安全返回 NULL** | 10a/10b/11g/29 |

结论：`wait_topic` 类 MCP 工具可依赖 `find_topic` 的阻塞+唤醒语义，但封装内部必须配对补删。

### 2.6 默认 TopicQos

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| 出厂默认值 | — | reliability=BEST_EFFORT(1)、durability=VOLATILE(0)、history=KEEP_LAST(0) depth=1、deadline=∞ | 06b |
| `set_default_topic_qos`（deadline=5s）后建题 | 新题继承 | `get_qos` 回读 deadline=5s | 06c/06d |
| 恢复默认（传 TOPIC_QOS_DEFAULT） | OK | OK(0) | 06e |

### 2.7 Topic::get_qos / set_qos（QoS 可变性）

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| `get_qos` | OK | OK(0) | 07a |
| 使能后改 deadline | — | **OK(0)（可变）** | 07b |
| 使能后改 history.depth / durability.kind | — | IMMUTABLE_POLICY(7)（日志 `unchangeable`） | 07c/07d |
| **`set_qos(TOPIC_QOS_DEFAULT)` 特殊值** | — | OK(0)；可变项被重置（deadline 5s→∞），不可变项与默认相同故不冲突 | 25 |

结论：history/durability 必须创建时定——直接决定 MCP `create_topic` 工具的参数面。

### 2.8 监听器与主题不一致检测

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| `set_listener` / `get_listener` / NULL 清除 | 覆盖式 | 均符合 | 08a-08c |
| 无冲突时读状态 | total=0 | OK(0)，total_count=0 | 09 |
| 两参与者同名主题（ShapeType vs DDS_String），一写一读，mask=INCONSISTENT | 回调触发 | **双方回调约 200ms 内触发**，双方 total_count=1 | 15a |
| **同场景但 mask=STATUS_MASK_NONE** | — | **回调 0 次、状态计数照常 +1**——mask 只抑制通知不影响记录 | 15d |
| 状态读取语义 | change 读后清零 | 第二次读 total=1、change=0 | 15b |
| `get_status_changes` 在读取状态之后 | — | 返回 0（读取已消费变化；不能依赖它作为轮询信号） | 15e |

结论：MCP 诊断可用"轮询 `get_inconsistent_topic_status`"或"listener 回调"两种方式；mask 语义已证实。

### 2.9 ContentFilteredTopic

| 场景 | 预期 | 实际 | CASE |
|---|---|---|---|
| 创建（`x > %0`，`["10"]`） | 非 NULL | 非 NULL | 11a |
| `get_filter_expression` / `get_related_topic` / `get_expression_parameters` | 与入参一致 | 一致 | 11b-11d |
| `set_expression_parameters(["20"])` | OK | OK(0)，回读生效 | 11e |
| ⚠ 运行时传 2 个参数（表达式只要 1 个） | BAD_PARAMETER（按头文件） | **OK(0)，多余参数被存储** | 11f |
| 运行时传 0 个参数（不足） | BAD_PARAMETER | BAD_PARAMETER(3) | 11f2 |
| 创建时表达式语法错（`"x >"`）/ 未知字段 / 占位符超界（`%5` 给 1 参） | — | **全部 NULL（创建时严格校验，含字段名）** | E06a-E06c |
| CFT 名撞已存在普通主题名 | NULL | NULL（共命名空间证实） | E06d |
| **CFT 上建 DataReader 后删 CFT** | PRECONDITION_NOT_MET | PRECONDITION_NOT_MET(4)；删 Reader → 删 CFT → 删基础题依次 OK | 27a-27e |
| 基础题在 CFT 存活时删除 | PRECONDITION_NOT_MET | PRECONDITION_NOT_MET(4) | 11h |
| `delete_contentfilteredtopic`（无挂载） | OK | OK(0) | 11i |

结论：创建时校验严格可依赖；**运行时改参数只校验不足不校验过多**（⚠ 与 ContentFilteredTopic.h:76 部分不符）——仅"改参数"路径需 MCP 补校验。删除顺序链 Reader→CFT→基础题已完整证实。

### 2.10 发现接口（get_discovered_topics / get_discovered_topic_data）

| 场景 | 头文件说法 | 实际 | CASE |
|---|---|---|---|
| ⚠ `get_discovered_topics`（对端参与者存活） | "总是 UNSUPPORTED，未实现"（DomainParticipant.h:1120/1122） | **OK(0)，真实句柄列表**（含本参与者与远端主题） | 16a |
| ⚠ `get_discovered_topic_data`（逐句柄） | "总是 UNSUPPORTED，未实现"（:1136/1138） | **OK(0)**，取回全部 `topic_name`/`type_name`，含远端 `TOPIC_DEMO_CONFLICT / DDS_String` | 16b |
| `get_discovered_topic_data(HANDLE_NIL)` | — | BAD_PARAMETER(3) | 16e |
| 跨独立进程 | — | 独立进程建的 `MCP_DEMO_SHAPE` 约 1-2s 内被 MCP `list_topics` 枚举到 | test_topic_mcp.py |
| **本地新建主题在自己发现列表中的出现时机** | — | **约 100ms 后**（创建后立即查询可能缺项：批量建 200 后即查两轮得 45/0 句柄，证实异步快照） | E10/E03 |
| 远端新主题出现 / 远端优雅删除主题 / 远端参与者优雅退出 | — | 107ms 出现 / 0-103ms 消失 / ≈0ms 消失（无僵尸条目） | E09a-E09c |
| **CFT 是否进入发现列表** | — | **不出现**（CFT 是本地概念）——`list_topics` 只含真正的 Topic | 28 |

结论：两接口已实现且可支撑 `list_topics`（⚠ 头文件注释错误，见 3.2 问题 1/2）；但为**最终一致视图**（风险 R2）。`TopicBuiltinTopicData` 需 `calloc` 构造（栈上 `{}` 编译报 C2512）。

### 2.11 标注"未实现"的接口验证（对照组）

| 接口 | 头文件说法 | 实际 | CASE |
|---|---|---|---|
| `ignore_topic`（真实发现句柄） | "ZRDDS当前未实现"（DomainParticipant.h:858） | UNSUPPORTED(2)，**属实** | 16d |
| `create_multitopic` | 恒 NULL（:1088/1090） | NULL，属实 | 16c |
| `delete_multitopic(NULL)` | 恒 ERROR（:1106/1108） | ERROR(1)，属实 | 16f |

### 2.12 不可用接口验证（`_ZRXMLENTITYINTERFACE` 系列）

| 接口 | 验证方式 | 结果 | CASE |
|---|---|---|---|
| `lookup_topic_by_name` / `lookup_named_topics` | 直接编译调用 | C2039 编译错误（默认宏不可见）；库中无实现符号（字节级 + dumpbin 双查 .lib/.dll） | 10c |
| `Entity::to_xml` / `Entity::get_factory` | 直接编译调用 | 同上 C2039 | 18e/18g |
| `create_topic_from_xml_string` 等其余 | 符号搜索 | 库中无符号 | — |

结论：编译不可见 + 库无实现 + 强开宏会虚表错位，三重证据确认本发行包不可用（见 3.2 问题 4）。

### 2.13 Entity 继承方法与常量

| 场景 | 实际 | CASE |
|---|---|---|
| `get_statuscondition()` | 非 NULL | 18a |
| `get_status_changes()` | 空闲时 0；读取状态后亦 0（见 2.8） | 18b/15e |
| `enable()`（已使能） | OK(0)，幂等 | 18c |
| `get_instance_handle()` | 正常返回 | 18d |
| `BUILTIN_*_TOPIC_NAME` 常量 | 值即其宏名字符串 | 18f |

### 2.14 批量与稳定性（横切）

| 场景 | 实际 | CASE |
|---|---|---|
| 批量创建 200 个主题 → 全部删除 | 200 建（6-8ms）、200 删全 OK | E03 |
| 同名建删循环 200 次 | 200 轮全 OK（9-10ms），无退化无泄漏迹象 | E04 |

## 3. 总结

### 3.1 本轮补测新增的行为结论（对 MCP 设计有直接意义）

1. `register_type` **幂等**且支持同一类型多注册名；`unregister_type` 两类失败返回码相同（2.1）；
2. `find_topic` 的**阻塞-唤醒**语义精确可靠（802ms，2.5）；
3. listener **mask 只抑制回调、不影响状态计数**；`get_status_changes` 读取后清零不能作轮询信号（2.8）；
4. `set_qos(TOPIC_QOS_DEFAULT)` 可将可变项恢复默认（2.7）；
5. CFT 删除顺序链（Reader→CFT→基础题）完整证实；CFT **不进入发现列表**（2.9/2.10）；
6. `qos_name=NULL` 找不到 default 时**拒绝而非静默回退**（2.3）；
7. 跨参与者 `delete_topic` 返回 PRECONDITION_NOT_MET，头文件承诺兑现（2.4）；
8. `lookup_topicdescription(NULL)` 安全（2.5）。

### 3.2 与 SDK 文档不符项（4 处，均已排除测试方配置问题）

| # | 问题 | 文档出处 | 实测证据 |
|---|---|---|---|
| 1 | `get_discovered_topics` 注释称未实现，实际已实现 | DomainParticipant.h:1120/1122 | CASE 16a：OK(0) + 真实句柄 |
| 2 | `get_discovered_topic_data` 注释称未实现且官方 API 文档漏列，实际已实现 | DomainParticipant.h:1136/1138 | CASE 16b/16e + 跨进程验证 |
| 3 | CFT `set_expression_parameters` 对参数过多不校验（头文件称个数不匹配即报错） | ContentFilteredTopic.h:76 | CASE 11f（过多 OK）vs 11f2（不足报错） |
| 4 | `_ZRXMLENTITYINTERFACE` 系列 8 个接口头文件正常展示但发行包不可用、无提示 | DomainParticipant.h:81/97/113/130/178/232、Entity.h:94/108 | C2039 + 库无符号 + 官方文档不收录 |

根因：头文件 Doxygen 注释（2018 年版权）显著滞后于库实现（2026-08 构建）；官方 HTML 文档按生成时配置输出，与发行头文件存在一处配置漂移（问题 2）。`ignore_topic`、MultiTopic 的"未实现"标注经实测**属实**（2.11，对照组）。

### 3.3 风险点（对 MCP 设计的直接影响）

| # | 风险 | 依据 | 应对 |
|---|---|---|---|
| R1 | 主题名底层零校验：任意长度（实测 1000 字符）、空串、空格、换行、通配符均可创建并经发现协议原样传播 | E01/E02/E11 | 写路径 MCP 白名单校验（已实现）；读路径 JSON 转义（已实现）；>256 字符名的互操作隐患记录在案 |
| R2 | `get_discovered_topics` 为最终一致视图：本地新建主题约 100ms 后才可见，create 后立即 list 可能缺项 | E10/E03/E09a | `list_topics` 文档注明语义，或 agent 合并本地登记表 |
| R3 | 远端进程**崩溃**（非优雅退出）时发现条目需等 liveliness 租约到期才清除，可能短暂出现僵尸条目 | 推论（优雅路径 E09b/c 实测及时；崩溃路径未实测） | 列为已知未测项，整合阶段跨进程强杀实验 |
| R4 | 运行时 `set_expression_parameters` 校验宽松与创建时严格校验形成反差，易误判"底层会校验" | E05/E06 vs 11f | 仅"改参数"路径需 MCP 补校验 |
| R5 | `delete_participant` 不清子实体直接失败 | E08 | agent 退出顺序：先 `delete_contained_entities`（现实现正确） |

### 3.4 差异项取舍（与接口整理文档一致）

- `get_discovered_topics`/`get_discovered_topic_data`：**保留使用**，按"未文档化行为"管理（适配层单点收敛、启动自检降级、升级重跑回归、有渠道时向厂商确认）；
- `_ZRXMLENTITYINTERFACE` 系列：代码不留依赖，文档保留记录防踩坑；
- CFT 宽松校验：接口照用，封装层补参数个数校验；
- `ignore_topic`、MultiTopic、无注释内部 `register_type(TypePlugin)`：不纳入工具面。

### 3.5 未覆盖项及原因

1. `find_topic(NULL, timeout)`——空指针行为未定义、可能崩溃，为保证测试程序完整跑完未测（`delete_topic(NULL)`、`lookup_topicdescription(NULL)` 已证实安全）；
2. CFT 过滤对实际数据流的作用——需 DataReader 收数验证，归订阅者模块联测；
3. `create_datawriter/datareader_with_topic_and_qos_profile`——主体是读写者实体，归发布者/订阅者模块；
4. `topic_data` QoS 经内置主题的传播——需订阅端配合，留待整合阶段；
5. 远端进程崩溃后发现条目的清除时机（R3）——需跨进程强杀实验，留待整合阶段。

### 3.6 对下一步工作的输入

1. MCP `create_topic` 参数面：reliability/history/durability 创建时定，deadline 可后改；失败原因靠预校验产出（底层只给 NULL）；主题名校验是 MCP 层的责任（R1）。
2. MCP `list_topics` 用发现接口实现（已试封装跑通），带降级自检；注明最终一致语义或合并本地登记（R2）；结果天然不含 CFT。
3. `unregister_type` 两类失败返回码相同，MCP 层自维护已注册类型表；同一 IDL 类型可多名注册，未来"类型别名"特性可行。
4. `wait_topic` 工具可靠（阻塞-唤醒语义已证），内部配对补删。
5. 主题不一致检测：轮询 `get_inconsistent_topic_status`（total 累计）或 listener 回调均可；勿依赖 `get_status_changes`。
6. 方法论（供其他模块复用）：接口全集以 `doc/cppdoc` 的 `class_*-members.html` 为基准核对而非只读头文件；"能不能用"以实测为准；主回归 + 边界探测两个程序即升级回归用例。
