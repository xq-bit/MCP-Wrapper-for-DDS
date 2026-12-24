"""命令行与 Web 对话入口共享的工具选择和固定结果展示逻辑。

职责：
- 提供精简、统一的工具选择提示词；
- 限制发送给小模型的历史长度；
- 保存有限条真实工具事实，避免实体 ID 随历史裁剪丢失；
- 严格识别被模型误放进正文的工具调用 JSON；
- 把 MCP 结构化结果确定性地转换为中文，不再调用模型润色。

本模块不连接模型 API、MCP 或 DDSService，也不执行任何工具。
"""

from __future__ import annotations

import json
from typing import Any


SYSTEM_PROMPT = (
    "你是 DDS MCP 工具选择器。工具的名称、描述和参数 Schema 是唯一依据。\n"
    "只处理最后一条用户消息；更早的内容仅用于解析指代，不能当作待执行命令。\n"
    "选择工具时必须同时匹配用户要求的动作和目标对象。创建、删除、查询、发布、"
    "接收互不替代；不同 DDS 实体的编号也不能混用。\n"
    "只有当工具的全部必填参数都能从当前消息或已确认事实中唯一确定时才能调用。"
    "不得先调用其他工具补参数；参数缺失、对象不唯一或多个动作存在依赖时，"
    "不调用工具，直接用自然语言向用户询问或确认。\n"
    "查询或改变 DDS 实时状态时调用一个最匹配的工具；普通知识问答直接回答。"
    "每轮最多调用一个工具，不重试，并使用原生 tool_calls 返回。"
)

# 上一条用户请求仅用于解析“它、下面呢”等省略表达，不能继续保持 user 角色，
# 否则模型可能在新一轮误执行上一条命令。
REFERENCE_USER_MESSAGES = 1
TOOL_FACT_LIMIT = 6
TOOL_FACT_CHAR_LIMIT = 500

REFERENCE_FACT_TOOLS = {
    "prepare_idl_for_dll",
    "prepare_uploaded_idl",
    "load_type_adapter",
    "register_type_adapter",
    "create_domain_participant",
    "create_topic",
    "create_publisher",
    "create_subscriber",
    "create_datawriter",
    "create_datareader",
}


def model_tools(mcp_tools: list[Any]) -> list[dict[str, Any]]:
    """把 MCP 工具描述转换为 Chat Completions ``tools`` 所需的结构。

    MCP 与 OpenAI 兼容接口的工具描述只有外层字段不同，参数 JSON Schema
    可以直接复用。本函数只转换元数据，不会调用工具或访问 DDSService。
    """
    return [
        {
            "type": "function",
            "function": {
                "name": tool.name,
                "description": tool.description or "",
                "parameters": tool.inputSchema,
            },
        }
        for tool in mcp_tools
    ]


def tool_result_text(result: Any) -> str:
    """合并 MCP ``CallToolResult`` 的内容块，供解析和页面显示使用。"""
    parts: list[str] = []
    for item in result.content:
        value = getattr(item, "text", None)
        parts.append(value if value is not None else str(item))
    return "\n".join(parts)


# 工具名仍保留在 Tool Trace 中；这里仅提供面向普通用户的固定中文名称。
TOOL_DISPLAY_NAMES = {
    "list_dds_domains": "DDS 域查询",
    "create_domain_participant": "域参与者创建",
    "list_domain_participants": "域参与者查询",
    "get_domain_participant": "域参与者详情查询",
    "get_domain_participant_entities": "域参与者实体查询",
    "delete_domain_participant": "域参与者删除",
    "create_topic": "Topic 创建",
    "list_topics": "Topic 查询",
    "list_discovered_topics": "网络主题发现",
    "list_discovered_participants": "外部参与者发现",
    "set_reader_streaming": "持续接收设置",
    "get_topic_info": "Topic 详情查询",
    "set_topic_qos": "Topic QoS 修改",
    "delete_topic": "Topic 删除",
    "load_type_adapter": "TypeAdapter 加载",
    "get_type_adapter_status": "TypeAdapter 状态查询",
    "unload_type_adapter": "TypeAdapter 卸载",
    "register_type_adapter": "类型注册",
    "prepare_idl_for_dll": "TypeAdapter 生成",
    "prepare_uploaded_idl": "TypeAdapter 生成",
    "create_publisher": "Publisher 创建",
    "list_datawriters": "DataWriter 查询",
    "get_publisher_qos": "Publisher QoS 查询",
    "set_publisher_qos": "Publisher QoS 修改",
    "get_datawriter_qos": "DataWriter QoS 查询",
    "set_datawriter_qos": "DataWriter QoS 修改",
    "get_datawriter_status": "DataWriter 状态查询",
    "delete_publisher": "Publisher 删除",
    "create_datawriter": "DataWriter 创建",
    "delete_datawriter": "DataWriter 删除",
    "publish_data": "数据发布",
    "create_subscriber": "Subscriber 创建",
    "list_datareaders": "DataReader 查询",
    "get_subscriber_qos": "Subscriber QoS 查询",
    "set_subscriber_qos": "Subscriber QoS 修改",
    "get_datareader_qos": "DataReader QoS 查询",
    "set_datareader_qos": "DataReader QoS 修改",
    "get_datareader_status": "DataReader 状态查询",
    "delete_subscriber": "Subscriber 删除",
    "create_datareader": "DataReader 创建",
    "delete_datareader": "DataReader 删除",
    "take_data": "数据接收",
    "get_task_status": "任务状态查询",
    "wait_task": "任务等待",
    "cancel_task": "任务取消",
    "list_tasks": "任务查询",
    "get_resource_metrics": "资源监控查询",
    "get_sensor_status": "传感器状态查询",
    "add_numbers": "加法计算",
}

QUERY_TOOLS = {
    "list_dds_domains",
    "list_domain_participants",
    "get_domain_participant",
    "get_domain_participant_entities",
    "list_topics",
    "get_topic_info",
    "list_datawriters",
    "list_datareaders",
    "get_publisher_qos",
    "get_datawriter_qos",
    "get_datawriter_status",
    "get_subscriber_qos",
    "get_datareader_qos",
    "get_datareader_status",
    "get_type_adapter_status",
    "get_task_status",
    "list_tasks",
    "get_resource_metrics",
    "get_sensor_status",
}

IMPORTANT_RESULT_KEYS = (
    "domain_id",
    "participant_id",
    "topic_id",
    "topic_name",
    "type_name",
    "publisher_id",
    "subscriber_id",
    "writer_id",
    "reader_id",
    "task_id",
    "dll_path",
    "artifact_dir",
    "status",
)

FIELD_LABELS = {
    "domain_id": "域编号",
    "participant_id": "参与者编号",
    "participant_ids": "参与者编号",
    "participant_count": "参与者数量",
    "topic_id": "主题编号",
    "topic_name": "主题名称",
    "topic_count": "主题数量",
    "type_name": "数据类型",
    "registered_types": "已注册的数据类型",
    "registered_type_count": "已注册类型数量",
    "publisher_id": "发布者编号",
    "publisher_count": "发布者数量",
    "subscriber_id": "订阅者编号",
    "subscriber_count": "订阅者数量",
    "writer_id": "数据写入器编号",
    "writer_count": "数据写入器数量",
    "reader_id": "数据读取器编号",
    "reader_count": "数据读取器数量",
    "task_id": "任务编号",
    "task_operation": "任务操作",
    "progress": "完成进度",
    "duration_ms": "执行耗时",
    "registered_participant_count": "已注册参与者数量",
    "registered_participants": "已注册参与者",
    "dll_path": "动态库路径",
    "artifact_dir": "产物目录",
    "qos": "QoS 配置",
    "reliability": "可靠性",
    "durability": "持久性",
    "history": "历史缓存",
    "resource_limits": "资源限制",
    "deadline": "截止时间",
    "liveliness": "存活性",
    "lifespan": "样本有效期",
    "partition": "逻辑分区",
    "time_based_filter": "按时间过滤",
    "publish_mode": "发布模式",
    "kind": "类型",
    "depth": "缓存深度",
    "max_blocking_time": "最大阻塞时间",
    "max_samples": "最大样本数",
    "max_instances": "最大实例数",
    "max_samples_per_instance": "每实例最大样本数",
    "initial_samples": "初始样本池大小",
    "period": "周期",
    "lease_duration": "租约时间",
    "duration": "持续时间",
    "minimum_separation": "最小间隔",
    "names": "分区名称",
    "sec": "秒",
    "nanosec": "纳秒",
    "publication_matched": "发布匹配状态",
    "subscription_matched": "订阅匹配状态",
    "offered_incompatible_qos": "发布端 QoS 不兼容状态",
    "requested_incompatible_qos": "订阅端 QoS 不兼容状态",
    "offered_deadline_missed": "发布端 Deadline 违约状态",
    "requested_deadline_missed": "订阅端 Deadline 违约状态",
    "liveliness_lost": "发布端存活性丢失状态",
    "liveliness_changed": "订阅端存活性变化状态",
    "sample_rejected": "样本拒绝状态",
    "sample_lost": "样本丢失状态",
    "last_reason": "最近拒绝原因编号",
    "last_reason_name": "最近拒绝原因",
    "total_count": "累计次数",
    "total_count_change": "本次变化次数",
    "current_count": "当前匹配数",
    "current_count_change": "当前匹配变化数",
    "last_policy_id": "最近不兼容策略编号",
    "last_policy_name": "最近不兼容策略",
    "alive_count": "存活写入器数",
    "not_alive_count": "非存活写入器数",
    "alive_count_change": "存活数变化",
    "not_alive_count_change": "非存活数变化",
    "scope": "范围",
    "state": "状态",
    "status": "状态",
}

VALUE_LABELS = {
    "enabled": "已启用",
    "deleted": "已删除",
    "local": "本地",
    "remote": "远端",
    "queued": "排队中",
    "running": "执行中",
    "succeeded": "已完成",
    "failed": "失败",
    "cancelled": "已取消",
}


def json_object(value: str) -> dict[str, Any] | None:
    """解析 JSON 对象；数组、标量和无效 JSON 均返回 None。"""
    try:
        result = json.loads(value)
    except (TypeError, json.JSONDecodeError):
        return None
    return result if isinstance(result, dict) else None


def text_tool_call(
    content: Any, allowed_names: set[str]
) -> tuple[str, dict[str, Any]] | None:
    """严格识别小模型偶尔输出到正文中的完整工具调用 JSON。

    仅接受整个正文恰好为 name/arguments 对象、工具名来自 MCP 动态工具
    列表且没有额外字段的情况，避免把普通聊天内容误当成操作指令。
    """
    if not isinstance(content, str):
        return None
    try:
        value = json.loads(content.strip())
    except (TypeError, json.JSONDecodeError):
        return None
    if not isinstance(value, dict) or set(value) != {"name", "arguments"}:
        return None
    name = value.get("name")
    arguments = value.get("arguments")
    if not isinstance(name, str) or name not in allowed_names:
        return None
    if not isinstance(arguments, dict):
        return None
    return name, arguments


def compact_tool_fact(name: str, arguments: dict[str, Any], result_text: str) -> str:
    """把一次真实调用压缩成后续工具选择所需的短记录。"""
    payload: Any = json_object(result_text)
    if payload is None:
        payload = result_text
    result_json = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
    if len(result_json) > TOOL_FACT_CHAR_LIMIT:
        result_json = result_json[:TOOL_FACT_CHAR_LIMIT] + "…"
    args_json = json.dumps(arguments, ensure_ascii=False, separators=(",", ":"))
    return f"{name}({args_json}) -> {result_json}"


def should_remember_tool_fact(name: str, result_text: str) -> bool:
    """只允许成功的资源创建或类型关联结果进入后续指代上下文。"""
    if name not in REFERENCE_FACT_TOOLS:
        return False
    payload = json_object(result_text)
    if payload is None or payload.get("ok") is not True:
        return False
    return payload.get("status") not in {"failed", "cancelled"}


def selection_context(
    messages: list[dict[str, Any]], tool_facts: list[str]
) -> list[dict[str, Any]]:
    """构建工具选择上下文，并保证当前请求是唯一可执行的 user 消息。

    历史使用低优先级 assistant 角色，只保留最后一条请求的 user 角色。失败、
    查询、收发和删除结果不会进入 ``tool_facts``，避免旧状态覆盖当前指令。
    """
    user_messages = [
        message
        for message in messages
        if message.get("role") == "user" and isinstance(message.get("content"), str)
    ]
    context: list[dict[str, Any]] = [{"role": "system", "content": SYSTEM_PROMPT}]
    if tool_facts:
        context.append(
            {
                "role": "assistant",
                "content": "先前成功操作，仅供解析指代，不能代替当前调用：\n" + "\n".join(tool_facts),
            }
        )
    if len(user_messages) > 1:
        references = user_messages[-(REFERENCE_USER_MESSAGES + 1):-1]
        context.append(
            {
                "role": "assistant",
                "content": (
                    "上一条请求仅供解析指代，不能覆盖或替代当前请求：\n"
                    + "\n".join(str(item["content"]) for item in references)
                ),
            }
        )
    if user_messages:
        context.append(
            {
                "role": "user",
                "content": str(user_messages[-1]["content"]),
            }
        )
    return context


def _error_detail(payload: dict[str, Any]) -> str:
    """从不同模块的错误响应中选择最具体的一项。"""
    for key in ("error", "detail", "hint", "error_code"):
        value = payload.get(key)
        if value not in (None, ""):
            return str(value)
    return "工具没有提供具体错误信息"


def _important_details(payload: dict[str, Any]) -> str:
    """抽取常见实体 ID，避免成功回答重复展示整份 JSON。"""
    details = []
    sources = [payload]
    if isinstance(payload.get("result"), dict):
        sources.append(payload["result"])
    for source in sources:
        for key in IMPORTANT_RESULT_KEYS:
            value = source.get(key)
            detail = _field_phrase(key, value)
            if value not in (None, "", "succeeded") and detail not in details:
                details.append(detail)
    return "，".join(details)


def _result_body(payload: dict[str, Any]) -> dict[str, Any]:
    """统一读取有 result 包装和无包装两类 DDSService 成功响应。"""
    result = payload.get("result")
    return result if isinstance(result, dict) else payload


def _natural_value(value: Any) -> str:
    """把状态、布尔值和集合转换为适合句子展示的文本。"""
    if value is None:
        return "未知"
    if isinstance(value, bool):
        return "是" if value else "否"
    if isinstance(value, (dict, list)):
        if isinstance(value, list):
            return "、".join(str(item) for item in value) if value else "无"
        return "；".join(
            f"{FIELD_LABELS.get(str(key), key)}为{_natural_value(item)}"
            for key, item in value.items()
        )
    return VALUE_LABELS.get(str(value), str(value))


def _field_phrase(key: str, value: Any) -> str:
    """将一个协议字段转换为中文短语。"""
    label = FIELD_LABELS.get(key, f"字段“{key}”")
    shown = _natural_value(value)
    if key == "duration_ms":
        return f"{label}为 {shown} 毫秒"
    if key == "progress":
        return f"{label}为 {shown}%"
    return f"{label}为 {shown}"


def _sample_text(data: Any) -> str:
    """把任意 IDL 样本转成自然语言字段列表，不直接倾倒 JSON。"""
    if not isinstance(data, dict):
        return _natural_value(data)
    return "，".join(
        f"字段“{key}”的值为 {_natural_value(value)}"
        for key, value in data.items()
    )


def _readable_bytes(value: Any) -> str:
    """把监控字节数转换成适合对话展示的单位。"""
    if not isinstance(value, (int, float)):
        return "未知"
    size = float(value)
    for unit in ("B", "KB", "MB", "GB"):
        if size < 1024 or unit == "GB":
            return f"{size:.1f} {unit}"
        size /= 1024
    return f"{size:.1f} GB"


def _query_answer(name: str, label: str, payload: dict[str, Any]) -> str:
    """为查询工具生成可读的固定摘要；完整对象仍由 Tool Trace 展示。"""
    body = _result_body(payload)

    if name == "list_domain_participants":
        participants = body.get("participants", [])
        if not isinstance(participants, list) or not participants:
            return "当前没有本地域参与者。"
        lines = [f"当前共有 {len(participants)} 个本地域参与者："]
        for item in participants:
            if not isinstance(item, dict):
                continue
            lines.append(
                f"- 参与者 {item.get('participant_id')} 位于 {item.get('domain_id')} 号域，"
                f"当前{_natural_value(item.get('state'))}；拥有 "
                f"{item.get('topic_count', 0)} 个主题、"
                f"{item.get('publisher_count', 0)} 个发布者、"
                f"{item.get('subscriber_count', 0)} 个订阅者、"
                f"{item.get('writer_count', 0)} 个数据写入器和 "
                f"{item.get('reader_count', 0)} 个数据读取器，"
                f"已注册 {item.get('registered_type_count', 0)} 种数据类型。"
            )
        return "\n".join(lines)

    if name == "list_dds_domains":
        domains = body.get("domains", [])
        if not isinstance(domains, list) or not domains:
            return "当前没有由本地 Participant 记录形成的 DDS 域。"
        lines = [f"当前共有 {len(domains)} 个 DDS 域："]
        for item in domains:
            if not isinstance(item, dict):
                continue
            participant_ids = _natural_value(item.get("participant_ids", []))
            lines.append(
                f"- {item.get('domain_id')} 号域包含 "
                f"{item.get('participant_count', 0)} 个参与者"
                f"（编号：{participant_ids}）。"
            )
        return "\n".join(lines)

    if name == "list_topics":
        topics = body.get("topics", [])
        if not isinstance(topics, list) or not topics:
            participant_id = body.get("participant_id")
            suffix = f"参与者 {participant_id} 下" if participant_id else ""
            return f"当前{suffix}没有本地 Topic。"
        lines = [f"当前共有 {len(topics)} 个本地 Topic："]
        for item in topics:
            if not isinstance(item, dict):
                continue
            lines.append(
                f"- 主题 {item.get('topic_id')} 名称为“{item.get('topic_name')}”，"
                f"使用 {_natural_value(item.get('type_name'))} 数据类型，"
                f"范围为{_natural_value(item.get('scope', 'local'))}。"
            )
        return "\n".join(lines)

    if name == "list_datawriters":
        publisher_id = body.get("publisher_id")
        writers = body.get("writers", [])
        if not isinstance(writers, list) or not writers:
            return f"Publisher {publisher_id} 当前没有本地 DataWriter。"
        lines = [f"Publisher {publisher_id} 当前共有 {len(writers)} 个本地 DataWriter："]
        for item in writers:
            if not isinstance(item, dict):
                continue
            lines.append(
                f"- DataWriter {item.get('writer_id')} 使用 Topic {item.get('topic_id')}，"
                f"数据类型为 {_natural_value(item.get('type_name'))}。"
            )
        return "\n".join(lines)

    if name == "list_datareaders":
        subscriber_id = body.get("subscriber_id")
        readers = body.get("readers", [])
        if not isinstance(readers, list) or not readers:
            return f"Subscriber {subscriber_id} 当前没有本地 DataReader。"
        lines = [f"Subscriber {subscriber_id} 当前共有 {len(readers)} 个本地 DataReader："]
        for item in readers:
            if not isinstance(item, dict):
                continue
            lines.append(
                f"- DataReader {item.get('reader_id')} 使用 Topic {item.get('topic_id')}，"
                f"数据类型为 {_natural_value(item.get('type_name'))}。"
            )
        return "\n".join(lines)

    if name == "get_type_adapter_status":
        adapters = body.get("adapters", [])
        if not isinstance(adapters, list) or not adapters:
            return "当前没有加载 TypeAdapter。"
        lines = [f"当前已加载 {len(adapters)} 个 TypeAdapter："]
        for item in adapters:
            if not isinstance(item, dict):
                continue
            lines.append(
                f"- {_natural_value(item.get('type_name'))} 类型，"
                f"已注册到 {item.get('registered_participant_count', 0)} 个参与者。"
            )
        return "\n".join(lines)

    if name == "list_tasks":
        tasks = body.get("tasks", [])
        if not isinstance(tasks, list) or not tasks:
            return "当前没有保留的异步任务。"
        lines = [f"当前保留 {len(tasks)} 个异步任务："]
        for item in tasks:
            if not isinstance(item, dict):
                continue
            lines.append(
                f"- 任务 {item.get('task_id')} 正在执行“"
                f"{item.get('task_operation', '未知操作')}”，"
                f"当前{_natural_value(item.get('status'))}，"
                f"完成进度为 {item.get('progress', 0)}%，"
                f"已耗时 {item.get('duration_ms', 0)} 毫秒。"
            )
        return "\n".join(lines)

    # 单项详情查询的字段规模有限，按后端原始字段稳定展示，忽略协议包装字段。
    ignored = {"ok", "operation", "request_id", "status"}
    details = []
    for key, value in body.items():
        if key in ignored:
            continue
        details.append(_field_phrase(key, value))
    return f"{label}完成。" + ("；".join(details) + "。" if details else "没有更多数据。")


def fixed_tool_answer(name: str, result_text: str, *, is_error: bool = False) -> str:
    """将 MCP 结果转换成固定中文回答，全程不调用语言模型。"""
    label = TOOL_DISPLAY_NAMES.get(name, name)
    payload = json_object(result_text)
    if payload is None:
        action = "执行失败" if is_error else "返回结果"
        return f"{label}{action}：{result_text or '无返回内容'}"

    status = str(payload.get("status", ""))
    task_id = payload.get("task_id")
    if status == "accepted":
        return (
            f"{label}任务已提交，任务编号为 {task_id}。"
            "任务仍在后台执行，最终结果以任务完成状态为准。"
        )

    # get_task_status 的最外层 ok=true 只表示查询成功，真正任务可能失败或取消。
    if task_id and status in {"succeeded", "failed", "cancelled"}:
        if status == "succeeded":
            nested = payload.get("result")
            if isinstance(nested, dict):
                nested_text = json.dumps(nested, ensure_ascii=False, separators=(",", ":"))
                return f"后台任务 {task_id} 已完成。\n{fixed_tool_answer(name, nested_text)}"
            return f"后台任务 {task_id} 已完成。"
        detail_source = payload.get("result")
        if not isinstance(detail_source, dict):
            detail_source = payload
        state_text = "已取消" if status == "cancelled" else "执行失败"
        return f"后台任务 {task_id} {state_text}：{_error_detail(detail_source)}"

    if is_error or payload.get("ok") is False or status == "failed":
        return f"{label}失败：{_error_detail(payload)}"

    if name == "set_reader_streaming":
        enabled = payload.get("enabled") is True
        return f"数据读者 {payload.get('reader_id')} 已{'开启' if enabled else '停止'}持续接收。" + (
            "后续样本会自动显示在运行总览的实时接收区域。" if enabled else "现在可以手动接收样本。")

    if name in {"list_discovered_topics", "list_discovered_participants"}:
        key = "topics" if name == "list_discovered_topics" else "participants"
        items = payload.get(key, [])
        lines = [f"{label}完成，当前发现 {len(items)} 项（只读）。"]
        for item in items:
            lines.append(f"- {item.get('topic_name', '外部参与者')}：" +
                         (f"类型 {item['type_name']}；" if "type_name" in item else "") +
                         f"网络标识 {item.get('handle', '未知')}。")
        if payload.get("skipped_count"):
            lines.append(f"有 {payload['skipped_count']} 项读取时不可用，可稍后刷新。")
        return "\n".join(lines)

    if name == "get_resource_metrics":
        body = _result_body(payload)
        service = body.get("service", {})
        resources = body.get("dds_resources", {})
        tasks = body.get("tasks", {})
        events = body.get("events", {})
        control = body.get("control_plane", {})
        uptime_seconds = int(service.get("uptime_ms", 0)) // 1000
        return (
            "DDSService 资源监控完成：\n"
            f"- 进程 {service.get('pid', '未知')} 已运行 {uptime_seconds} 秒，"
            f"CPU {service.get('cpu_percent', 0)}%，工作集 "
            f"{_readable_bytes(service.get('working_set_bytes'))}，"
            f"线程 {service.get('thread_count', 0)} 个，句柄 {service.get('handle_count', 0)} 个。\n"
            f"- DDS 实体：{resources.get('domain_count', 0)} 个域、"
            f"{resources.get('participant_count', 0)} 个参与者、"
            f"{resources.get('topic_count', 0)} 个 Topic、"
            f"{resources.get('publisher_count', 0)} 个 Publisher、"
            f"{resources.get('subscriber_count', 0)} 个 Subscriber、"
            f"{resources.get('writer_count', 0)} 个 Writer、"
            f"{resources.get('reader_count', 0)} 个 Reader。\n"
            f"- 异步任务：排队 {tasks.get('queued', 0)} 个，运行 {tasks.get('running', 0)} 个，"
            f"Worker {tasks.get('worker_count', 0)} 个；Listener 事件缓存 "
            f"{events.get('buffered', 0)}/{events.get('capacity', 0)} 条。\n"
            f"- 控制面累计请求 {control.get('requests', 0)} 次，成功 "
            f"{control.get('succeeded', 0)} 次，失败 {control.get('failed', 0)} 次。"
        )

    if name == "take_data":
        if payload.get("has_data") is False:
            return f"{label}完成：本次没有收到数据（{payload.get('return_code', 'NO_DATA')}）。"
        if "data" in payload:
            return f"{label}成功：{_sample_text(payload['data'])}。"

    if name in {
        "set_topic_qos",
        "set_publisher_qos",
        "set_subscriber_qos",
        "set_datawriter_qos",
        "set_datareader_qos",
    }:
        qos = payload.get("qos")
        if isinstance(qos, dict):
            return f"{label}成功，已返回修改后实际生效的 QoS：{_natural_value(qos)}。"

    # 查询类工具必须展示结果，不能仅报告“查询成功”。
    if name in QUERY_TOOLS:
        return _query_answer(name, label, payload)

    details = _important_details(payload)
    if details:
        return f"{label}成功。{details}。"
    if "result" in payload:
        return f"{label}成功，结果为 {_natural_value(payload['result'])}。"
    return f"{label}成功。"
