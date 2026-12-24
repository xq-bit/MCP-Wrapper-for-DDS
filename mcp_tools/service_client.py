"""常驻 DDSService 的同步 TCP 协议客户端。

普通操作使用一行 UTF-8 文本请求和一行 JSON 响应。IDL 的 PREPARE 请求先发送
ASCII 头 ``PREPARE <字节数> <request_id>``，再发送指定长度的 UTF-8 IDL 正文，
因此正文可以包含换行。该类只负责传输和 JSON 解码，不保存任何 DDS 实体状态。
"""

from __future__ import annotations

import json
import os
from config_loader import load_dotenv

load_dotenv()
import socket

MAX_RESPONSE_SIZE = 4 * 1024 * 1024


class DdsServiceClient:
    """向唯一的常驻 DDSService 同步发送单个请求。"""

    def __init__(self, host: str = "127.0.0.1", port: int = 45890) -> None:
        """保存服务端地址和超时配置；构造函数本身不会建立网络连接。"""
        self.host = host
        self.port = port
        # 普通同步操作和任务提交通常很快；wait_task 最多等待一分钟。这里保留较宽
        # 的响应上限，以便诊断服务负载时不会过早把服务端响应误判为断线。
        self.connect_timeout = 5
        self.response_timeout = float(os.getenv("DDS_SERVICE_RESPONSE_TIMEOUT", "610"))

    def request(self, operation: str, argument=None) -> dict:
        """执行一条普通命令并返回解码后的 JSON 对象。

        ``operation`` 是 DDSService 协议操作名；``argument`` 会转换为字符串并以
        一个空格连接。连接在收到一行响应后关闭，而 DDSService 内资源不受影响。
        网络失败、空响应和无效 JSON 都转换为 RuntimeError 交给 MCP 工具报告。
        """
        if not isinstance(operation, str) or not operation or any(
            character.isspace() for character in operation
        ):
            raise ValueError("operation 必须是非空的单个协议标识符")
        command = operation if argument is None else f"{operation} {argument}"
        if "\r" in command or "\n" in command:
            raise ValueError("普通 DDSService 命令不能包含换行符")
        try:
            with socket.create_connection(
                (self.host, self.port), timeout=self.connect_timeout
            ) as connection:
                connection.settimeout(self.response_timeout)
                connection.sendall((command + "\n").encode("utf-8"))
                # TCP 是字节流，一次 recv 不保证得到完整响应，因此累计到换行。
                response = b""
                while not response.endswith(b"\n"):
                    chunk = connection.recv(4096)
                    if not chunk:
                        break
                    response += chunk
                    if len(response) > MAX_RESPONSE_SIZE:
                        raise RuntimeError("DDS Service 响应超过 4 MB 安全上限")
        except OSError as exc:
            raise RuntimeError(
                f"无法连接 DDS Service {self.host}:{self.port}，请先启动 dds_service.exe"
            ) from exc
        if not response.strip():
            raise RuntimeError("DDS Service 未返回响应")
        try:
            return json.loads(response.decode("utf-8").strip())
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise RuntimeError(f"DDS Service 返回了无效响应: {response!r}") from exc

    def prepare_idl(self, idl_text: str, request_id: str) -> dict:
        """发送 IDL 正文并等待 DDSService 返回异步任务受理结果。

        类型名由 IDL 内部 struct 决定；该协议不携带 Topic 名。zrddsgen 与
        cl/link 在 DDSService worker 中继续运行，本连接只等待 task_id。
        """
        if not isinstance(idl_text, str):
            raise ValueError("idl_text 必须是字符串")
        if not isinstance(request_id, str) or not request_id or any(
            character.isspace() for character in request_id
        ):
            raise ValueError("request_id 必须是非空的单行标识符")
        try:
            request_id_ascii = request_id.encode("ascii")
        except UnicodeEncodeError as exc:
            raise ValueError("PREPARE request_id 只能包含 ASCII 字符") from exc

        idl = idl_text.encode("utf-8")
        # 长度按 UTF-8 字节数计算，而不是 Python 字符数。
        request = b"PREPARE " + str(len(idl)).encode("ascii") + b" " + request_id_ascii + b"\n" + idl
        try:
            with socket.create_connection((self.host, self.port), timeout=5) as connection:
                connection.sendall(request)
                connection.settimeout(self.response_timeout)
                response = b""
                while b"\n" not in response:
                    chunk = connection.recv(4096)
                    if not chunk:
                        break
                    response += chunk
                    if len(response) > MAX_RESPONSE_SIZE:
                        raise RuntimeError("DDSService PREPARE 响应超过 4 MB 安全上限")
        except OSError as exc:
            raise RuntimeError(
                f"无法连接 DDS Service {self.host}:{self.port}，请确认统一 DDSService 已启动"
            ) from exc
        if not response.strip():
            raise RuntimeError("DDSService 未返回 PREPARE 响应")
        try:
            return json.loads(response.split(b"\n", 1)[0].decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise RuntimeError(f"DDSService 返回了无效 PREPARE 响应: {response!r}") from exc


class DdsEventStream:
    """与 DDSService 建立持续事件连接，并按 JSON 行读取服务端主动推送。"""

    def __init__(self, host: str, port: int) -> None:
        """保存服务地址；连接由 open() 建立，close() 负责释放。"""
        self.host = host
        self.port = port
        self.connection: socket.socket | None = None
        self.buffer = b""

    def open(self, after: int = 0) -> None:
        """发送 subscribe_events 命令并保持 TCP 连接，直到 close() 被调用。"""
        if not isinstance(after, int) or after < 0:
            raise ValueError("事件游标必须是非负整数")
        self.connection = socket.create_connection((self.host, self.port), timeout=5)
        # 服务端每 30 秒发送一次心跳，因此读取超时略大于该周期。
        self.connection.settimeout(35)
        self.connection.sendall(f"subscribe_events {after}\n".encode("ascii"))

    def receive(self) -> dict:
        """读取下一行事件批次；TCP 断开或 JSON 无效时抛出 RuntimeError。"""
        if self.connection is None:
            raise RuntimeError("事件连接尚未建立")
        try:
            while b"\n" not in self.buffer:
                chunk = self.connection.recv(4096)
                if not chunk:
                    raise RuntimeError("DDSService 事件连接已关闭")
                self.buffer += chunk
                if len(self.buffer) > MAX_RESPONSE_SIZE:
                    raise RuntimeError("DDSService 事件响应超过 4 MB 安全上限")
            line, self.buffer = self.buffer.split(b"\n", 1)
            return json.loads(line.decode("utf-8"))
        except (OSError, UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise RuntimeError(f"DDSService 事件连接读取失败: {exc}") from exc

    def close(self) -> None:
        """关闭持续事件连接；重复调用是安全的。"""
        if self.connection is not None:
            try:
                self.connection.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.connection.close()
            self.connection = None
