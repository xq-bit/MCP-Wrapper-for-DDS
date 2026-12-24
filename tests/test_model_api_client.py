"""硅基流动模型客户端的离线协议测试，不发起真实网络请求。"""

import json
import os
from contextlib import redirect_stderr
from io import StringIO
import unittest
from unittest.mock import patch

from model_api_client import SiliconFlowChatClient


class _Response:
    """模拟 ``urlopen`` 返回的上下文管理器。"""

    def __init__(self, payload):
        self.payload = payload

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, traceback):
        return False

    def read(self):
        return json.dumps(self.payload).encode("utf-8")


class SiliconFlowClientTests(unittest.TestCase):
    def test_tool_call_arguments_are_converted_to_dict(self):
        """OpenAI 兼容响应中的 arguments 字符串应转换为现有 Agent 使用的字典。"""
        payload = {
            "choices": [
                {
                    "message": {
                        "content": None,
                        "tool_calls": [
                            {
                                "id": "call-1",
                                "type": "function",
                                "function": {
                                    "name": "take_data",
                                    "arguments": '{"reader_id":1,"timeout_ms":600000}',
                                },
                            }
                        ],
                    }
                }
            ]
        }
        client = SiliconFlowChatClient("test-key")
        with patch("model_api_client.urlopen", return_value=_Response(payload)) as opened:
            response = client.chat(
                model="test-model",
                messages=[{"role": "user", "content": "接收数据"}],
                tools=[{"type": "function", "function": {"name": "take_data"}}],
            )

        call = response.message.tool_calls[0]
        self.assertEqual(call.function.name, "take_data")
        self.assertEqual(call.function.arguments["reader_id"], 1)
        request = opened.call_args.args[0]
        sent = json.loads(request.data.decode("utf-8"))
        self.assertEqual(sent["tool_choice"], "auto")
        self.assertEqual(sent["temperature"], 0)

    def test_missing_api_key_fails_before_network_access(self):
        """没有 API Key 时给出明确配置错误，并且不能发出匿名请求。"""
        client = SiliconFlowChatClient("")
        with patch("model_api_client.urlopen") as opened:
            with self.assertRaisesRegex(RuntimeError, "SILICONFLOW_API_KEY"):
                client.chat(model="test", messages=[], tools=[])
        opened.assert_not_called()

    def test_debug_trace_contains_model_choice_but_never_api_key(self):
        """诊断日志可复现工具选择，同时不得泄露 Authorization。"""
        payload = {
            "choices": [
                {
                    "message": {
                        "content": None,
                        "tool_calls": [
                            {
                                "id": "call-2",
                                "type": "function",
                                "function": {
                                    "name": "create_datawriter",
                                    "arguments": '{"publisher_id":1,"topic_id":3}',
                                },
                            }
                        ],
                    }
                }
            ]
        }
        trace = StringIO()
        client = SiliconFlowChatClient("secret-test-key")
        with (
            patch.dict(os.environ, {"SILICONFLOW_DEBUG": "1"}),
            patch("model_api_client.urlopen", return_value=_Response(payload)),
            redirect_stderr(trace),
        ):
            client.chat(
                model="test-model",
                messages=[{"role": "user", "content": "添加数据写者"}],
                tools=[
                    {
                        "type": "function",
                        "function": {"name": "create_datawriter"},
                    }
                ],
            )
        output = trace.getvalue()
        self.assertIn("create_datawriter", output)
        self.assertNotIn("secret-test-key", output)


if __name__ == "__main__":
    unittest.main()
