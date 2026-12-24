"""异步任务及异步 IDL 提交工具的纯 Python 参数和协议测试。"""

import tempfile
import unittest
from pathlib import Path

from mcp_tools.idl_tools import register_idl_tools
from mcp_tools.task_tools import normalize_request_id, register_task_tools


class _Host:
    """收集 ``@mcp.tool()`` 装饰结果的最小 FastMCP 替身。"""

    def __init__(self):
        self.tools = {}

    def tool(self):
        def decorate(function):
            self.tools[function.__name__] = function
            return function

        return decorate


class _Service:
    """记录普通 DDSService 命令，但不建立网络连接。"""

    def __init__(self):
        self.calls = []

    def request(self, operation, argument=None):
        self.calls.append((operation, argument))
        return {"ok": True, "operation": operation}


class _IdlService(_Service):
    """记录 PREPARE 正文与 request_id，不建立真实 TCP 连接。"""

    def prepare_idl(self, idl_text, request_id):
        self.calls.append(("prepare_idl", idl_text, request_id))
        return {"ok": True, "status": "accepted", "task_id": "task-1"}


class TaskToolTests(unittest.TestCase):
    def test_registers_and_forwards_task_operations(self):
        host = _Host()
        service = _Service()
        register_task_tools(host, service)
        self.assertEqual(
            set(host.tools),
            {"get_task_status", "wait_task", "cancel_task", "list_tasks"},
        )
        host.tools["get_task_status"]("task-1")
        host.tools["wait_task"]("task-1", 250)
        host.tools["cancel_task"]("task-1")
        host.tools["list_tasks"]()
        self.assertEqual(
            service.calls,
            [
                ("get_task_status", "task-1"),
                ("wait_task", "task-1 250"),
                ("cancel_task", "task-1"),
                ("list_tasks", None),
            ],
        )

    def test_ids_and_wait_timeout_are_validated(self):
        host = _Host()
        register_task_tools(host, _Service())
        with self.assertRaises(ValueError):
            host.tools["get_task_status"]("not one token")
        with self.assertRaises(ValueError):
            host.tools["wait_task"]("task-1", 60001)
        generated = normalize_request_id()
        self.assertTrue(generated.startswith("mcp-"))
        with self.assertRaises(ValueError):
            normalize_request_id("invalid request")
        with self.assertRaises(ValueError):
            normalize_request_id("非ASCII编号")

    def test_idl_text_is_submitted_with_request_id(self):
        """直接 IDL 工具应提交异步请求，不再携带 Topic 参数。"""
        host = _Host()
        service = _IdlService()
        register_idl_tools(host, service, Path("uploads").resolve())

        idl = "struct Sensor { long id; };"
        result = host.tools["prepare_idl_for_dll"](idl, "idl-case-1")

        self.assertEqual(result["status"], "accepted")
        self.assertEqual(service.calls, [("prepare_idl", idl, "idl-case-1")])

    def test_uploaded_idl_is_submitted_as_async_text(self):
        """上传工具读取受限目录后也应走同一个异步 PREPARE 入口。"""
        with tempfile.TemporaryDirectory() as directory:
            upload_root = Path(directory).resolve()
            idl_path = upload_root / "Sample.idl"
            idl_path.write_text("struct Sample { long id; };", encoding="utf-8")
            host = _Host()
            service = _IdlService()
            register_idl_tools(host, service, upload_root)

            host.tools["prepare_uploaded_idl"](str(idl_path), "upload-case-1")

            self.assertEqual(
                service.calls,
                [("prepare_idl", "struct Sample { long id; };", "upload-case-1")],
            )


if __name__ == "__main__":
    unittest.main()
