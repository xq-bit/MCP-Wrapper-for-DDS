"""Web 对话 Agent 的离线生命周期测试，不启动 MCP 子进程、模型 API 或 DDSService。"""

import unittest
import threading
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import patch

from web_chat_agent import WebChatAgent, WebChatSessionPool, _text_tool_call


class _StdioContext:
    async def __aenter__(self):
        return object(), object()

    async def __aexit__(self, exc_type, exc, traceback):
        return False


class _Session:
    def __init__(self, tools=None):
        self.tools = tools or []
        self.calls = []

    async def __aenter__(self):
        return self

    async def __aexit__(self, exc_type, exc, traceback):
        return False

    async def initialize(self):
        return None

    async def list_tools(self):
        return SimpleNamespace(tools=self.tools)

    async def call_tool(self, name, arguments):
        self.calls.append((name, arguments))
        return SimpleNamespace(
            content=[SimpleNamespace(text='{"ok":true,"subscriber_id":7}')]
        )


class _Model:
    def __init__(self):
        self.message_counts = []
        self.think_values = []

    def chat(self, **kwargs):
        self.message_counts.append(len(kwargs.get("messages", [])))
        self.think_values.append(kwargs.get("think"))
        return SimpleNamespace(
            message=SimpleNamespace(content="你好，我已连接 MCP。", tool_calls=[])
        )


class _TextToolModel:
    def __init__(self):
        self.calls = 0

    def chat(self, **kwargs):
        self.calls += 1
        if self.calls == 1:
            return SimpleNamespace(
                message=SimpleNamespace(
                    content=(
                        '{"name":"create_subscriber",'
                        '"arguments":{"participant_id":2}}'
                    ),
                    tool_calls=[],
                )
            )
        return SimpleNamespace(
            message=SimpleNamespace(content="Subscriber 创建成功，ID 为 7。", tool_calls=[])
        )


class _PoolAgent:
    def __init__(self, *args):
        self.closed = False

    def history(self):
        return {"messages": [], "mcp_connected": True, "model": "test-model"}

    def close(self):
        self.closed = True


class WebChatAgentTests(unittest.TestCase):
    def test_configuration_changes_apply_to_next_request_without_losing_history(self):
        settings = [('old-key', 'https://old.test/v1', 'old-model', 120)]
        entered, release = threading.Event(), threading.Event()
        requests = []
        class Client:
            def __init__(self, key, base, timeout):
                self.key, self.base = key, base
            def chat(self, **kwargs):
                requests.append((self.key, self.base, kwargs['model']))
                if len(requests) == 1:
                    entered.set()
                    release.wait(3)
                return SimpleNamespace(message=SimpleNamespace(content='完成', tool_calls=[]))
        with (patch('web_chat_agent.stdio_client', return_value=_StdioContext()),
              patch('web_chat_agent.ClientSession', return_value=_Session()),
              patch('web_chat_agent.SiliconFlowChatClient', Client)):
            agent = WebChatAgent(Path.cwd(), '127.0.0.1', 45890, lambda: settings[0])
            try:
                worker = threading.Thread(target=lambda: agent.ask('first'))
                worker.start()
                self.assertTrue(entered.wait(2))
                settings[0] = ('new-key', 'https://new.test/v1', 'new-model', 120)
                self.assertEqual(agent.history()['model'], 'new-model')
                release.set()
                worker.join(3)
                self.assertTrue(agent.ask('second')['ok'])
                self.assertEqual(requests, [('old-key', 'https://old.test/v1', 'old-model'),
                                            ('new-key', 'https://new.test/v1', 'new-model')])
                self.assertEqual(len(agent.history()['messages']), 4)
                self.assertTrue(agent.history()['mcp_connected'])
            finally:
                release.set()
                agent.close()

    def test_persistent_session_chat_history_and_clean_shutdown(self):
        with (
            patch("web_chat_agent.stdio_client", return_value=_StdioContext()),
            patch("web_chat_agent.ClientSession", return_value=_Session()),
        ):
            agent = WebChatAgent(Path.cwd(), "127.0.0.1", 45890)
            try:
                agent._model_client = _Model()
                self.assertTrue(agent.history()["mcp_connected"])
                response = agent.ask("你好")
                self.assertTrue(response["ok"])
                self.assertEqual([item["role"] for item in response["history"]], ["user", "assistant"])
                # 供应商专用的 think/options 参数不应再传给 OpenAI 兼容客户端。
                self.assertEqual(agent._model_client.think_values, [None])
            finally:
                agent.close()

    def test_tool_selection_context_does_not_grow_with_full_history(self):
        with (
            patch("web_chat_agent.stdio_client", return_value=_StdioContext()),
            patch("web_chat_agent.ClientSession", return_value=_Session()),
        ):
            agent = WebChatAgent(Path.cwd(), "127.0.0.1", 45890)
            try:
                model = _Model()
                agent._model_client = model
                for index in range(8):
                    self.assertTrue(agent.ask(f"普通对话 {index}")["ok"])
                # 一个 system 消息加当前请求附近的两条 user/assistant 消息。
                self.assertLessEqual(model.message_counts[-1], 3)
                self.assertEqual(len(agent.history()["messages"]), 16)
            finally:
                agent.close()

    def test_exact_text_tool_json_is_executed_after_strict_validation(self):
        tool = SimpleNamespace(
            name="create_subscriber",
            description="在参与者下创建订阅者",
            inputSchema={"type": "object"},
        )
        session = _Session([tool])
        with (
            patch("web_chat_agent.stdio_client", return_value=_StdioContext()),
            patch("web_chat_agent.ClientSession", return_value=session),
        ):
            agent = WebChatAgent(Path.cwd(), "127.0.0.1", 45890)
            try:
                model = _TextToolModel()
                agent._model_client = model
                response = agent.ask("为 2 号参与者创建订阅者")
                self.assertTrue(response["ok"])
                self.assertEqual(model.calls, 1)
                self.assertEqual(
                    session.calls,
                    [("create_subscriber", {"participant_id": 2})],
                )
                self.assertEqual(
                    response["message"]["tool_call"]["mode"],
                    "strict_text_fallback",
                )
            finally:
                agent.close()

    def test_text_tool_json_rejects_prose_unknown_tools_and_extra_fields(self):
        allowed = {"create_subscriber"}
        self.assertEqual(
            _text_tool_call(
                '{"name":"create_subscriber","arguments":{"participant_id":2}}',
                allowed,
            ),
            ("create_subscriber", {"participant_id": 2}),
        )
        self.assertIsNone(
            _text_tool_call(
                '调用：{"name":"create_subscriber","arguments":{"participant_id":2}}',
                allowed,
            )
        )
        self.assertIsNone(
            _text_tool_call('{"name":"unknown","arguments":{}}', allowed)
        )
        self.assertIsNone(
            _text_tool_call(
                '{"name":"create_subscriber","arguments":{},"extra":true}',
                allowed,
            )
        )

    def test_query_results_are_not_remembered_as_long_lived_facts(self):
        with (
            patch("web_chat_agent.stdio_client", return_value=_StdioContext()),
            patch("web_chat_agent.ClientSession", return_value=_Session()),
        ):
            agent = WebChatAgent(Path.cwd(), "127.0.0.1", 45890)
            try:
                agent._remember_tool_result(
                    "list_datawriters",
                    {"publisher_id": 1},
                    '{"ok":true,"writers":[]}',
                )
                self.assertEqual(agent._tool_facts, [])

                agent._remember_tool_result(
                    "create_datawriter",
                    {"publisher_id": 1, "topic_id": 2},
                    '{"ok":true,"writer_id":3}',
                )
                self.assertEqual(len(agent._tool_facts), 1)
                self.assertIn("create_datawriter", agent._tool_facts[0])
            finally:
                agent.close()

    def test_session_pool_isolates_and_closes_conversations(self):
        with patch("web_chat_agent.WebChatAgent", _PoolAgent):
            pool = WebChatSessionPool(Path.cwd(), "127.0.0.1", 45890, max_sessions=2)
            first = pool.create("接收端")
            second = pool.create("发送端")
            self.assertTrue(first["ok"] and second["ok"])
            self.assertNotEqual(first["session_id"], second["session_id"])
            first_agent = pool.get(first["session_id"])
            second_agent = pool.get(second["session_id"])
            self.assertIsNot(first_agent, second_agent)
            self.assertFalse(pool.create("第三个")["ok"])
            renamed = pool.rename(first["session_id"], "一号接收端")
            self.assertTrue(renamed["ok"])
            self.assertEqual(renamed["title"], "一号接收端")
            self.assertEqual(pool.list()["sessions"][0]["title"], "一号接收端")
            self.assertFalse(pool.rename(first["session_id"], "  ")["ok"])
            pool.close_session(first["session_id"])
            self.assertTrue(first_agent.closed)
            self.assertIsNone(pool.get(first["session_id"]))
            pool.close()
            self.assertTrue(second_agent.closed)


if __name__ == "__main__":
    unittest.main()
