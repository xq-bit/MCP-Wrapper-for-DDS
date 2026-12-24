"""DDSService TCP 客户端的本地输入边界测试，不创建套接字或占用端口。"""

import unittest

from mcp_tools.service_client import DdsServiceClient


class DdsServiceClientValidationTests(unittest.TestCase):
    """验证危险输入会在连接网络前被拒绝。"""

    def setUp(self):
        """每个用例使用独立客户端配置，避免共享可变状态。"""
        self.client = DdsServiceClient()

    def test_operation_must_be_one_protocol_token(self):
        """操作名中的空白可能改变协议分词，必须直接拒绝。"""
        with self.assertRaises(ValueError):
            self.client.request("list_tasks extra")

    def test_regular_command_rejects_line_breaks(self):
        """普通参数不能注入第二条换行分帧命令。"""
        with self.assertRaises(ValueError):
            self.client.request("load_adapter", "bad.dll\nshutdown")

    def test_prepare_request_id_must_be_ascii_token(self):
        """PREPARE 头按 ASCII 编码，因此非 ASCII ID 必须给出明确参数错误。"""
        with self.assertRaises(ValueError):
            self.client.prepare_idl("struct A { long id; };", "中文编号")


if __name__ == "__main__":
    unittest.main()
