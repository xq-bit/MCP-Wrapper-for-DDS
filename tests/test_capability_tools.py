"""发布/订阅 MCP 工具的纯 Python 单元测试。

测试使用假 FastMCP 注册器和假 DDSService，因此不会加载 DLL、创建 DDS 实体或
占用端口。目标是验证工具集合、参数校验及 TCP 命令拼接是否稳定。
"""

import json
import inspect
import math
import unittest

from mcp_tools.publication_tools import register_publication_tools
from mcp_tools.subscription_tools import register_subscription_tools
from mcp_tools.adapter_tools import register_adapter_tools
from mcp_tools.topic_tools import register_topic_tools
from mcp_tools.monitoring_tools import register_monitoring_tools


class _Host:
    """只实现 ``@mcp.tool()`` 注册行为的最小测试替身。"""
    def __init__(self):
        self.tools = {}

    def tool(self):
        def decorate(function):
            self.tools[function.__name__] = function
            return function

        return decorate


class _Service:
    """记录请求而不联网，用于断言工具最终发送的协议参数。"""
    def __init__(self):
        self.calls = []

    def request(self, operation, argument=None):
        self.calls.append((operation, argument))
        return {"ok": True, "operation": operation}


class CapabilityToolTests(unittest.TestCase):
    """覆盖订阅 ID 转发、边界校验和发布 JSON 编码。"""
    def test_subscription_tools_forward_ids(self):
        """订阅工具应注册完整，并按服务协议拼接实体 ID 与超时。"""
        host = _Host()
        service = _Service()
        register_subscription_tools(host, service)

        self.assertEqual(
            set(host.tools),
            {"create_subscriber", "list_datareaders", "get_subscriber_qos",
             "set_subscriber_qos", "get_datareader_qos", "set_datareader_qos", "get_datareader_status", "delete_subscriber",
             "create_datareader", "delete_datareader", "take_data", "set_reader_streaming"},
        )

    def test_resource_monitoring_forwards_one_read_only_command(self):
        """资源监控工具不接收参数，也不在 Python 侧拼装虚假指标。"""
        host = _Host()
        service = _Service()
        register_monitoring_tools(host, service)

        result = host.tools["get_resource_metrics"]()

        self.assertTrue(result["ok"])
        self.assertEqual(service.calls, [("get_resource_metrics", None)])

    def test_entity_owners_require_explicit_participant(self):
        """不能用默认 Participant 让模型在参数缺失时静默操作 1 号实体。"""
        host = _Host()
        service = _Service()
        register_publication_tools(host, service)
        register_subscription_tools(host, service)
        register_adapter_tools(host, service)
        for tool_name in (
            "create_publisher",
            "create_subscriber",
        ):
            signature = inspect.signature(host.tools[tool_name])
            self.assertIs(
                signature.parameters["participant_id"].default,
                inspect.Parameter.empty,
            )
        unload_signature = inspect.signature(host.tools["unload_type_adapter"])
        self.assertIs(
            unload_signature.parameters["type_name"].default,
            inspect.Parameter.empty,
        )
        host.tools["create_subscriber"](4)
        host.tools["list_datareaders"](2)
        host.tools["get_subscriber_qos"](2)
        host.tools["create_datareader"](2, 8)
        host.tools["get_datareader_qos"](9)
        host.tools["get_datareader_status"](9)
        host.tools["take_data"](9, 30000, "case-take")
        self.assertEqual(
            service.calls,
            [("create_subscriber", "4 {}"),
             ("list_datareaders", 2),
             ("get_subscriber_qos", 2),
             ("create_datareader", "2 8 {}"),
             ("get_datareader_qos", 9),
             ("get_datareader_status", 9),
             ("take_json", "9 30000 case-take")],
        )

    def test_create_entities_encode_optional_qos(self):
        """五类实体创建工具应使用同一种紧凑 QoS JSON 编码。"""
        host = _Host()
        service = _Service()
        register_topic_tools(host, service)
        register_publication_tools(host, service)
        register_subscription_tools(host, service)

        host.tools["create_topic"](
            1,
            "Sensor",
            "SENSOR_TOPIC",
            {"reliability": {"kind": "RELIABLE"}},
            "qos-topic",
        )
        host.tools["create_publisher"](
            1, {"partition": {"names": ["factory-a"]}}
        )
        host.tools["create_datawriter"](
            2, 3, {"publish_mode": {"kind": "ASYNCHRONOUS"}}
        )
        host.tools["create_subscriber"](
            1, {"partition": {"names": ["factory-a"]}}
        )
        host.tools["create_datareader"](
            4,
            3,
            {"time_based_filter": {"minimum_separation": {"milliseconds": 50}}},
        )

        self.assertEqual(
            service.calls,
            [
                (
                    "create_topic",
                    '1 Sensor SENSOR_TOPIC {"reliability":{"kind":"RELIABLE"}}',
                ),
                (
                    "create_publisher",
                    '1 {"partition":{"names":["factory-a"]}}',
                ),
                (
                    "create_datawriter",
                    '2 3 {"publish_mode":{"kind":"ASYNCHRONOUS"}}',
                ),
                (
                    "create_subscriber",
                    '1 {"partition":{"names":["factory-a"]}}',
                ),
                (
                    "create_datareader",
                    '4 3 {"time_based_filter":{"minimum_separation":{"milliseconds":50}}}',
                ),
            ],
        )

    def test_create_entity_rejects_non_object_qos(self):
        """QoS 必须是对象，不能把字符串或数组原样送入协议。"""
        host = _Host()
        register_publication_tools(host, _Service())
        with self.assertRaises(ValueError):
            host.tools["create_publisher"](1, ["RELIABLE"])

    def test_subscription_rejects_invalid_id(self):
        """布尔值、非正 ID 和越界超时不得进入 DDSService。"""
        host = _Host()
        register_subscription_tools(host, _Service())
        with self.assertRaises(ValueError):
            host.tools["take_data"](0)
        with self.assertRaises(ValueError):
            host.tools["create_datareader"](True, 1)
        with self.assertRaises(ValueError):
            host.tools["take_data"](1, 600001)

    def test_publication_uses_compact_finite_json(self):
        """发布负载应是紧凑标准 JSON，并拒绝 JSON 不支持的 NaN。"""
        host = _Host()
        service = _Service()
        register_publication_tools(host, service)
        self.assertIn("list_datawriters", host.tools)
        host.tools["list_datawriters"](1)
        self.assertEqual(service.calls[-1], ("list_datawriters", 1))
        host.tools["publish_data"](3, {"name": "sensor", "value": 1.5})
        self.assertEqual(
            service.calls[-1],
            ("publish_json", '3 {"name":"sensor","value":1.5}'),
        )
        with self.assertRaises(ValueError):
            host.tools["publish_data"](3, {"value": math.nan})


if __name__ == "__main__":
    unittest.main()
