"""Publisher、DataWriter 与强类型数据发布的 FastMCP 工具模块。

所有 DDS 实体均由 DDSService 持有。本模块不启动进程、不保存 Topic、不解析
IDL，也不实现 CDR 转换。DDSService 创建 Writer 时固定其 Adapter 关联，
``publish_data`` 只把合法 JSON 转发到对应 Adapter。
"""

from __future__ import annotations

import json
from typing import Any

from .qos_payload import build_arguments

SERVICE_LINE_LIMIT = 4095


def _positive_id(value: Any, field: str) -> None:
    """确保实体编号为正整数，并生成清晰的 MCP 参数错误。"""
    if not isinstance(value, int) or isinstance(value, bool) or value <= 0:
        raise ValueError(f"{field} 必须是正整数")


def _json_payload(data: Any) -> str:
    """校验并编码 DDSService 单行协议使用的 JSON 对象。

    ``allow_nan=False`` 防止 Python 输出并非标准 JSON 的 NaN/Infinity；字段名、
    必填项和 IDL 类型范围仍由 TypeAdapter 做最终权威校验。
    """
    if not isinstance(data, dict):
        raise ValueError("data 必须是 JSON 对象")
    try:
        payload = json.dumps(
            data,
            ensure_ascii=False,
            separators=(",", ":"),
            allow_nan=False,
        )
    except (TypeError, ValueError) as exc:
        raise ValueError(f"data 不是可编码的有限 JSON 对象: {exc}") from exc

    # DDSService 普通命令使用换行分帧，因此不能把控制字符带入协议正文。
    if any(ord(ch) < 0x20 for ch in payload):
        raise ValueError("data 序列化结果不能包含控制字符")
    return payload


def register_publication_tools(mcp, dds_service) -> None:
    """Register publication tools on the application's FastMCP instance."""

    @mcp.tool()
    def create_publisher(
        participant_id: int, qos: dict[str, Any] | None = None
    ) -> dict:
        """在 participant_id 指定的 DomainParticipant 下创建 Publisher。

        qos 可选；支持 ``partition: {names: [字符串]}``。不传时使用 ZRDDS 默认值。
        """
        _positive_id(participant_id, "participant_id")
        return dds_service.request(
            "create_publisher", build_arguments(participant_id, qos=qos)
        )

    @mcp.tool()
    def list_datawriters(publisher_id: int) -> dict:
        """列出 publisher_id 指定的 Publisher 直接拥有的本地 DataWriter。"""
        _positive_id(publisher_id, "publisher_id")
        return dds_service.request("list_datawriters", publisher_id)

    @mcp.tool()
    def get_publisher_qos(publisher_id: int) -> dict:
        """查询 Publisher 的 ZRDDS 原生最终生效 QoS。"""
        _positive_id(publisher_id, "publisher_id")
        return dds_service.request("get_publisher_qos", publisher_id)

    @mcp.tool()
    def set_publisher_qos(publisher_id: int, qos: dict[str, Any]) -> dict:
        """修改 Publisher 的 QoS；仅传入需要修改的策略。"""
        _positive_id(publisher_id, "publisher_id")
        if not isinstance(qos, dict):
            raise ValueError("qos 必须是 JSON 对象")
        return dds_service.request(
            "set_publisher_qos", build_arguments(publisher_id, qos=qos)
        )

    @mcp.tool()
    def get_datawriter_qos(writer_id: int) -> dict:
        """查询 DataWriter 的 ZRDDS 原生最终生效 QoS。"""
        _positive_id(writer_id, "writer_id")
        return dds_service.request("get_datawriter_qos", writer_id)

    @mcp.tool()
    def set_datawriter_qos(writer_id: int, qos: dict[str, Any]) -> dict:
        """修改 DataWriter 的 QoS；不可变策略由 ZRDDS 返回失败。"""
        _positive_id(writer_id, "writer_id")
        if not isinstance(qos, dict):
            raise ValueError("qos 必须是 JSON 对象")
        return dds_service.request(
            "set_datawriter_qos", build_arguments(writer_id, qos=qos)
        )

    @mcp.tool()
    def get_datawriter_status(writer_id: int) -> dict:
        """查询 DataWriter 的匹配、QoS 不兼容、Deadline 和 Liveliness 状态。"""
        _positive_id(writer_id, "writer_id")
        return dds_service.request("get_datawriter_status", writer_id)

    @mcp.tool()
    def delete_publisher(publisher_id: int) -> dict:
        """删除 publisher_id 指定的 Publisher；它仍有 DataWriter 时操作失败。"""
        _positive_id(publisher_id, "publisher_id")
        return dds_service.request("delete_publisher", publisher_id)

    @mcp.tool()
    def create_datawriter(
        publisher_id: int,
        topic_id: int,
        qos: dict[str, Any] | None = None,
    ) -> dict:
        """使用指定 Publisher 和 Topic 创建 DataWriter。

        qos 可选；支持 reliability、durability、history、resource_limits、
        deadline、liveliness、lifespan 和 publish_mode。显式参数会覆盖从 Topic
        复制的共有策略。时间值使用 {"milliseconds": 500}、
        {"sec": 0, "nanosec": 500000000} 或字符串 "INFINITE"。
        复杂策略的结构固定为 deadline={period: Duration}、
        liveliness={kind: "AUTOMATIC", lease_duration: Duration}、
        lifespan={duration: Duration}、publish_mode={kind: "SYNCHRONOUS"|"ASYNCHRONOUS"}。
        """
        _positive_id(publisher_id, "publisher_id")
        _positive_id(topic_id, "topic_id")
        return dds_service.request(
            "create_datawriter",
            build_arguments(publisher_id, topic_id, qos=qos),
        )

    @mcp.tool()
    def delete_datawriter(writer_id: int) -> dict:
        """删除 writer_id 指定的 DataWriter。"""
        _positive_id(writer_id, "writer_id")
        return dds_service.request("delete_datawriter", writer_id)

    @mcp.tool()
    def publish_data(writer_id: int, data: dict) -> dict:
        """通过 Writer 绑定的 TypeAdapter 发布一个 IDL 类型样本。

        ``data`` is intentionally not interpreted here.  The adapter loaded
        for the Topic's type performs JSON-to-generated-struct conversion,
        key handling, range checks, and the typed ``DataWriter::write`` call.
        """
        _positive_id(writer_id, "writer_id")
        payload = _json_payload(data)
        command = f"publish_json {writer_id} {payload}"
        if len(command.encode("utf-8")) > SERVICE_LINE_LIMIT:
            raise ValueError(
                f"发布数据过大：DDSService 单行协议最多 {SERVICE_LINE_LIMIT} 字节"
            )
        return dds_service.request("publish_json", f"{writer_id} {payload}")
