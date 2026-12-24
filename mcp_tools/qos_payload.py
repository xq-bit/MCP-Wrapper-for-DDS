"""DDS QoS 参数的公共编码工具。

MCP 工具接收 Python 字典，DDSService TCP 协议接收单行紧凑 JSON。本模块只负责
安全、无损地完成这一层转换；具体策略名称、枚举值、Duration 以及策略组合约束，
仍由 DDSService 的 ``qos_config`` 模块统一校验，避免 Python/C++ 各维护一套规则。
"""

from __future__ import annotations

import json
from typing import Any

# DDSService 整行上限为 4096；为操作名称、分隔空格和换行预留空间。
SERVICE_ARGUMENT_LIMIT = 4000


def encode_qos(qos: dict[str, Any] | None) -> str:
    """把可选 QoS 对象编码为 TCP 协议可携带的紧凑 JSON。"""
    if qos is None:
        return "{}"
    if not isinstance(qos, dict):
        raise ValueError("qos 必须是 JSON 对象")
    try:
        return json.dumps(
            qos,
            ensure_ascii=False,
            separators=(",", ":"),
            allow_nan=False,
        )
    except (TypeError, ValueError) as exc:
        raise ValueError(f"qos 不是可编码的有限 JSON 对象: {exc}") from exc


def build_arguments(*fixed_values: object, qos: dict[str, Any] | None) -> str:
    """拼接固定位置参数与 QoS，并检查 DDSService 单行协议上限。"""
    payload = encode_qos(qos)
    arguments = " ".join([*(str(value) for value in fixed_values), payload])
    if len(arguments.encode("utf-8")) > SERVICE_ARGUMENT_LIMIT:
        raise ValueError(
            f"QoS 配置过大：创建参数最多 {SERVICE_ARGUMENT_LIMIT} 字节"
        )
    return arguments
