"""Topic 生命周期与本地只读查询的 FastMCP 工具模块。

本模块负责统一名称、编号和 request_id 校验；Topic 对象及其与 Participant、
TypeAdapter、Writer、Reader 的依赖关系仍由 DDSService 管理。
"""

from __future__ import annotations

import logging
import re
import time
import uuid
from typing import Any

from .qos_payload import build_arguments

TOPIC_NAME_PATTERN = re.compile(r"^[A-Za-z0-9_\-.:]{1,200}$")
TYPE_NAME_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*(?:::[A-Za-z_][A-Za-z0-9_]*)*$")
logger = logging.getLogger("dds_topic_tools")


def _failure(
    operation: str,
    request_id: str,
    code: str,
    message: str,
    *,
    retryable: bool = False,
    **extra: Any,
) -> dict:
    """生成 Topic 工具统一失败响应，不改变 DDSService 返回的事实。"""
    return {
        "ok": False,
        "status": "failed",
        "operation": operation,
        "request_id": request_id,
        "error_code": code,
        "error": message,
        "retryable": retryable,
        **extra,
    }


def _request_id(operation: str, supplied: str) -> tuple[str, dict | None]:
    """生成或校验用于追踪操作的单行 request_id。"""
    if supplied is None or supplied == "":
        return f"mcp-{uuid.uuid4().hex}", None
    if not isinstance(supplied, str) or len(supplied) > 128 or any(
        ch.isspace() or ord(ch) < 0x20 for ch in supplied
    ):
        return str(supplied)[:128], _failure(
            operation, str(supplied)[:128], "INVALID_ARGUMENT",
            "request_id 必须是不超过 128 字符的单行标识",
        )
    return supplied, None


def _participant(operation: str, request_id: str, value: int) -> dict | None:
    """校验 DDSService 本地 Participant ID。"""
    if not isinstance(value, int) or isinstance(value, bool) or value <= 0:
        return _failure(operation, request_id, "INVALID_ARGUMENT", "participant_id 必须是正整数")
    return None


def _topic_name(operation: str, request_id: str, value: str) -> dict | None:
    """限制 Topic 名称为当前空格分隔 TCP 协议可以安全承载的字符。"""
    if not isinstance(value, str) or not TOPIC_NAME_PATTERN.fullmatch(value):
        return _failure(operation, request_id, "INVALID_ARGUMENT", "topic_name 必须是 1-200 个合法字符")
    return None


def _type_name(operation: str, request_id: str, value: str) -> dict | None:
    """校验普通或带 ``::`` 命名空间的 IDL 类型名。"""
    if not isinstance(value, str) or not TYPE_NAME_PATTERN.fullmatch(value) or len(value) > 200:
        return _failure(operation, request_id, "INVALID_ARGUMENT", "type_name 必须是合法的 IDL 类型名")
    return None


def _execute(dds_service, operation: str, native_operation: str, argument: Any, request_id: str) -> dict:
    """调用 DDSService，并把底层 stage 映射为统一 MCP 错误码。"""
    started = time.perf_counter()
    try:
        raw = dds_service.request(native_operation, argument)
    except RuntimeError as exc:
        return _failure(operation, request_id, "INTERNAL_ERROR", str(exc), retryable=True)
    if not isinstance(raw, dict):
        return _failure(operation, request_id, "INTERNAL_ERROR", "DDSService 返回格式无效")
    if raw.get("ok") is True:
        payload = {k: v for k, v in raw.items() if k not in {"ok", "stage", "operation"}}
        return {"ok": True, "status": "succeeded", "operation": operation, "request_id": request_id, **payload}
    stage = str(raw.get("stage", "dds_error"))
    code = {
        "validation": "INVALID_ARGUMENT",
        "not_found": "NOT_FOUND",
        "type_not_registered": "TYPE_NOT_REGISTERED",
        "duplicate_topic": "CONFLICT",
        "precondition_not_met": "PRECONDITION_NOT_MET",
        "postcondition_failed": "POSTCONDITION_FAILED",
    }.get(stage, "DDS_ERROR")
    details = {k: v for k, v in raw.items() if k not in {"ok", "stage", "error"}}
    return _failure(operation, request_id, code, str(raw.get("error", "未知错误")), native_stage=stage, **details)


def register_topic_tools(mcp, dds_service) -> None:
    """向统一 FastMCP 实例注册 Topic 创建、查询与删除工具。"""
    @mcp.tool()
    def create_topic(
        participant_id: int,
        type_name: str,
        topic_name: str,
        qos: dict[str, Any] | None = None,
        request_id: str = "",
    ) -> dict:
        """在指定 Participant 中创建 Topic。

        topic_name 只能包含字母、数字、下划线、连字符、点和冒号，不能包含空格。
        qos 可选；支持 reliability、durability、history、resource_limits、
        deadline、liveliness 和 lifespan。不传时使用 ZRDDS 默认 Topic QoS。
        复杂策略的结构固定为 deadline={period: Duration}、
        liveliness={kind: "AUTOMATIC", lease_duration: Duration}、
        lifespan={duration: Duration}。
        时间值使用 {"milliseconds": 500}、{"sec": 0, "nanosec": 500000000}
        或字符串 "INFINITE"；不接受 seconds/nanoseconds 等其他字段名。
        """
        operation = "create_topic"
        request_id, error = _request_id(operation, request_id)
        if error:
            return error
        for validation in (
            _participant(operation, request_id, participant_id),
            _type_name(operation, request_id, type_name),
            _topic_name(operation, request_id, topic_name),
        ):
            if validation:
                return validation
        arguments = build_arguments(
            participant_id, type_name, topic_name, qos=qos
        )
        return _execute(
            dds_service, operation, operation, arguments, request_id
        )

    @mcp.tool()
    def list_topics(participant_id: int, request_id: str = "") -> dict:
        """列出 participant_id 指定的 DomainParticipant 管理的本地 Topic。"""
        operation = "list_topics"
        request_id, error = _request_id(operation, request_id)
        if error:
            return error
        if validation := _participant(operation, request_id, participant_id):
            return validation
        return _execute(dds_service, operation, operation, participant_id, request_id)

    @mcp.tool()
    def list_discovered_topics(participant_id: int, request_id: str = "") -> dict:
        """列出该 Participant 通过 DDS 发现到的远端 Topic。

        发现结果是最终一致的只读视图；远端 Topic 没有本地 topic_id，不能直接
        用于删除或创建本地 DataWriter/DataReader。
        """
        operation = "list_discovered_topics"
        request_id, error = _request_id(operation, request_id)
        if error:
            return error
        if validation := _participant(operation, request_id, participant_id):
            return validation
        return _execute(dds_service, operation, operation, participant_id, request_id)

    @mcp.tool()
    def get_topic_info(participant_id: int, topic_name: str, request_id: str = "") -> dict:
        """按 Participant 和 Topic 名查询单个 Topic 的类型及原生状态。"""
        operation = "get_topic_info"
        request_id, error = _request_id(operation, request_id)
        if error:
            return error
        if validation := _participant(operation, request_id, participant_id):
            return validation
        if validation := _topic_name(operation, request_id, topic_name):
            return validation
        return _execute(dds_service, operation, "topic_info",
                        f"{participant_id} {topic_name}", request_id)

    @mcp.tool()
    def set_topic_qos(topic_id: int, qos: dict[str, Any]) -> dict:
        """修改已存在 Topic 的 QoS，并返回 DDS 实际接受的最终值。

        仅传入需要修改的策略即可；DDS 对不可变策略会返回明确错误。
        """
        operation = "set_topic_qos"
        request_id, error = _request_id(operation, "")
        if error:
            return error
        if not isinstance(qos, dict):
            return _failure(operation, request_id, "INVALID_ARGUMENT", "qos 必须是 JSON 对象")
        if not isinstance(topic_id, int) or isinstance(topic_id, bool) or topic_id <= 0:
            return _failure(operation, request_id, "INVALID_ARGUMENT", "topic_id 必须是正整数")
        return _execute(dds_service, operation, operation,
                        build_arguments(topic_id, qos=qos), request_id)

    @mcp.tool()
    def delete_topic(topic_id: int, request_id: str = "") -> dict:
        """删除 topic_id 指定的 Topic；存在 DataWriter 或 DataReader 引用时操作失败。"""
        operation = "delete_topic"
        request_id, error = _request_id(operation, request_id)
        if error:
            return error
        if not isinstance(topic_id, int) or isinstance(topic_id, bool) or topic_id <= 0:
            return _failure(operation, request_id, "INVALID_ARGUMENT", "topic_id 必须是正整数")
        return _execute(dds_service, operation, operation, topic_id, request_id)
