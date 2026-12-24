"""固定工具回答的离线测试，不连接模型 API、MCP 或 DDSService。"""

import unittest

from chat_model_support import (
    SYSTEM_PROMPT,
    fixed_tool_answer,
    selection_context,
    should_remember_tool_fact,
)


class FixedToolAnswerTests(unittest.TestCase):
    def test_prompt_contains_generic_tool_selection_contract(self):
        """提示词应表达通用规则，不能堆积针对单个误选案例的映射。"""
        self.assertIn("名称、描述和参数 Schema 是唯一依据", SYSTEM_PROMPT)
        self.assertIn("必须同时匹配用户要求的动作和目标对象", SYSTEM_PROMPT)
        self.assertIn("全部必填参数", SYSTEM_PROMPT)
        self.assertIn("不得先调用其他工具补参数", SYSTEM_PROMPT)
        self.assertNotIn("delete_publisher", SYSTEM_PROMPT)
        self.assertNotIn("create_datawriter", SYSTEM_PROMPT)

    def test_previous_request_is_reference_not_an_executable_user_message(self):
        """上一轮查询不能与当前删除请求并列成为两个可执行 user 消息。"""
        context = selection_context(
            [
                {"role": "system", "content": SYSTEM_PROMPT},
                {"role": "user", "content": "查询参与者1的状态"},
                {"role": "user", "content": "删除发布者2"},
            ],
            [],
        )
        executable = [item for item in context if item["role"] == "user"]
        self.assertEqual(executable, [{"role": "user", "content": "删除发布者2"}])
        references = [
            item["content"]
            for item in context
            if item["role"] == "assistant" and "上一条请求" in item["content"]
        ]
        self.assertEqual(len(references), 1)
        self.assertIn("查询参与者1的状态", references[0])
        self.assertIn("不能覆盖或替代当前请求", references[0])

    def test_failed_or_data_plane_results_are_not_reused_as_facts(self):
        """旧失败和收发结果不能阻止用户再次发起真实 DDS 操作。"""
        self.assertFalse(
            should_remember_tool_fact(
                "create_datawriter", '{"ok":false,"error":"writer not found"}'
            )
        )
        self.assertFalse(
            should_remember_tool_fact(
                "publish_data", '{"ok":true,"writer_id":1}'
            )
        )
        self.assertTrue(
            should_remember_tool_fact(
                "create_datawriter", '{"ok":true,"writer_id":1}'
            )
        )

    def test_success_answer_contains_created_entity_id(self):
        answer = fixed_tool_answer(
            "create_subscriber",
            '{"ok":true,"operation":"create_subscriber","subscriber_id":7}',
        )
        self.assertEqual(answer, "Subscriber 创建成功。订阅者编号为 7。")
        participant = fixed_tool_answer(
            "create_domain_participant",
            '{"ok":true,"operation":"create_domain_participant",'
            '"participant_id":3,"domain_id":11}',
        )
        self.assertIn("参与者编号为 3", participant)
        self.assertIn("域编号为 11", participant)

    def test_failure_uses_backend_detail_without_model_rewrite(self):
        answer = fixed_tool_answer(
            "publish_data",
            (
                '{"ok":false,"operation":"publish_json","return_code":3,'
                '"detail":"missing or invalid field: id"}'
            ),
        )
        self.assertEqual(answer, "数据发布失败：missing or invalid field: id")

    def test_take_answer_preserves_received_json(self):
        answer = fixed_tool_answer(
            "take_data",
            (
                '{"ok":true,"operation":"take_json","reader_id":1,'
                '"data":{"id":1,"value":22,"name":"sensor"}}'
            ),
        )
        self.assertIn("字段“id”的值为 1", answer)
        self.assertIn("字段“name”的值为 sensor", answer)

    def test_accepted_and_completed_task_have_fixed_messages(self):
        accepted = fixed_tool_answer(
            "take_data",
            '{"ok":true,"status":"accepted","task_id":"task-1"}',
        )
        self.assertIn("任务编号为 task-1", accepted)
        completed = fixed_tool_answer(
            "take_data",
            (
                '{"ok":true,"status":"succeeded","task_id":"task-1",'
                '"result":{"ok":true,"operation":"take_json","reader_id":1,'
                '"data":{"id":2}}}'
            ),
        )
        self.assertIn("后台任务 task-1 已完成", completed)
        self.assertIn("字段“id”的值为 2", completed)

    def test_participant_query_is_rendered_as_fixed_chinese_summary(self):
        answer = fixed_tool_answer(
            "list_domain_participants",
            (
                '{"ok":true,"operation":"list_domain_participants","count":2,'
                '"participants":[{"participant_id":1,"domain_id":67,'
                '"state":"enabled","topic_count":1},{"participant_id":2,'
                '"domain_id":67,"state":"enabled","topic_count":1}]}'
            ),
        )
        self.assertIn("当前共有 2 个本地域参与者", answer)
        self.assertIn("参与者 1 位于 67 号域", answer)
        self.assertIn("参与者 2 位于 67 号域", answer)
        self.assertNotIn("participant_id", answer)
        self.assertNotIn('"participants"', answer)

    def test_writer_and_reader_queries_show_exact_parent_relationship(self):
        writer_answer = fixed_tool_answer(
            "list_datawriters",
            (
                '{"ok":true,"operation":"list_datawriters","publisher_id":1,'
                '"participant_id":1,"count":1,"writers":[{"writer_id":3,'
                '"publisher_id":1,"topic_id":2,"type_name":"TestA"}]}'
            ),
        )
        self.assertIn("Publisher 1 当前共有 1 个本地 DataWriter", writer_answer)
        self.assertIn("DataWriter 3 使用 Topic 2", writer_answer)
        self.assertNotIn('"writers"', writer_answer)

        reader_answer = fixed_tool_answer(
            "list_datareaders",
            (
                '{"ok":true,"operation":"list_datareaders","subscriber_id":4,'
                '"participant_id":2,"count":0,"readers":[]}'
            ),
        )
        self.assertEqual(
            reader_answer,
            "Subscriber 4 当前没有本地 DataReader。",
        )

    def test_qos_query_is_rendered_as_chinese_fields(self):
        answer = fixed_tool_answer(
            "get_datawriter_qos",
            (
                '{"ok":true,"operation":"get_datawriter_qos","writer_id":3,'
                '"qos":{"reliability":{"kind":"RELIABLE"},'
                '"history":{"kind":"KEEP_LAST","depth":10}}}'
            ),
        )
        self.assertIn("数据写入器编号为 3", answer)
        self.assertIn("可靠性", answer)
        self.assertIn("历史缓存", answer)
        self.assertNotIn('"qos"', answer)

    def test_reader_resource_status_is_rendered_without_raw_json(self):
        answer = fixed_tool_answer(
            "get_datareader_status",
            (
                '{"ok":true,"operation":"get_datareader_status","reader_id":7,'
                '"sample_rejected":{"total_count":2,"total_count_change":1,'
                '"last_reason":1,"last_reason_name":"BY_INSTANCE_LIMIT"},'
                '"sample_lost":{"total_count":3,"total_count_change":2}}'
            ),
        )
        self.assertIn("样本拒绝状态", answer)
        self.assertIn("样本丢失状态", answer)
        self.assertIn("BY_INSTANCE_LIMIT", answer)
        self.assertNotIn('"sample_rejected"', answer)

    def test_resource_metrics_are_rendered_as_a_chinese_summary(self):
        answer = fixed_tool_answer(
            "get_resource_metrics",
            (
                '{"ok":true,"operation":"get_resource_metrics",'
                '"service":{"pid":42,"uptime_ms":90000,"cpu_percent":1.25,'
                '"working_set_bytes":1048576,"thread_count":8,"handle_count":20},'
                '"dds_resources":{"domain_count":1,"participant_count":2,'
                '"topic_count":3,"publisher_count":1,"subscriber_count":1,'
                '"writer_count":1,"reader_count":1},'
                '"tasks":{"queued":0,"running":1,"worker_count":16},'
                '"events":{"buffered":2,"capacity":512},'
                '"control_plane":{"requests":10,"succeeded":9,"failed":1}}'
            ),
        )
        self.assertIn("进程 42 已运行 90 秒", answer)
        self.assertIn("2 个参与者", answer)
        self.assertIn("控制面累计请求 10 次", answer)
        self.assertNotIn('"dds_resources"', answer)


if __name__ == "__main__":
    unittest.main()
