"""交互式演示客户端：把自然语言、硅基流动 API 和本地 FastMCP 服务串起来。

数据流为 ``用户输入 -> 硅基流动选择工具 -> MCP stdio -> server.py -> DDSService``。
本文件不直接操作 DDS，也不启动 DDSService；它只启动 Python MCP 服务子进程，
并把 DDSService 的地址通过环境变量传给该进程。DDSService 需要由用户独立启动。
"""

import asyncio
import json
import os
import sys
from config_loader import load_dotenv
from pathlib import Path

from mcp import ClientSession, StdioServerParameters

load_dotenv()
from mcp.client.stdio import stdio_client
from chat_model_support import (
    QUERY_TOOLS,
    SYSTEM_PROMPT,
    TOOL_FACT_LIMIT,
    compact_tool_fact,
    fixed_tool_answer,
    json_object as tool_result_json,
    model_tools,
    selection_context,
    should_remember_tool_fact,
    text_tool_call,
    tool_result_text,
)
from model_api_client import SiliconFlowChatClient, model_settings

MODEL_HISTORY_LIMIT = 200

API_KEY, MODEL_BASE_URL, MODEL, MODEL_TIMEOUT = model_settings()
SERVER = Path(__file__).with_name("server.py")
UPLOADS = (SERVER.parent / "uploads").resolve()


async def main():
    """建立一次持续的 MCP 会话，并循环处理用户问题直到显式退出。"""
    if not API_KEY:
        print("未设置 SILICONFLOW_API_KEY。")
        print("请先在当前 PowerShell 中执行：")
        print("$env:SILICONFLOW_API_KEY = '你的 API Key'")
        return
    model_client = SiliconFlowChatClient(API_KEY, MODEL_BASE_URL, MODEL_TIMEOUT)
    # MCP's stdio transport intentionally inherits only a small allow-list of
    # environment variables. Pass the DDS endpoint explicitly so server.py
    # does not silently fall back to its default port (45890).
    dds_host = os.getenv("DDS_SERVICE_HOST", "127.0.0.1")
    dds_port = os.getenv("DDS_SERVICE_PORT", "45890")
    dds_response_timeout = os.getenv("DDS_SERVICE_RESPONSE_TIMEOUT", "610")
    # stdio_client 会启动 server.py，并通过标准输入/输出交换 MCP JSON-RPC。
    # 这里启动的是轻量 MCP 代理，不是常驻的 C++ DDSService。
    server = StdioServerParameters(
        command=os.getenv("PYTHON", sys.executable),
        args=[str(SERVER)],
        env={
            "DDS_SERVICE_HOST": dds_host,
            "DDS_SERVICE_PORT": dds_port,
            "DDS_SERVICE_RESPONSE_TIMEOUT": dds_response_timeout,
        },
    )

    async with stdio_client(server) as (read_stream, write_stream):
        async with ClientSession(read_stream, write_stream) as session:
            # 完成 MCP 握手后动态读取工具 Schema，避免客户端硬编码工具列表。
            await session.initialize()
            listed = await session.list_tools()
            tools = model_tools(listed.tools)
            print("MCP tools:", ", ".join(t["function"]["name"] for t in tools))
            print("SiliconFlow model:", MODEL)
            print("SiliconFlow API:", MODEL_BASE_URL)
            print("DDS service:", f"{dds_host}:{dds_port}")
            print("统一后端：DDSService（包含 IDL 生成、DLL 编译和 DDS 运行时）")

            # 保留实体 ID 等对话上下文，使后续“给它创建 Writer”能引用前次结果。
            # 系统提示同时约束小模型每轮只选择一个工具，防止失败时自行反复重试。
            messages = [{"role": "system", "content": SYSTEM_PROMPT}]
            tool_facts = []

            def remember_message(message):
                """保留系统提示和最近对话，避免长时间 CLI 会话无界占用内存。"""
                messages.append(message)
                if len(messages) > MODEL_HISTORY_LIMIT:
                    messages[1:] = messages[-(MODEL_HISTORY_LIMIT - 1):]

            # 模型调用串行化，避免用户请求和后台任务完成事件同时修改上下文。
            model_lock = asyncio.Lock()
            history_lock = asyncio.Lock()
            task_watchers = {}

            async def model_chat(**kwargs):
                """在线程中调用同步硅基流动客户端，并串行化模型轮次。"""
                async with model_lock:
                    return await asyncio.to_thread(model_client.chat, **kwargs)

            async def watch_task(task_id, task_operation):
                """后台轮询一个 DDSService 任务，并让模型主动说明最终结果。"""
                consecutive_errors = 0
                while True:
                    await asyncio.sleep(0.5)
                    try:
                        status_result = await session.call_tool(
                            "get_task_status", {"task_id": task_id}
                        )
                        status_text = tool_result_text(status_result)
                        status = tool_result_json(status_text)
                    except Exception as exc:
                        consecutive_errors += 1
                        if consecutive_errors < 3:
                            continue
                        print(f"\n[后台任务 {task_id} 状态查询中止：{exc}]")
                        return

                    consecutive_errors = 0
                    if not status or status.get("status") not in {
                        "succeeded", "failed", "cancelled"
                    }:
                        continue

                    completion_text = fixed_tool_answer(task_operation, status_text)
                    print(f"\n\n后台任务完成（{task_id}）：")
                    print(completion_text)
                    async with history_lock:
                        # 只保留成功且能产生后续引用对象的最终结果。
                        if should_remember_tool_fact(task_operation, status_text):
                            tool_facts.append(
                                compact_tool_fact(
                                    task_operation, {"task_id": task_id}, status_text
                                )
                            )
                            if len(tool_facts) > TOOL_FACT_LIMIT:
                                del tool_facts[:-TOOL_FACT_LIMIT]
                            remember_message(
                                {
                                    "role": "assistant",
                                    "content": completion_text,
                                }
                            )
                    return

            def start_task_watcher(payload, task_operation):
                """同一 task_id 只创建一个后台轮询协程。"""
                task_id = payload.get("task_id")
                if not isinstance(task_id, str) or not task_id or task_id in task_watchers:
                    return
                watcher = asyncio.create_task(
                    watch_task(task_id, task_operation)
                )
                task_watchers[task_id] = watcher

                def remove_finished(completed, watched_id=task_id):
                    """任务结束时移除本地 watcher 引用，避免字典持续增长。"""
                    if task_watchers.get(watched_id) is completed:
                        task_watchers.pop(watched_id, None)

                watcher.add_done_callback(remove_finished)

            async def stop_task_watchers():
                """客户端退出只停止本地轮询，不取消 DDSService 中的任务。"""
                watchers = list(task_watchers.values())
                for watcher in watchers:
                    watcher.cancel()
                if watchers:
                    await asyncio.gather(*watchers, return_exceptions=True)

            while True:
                try:
                    # input 放在线程中，后台任务轮询才能在用户继续思考/输入时运行。
                    prompt = (
                        await asyncio.to_thread(
                            input, "\n请输入问题（输入 exit/退出结束）：\n> "
                        )
                    ).strip()
                except (EOFError, KeyboardInterrupt):
                    await stop_task_watchers()
                    print("\n会话结束。")
                    return

                if prompt.lower() in {"exit", "quit", "q", "退出"}:
                    await stop_task_watchers()
                    print("会话结束。")
                    return
                if not prompt:
                    continue

                # /upload 是便捷命令，只负责把安全的本地路径改写成自然语言请求；
                # 真正读取文件及目录边界校验仍由 idl_tools 再执行一次。
                if prompt.lower().startswith("/upload "):
                    path = Path(prompt[8:].strip())
                    path = (SERVER.parent / path).resolve() if not path.is_absolute() else path.resolve()
                    if UPLOADS not in path.parents or path.suffix.lower() != ".idl" or not path.is_file():
                        print(f"只允许 uploads 下存在的 .idl 文件：{UPLOADS}")
                        continue
                    prompt = "请调用 prepare_uploaded_idl，path 使用下面的文件：" + str(path)

                async with history_lock:
                    remember_message({"role": "user", "content": prompt})
                    selection_messages = selection_context(messages, tool_facts)

                # 第一轮允许模型看到工具，让它依据用户意图产生工具调用参数。
                response = await model_chat(
                    model=MODEL,
                    messages=selection_messages,
                    tools=tools,
                )
                message = response.message
                calls = message.tool_calls or []
                fallback = None
                if not calls:
                    fallback = text_tool_call(
                        message.content,
                        {tool["function"]["name"] for tool in tools},
                    )
                if not calls and fallback is None:
                    print("\n最终回答：")
                    print(message.content)
                    async with history_lock:
                        remember_message(
                            {"role": "assistant", "content": message.content or ""}
                        )
                    continue

                # 当前 Demo 每轮只执行一个工具。短操作同步返回；IDL 构建和带等待
                # 的 take_data 会先返回 task_id，再由上面的 watcher 跟踪后台结果。
                if calls:
                    call = calls[0]
                    if len(calls) > 1:
                        print("模型请求了多个工具调用；本次只执行第一个。")
                    name = call.function.name
                    arguments = call.function.arguments
                else:
                    name, arguments = fallback
                    print("模型返回了文本工具 JSON，已通过严格校验并转为真实 MCP 调用。")
                protocol_assistant = {
                    "role": "assistant",
                    "content": message.content or "",
                    "tool_calls": [
                        {
                            "function": {
                                "name": name,
                                "arguments": arguments,
                            }
                        }
                    ],
                }
                async with history_lock:
                    remember_message(protocol_assistant)
                print(
                    f"调用 MCP 工具: {name}("
                    f"{json.dumps(arguments, ensure_ascii=False)})"
                )
                # MCP 调用进入 server.py；server.py 再通过 TCP 请求常驻 DDSService。
                result = await session.call_tool(name, arguments)
                tool_text = tool_result_text(result)
                protocol_tool = {
                    "role": "tool",
                    "tool_name": name,
                    "content": tool_text,
                }
                async with history_lock:
                    # 失败、查询、收发和删除结果不进入后续工具选择上下文。
                    if should_remember_tool_fact(name, tool_text):
                        tool_facts.append(compact_tool_fact(name, arguments, tool_text))
                        if len(tool_facts) > TOOL_FACT_LIMIT:
                            del tool_facts[:-TOOL_FACT_LIMIT]
                    remember_message(protocol_tool)

                # 工具结果由固定格式转换，避免为了润色结果再次运行模型。
                final_text = fixed_tool_answer(
                    name,
                    tool_text,
                    is_error=bool(getattr(result, "isError", False)),
                )
                print("\n最终回答：")
                print(final_text)

                # Keep only the natural-language outcome in conversation
                # history. The transient assistant/tool protocol messages are
                # not needed for selecting the next tool.
                async with history_lock:
                    # 按对象删除临时协议消息，避免后台完成事件改变列表尾部顺序。
                    if protocol_assistant in messages:
                        messages.remove(protocol_assistant)
                    if protocol_tool in messages:
                        messages.remove(protocol_tool)
                    if name not in QUERY_TOOLS:
                        remember_message(
                            {
                                "role": "assistant",
                                "content": final_text,
                            }
                        )

                payload = tool_result_json(tool_text)
                if payload and payload.get("status") == "accepted":
                    start_task_watcher(payload, name)


if __name__ == "__main__":
    asyncio.run(main())
