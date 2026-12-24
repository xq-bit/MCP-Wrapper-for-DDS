"""事件传输测试：工具参数、SSE 重连游标、后端重启和多个观察者的独立读取。"""
import io
import unittest
from unittest.mock import patch

from mcp_tools.subscription_tools import register_subscription_tools
from mcp_tools.topic_tools import register_topic_tools
from web_events import parse_cursor, serve_events


class Host:
    def __init__(self): self.tools = {}
    def tool(self):
        def register(fn):
            self.tools[fn.__name__] = fn
            return fn
        return register


class LiveTests(unittest.TestCase):
    def test_streaming_rejects_ambiguous_inputs(self):
        host = Host()
        from unittest.mock import Mock
        client = Mock()
        register_subscription_tools(host, client)
        host.tools["set_reader_streaming"](2, True)
        client.request.assert_called_once_with("set_reader_streaming", "2 1")
        for value in (1, "true", None):
            with self.assertRaises(ValueError):
                host.tools["set_reader_streaming"](2, value)
        with self.assertRaises(ValueError):
            host.tools["set_reader_streaming"](True, False)

    def test_discovery_requires_observer(self):
        host = Host()
        from unittest.mock import Mock
        client = Mock()
        register_topic_tools(host, client)
        response = host.tools["list_discovered_topics"](0)
        self.assertFalse(response["ok"])
        client.request.assert_not_called()
        host.tools["list_discovered_topics"](3)
        self.assertEqual(client.request.call_args.args, ("list_discovered_topics", 3))

    def test_cursor_validation(self):
        self.assertEqual(parse_cursor("123:42"), ("123", 42))
        for invalid in ("1:-1", "x\npoll:1", "123:999999999999999999999"):
            with self.assertRaises(ValueError):
                parse_cursor(invalid)

    def test_sse_resets_cursor_and_reports_gap(self):
        from unittest.mock import Mock
        handler = Mock()
        handler.headers = {"Last-Event-ID": "111:999"}
        handler.wfile = io.BytesIO()
        stream = Mock()
        stream.receive.side_effect = [
            {"ok": True, "operation": "subscribe_events", "stream_id": "222", "next_cursor": 999},
            {"ok": True, "stream_id": "222", "lost_events": 3,
             "events": [{"event_id": 4, "event": {"type": "sample", "data": {"id": 1}}}]},
            {"ok": False, "error": "stopped"},
        ]
        with patch("web_events.DdsEventStream", return_value=stream):
            serve_events(handler, "127.0.0.1", 45890)
        stream.open.assert_called_once_with(999)
        output = handler.wfile.getvalue().decode()
        self.assertIn("event: reset", output)
        self.assertIn("event: gap", output)
        self.assertIn("id: 222:4", output)
        self.assertIn("event: backend_error", output)
