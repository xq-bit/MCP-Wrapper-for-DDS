"""FastMCP tools and shared validation for DDSService asynchronous tasks."""

from __future__ import annotations

import uuid
from typing import Any


def normalize_request_id(value: str = "") -> str:
    """返回协议安全的 ASCII request_id；省略时自动生成。"""
    if not isinstance(value, str):
        raise ValueError("request_id 必须是字符串")
    if not value:
        return f"mcp-{uuid.uuid4().hex}"
    if (
        len(value) > 128
        or any(character.isspace() for character in value)
        or not value.isascii()
    ):
        raise ValueError("request_id 必须是不超过 128 字符的 ASCII 单行标识，且不能包含空白")
    return value


def _task_id(value: Any) -> str:
    """校验任务查询协议使用的非空、无空白任务编号。"""
    if not isinstance(value, str) or not value or len(value) > 128:
        raise ValueError("task_id 必须是非空字符串")
    if any(character.isspace() for character in value):
        raise ValueError("task_id 不能包含空白")
    return value


def register_task_tools(mcp, dds_service) -> None:
    """注册任务查询、有限等待、取消和列表工具。"""

    @mcp.tool()
    def get_task_status(task_id: str) -> dict:
        """非阻塞查询异步任务状态及最终 result。"""
        return dds_service.request("get_task_status", _task_id(task_id))

    @mcp.tool()
    def wait_task(task_id: str, timeout_ms: int = 5000) -> dict:
        """有限等待任务状态变化；最多等待 60000 毫秒，不会取消任务。"""
        task = _task_id(task_id)
        if (
            not isinstance(timeout_ms, int)
            or isinstance(timeout_ms, bool)
            or not 0 <= timeout_ms <= 60000
        ):
            raise ValueError("timeout_ms 必须是 0 到 60000 之间的整数")
        return dds_service.request("wait_task", f"{task} {timeout_ms}")

    @mcp.tool()
    def cancel_task(task_id: str) -> dict:
        """请求取消 queued/running 任务；运行中任务在安全检查点响应。"""
        return dds_service.request("cancel_task", _task_id(task_id))

    @mcp.tool()
    def list_tasks() -> dict:
        """列出 DDSService 当前保留的异步任务及状态。"""
        return dds_service.request("list_tasks")
