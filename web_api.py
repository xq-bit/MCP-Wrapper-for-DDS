"""Vue 可视化 Demo 的本地 HTTP 桥接服务。

职责：
- 为浏览器提供同源 JSON API，并在 Vite 构建后托管静态文件；
- 把经过白名单和类型校验的请求转发给常驻 DDSService；
- 提供总览快照、IDL 异步提交、任务查询/取消和 DDS 操作入口；
- 不保存 DDS 实体状态，不启动 DDSService，也不重复定义 MCP 工具。

浏览器无法直接访问 DDSService 的本地 TCP 文本协议，因此需要这一层协议适配。
所有权威状态仍由 C++ DDSService 中的各 Manager 和 TaskManager 保存。
"""

from __future__ import annotations

import argparse
import json
import mimetypes
import os
import re
import uuid
from config_loader import load_dotenv
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Any, Callable
from urllib.parse import parse_qs, unquote, urlparse

from mcp_tools.service_client import DdsServiceClient
from mcp_tools.task_tools import normalize_request_id
from web_chat_agent import WebChatSessionPool
from web_model_settings import WebModelSettings
from web_events import serve_events

load_dotenv()


PROJECT_ROOT = Path(__file__).resolve().parent
FRONTEND_DIST = PROJECT_ROOT / "frontend" / "dist"
MAX_BODY_SIZE = 256 * 1024
MAX_DLL_SIZE = 64 * 1024 * 1024
TYPE_ADAPTER_UPLOAD_ROOT = PROJECT_ROOT / "work" / "browser_uploads"
TOKEN_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_:.-]{0,199}$")
TYPE_NAME_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,199}$")
TOPIC_PATTERN = re.compile(r"^[A-Za-z0-9_.:-]{1,200}$")
TASK_PATTERN = re.compile(r"^task-[A-Za-z0-9_.:-]+$")


class ApiError(Exception):
    """携带 HTTP 状态码的可预期输入或下游错误。"""

    def __init__(self, status: int, message: str) -> None:
        """保存要返回浏览器的 HTTP 状态码和安全错误文本。"""
        super().__init__(message)
        self.status = status


def _request_id(value: Any = "") -> str:
    """生成或校验协议安全的幂等 ID。"""
    try:
        return normalize_request_id(value if value is not None else "")
    except ValueError as exc:
        raise ApiError(HTTPStatus.BAD_REQUEST, str(exc)) from exc


def _integer(
    params: dict[str, Any],
    name: str,
    *,
    minimum: int = 1,
    maximum: int | None = None,
) -> int:
    """严格读取整数；拒绝 bool、浮点和数字字符串。"""
    value = params.get(name)
    if not isinstance(value, int) or isinstance(value, bool):
        raise ApiError(HTTPStatus.BAD_REQUEST, f"{name} 必须是整数")
    if value < minimum or (maximum is not None and value > maximum):
        suffix = f" 到 {maximum}" if maximum is not None else "以上"
        raise ApiError(HTTPStatus.BAD_REQUEST, f"{name} 必须在 {minimum}{suffix}")
    return value


def _text(
    params: dict[str, Any],
    name: str,
    *,
    pattern: re.Pattern[str] | None = TOKEN_PATTERN,
) -> str:
    """读取单行文本，并按当前空格分隔 TCP 协议限制字符。"""
    value = params.get(name)
    if not isinstance(value, str) or not value.strip():
        raise ApiError(HTTPStatus.BAD_REQUEST, f"{name} 不能为空")
    value = value.strip()
    if "\r" in value or "\n" in value or (pattern and not pattern.fullmatch(value)):
        raise ApiError(HTTPStatus.BAD_REQUEST, f"{name} 格式不合法")
    return value


def _qos_json(params: dict[str, Any]) -> str:
    """将 HTTP 请求中的 QoS 对象编码为 DDSService 单行 JSON。"""
    qos = params.get("qos", {})
    if qos is None:
        qos = {}
    if not isinstance(qos, dict):
        raise ApiError(HTTPStatus.BAD_REQUEST, "qos 必须是 JSON 对象")
    try:
        return json.dumps(qos, ensure_ascii=False, separators=(",", ":"), allow_nan=False)
    except (TypeError, ValueError) as exc:
        raise ApiError(HTTPStatus.BAD_REQUEST, f"qos 不是有效 JSON: {exc}") from exc


class DdsWebFacade:
    """无状态 HTTP 门面；每次调用仍由 DdsServiceClient 建立短 TCP 连接。"""

    def __init__(self, host: str, port: int) -> None:
        """创建协议门面；此时只保存地址，不主动连接 DDSService。"""
        self.host = host
        self.port = port
        self.client = DdsServiceClient(host, port)

    def _call(self, operation: str, argument: Any = None) -> dict[str, Any]:
        """调用 DDSService，并把传输异常翻译为 HTTP 502。"""
        try:
            return self.client.request(operation, argument)
        except RuntimeError as exc:
            raise ApiError(HTTPStatus.BAD_GATEWAY, str(exc)) from exc

    def health(self) -> dict[str, Any]:
        """读取 DDSService 的真实资源快照，同时验证控制端口。"""
        result = self._call("get_resource_metrics")
        return {
            "ok": result.get("ok") is True,
            "dds_service": f"{self.host}:{self.port}",
            "uptime_ms": result.get("service", {}).get("uptime_ms", 0),
        }

    def metrics(self) -> dict[str, Any]:
        """返回 DDSService 权威资源监控快照，不在 Web 层重新计算指标。"""
        return self._call("get_resource_metrics")

    def snapshot(self, participant_id: int | None) -> dict[str, Any]:
        """聚合多个只读接口供仪表盘展示；不在 HTTP 层缓存结果。"""
        snapshot: dict[str, Any] = {
            "ok": True,
            "dds_service": f"{self.host}:{self.port}",
            "domains": self._call("list_domains"),
            "participants": self._call("list_participants", -1),
            "adapters": self._call("adapter_status"),
            "tasks": self._call("list_tasks"),
            "metrics": self.metrics(),
        }
        if participant_id is not None:
            # 页面默认观察 1 号 Participant；没有本地 Participant 时直接返回
            # 空的实体区域，避免每次刷新都产生一次 get_participant_entities 失败。
            participant_payload = snapshot["participants"].get("result", snapshot["participants"])
            local_participants = participant_payload.get("participants")
            if isinstance(local_participants, list) and not any(
                isinstance(item, dict) and item.get("participant_id") == participant_id
                for item in local_participants
            ):
                snapshot["topics"] = {"ok": True, "operation": "list_topics", "participant_id": participant_id, "count": 0, "topics": []}
                snapshot["entities"] = {"ok": True, "operation": "get_participant_entities", "participant_id": participant_id, "entities": {"topic_ids": [], "publisher_ids": [], "subscriber_ids": [], "writer_ids": [], "reader_ids": []}}
                snapshot["publishers"] = []
                snapshot["subscribers"] = []
                snapshot["writers"] = []
                snapshot["readers"] = []
                return snapshot
            snapshot["topics"] = self._call("list_topics", participant_id)
            entity_response = self._call("get_participant_entities", participant_id)
            snapshot["entities"] = entity_response

            # Participant 查询只给出实体编号。运行总览还需要 Writer/Reader
            # 与 Topic 的真实绑定关系，因此按其直属 Publisher/Subscriber
            # 继续调用各模块的本地查询接口。这里不保存第二份资源状态。
            entity_payload = entity_response.get("result", entity_response)
            entity_ids = entity_payload.get("entities", entity_payload)
            writers: list[dict[str, Any]] = []
            readers: list[dict[str, Any]] = []
            publishers: list[dict[str, Any]] = []
            subscribers: list[dict[str, Any]] = []
            for publisher_id in entity_ids.get("publisher_ids", []):
                qos_response = self._call("get_publisher_qos", publisher_id)
                qos_payload = qos_response.get("result", qos_response)
                publishers.append({
                    "publisher_id": publisher_id,
                    "qos": qos_payload.get("qos", {}),
                })
                response = self._call("list_datawriters", publisher_id)
                payload = response.get("result", response)
                writers.extend(payload.get("writers", []))
            for subscriber_id in entity_ids.get("subscriber_ids", []):
                qos_response = self._call("get_subscriber_qos", subscriber_id)
                qos_payload = qos_response.get("result", qos_response)
                subscribers.append({
                    "subscriber_id": subscriber_id,
                    "qos": qos_payload.get("qos", {}),
                })
                response = self._call("list_datareaders", subscriber_id)
                payload = response.get("result", response)
                readers.extend(payload.get("readers", []))
            snapshot["publishers"] = publishers
            snapshot["subscribers"] = subscribers
            snapshot["writers"] = writers
            snapshot["readers"] = readers
        return snapshot

    def prepare_idl(self, payload: dict[str, Any]) -> dict[str, Any]:
        """校验浏览器提交的 IDL，再交给后端异步生成 TypeAdapter。"""
        idl_text = payload.get("idl_text")
        if not isinstance(idl_text, str) or not idl_text.strip():
            raise ApiError(HTTPStatus.BAD_REQUEST, "idl_text 不能为空")
        if len(idl_text.encode("utf-8")) > 128 * 1024:
            raise ApiError(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "IDL 最大允许 128 KB")
        return self.client.prepare_idl(idl_text, _request_id(payload.get("request_id", "")))

    def store_type_adapter(self, filename: str, content: bytes) -> dict[str, Any]:
        """保存浏览器选择的 DLL，并返回 DDSService 可访问的 work 内绝对路径。"""
        if not isinstance(filename, str) or not filename:
            raise ApiError(HTTPStatus.BAD_REQUEST, "缺少 DLL 文件名")
        if Path(filename).name != filename or Path(filename).suffix.lower() != ".dll":
            raise ApiError(HTTPStatus.BAD_REQUEST, "只能上传不含目录的 .dll 文件")
        if not content or len(content) > MAX_DLL_SIZE:
            raise ApiError(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "DLL 文件为空或超过 64 MB")
        if not content.startswith(b"MZ"):
            raise ApiError(HTTPStatus.BAD_REQUEST, "所选文件不是有效的 Windows DLL")

        TYPE_ADAPTER_UPLOAD_ROOT.mkdir(parents=True, exist_ok=True)
        target = (TYPE_ADAPTER_UPLOAD_ROOT / filename).resolve()
        root = TYPE_ADAPTER_UPLOAD_ROOT.resolve()
        if root not in target.parents:
            raise ApiError(HTTPStatus.BAD_REQUEST, "DLL 文件名不安全")

        temporary = root / f".{filename}.{uuid.uuid4().hex}.tmp"
        try:
            temporary.write_bytes(content)
            os.replace(temporary, target)
        except OSError as exc:
            raise ApiError(
                HTTPStatus.CONFLICT,
                f"保存 DLL 失败，文件可能正在使用：{exc}",
            ) from exc
        finally:
            temporary.unlink(missing_ok=True)

        return {
            "ok": True,
            "filename": filename,
            "dll_path": str(target),
            "size": len(content),
        }

    def task_status(self, task_id: str) -> dict[str, Any]:
        """查询一个符合本地任务编号格式的异步任务。"""
        if not TASK_PATTERN.fullmatch(task_id):
            raise ApiError(HTTPStatus.BAD_REQUEST, "task_id 格式不合法")
        return self._call("get_task_status", task_id)

    def cancel_task(self, task_id: str) -> dict[str, Any]:
        """请求取消一个尚未进入终态的异步任务。"""
        if not TASK_PATTERN.fullmatch(task_id):
            raise ApiError(HTTPStatus.BAD_REQUEST, "task_id 格式不合法")
        return self._call("cancel_task", task_id)

    def action(self, payload: dict[str, Any]) -> dict[str, Any]:
        """将页面动作映射到固定 DDSService 协议，拒绝任意命令注入。"""
        action = payload.get("action")
        params = payload.get("params", {})
        if not isinstance(action, str) or not isinstance(params, dict):
            raise ApiError(HTTPStatus.BAD_REQUEST, "action 和 params 格式不合法")

        handlers: dict[str, Callable[[dict[str, Any]], dict[str, Any]]] = {
            "create_domain_participant": self._create_participant,
            "delete_domain_participant": self._delete_participant,
            "load_type_adapter": self._load_adapter,
            "unload_type_adapter": self._unload_adapter,
            "create_topic": self._create_topic,
            "set_topic_qos": self._set_topic_qos,
            "delete_topic": self._delete_topic,
            "create_publisher": self._create_publisher,
            "set_publisher_qos": self._set_publisher_qos,
            "delete_publisher": self._delete_publisher,
            "create_subscriber": self._create_subscriber,
            "set_subscriber_qos": self._set_subscriber_qos,
            "delete_subscriber": self._delete_subscriber,
            "create_datawriter": self._create_writer,
            "set_datawriter_qos": self._set_writer_qos,
            "delete_datawriter": self._delete_writer,
            "create_datareader": self._create_reader,
            "set_datareader_qos": self._set_reader_qos,
            "delete_datareader": self._delete_reader,
            "publish_data": self._publish,
            "take_data": self._take,
            "set_reader_streaming": self._set_reader_streaming,
        }
        handler = handlers.get(action)
        if handler is None:
            raise ApiError(HTTPStatus.BAD_REQUEST, "不支持的页面动作")
        return handler(params)

    def _create_participant(self, p: dict[str, Any]) -> dict[str, Any]:
        """组装创建 DomainParticipant 的行协议参数。"""
        domain_id = _integer(p, "domain_id", minimum=0, maximum=232)
        return self._call("create_participant", domain_id)

    def _delete_participant(self, p: dict[str, Any]) -> dict[str, Any]:
        """组装删除 DomainParticipant 的行协议参数。"""
        entity_id = _integer(p, "participant_id")
        return self._call("delete_participant", entity_id)

    def _load_adapter(self, p: dict[str, Any]) -> dict[str, Any]:
        """按数据类型名称加载 work/<type>/ZrddsTypeAdapter_<type>.dll。"""
        type_name = _text(p, "type_name", pattern=TYPE_NAME_PATTERN)
        path = PROJECT_ROOT / "work" / type_name / f"ZrddsTypeAdapter_{type_name}.dll"
        if not path.is_file():
            raise ApiError(
                HTTPStatus.NOT_FOUND,
                f"工作目录中未找到类型 {type_name} 对应的 TypeAdapter DLL",
            )
        return self._call("load_adapter", str(path))

    def _unload_adapter(self, p: dict[str, Any]) -> dict[str, Any]:
        """按 IDL 类型名卸载不再被 Topic 使用的适配器。"""
        return self._call("unload_adapter", _text(p, "type_name"))

    def _create_topic(self, p: dict[str, Any]) -> dict[str, Any]:
        """使用 Participant、类型名和 Topic 名创建本地 Topic。"""
        return self._call(
            "create_topic",
            f"{_integer(p, 'participant_id')} {_text(p, 'type_name')} "
            f"{_text(p, 'topic_name', pattern=TOPIC_PATTERN)} {_qos_json(p)}",
        )

    def _delete_topic(self, p: dict[str, Any]) -> dict[str, Any]:
        """按 DDSService 本地编号删除 Topic。"""
        return self._call("delete_topic", _integer(p, "topic_id"))

    def _set_topic_qos(self, p: dict[str, Any]) -> dict[str, Any]:
        return self._call("set_topic_qos", f"{_integer(p, 'topic_id')} {_qos_json(p)}")

    def _create_publisher(self, p: dict[str, Any]) -> dict[str, Any]:
        """在指定 DomainParticipant 下创建 Publisher。"""
        return self._call("create_publisher", f"{_integer(p, 'participant_id')} {_qos_json(p)}")

    def _delete_publisher(self, p: dict[str, Any]) -> dict[str, Any]:
        """删除不再拥有 DataWriter 的 Publisher。"""
        return self._call("delete_publisher", _integer(p, "publisher_id"))

    def _set_publisher_qos(self, p: dict[str, Any]) -> dict[str, Any]:
        return self._call("set_publisher_qos", f"{_integer(p, 'publisher_id')} {_qos_json(p)}")

    def _create_subscriber(self, p: dict[str, Any]) -> dict[str, Any]:
        """在指定 DomainParticipant 下创建 Subscriber。"""
        return self._call("create_subscriber", f"{_integer(p, 'participant_id')} {_qos_json(p)}")

    def _delete_subscriber(self, p: dict[str, Any]) -> dict[str, Any]:
        """删除不再拥有 DataReader 的 Subscriber。"""
        return self._call("delete_subscriber", _integer(p, "subscriber_id"))

    def _set_subscriber_qos(self, p: dict[str, Any]) -> dict[str, Any]:
        return self._call("set_subscriber_qos", f"{_integer(p, 'subscriber_id')} {_qos_json(p)}")

    def _create_writer(self, p: dict[str, Any]) -> dict[str, Any]:
        """为 Publisher 与 Topic 创建并绑定 DataWriter。"""
        return self._call(
            "create_datawriter",
            f"{_integer(p, 'publisher_id')} {_integer(p, 'topic_id')} {_qos_json(p)}",
        )

    def _delete_writer(self, p: dict[str, Any]) -> dict[str, Any]:
        """按 DDSService 本地编号删除 DataWriter。"""
        return self._call("delete_datawriter", _integer(p, "writer_id"))

    def _set_writer_qos(self, p: dict[str, Any]) -> dict[str, Any]:
        return self._call("set_datawriter_qos", f"{_integer(p, 'writer_id')} {_qos_json(p)}")

    def _create_reader(self, p: dict[str, Any]) -> dict[str, Any]:
        """为 Subscriber 与 Topic 创建并绑定 DataReader。"""
        return self._call(
            "create_datareader",
            f"{_integer(p, 'subscriber_id')} {_integer(p, 'topic_id')} {_qos_json(p)}",
        )

    def _delete_reader(self, p: dict[str, Any]) -> dict[str, Any]:
        """按 DDSService 本地编号删除 DataReader。"""
        return self._call("delete_datareader", _integer(p, "reader_id"))

    def _set_reader_qos(self, p: dict[str, Any]) -> dict[str, Any]:
        return self._call("set_datareader_qos", f"{_integer(p, 'reader_id')} {_qos_json(p)}")

    def _publish(self, p: dict[str, Any]) -> dict[str, Any]:
        """把页面 JSON 压缩为单行文本并交给 Writer 对应的适配器发布。"""
        writer_id = _integer(p, "writer_id")
        data = p.get("data")
        if not isinstance(data, dict):
            raise ApiError(HTTPStatus.BAD_REQUEST, "data 必须是 JSON 对象")
        try:
            encoded = json.dumps(
                data, ensure_ascii=False, separators=(",", ":"), allow_nan=False
            )
        except (TypeError, ValueError) as exc:
            raise ApiError(HTTPStatus.BAD_REQUEST, f"data 不是有效的有限 JSON：{exc}") from exc
        if len(f"publish_json {writer_id} {encoded}".encode("utf-8")) > 4095:
            raise ApiError(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "发布数据超过单行协议限制")
        return self._call("publish_json", f"{writer_id} {encoded}")

    def _set_reader_streaming(self, p: dict[str, Any]) -> dict[str, Any]:
        """持续接收是服务级 Reader 设置，不随浏览器关闭而撤销。"""
        if not isinstance(p.get("enabled"), bool):
            raise ApiError(HTTPStatus.BAD_REQUEST, "enabled 必须是布尔值")
        return self._call("set_reader_streaming", f"{_integer(p, 'reader_id')} {int(p['enabled'])}")

    def discovery(self, participant_id: int) -> dict[str, Any]:
        """分别返回参与者与 Topic 发现结果，保留各自的失败信息。"""
        return {
            "participants": self._call("list_discovered_participants", participant_id),
            "topics": self._call("list_discovered_topics", participant_id),
        }

    def _take(self, p: dict[str, Any]) -> dict[str, Any]:
        """立即取样，或提交一个带有限超时的异步取样任务。"""
        reader_id = _integer(p, "reader_id")
        timeout_ms = _integer(p, "timeout_ms", minimum=0, maximum=600000)
        if timeout_ms == 0:
            return self._call("take_json", reader_id)
        return self._call(
            "take_json",
            f"{reader_id} {timeout_ms} {_request_id(p.get('request_id', ''))}",
        )


class DdsWebRequestHandler(BaseHTTPRequestHandler):
    """处理 `/api` JSON 请求，并可托管已经构建的 Vue 静态资源。"""

    facade: DdsWebFacade
    chat_pool: WebChatSessionPool
    model_config: WebModelSettings
    server_version = "DdsWebDemo/1.0"

    def _chat_agent(self, session_id: str):
        """解析本地对话 ID；不存在时返回 404，不回退到其他对话。"""
        agent = self.chat_pool.get(session_id)
        if agent is None:
            raise ApiError(HTTPStatus.NOT_FOUND, "对话不存在或已经关闭")
        return agent

    def log_message(self, format: str, *args: Any) -> None:
        """采用统一前缀输出访问日志，便于和 DDSService 日志区分。"""
        print(f"[web] {self.address_string()} - {format % args}")

    def _json(self, status: int, payload: dict[str, Any]) -> None:
        """发送 UTF-8 JSON 响应并关闭浏览器缓存。"""
        content = json.dumps(payload, ensure_ascii=False, separators=(",", ":")).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(content)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(content)

    def _body(self) -> dict[str, Any]:
        """读取有大小上限的 JSON 对象请求体。"""
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError as exc:
            raise ApiError(HTTPStatus.BAD_REQUEST, "Content-Length 不合法") from exc
        if length <= 0 or length > MAX_BODY_SIZE:
            raise ApiError(HTTPStatus.BAD_REQUEST, "请求正文为空或过大")
        try:
            value = json.loads(self.rfile.read(length).decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise ApiError(HTTPStatus.BAD_REQUEST, "请求正文不是有效 JSON") from exc
        if not isinstance(value, dict):
            raise ApiError(HTTPStatus.BAD_REQUEST, "请求正文必须是 JSON 对象")
        return value

    def _binary_body(self) -> bytes:
        """读取浏览器上传的 DLL 二进制，请求体上限与普通 JSON 分开控制。"""
        try:
            length = int(self.headers.get("Content-Length", "0"))
        except ValueError as exc:
            raise ApiError(HTTPStatus.BAD_REQUEST, "Content-Length 不合法") from exc
        if length <= 0:
            raise ApiError(HTTPStatus.BAD_REQUEST, "DLL 文件为空")
        if length > MAX_DLL_SIZE:
            raise ApiError(HTTPStatus.REQUEST_ENTITY_TOO_LARGE, "DLL 文件超过 64 MB")
        return self.rfile.read(length)

    def _run(self, callback: Callable[[], dict[str, Any]]) -> None:
        """统一捕获 API 异常，确保单个请求不会终止 HTTP 服务。"""
        try:
            self._json(HTTPStatus.OK, callback())
        except ApiError as exc:
            self._json(exc.status, {"ok": False, "error": str(exc)})
        except Exception as exc:  # 最外层保护：Web Demo 不能因一个请求退出。
            self._json(
                HTTPStatus.INTERNAL_SERVER_ERROR,
                {"ok": False, "error": f"Web API 内部错误：{exc}"},
            )

    def _model_settings(self, *, reset: bool = False) -> dict[str, Any]:
        """模型配置只接受同源 JSON 写入；明文密钥不进入响应或操作记录。"""
        origin = self.headers.get("Origin")
        if origin and urlparse(origin).netloc != self.headers.get("Host"):
            raise ApiError(HTTPStatus.FORBIDDEN, "模型配置仅允许同源请求")
        if self.headers.get("Content-Type", "").split(";")[0].strip() != "application/json":
            raise ApiError(HTTPStatus.UNSUPPORTED_MEDIA_TYPE, "模型配置需要 JSON 请求")
        payload = self._body()
        try:
            return self.model_config.reset() if reset else self.model_config.save(payload)
        except ValueError as exc:
            raise ApiError(HTTPStatus.BAD_REQUEST, str(exc)) from exc

    def do_GET(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        """分发只读 API 与前端静态资源请求。"""
        parsed = urlparse(self.path)
        if parsed.path == "/api/events":
            serve_events(self, self.facade.host, self.facade.port)
            return
        if parsed.path == "/api/discovery":
            def query_discovery():
                try:
                    value = int(parse_qs(parsed.query).get("participant_id", [""])[0])
                except ValueError:
                    raise ApiError(HTTPStatus.BAD_REQUEST, "participant_id 必须是正整数")
                return self.facade.discovery(_integer({"participant_id": value}, "participant_id"))
            self._run(query_discovery)
            return
        if parsed.path == "/api/settings/model":
            self._run(self.model_config.public)
            return
        if parsed.path == "/api/health":
            self._run(self.facade.health)
            return
        if parsed.path == "/api/metrics":
            self._run(self.facade.metrics)
            return
        if parsed.path == "/api/snapshot":
            query = parse_qs(parsed.query)
            participant: int | None = None
            if query.get("participant_id"):
                try:
                    participant = int(query["participant_id"][0])
                except ValueError:
                    self._json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "participant_id 必须是整数"})
                    return
                if participant <= 0:
                    self._json(HTTPStatus.BAD_REQUEST, {"ok": False, "error": "participant_id 必须是正整数"})
                    return
            self._run(lambda: self.facade.snapshot(participant))
            return
        if parsed.path == "/api/tasks":
            self._run(lambda: self.facade._call("list_tasks"))
            return
        if parsed.path == "/api/chat/sessions":
            self._run(self.chat_pool.list)
            return
        chat_match = re.fullmatch(r"/api/chat/(chat-[A-Za-z0-9]+)/history", parsed.path)
        if chat_match:
            session_id = chat_match.group(1)
            self._run(lambda: self._chat_agent(session_id).history())
            return
        if parsed.path.startswith("/api/tasks/"):
            task_id = unquote(parsed.path.removeprefix("/api/tasks/"))
            self._run(lambda: self.facade.task_status(task_id))
            return
        if parsed.path.startswith("/api/"):
            self._json(HTTPStatus.NOT_FOUND, {"ok": False, "error": "API 不存在"})
            return
        self._serve_static(parsed.path)

    def do_POST(self) -> None:  # noqa: N802 - BaseHTTPRequestHandler API
        """分发会改变状态的页面动作、任务取消和对话请求。"""
        parsed = urlparse(self.path)
        if parsed.path in {"/api/settings/model", "/api/settings/model/reset"}:
            self._run(lambda: self._model_settings(reset=parsed.path.endswith("/reset")))
            return
        if parsed.path == "/api/files/type-adapter":
            filename = unquote(self.headers.get("X-File-Name", ""))
            self._run(
                lambda: self.facade.store_type_adapter(filename, self._binary_body())
            )
            return
        if parsed.path == "/api/idl/prepare":
            self._run(lambda: self.facade.prepare_idl(self._body()))
            return
        if parsed.path == "/api/action":
            self._run(lambda: self.facade.action(self._body()))
            return
        if parsed.path == "/api/chat/sessions":
            self._run(lambda: self.chat_pool.create(self._body().get("title", "")))
            return
        chat_message = re.fullmatch(r"/api/chat/(chat-[A-Za-z0-9]+)/messages", parsed.path)
        if chat_message:
            session_id = chat_message.group(1)
            self._run(lambda: self._chat_agent(session_id).ask(self._body().get("message", "")))
            return
        chat_reset = re.fullmatch(r"/api/chat/(chat-[A-Za-z0-9]+)/reset", parsed.path)
        if chat_reset:
            session_id = chat_reset.group(1)
            self._run(lambda: self._chat_agent(session_id).reset())
            return
        chat_rename = re.fullmatch(r"/api/chat/(chat-[A-Za-z0-9]+)/rename", parsed.path)
        if chat_rename:
            session_id = chat_rename.group(1)
            self._run(
                lambda: self.chat_pool.rename(
                    session_id, self._body().get("title", "")
                )
            )
            return
        chat_close = re.fullmatch(r"/api/chat/(chat-[A-Za-z0-9]+)/close", parsed.path)
        if chat_close:
            self._run(lambda: self.chat_pool.close_session(chat_close.group(1)))
            return
        if parsed.path.startswith("/api/tasks/") and parsed.path.endswith("/cancel"):
            task_id = unquote(parsed.path.removeprefix("/api/tasks/").removesuffix("/cancel"))
            self._run(lambda: self.facade.cancel_task(task_id))
            return
        self._json(HTTPStatus.NOT_FOUND, {"ok": False, "error": "API 不存在"})

    def _serve_static(self, request_path: str) -> None:
        """安全托管 dist；前端路由未知时回退到 index.html。"""
        if not FRONTEND_DIST.is_dir():
            self._json(
                HTTPStatus.NOT_FOUND,
                {"ok": False, "error": "前端尚未构建，请先在 frontend 执行 npm run dev 或 npm run build"},
            )
            return
        relative = unquote(request_path).lstrip("/") or "index.html"
        candidate = (FRONTEND_DIST / relative).resolve()
        if FRONTEND_DIST.resolve() not in candidate.parents or not candidate.is_file():
            candidate = FRONTEND_DIST / "index.html"
        content = candidate.read_bytes()
        mime_type = mimetypes.guess_type(candidate.name)[0] or "application/octet-stream"
        self.send_response(HTTPStatus.OK)
        self.send_header("Content-Type", f"{mime_type}; charset=utf-8" if mime_type.startswith("text/") else mime_type)
        self.send_header("Content-Length", str(len(content)))
        self.end_headers()
        self.wfile.write(content)


def main() -> None:
    """读取启动参数，组装唯一门面与会话池，然后运行本地 HTTP 服务。"""
    parser = argparse.ArgumentParser(description="DDS MCP Vue Demo HTTP bridge")
    parser.add_argument("--host", default="127.0.0.1", help="Web API 监听地址")
    parser.add_argument("--port", type=int, default=5179, help="Web API 监听端口")
    args = parser.parse_args()

    dds_host = os.getenv("DDS_SERVICE_HOST", "127.0.0.1")
    dds_port = int(os.getenv("DDS_SERVICE_PORT", "45890"))
    DdsWebRequestHandler.facade = DdsWebFacade(dds_host, dds_port)
    DdsWebRequestHandler.model_config = WebModelSettings(PROJECT_ROOT / ".local" / "model-settings.json")
    DdsWebRequestHandler.chat_pool = WebChatSessionPool(
        PROJECT_ROOT, dds_host, dds_port,
        settings_provider=DdsWebRequestHandler.model_config.current,
    )
    server = ThreadingHTTPServer((args.host, args.port), DdsWebRequestHandler)
    print(f"DDS Web Demo listening on http://{args.host}:{args.port}")
    print(f"DDSService endpoint: {dds_host}:{dds_port}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        print("\nDDS Web Demo stopped")
    finally:
        server.server_close()
        DdsWebRequestHandler.chat_pool.close()


if __name__ == "__main__":
    main()
