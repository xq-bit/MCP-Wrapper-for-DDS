"""域与 DomainParticipant MCP 工具的无网络单元测试。

这里只测试 FastMCP 注册函数和输入边界；原生 Participant 生命周期由完整链路测试
覆盖。FakeDdsService 保存调用记录，确保非法参数不会意外抵达 C++ 后端。
"""

import inspect
import unittest

from mcp_tools.domain_participant_tools import register_domain_participant_tools


class FakeMcp:
    """收集被装饰函数的 FastMCP 最小替身。"""
    def __init__(self):
        self.tools = {}

    def tool(self):
        def register(function):
            self.tools[function.__name__] = function
            return function

        return register


class FakeDdsService:
    """模拟成功响应，并保留每次 operation/argument 供断言。"""
    def __init__(self):
        self.requests = []

    def request(self, operation, argument=None):
        self.requests.append((operation, argument))
        return {"ok": True, "operation": operation, "argument": argument}


class DomainParticipantToolsTests(unittest.TestCase):
    """验证域参与者工具、参数转发和参数错误结构。"""
    def setUp(self):
        """为每个测试创建独立注册表和调用记录，防止用例互相污染。"""
        self.mcp = FakeMcp()
        self.service = FakeDdsService()
        register_domain_participant_tools(self.mcp, self.service)

    def test_registers_only_domain_participant_tools(self):
        """域模块不应偷偷注册 Topic 或其他模块工具。"""
        self.assertEqual(
            set(self.mcp.tools),
            {
                "list_dds_domains",
                "create_domain_participant",
                "list_domain_participants",
                "list_discovered_participants",
                "get_domain_participant",
                "get_domain_participant_entities",
                "delete_domain_participant",
            },
        )

    def test_create_forwards_domain(self):
        """创建工具只向后端发送 Domain ID。"""
        response = self.mcp.tools["create_domain_participant"](7)
        self.assertTrue(response["ok"])
        self.assertEqual(
            self.service.requests[-1],
            ("create_participant", 7),
        )

    def test_list_domains_has_no_protocol_argument(self):
        """域列表查询不需要额外协议参数。"""
        self.mcp.tools["list_dds_domains"]()
        self.assertEqual(self.service.requests[-1], ("list_domains", None))

    def test_synchronous_tools_do_not_expose_request_id(self):
        """同步资源工具的 MCP Schema 不应混入异步任务标识。"""
        for tool in self.mcp.tools.values():
            self.assertNotIn("request_id", inspect.signature(tool).parameters)

    def test_list_supports_domain_filter_and_all_domains(self):
        """None 用协议内部的 -1 表示不过滤 Domain ID。"""
        self.mcp.tools["list_domain_participants"](3)
        self.assertEqual(
            self.service.requests[-1], ("list_participants", 3)
        )
        self.mcp.tools["list_domain_participants"]()
        self.assertEqual(self.service.requests[-1], ("list_participants", -1))

    def test_validation_uses_standard_error_envelope_without_transport(self):
        """非法参数在 MCP 层失败，且不产生后端请求。"""
        response = self.mcp.tools["create_domain_participant"](233)
        self.assertEqual(response["status"], "failed")
        self.assertEqual(response["error_code"], "INVALID_ARGUMENT")
        self.assertFalse(response["retryable"])
        self.assertEqual(self.service.requests, [])

        response = self.mcp.tools["get_domain_participant"](False)
        self.assertEqual(response["error_code"], "INVALID_ARGUMENT")
        self.assertEqual(self.service.requests, [])

    def test_delete_requires_an_explicit_participant_id(self):
        """删除操作不能依靠危险的默认 Participant ID。"""
        signature = inspect.signature(self.mcp.tools["delete_domain_participant"])
        self.assertIs(signature.parameters["participant_id"].default, inspect.Parameter.empty)


if __name__ == "__main__":
    unittest.main()
