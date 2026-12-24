"""将 DDSService 的持续事件连接转发为浏览器 SSE。"""

from __future__ import annotations

import json
import re

from mcp_tools.service_client import DdsEventStream


def parse_cursor(value: str) -> tuple[str, int]:
    """解析浏览器 Last-Event-ID 中的服务实例标识和事件序号。"""
    if not value:
        return "", 0
    match = re.fullmatch(r"([0-9-]{1,40}):([0-9]{1,18})", value)
    if not match:
        raise ValueError("无效的事件游标")
    return match.group(1), int(match.group(2))


def serve_events(handler, host: str, port: int) -> None:
    """把 DDSService 的持久事件连接转发为 SSE，不再周期性建立短连接。"""
    try:
        stream, cursor = parse_cursor(handler.headers.get("Last-Event-ID", ""))
    except ValueError as exc:
        handler._json(400, {"ok": False, "error": str(exc)})
        return

    event_stream = DdsEventStream(host, port)
    try:
        event_stream.open(cursor)
        connected = event_stream.receive()
    except (OSError, TimeoutError, RuntimeError, ValueError) as exc:
        event_stream.close()
        handler._json(502, {"ok": False, "error": str(exc)})
        return

    if connected.get("ok") is not True:
        event_stream.close()
        handler._json(502, connected)
        return

    try:
        handler.connection.settimeout(35)
        handler.send_response(200)
        handler.send_header("Content-Type", "text/event-stream; charset=utf-8")
        handler.send_header("Cache-Control", "no-cache")
        handler.send_header("X-Accel-Buffering", "no")
        handler.send_header("Connection", "close")
        handler.end_headers()
        handler.close_connection = True
        handler.wfile.write(b"retry: 1500\n\n")
        handler.wfile.flush()

        def emit(kind, payload, event_id=None):
            body = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
            frame = (f"id: {event_id}\n" if event_id else "") + f"event: {kind}\ndata: {body}\n\n"
            handler.wfile.write(frame.encode("utf-8"))
            handler.wfile.flush()

        current = str(connected.get("stream_id", ""))
        if stream and stream != current:
            cursor = 0
            emit("reset", {"message": "DDS 服务已重启，事件序列已重置"}, f"{current}:0")
        stream = current
        emit("heartbeat", {"ok": True}, f"{stream}:{cursor}")

        # DDSService 在事件到达时立即返回；无事件时每 30 秒返回一次心跳批次。
        while True:
            result = event_stream.receive()
            if result.get("ok") is not True:
                emit("backend_error", result)
                return
            current = str(result.get("stream_id", stream))
            if stream and stream != current:
                cursor = 0
                stream = current
                emit("reset", {"message": "DDS 服务已重启，事件序列已重置"}, f"{stream}:0")
                continue
            stream = current
            if result.get("lost_events"):
                emit("gap", {"lost_events": result["lost_events"]})
            for item in result.get("events", []):
                cursor = item["event_id"]
                emit("dds", item, f"{stream}:{cursor}")
            emit("heartbeat", {"ok": True}, f"{stream}:{cursor}")
    except (OSError, TimeoutError, RuntimeError, KeyError, ValueError):
        # 浏览器主动关闭 SSE 时，写入或读取会失败；无需影响 Web 服务进程。
        pass
    finally:
        event_stream.close()
