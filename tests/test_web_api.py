"""Vue Demo HTTP 门面的离线协议映射测试，不启动任何端口或 DDSService。"""

import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from web_api import ApiError, DdsWebFacade


class _Service:
    """记录 Web 门面转发结果的内存协议客户端。"""

    def __init__(self):
        self.calls = []

    def request(self, operation, argument=None):
        self.calls.append((operation, argument))
        if operation == "get_participant_entities":
            return {
                "ok": True,
                "result": {
                    "entities": {
                        "publisher_ids": [3],
                        "subscriber_ids": [4],
                    }
                },
            }
        if operation == "list_datawriters":
            return {
                "ok": True,
                "writers": [
                    {
                        "writer_id": 5,
                        "publisher_id": 3,
                        "topic_id": 7,
                        "type_name": "Demo",
                    }
                ],
            }
        if operation == "list_datareaders":
            return {
                "ok": True,
                "readers": [
                    {
                        "reader_id": 6,
                        "subscriber_id": 4,
                        "topic_id": 7,
                        "type_name": "Demo",
                    }
                ],
            }
        return {"ok": True, "operation": operation}

    def prepare_idl(self, idl_text, request_id):
        self.calls.append(("PREPARE", idl_text, request_id))
        return {"ok": True, "status": "accepted", "task_id": "task-1"}


class WebApiFacadeTests(unittest.TestCase):
    def setUp(self):
        self.facade = DdsWebFacade("127.0.0.1", 45890)
        self.service = _Service()
        self.facade.client = self.service

    def test_idl_submission_keeps_topic_out_of_prepare(self):
        result = self.facade.prepare_idl(
            {"idl_text": "struct Demo { long id; };", "request_id": "web-idl-1"}
        )
        self.assertEqual(result["status"], "accepted")
        self.assertEqual(
            self.service.calls,
            [("PREPARE", "struct Demo { long id; };", "web-idl-1")],
        )

    def test_take_zero_is_sync_and_waiting_take_has_request_id(self):
        self.facade.action(
            {"action": "take_data", "params": {"reader_id": 3, "timeout_ms": 0}}
        )
        self.facade.action(
            {
                "action": "take_data",
                "params": {"reader_id": 3, "timeout_ms": 5000, "request_id": "web-take-1"},
            }
        )
        self.assertEqual(
            self.service.calls,
            [("take_json", 3), ("take_json", "3 5000 web-take-1")],
        )

    def test_action_is_allowlisted_and_ids_are_strict(self):
        with self.assertRaises(ApiError):
            self.facade.action({"action": "shutdown", "params": {}})
        with self.assertRaises(ApiError):
            self.facade.action(
                {"action": "delete_datareader", "params": {"reader_id": True}}
            )

    def test_snapshot_collects_endpoint_topic_bindings(self):
        result = self.facade.snapshot(2)
        self.assertEqual(result["writers"][0]["topic_id"], 7)
        self.assertEqual(result["readers"][0]["topic_id"], 7)
        self.assertIn(("list_datawriters", 3), self.service.calls)
        self.assertIn(("list_datareaders", 4), self.service.calls)
        self.assertIn(("get_resource_metrics", None), self.service.calls)
        self.assertIn(("list_domains", None), self.service.calls)
        self.assertIn(("list_participants", -1), self.service.calls)

    def test_store_type_adapter_validates_and_saves_dll_under_work(self):
        """浏览器只能上传合法 DLL 文件名，且文件最终落在受控目录。"""
        content = b"MZ\x00\x00type-adapter"
        with tempfile.TemporaryDirectory() as directory:
            upload_root = Path(directory)
            with patch("web_api.TYPE_ADAPTER_UPLOAD_ROOT", upload_root):
                result = self.facade.store_type_adapter("Demo.dll", content)
                saved_path = Path(result["dll_path"])

                self.assertTrue(result["ok"])
                self.assertEqual(saved_path.parent, upload_root.resolve())
                self.assertEqual(saved_path.read_bytes(), content)

                with self.assertRaises(ApiError):
                    self.facade.store_type_adapter("../Demo.dll", content)
                with self.assertRaises(ApiError):
                    self.facade.store_type_adapter("Demo.txt", content)
                with self.assertRaises(ApiError):
                    self.facade.store_type_adapter("Invalid.dll", b"not-a-dll")


if __name__ == "__main__":
    unittest.main()
