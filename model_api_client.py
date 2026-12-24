"""硅基流动 Chat Completions 客户端及统一模型响应结构。

职责：
- 从环境变量读取 API Key、模型和服务地址；
- 调用硅基流动 OpenAI 兼容的 ``/chat/completions``；
- 把远端返回的 tool_calls 参数从 JSON 字符串转换为字典；
- 向 CLI 与 Web Agent 提供相同的 ``response.message`` 访问方式。

本模块只负责模型通信，不读取 MCP 工具、不调用 DDSService，也不会记录 API Key。
"""

from __future__ import annotations

import json
import os
import sys
from dataclasses import dataclass
from typing import Any
from urllib.error import HTTPError, URLError
from urllib.request import Request, urlopen

from config_loader import load_dotenv

load_dotenv()


DEFAULT_BASE_URL = "https://api.siliconflow.cn/v1"
DEFAULT_MODEL = "Pro/zai-org/GLM-5.1"


def _debug_enabled() -> bool:
    """仅在显式启用时记录脱敏后的模型请求，默认不输出对话内容。"""
    return os.getenv("SILICONFLOW_DEBUG", "").strip().lower() in {
        "1", "true", "yes", "on"
    }


def _debug_log(label: str, value: Any) -> None:
    """把模型输入/选择写到 stderr；日志永远不包含 Authorization/API Key。"""
    if not _debug_enabled():
        return
    rendered = json.dumps(value, ensure_ascii=False, separators=(",", ":"))
    print(f"[SiliconFlow {label}] {rendered}", file=sys.stderr, flush=True)


@dataclass(frozen=True)
class ToolFunction:
    """模型选择的一个函数名及已经解析完成的参数对象。"""

    name: str
    arguments: dict[str, Any]


@dataclass(frozen=True)
class ToolCall:
    """与现有 Agent 访问方式兼容的工具调用。"""

    id: str
    function: ToolFunction


@dataclass(frozen=True)
class ChatMessage:
    """一次模型回复；正文和工具调用可以同时存在。"""

    content: str
    tool_calls: list[ToolCall]


@dataclass(frozen=True)
class ChatResponse:
    """统一响应外壳，避免 CLI 和 Web Agent 分别解析服务商 JSON。"""

    message: ChatMessage


def model_settings() -> tuple[str, str, str, float]:
    """返回 API Key、Base URL、模型名称和请求超时。"""
    api_key = os.getenv("SILICONFLOW_API_KEY", "").strip()
    base_url = os.getenv("SILICONFLOW_BASE_URL", DEFAULT_BASE_URL).strip().rstrip("/")
    model = os.getenv("SILICONFLOW_MODEL", DEFAULT_MODEL).strip()
    try:
        timeout = float(os.getenv("SILICONFLOW_TIMEOUT", "120"))
    except ValueError as exc:
        raise RuntimeError("SILICONFLOW_TIMEOUT 必须是数字") from exc
    if not base_url.startswith(("https://", "http://")):
        raise RuntimeError("SILICONFLOW_BASE_URL 必须以 http:// 或 https:// 开头")
    if not model:
        raise RuntimeError("SILICONFLOW_MODEL 不能为空")
    if not 1 <= timeout <= 600:
        raise RuntimeError("SILICONFLOW_TIMEOUT 必须在 1 到 600 秒之间")
    return api_key, base_url, model, timeout


class SiliconFlowChatClient:
    """硅基流动非流式 Chat Completions 客户端。"""

    def __init__(
        self,
        api_key: str,
        base_url: str = DEFAULT_BASE_URL,
        timeout: float = 120,
    ) -> None:
        self._api_key = api_key.strip()
        self.base_url = base_url.rstrip("/")
        self.timeout = timeout

    def chat(
        self,
        *,
        model: str,
        messages: list[dict[str, Any]],
        tools: list[dict[str, Any]],
    ) -> ChatResponse:
        """请求模型选择工具或生成普通回答，并标准化第一条 choice。"""
        if not self._api_key:
            raise RuntimeError(
                "未配置 API Key，请在页面的模型设置中填写，或设置 SILICONFLOW_API_KEY 环境变量"
            )

        payload = {
            "model": model,
            "messages": messages,
            "tools": tools,
            "tool_choice": "auto",
            "temperature": 0,
            "stream": False,
        }
        _debug_log(
            "request",
            {
                "model": model,
                "messages": messages,
                "tools": tools,
                "tool_choice": "auto",
            },
        )
        request = Request(
            self.base_url + "/chat/completions",
            data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
            headers={
                "Authorization": f"Bearer {self._api_key}",
                "Content-Type": "application/json",
            },
            method="POST",
        )
        try:
            with urlopen(request, timeout=self.timeout) as response:
                body = response.read().decode("utf-8")
        except HTTPError as exc:
            detail = exc.read().decode("utf-8", errors="replace")
            raise RuntimeError(f"硅基流动 API 返回 HTTP {exc.code}：{detail}") from exc
        except URLError as exc:
            raise RuntimeError(f"无法连接硅基流动 API：{exc.reason}") from exc

        try:
            data = json.loads(body)
            message = data["choices"][0]["message"]
        except (json.JSONDecodeError, KeyError, IndexError, TypeError) as exc:
            raise RuntimeError("硅基流动 API 返回了无法识别的响应") from exc

        calls: list[ToolCall] = []
        for item in message.get("tool_calls") or []:
            function = item.get("function") or {}
            name = function.get("name")
            raw_arguments = function.get("arguments", "{}")
            try:
                arguments = (
                    json.loads(raw_arguments)
                    if isinstance(raw_arguments, str)
                    else raw_arguments
                )
            except json.JSONDecodeError as exc:
                raise RuntimeError(f"模型为工具 {name} 返回了无效 JSON 参数") from exc
            if not isinstance(name, str) or not name or not isinstance(arguments, dict):
                raise RuntimeError("模型返回的 tool_calls 结构不完整")
            calls.append(
                ToolCall(
                    id=str(item.get("id", "")),
                    function=ToolFunction(name=name, arguments=arguments),
                )
            )

        content = message.get("content")
        _debug_log("response_message", message)
        return ChatResponse(
            message=ChatMessage(
                content=content if isinstance(content, str) else "",
                tool_calls=calls,
            )
        )
