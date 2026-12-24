"""Subscriber、DataReader 与强类型样本接收的 FastMCP 工具模块。

Reader 的 Adapter 由 DDSService 在创建时根据 Topic 固定。立即取样同步返回；
带正超时的取样提交到后端任务队列，并由任务查询工具读取最终结果。
"""

from __future__ import annotations

from typing import Any

from .qos_payload import build_arguments
from .task_tools import normalize_request_id


def _positive_id(value: Any, field: str) -> None:
    """确保传给 DDSService 的本地实体 ID 是正整数。"""
    if not isinstance(value, int) or isinstance(value, bool) or value <= 0:
        raise ValueError(f"{field} 必须是正整数")


def register_subscription_tools(mcp, dds_service) -> None:
    """在同一 FastMCP 实例上注册订阅侧生命周期与收数工具。"""
    @mcp.tool()
    def create_subscriber(
        participant_id: int, qos: dict[str, Any] | None = None
    ) -> dict:
        """在 participant_id 指定的 DomainParticipant 下创建 Subscriber。

        qos 可选；支持 ``partition: {names: [字符串]}``。不传时使用 ZRDDS 默认值。
        """
        _positive_id(participant_id, "participant_id")
        return dds_service.request(
            "create_subscriber", build_arguments(participant_id, qos=qos)
        )

    @mcp.tool()
    def list_datareaders(subscriber_id: int) -> dict:
        """列出 subscriber_id 指定的 Subscriber 直接拥有的本地 DataReader。"""
        _positive_id(subscriber_id, "subscriber_id")
        return dds_service.request("list_datareaders", subscriber_id)

    @mcp.tool()
    def get_subscriber_qos(subscriber_id: int) -> dict:
        """查询 Subscriber 的 ZRDDS 原生最终生效 QoS。"""
        _positive_id(subscriber_id, "subscriber_id")
        return dds_service.request("get_subscriber_qos", subscriber_id)

    @mcp.tool()
    def set_subscriber_qos(subscriber_id: int, qos: dict[str, Any]) -> dict:
        """修改 Subscriber 的 QoS；仅传入需要修改的策略。"""
        _positive_id(subscriber_id, "subscriber_id")
        if not isinstance(qos, dict):
            raise ValueError("qos 必须是 JSON 对象")
        return dds_service.request(
            "set_subscriber_qos", build_arguments(subscriber_id, qos=qos)
        )

    @mcp.tool()
    def get_datareader_qos(reader_id: int) -> dict:
        """查询 DataReader 的 ZRDDS 原生最终生效 QoS。"""
        _positive_id(reader_id, "reader_id")
        return dds_service.request("get_datareader_qos", reader_id)

    @mcp.tool()
    def set_datareader_qos(reader_id: int, qos: dict[str, Any]) -> dict:
        """修改 DataReader 的 QoS；仅传入需要修改的策略。"""
        _positive_id(reader_id, "reader_id")
        if not isinstance(qos, dict):
            raise ValueError("qos 必须是 JSON 对象")
        return dds_service.request(
            "set_datareader_qos", build_arguments(reader_id, qos=qos)
        )

    @mcp.tool()
    def get_datareader_status(reader_id: int) -> dict:
        """查询 DataReader 的匹配、QoS 不兼容、资源限制导致的样本拒绝/丢失、Deadline 和 Liveliness 状态。"""
        _positive_id(reader_id, "reader_id")
        return dds_service.request("get_datareader_status", reader_id)

    @mcp.tool()
    def delete_subscriber(subscriber_id: int) -> dict:
        """删除 subscriber_id 指定的 Subscriber；它仍有 DataReader 时操作失败。"""
        _positive_id(subscriber_id, "subscriber_id")
        return dds_service.request("delete_subscriber", subscriber_id)

    @mcp.tool()
    def create_datareader(
        subscriber_id: int,
        topic_id: int,
        qos: dict[str, Any] | None = None,
    ) -> dict:
        """使用指定 Subscriber 和 Topic 创建 DataReader。

        qos 可选；支持 reliability、durability、history、resource_limits、
        deadline、liveliness 和 time_based_filter。显式参数会覆盖从 Topic 复制的共有策略。
        时间值使用 {"milliseconds": 500}、{"sec": 0, "nanosec": 500000000}
        或字符串 "INFINITE"。
        复杂策略的结构固定为 deadline={period: Duration}、
        liveliness={kind: "AUTOMATIC", lease_duration: Duration}、
        time_based_filter={minimum_separation: Duration}。
        """
        _positive_id(subscriber_id, "subscriber_id")
        _positive_id(topic_id, "topic_id")
        return dds_service.request(
            "create_datareader",
            build_arguments(subscriber_id, topic_id, qos=qos),
        )

    @mcp.tool()
    def delete_datareader(reader_id: int) -> dict:
        """删除 reader_id 指定的 DataReader。"""
        _positive_id(reader_id, "reader_id")
        return dds_service.request("delete_datareader", reader_id)

    @mcp.tool()
    def set_reader_streaming(reader_id: int, enabled: bool) -> dict:
        """开启或停止 Reader 的 Listener 持续接收，样本经事件流自动显示在 Web 前端。

        开启后会消费 Reader 中的样本；同一 Reader 不能再使用 take_data。
        停止后恢复手动取样。浏览器断开不会自动停止此服务级设置。
        """
        _positive_id(reader_id, "reader_id")
        if not isinstance(enabled, bool):
            raise ValueError("enabled 必须是布尔值")
        return dds_service.request("set_reader_streaming", f"{reader_id} {int(enabled)}")

    @mcp.tool()
    def take_data(reader_id: int, timeout_ms: int = 0, request_id: str = "") -> dict:
        """从 reader_id 指定的 DataReader 接收一个样本。

        reader_id 是 DataReader 编号，不是 Participant 编号。

        timeout_ms 为 0 时同步立即返回；大于 0 时进入 DDSService 任务队列并
        立即返回 task_id，可通过 get_task_status 查询最终样本或超时结果。
        """
        _positive_id(reader_id, "reader_id")
        if not isinstance(timeout_ms, int) or isinstance(timeout_ms, bool) or not 0 <= timeout_ms <= 600000:
            raise ValueError("timeout_ms 必须是 0 到 600000 之间的整数")
        if request_id:
            normalize_request_id(request_id)
        argument = (
            str(reader_id)
            if timeout_ms == 0
            else f"{reader_id} {timeout_ms} {normalize_request_id(request_id)}"
        )
        return dds_service.request("take_json", argument)
