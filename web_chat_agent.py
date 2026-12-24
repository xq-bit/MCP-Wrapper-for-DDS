"""供 Vue 对话页使用的长生命周期硅基流动 + MCP 会话。

职责：
- 在专用 asyncio 线程中维护一个 MCP stdio ClientSession；
- 从 FastMCP 动态读取工具 Schema，不在 Web 层重复定义 DDS 工具；
- 让硅基流动模型根据自然语言选择并调用一个真实 MCP 工具；
- 对 accepted 异步任务后台轮询，完成后生成主动播报消息；
- 保存当前 Web Demo 的对话历史，供浏览器轮询显示。

这里启动的子进程只是现有 ``server.py`` MCP stdio 代理，不是 DDSService。
DDSService 仍必须由用户独立启动并持续持有全部 DDS 实体。
"""

from __future__ import annotations

import asyncio
import os
import sys
import threading
from datetime import datetime
from pathlib import Path
from typing import Any, Callable
from uuid import uuid4

from mcp import ClientSession, StdioServerParameters
from mcp.client.stdio import stdio_client
from chat_model_support import (
    QUERY_TOOLS,
    SYSTEM_PROMPT,
    TOOL_FACT_LIMIT,
    compact_tool_fact,
    fixed_tool_answer,
    json_object as _json_object,
    model_tools as _model_tools,
    selection_context,
    should_remember_tool_fact,
    text_tool_call as _text_tool_call,
    tool_result_text as _tool_text,
)
from model_api_client import SiliconFlowChatClient, model_settings

MODEL_HISTORY_LIMIT = 200
VISIBLE_HISTORY_LIMIT = 500


class WebChatAgent:
    """把同步 HTTP 请求安全地转交给持久 asyncio/MCP 会话。"""

    def __init__(self, project_root: Path, dds_host: str, dds_port: int,
                 settings_provider: Callable[[], tuple[str, str, str, float]] | None = None) -> None:
        """保存端点配置，并启动专门持有 MCP 会话的事件循环线程。"""
        self.project_root = project_root
        self.server_path = project_root / "server.py"
        self.dds_host = dds_host
        self.dds_port = dds_port
        self._settings_provider = settings_provider
        self._settings = settings_provider() if settings_provider else model_settings()
        api_key, self.model_base_url, self.model, model_timeout = self._settings

        # 以下字段只在专用事件循环线程中访问。
        self._session: ClientSession | None = None
        self._tools: list[dict[str, Any]] = []
        self._model_client = SiliconFlowChatClient(
            api_key, self.model_base_url, model_timeout
        )
        self._model_lock: asyncio.Lock | None = None
        self._chat_lock: asyncio.Lock | None = None
        self._history_lock: asyncio.Lock | None = None
        self._messages: list[dict[str, Any]] = []
        self._tool_facts: list[str] = []
        self._visible: list[dict[str, Any]] = []
        self._watchers: dict[str, asyncio.Task[Any]] = {}
        self._next_message_id = 1
        self._startup_error = ""
        self._shutdown_event: asyncio.Event | None = None

        # stdio_client 内部使用 AnyIO TaskGroup，其上下文必须在进入它的同一个
        # asyncio Task 中退出。因此由一个 owner 协程持有整个 MCP 生命周期，
        # HTTP 请求只向这个事件循环提交短协程，不能各自进入/退出 MCP 上下文。
        self._loop = asyncio.new_event_loop()
        self._ready = threading.Event()
        self._thread = threading.Thread(target=self._run_loop, name="web-mcp-agent", daemon=True)
        self._thread.start()
        if not self._ready.wait(timeout=15):
            self._startup_error = "MCP 会话初始化超时"

    def _run_loop(self) -> None:
        """线程入口：运行 MCP owner 协程，退出后关闭专用事件循环。"""
        asyncio.set_event_loop(self._loop)
        self._loop.run_until_complete(self._own_mcp_session())
        self._loop.close()

    async def _own_mcp_session(self) -> None:
        """在一个长期存活的协程中进入并退出 MCP/AnyIO 上下文。"""
        self._model_lock = asyncio.Lock()
        self._chat_lock = asyncio.Lock()
        self._history_lock = asyncio.Lock()
        self._shutdown_event = asyncio.Event()
        self._messages = [{"role": "system", "content": SYSTEM_PROMPT}]
        self._tool_facts = []
        params = StdioServerParameters(
            command=os.getenv("PYTHON", sys.executable),
            args=[str(self.server_path)],
            env={
                "DDS_SERVICE_HOST": self.dds_host,
                "DDS_SERVICE_PORT": str(self.dds_port),
                "DDS_SERVICE_RESPONSE_TIMEOUT": os.getenv("DDS_SERVICE_RESPONSE_TIMEOUT", "610"),
            },
        )
        try:
            async with stdio_client(params) as (read_stream, write_stream):
                async with ClientSession(read_stream, write_stream) as session:
                    await session.initialize()
                    listed = await session.list_tools()
                    self._tools = _model_tools(listed.tools)
                    self._session = session
                    self._startup_error = ""
                    self._ready.set()
                    await self._shutdown_event.wait()
        except Exception as exc:
            self._startup_error = str(exc)
            self._ready.set()
            # 初始化失败时仍保持事件循环，使 history 能返回错误，close 也能
            # 正常结束线程；不在后台无边界重启 MCP 子进程。
            await self._shutdown_event.wait()
        finally:
            self._session = None
            if self._watchers:
                watchers = list(self._watchers.values())
                for watcher in watchers:
                    watcher.cancel()
                await asyncio.gather(*watchers, return_exceptions=True)
                self._watchers.clear()

    def _ensure_mcp(self) -> None:
        """在工具调用前确认 MCP 初始化成功且会话仍然可用。"""
        if self._startup_error:
            raise RuntimeError(f"MCP 会话不可用：{self._startup_error}")
        if self._session is None:
            raise RuntimeError("MCP 会话尚未就绪")

    async def _model_chat(self, **kwargs: Any) -> Any:
        """在线程池调用同步硅基流动客户端，并串行化同一对话的请求。"""
        assert self._model_lock is not None
        async with self._model_lock:
            return await asyncio.to_thread(self._model_client.chat, **kwargs)

    def _new_visible(
        self,
        role: str,
        content: str,
        *,
        kind: str = "message",
        **metadata: Any,
    ) -> dict[str, Any]:
        """创建一条供页面显示的消息，并分配会话内递增编号。"""
        message = {
            "id": self._next_message_id,
            "role": role,
            "content": content,
            "kind": kind,
            "created_at": datetime.now().strftime("%H:%M:%S"),
            **metadata,
        }
        self._next_message_id += 1
        self._visible.append(message)
        if len(self._visible) > VISIBLE_HISTORY_LIMIT:
            del self._visible[:-VISIBLE_HISTORY_LIMIT]
        return message

    def _remember_model_message(self, role: str, content: str) -> None:
        """保存有上限的模型上下文；调用时必须已经持有 ``_history_lock``。"""
        self._messages.append({"role": role, "content": content})
        # 第 0 条系统提示必须永久保留，其余只保留最近的对话记录。
        if len(self._messages) > MODEL_HISTORY_LIMIT:
            self._messages[1:] = self._messages[-(MODEL_HISTORY_LIMIT - 1):]

    def _selection_messages(self) -> list[dict[str, Any]]:
        """构建短工具选择上下文，不把完整页面历史反复发送给小模型。"""
        return selection_context(self._messages, self._tool_facts)

    def _remember_tool_result(
        self, name: str, arguments: dict[str, Any], result_text: str
    ) -> None:
        """只保存成功的资源创建或类型关联结果，供下一轮解析指代。"""
        if not should_remember_tool_fact(name, result_text):
            return
        self._tool_facts.append(compact_tool_fact(name, arguments, result_text))
        if len(self._tool_facts) > TOOL_FACT_LIMIT:
            del self._tool_facts[:-TOOL_FACT_LIMIT]

    async def _ask(self, prompt: str) -> dict[str, Any]:
        """完成一次模型工具选择、MCP 调用和固定结果展示。"""
        assert self._chat_lock is not None and self._history_lock is not None
        async with self._chat_lock:
            # A request keeps one complete configuration snapshot. Saving settings never
            # restarts MCP, clears history or changes a request already in flight.
            settings = self._settings_provider() if self._settings_provider else self._settings
            if settings != self._settings:
                api_key, self.model_base_url, self.model, timeout = settings
                self._model_client = SiliconFlowChatClient(api_key, self.model_base_url, timeout)
                self._settings = settings
            self._new_visible("user", prompt)
            async with self._history_lock:
                self._remember_model_message("user", prompt)
                selection_messages = self._selection_messages()

            try:
                self._ensure_mcp()
                response = await self._model_chat(
                    model=self.model,
                    messages=selection_messages,
                    tools=self._tools,
                )
                model_message = response.message
                calls = model_message.tool_calls or []
                text_fallback = None
                if not calls:
                    allowed_names = {
                        str(tool["function"]["name"])
                        for tool in self._tools
                    }
                    text_fallback = _text_tool_call(
                        model_message.content, allowed_names
                    )
                if not calls and text_fallback is None:
                    answer = model_message.content or "模型没有返回内容。"
                    async with self._history_lock:
                        self._remember_model_message("assistant", answer)
                    self._new_visible("assistant", answer)
                    return {"ok": True, "answer": answer, "history": list(self._visible)}

                # 和命令行客户端一致，每轮只执行第一个工具，防止小模型一次发起
                # 多个有依赖关系的 DDS 操作而使用尚未返回的实体 ID。
                if calls:
                    call = calls[0]
                    name = call.function.name
                    arguments = call.function.arguments
                    call_mode = "structured"
                else:
                    assert text_fallback is not None
                    name, arguments = text_fallback
                    call_mode = "strict_text_fallback"
                result = await self._session.call_tool(name, arguments)
                result_text = _tool_text(result)
                self._remember_tool_result(name, arguments, result_text)
                answer = fixed_tool_answer(
                    name,
                    result_text,
                    is_error=bool(getattr(result, "isError", False)),
                )
                async with self._history_lock:
                    # 查询回答保留在页面历史中，但不送回模型形成陈旧状态缓存。
                    if name not in QUERY_TOOLS:
                        self._remember_model_message("assistant", answer)
                payload = _json_object(result_text)
                visible = self._new_visible(
                    "assistant",
                    answer,
                    kind="tool_result",
                    tool_call={
                        "name": name,
                        "arguments": arguments,
                        "mode": call_mode,
                    },
                    tool_result=payload if payload is not None else result_text,
                )
                if payload and payload.get("status") == "accepted" and payload.get("task_id"):
                    self._start_watcher(str(payload["task_id"]), name)
                return {
                    "ok": True,
                    "answer": answer,
                    "message": visible,
                    "history": list(self._visible),
                }
            except Exception as exc:
                error_text = f"对话调用失败：{exc}"
                async with self._history_lock:
                    self._remember_model_message("assistant", error_text)
                self._new_visible("assistant", error_text, kind="error")
                return {"ok": False, "error": str(exc), "history": list(self._visible)}

    def _start_watcher(self, task_id: str, operation: str) -> None:
        """为 accepted 任务启动唯一后台轮询协程。"""
        if task_id in self._watchers:
            return
        watcher = asyncio.create_task(self._watch_task(task_id, operation))
        self._watchers[task_id] = watcher
        watcher.add_done_callback(lambda done, key=task_id: self._watchers.pop(key, None))

    async def _watch_task(self, task_id: str, operation: str) -> None:
        """轮询 accepted 任务，并把最终结果作为主动助手消息加入历史。"""
        assert self._session is not None and self._history_lock is not None
        errors = 0
        while True:
            await asyncio.sleep(0.5)
            try:
                result = await self._session.call_tool("get_task_status", {"task_id": task_id})
                result_text = _tool_text(result)
                status = _json_object(result_text)
            except Exception as exc:
                errors += 1
                if errors < 3:
                    continue
                self._new_visible(
                    "assistant",
                    f"后台任务 {task_id} 状态查询中止：{exc}",
                    kind="error",
                    task_id=task_id,
                )
                return
            errors = 0
            if not status or status.get("status") not in {"succeeded", "failed", "cancelled"}:
                continue

            text = fixed_tool_answer(operation, result_text)
            async with self._history_lock:
                self._remember_model_message("assistant", text)
                self._remember_tool_result(
                    operation, {"task_id": task_id}, result_text
                )
            self._new_visible(
                "assistant",
                text,
                kind="task_completion",
                task_id=task_id,
                task_status=status.get("status"),
                tool_result=status,
            )
            return

    async def _history(self) -> dict[str, Any]:
        """返回页面需要的连接元数据和可见消息快照。"""
        _, base_url, model, _ = self._settings_provider() if self._settings_provider else self._settings
        return {
            "ok": True,
            "model": model,
            "model_base_url": base_url,
            "mcp_connected": self._session is not None,
            "mcp_error": self._startup_error or None,
            "messages": list(self._visible),
        }

    async def _reset(self) -> dict[str, Any]:
        """取消本地 watcher，并清空该对话的模型上下文和页面历史。"""
        assert self._chat_lock is not None and self._history_lock is not None
        async with self._chat_lock:
            watchers = list(self._watchers.values())
            self._watchers.clear()
            for watcher in watchers:
                watcher.cancel()
            if watchers:
                await asyncio.gather(*watchers, return_exceptions=True)
            async with self._history_lock:
                self._messages = [{"role": "system", "content": SYSTEM_PROMPT}]
                self._tool_facts = []
                self._visible = []
                self._next_message_id = 1
        return {"ok": True, "messages": []}

    def ask(self, prompt: str) -> dict[str, Any]:
        """供同步 HTTP 线程调用；把提问安全投递到 agent 事件循环。"""
        if not isinstance(prompt, str) or not prompt.strip():
            return {"ok": False, "error": "message 不能为空"}
        if len(prompt) > 16000:
            return {"ok": False, "error": "message 最多 16000 字符"}
        future = asyncio.run_coroutine_threadsafe(self._ask(prompt.strip()), self._loop)
        return future.result(timeout=700)

    def history(self) -> dict[str, Any]:
        """从任意 HTTP 线程同步获取当前对话快照。"""
        future = asyncio.run_coroutine_threadsafe(self._history(), self._loop)
        return future.result(timeout=10)

    def reset(self) -> dict[str, Any]:
        """从任意 HTTP 线程同步重置当前对话。"""
        future = asyncio.run_coroutine_threadsafe(self._reset(), self._loop)
        return future.result(timeout=10)

    def close(self) -> None:
        """通知 owner 协程退出并有限等待线程回收。"""
        if not self._loop.is_running():
            return
        if self._shutdown_event is not None:
            self._loop.call_soon_threadsafe(self._shutdown_event.set)
        self._thread.join(timeout=10)


class WebChatSessionPool:
    """管理多个相互隔离的 Web 对话，每个对话拥有独立 MCP 会话。

    Pool 只管理对话生命周期，不管理任何 DDS 实体。多个对话仍指向同一个
    DDSService 地址，因此可以分别扮演发送端和接收端并共享真实实体状态。
    """

    def __init__(
        self,
        project_root: Path,
        dds_host: str,
        dds_port: int,
        max_sessions: int = 6,
        settings_provider: Callable[[], tuple[str, str, str, float]] | None = None,
    ) -> None:
        """保存共享 DDSService 地址并初始化有上限的会话注册表。"""
        self.project_root = project_root
        self.dds_host = dds_host
        self.dds_port = dds_port
        self.max_sessions = max_sessions
        self.settings_provider = settings_provider
        self._lock = threading.Lock()
        self._sessions: dict[str, dict[str, Any]] = {}

    def create(self, title: str = "") -> dict[str, Any]:
        """创建一个拥有独立模型上下文和 MCP 会话的页面对话。"""
        if not isinstance(title, str):
            return {"ok": False, "error": "title 必须是字符串"}
        title = title.strip()
        if len(title) > 60:
            return {"ok": False, "error": "title 最多 60 字符"}
        with self._lock:
            if len(self._sessions) >= self.max_sessions:
                return {
                    "ok": False,
                    "error": f"最多同时保留 {self.max_sessions} 个对话，请先关闭不用的对话",
                }
            session_id = f"chat-{uuid4().hex}"
            display_title = title or f"DDS 对话 {len(self._sessions) + 1}"
            agent = WebChatAgent(
                self.project_root, self.dds_host, self.dds_port, self.settings_provider
            )
            record = {
                "session_id": session_id,
                "title": display_title,
                "created_at": datetime.now().strftime("%H:%M:%S"),
                "agent": agent,
            }
            self._sessions[session_id] = record
            return {"ok": True, **self._public(record)}

    @staticmethod
    def _public(record: dict[str, Any]) -> dict[str, Any]:
        """移除内部 agent 对象，只返回可序列化的对话摘要。"""
        agent: WebChatAgent = record["agent"]
        history = agent.history()
        return {
            "session_id": record["session_id"],
            "title": record["title"],
            "created_at": record["created_at"],
            "message_count": len(history.get("messages", [])),
            "mcp_connected": history.get("mcp_connected", False),
            "model": history.get("model"),
        }

    def list(self) -> dict[str, Any]:
        """列出当前会话池内的全部对话摘要。"""
        with self._lock:
            records = list(self._sessions.values())
        return {
            "ok": True,
            "count": len(records),
            "max_sessions": self.max_sessions,
            "sessions": [self._public(record) for record in records],
        }

    def get(self, session_id: str) -> WebChatAgent | None:
        """按会话编号查找 agent；无效或已关闭编号返回 None。"""
        if not isinstance(session_id, str) or not session_id.startswith("chat-"):
            return None
        with self._lock:
            record = self._sessions.get(session_id)
            return record["agent"] if record is not None else None

    def rename(self, session_id: str, title: str) -> dict[str, Any]:
        """修改一个页面对话的显示名称，不重建其模型或 MCP 会话。"""
        if not isinstance(title, str):
            return {"ok": False, "error": "title 必须是字符串"}
        title = title.strip()
        if not title:
            return {"ok": False, "error": "对话名称不能为空"}
        if len(title) > 60:
            return {"ok": False, "error": "title 最多 60 字符"}
        with self._lock:
            record = self._sessions.get(session_id)
            if record is None:
                return {"ok": False, "error": "对话不存在"}
            record["title"] = title
            return {"ok": True, **self._public(record)}

    def close_session(self, session_id: str) -> dict[str, Any]:
        """从注册表移除一个对话并释放其 MCP 子进程。"""
        with self._lock:
            record = self._sessions.pop(session_id, None)
        if record is None:
            return {"ok": False, "error": "对话不存在"}
        record["agent"].close()
        return {"ok": True, "session_id": session_id}

    def close(self) -> None:
        """关闭池中所有对话，供 HTTP 服务退出时统一清理。"""
        with self._lock:
            records = list(self._sessions.values())
            self._sessions.clear()
        for record in records:
            record["agent"].close()
