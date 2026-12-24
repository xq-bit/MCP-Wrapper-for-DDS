"""通过现有 Web 对话接口复现 Q07：发布完成后才创建 Reader。

所有 DDS 状态变更均由模型选择 MCP 工具完成；HTTP 快照只用于核验。
逐步核对工具名、参数、后端结果及真实样本，并保存 UTF-8 审计记录。
任何异常立即停止，保留实体供调试；成功时通过模型按依赖顺序清理。
不启动、停止服务，不构建或覆盖 DLL，不操作其他会话与实体。
"""

import json
import time
import urllib.error
import urllib.request
from datetime import datetime
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
STAMP = datetime.now().strftime("%Y%m%d_%H%M%S")
LOG = ROOT / "DOC" / f"Q07_late_reader_{STAMP}.jsonl"
SUMMARY = LOG.with_suffix(".summary.json")
TOPIC = f"Q07_LATE_{STAMP}"
SID = {}
STATE = {"topic_name": TOPIC, "domain_id": 200, "sessions": SID}
QOS = {
    "reliability": {"kind": "RELIABLE"},
    "durability": {"kind": "TRANSIENT_LOCAL"},
    "history": {"kind": "KEEP_LAST", "depth": 2},
    "resource_limits": {"max_samples": 20, "max_instances": 10,
                        "max_samples_per_instance": 2},
}


def record(kind, **data):
    entry = {"time": datetime.now().isoformat(), "kind": kind, **data}
    with LOG.open("a", encoding="utf-8") as stream:
        stream.write(json.dumps(entry, ensure_ascii=False) + "\n")


def http(port, path, payload=None):
    raw = None if payload is None else json.dumps(payload, ensure_ascii=False).encode("utf-8")
    req = urllib.request.Request(f"http://127.0.0.1:{port}{path}", data=raw,
                                 headers={"Content-Type": "application/json"})
    # 本地服务和模型调用均不走操作系统代理。
    opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
    with opener.open(req, timeout=180 if "/messages" in path else 10) as response:
        return json.load(response)


def check_subset(actual, expected):
    if isinstance(expected, dict):
        return isinstance(actual, dict) and all(
            k in actual and check_subset(actual[k], v) for k, v in expected.items())
    return actual == expected


def ask(port, text, tool, expected):
    start = time.monotonic()
    response = http(port, f"/api/chat/{SID[port]}/messages", {"message": text})
    message = response.get("message", {})
    call = message.get("tool_call", {})
    result = message.get("tool_result")
    valid_tool = call.get("name") == tool
    valid_args = check_subset(call.get("arguments", {}), expected)
    success = isinstance(result, dict) and result.get("ok") is True
    record("dialogue", port=port, input=text, expected_tool=tool,
           expected_arguments=expected, message=message,
           duration_ms=round((time.monotonic() - start) * 1000),
           tool_selected=valid_tool, arguments_valid=valid_args, service_ok=success)
    print(port, tool, json.dumps(result, ensure_ascii=True), flush=True)
    if not (valid_tool and valid_args and success):
        raise RuntimeError(f"{port} {tool}: 调用/参数/后端结果未通过，详见 JSONL")
    return result


def identifier(result, key):
    value = result.get(key, result.get("result", {}).get(key))
    if not isinstance(value, int) or value < 1:
        raise RuntimeError(f"缺少实体 ID: {key}")
    return value


def main():
    for port in (5179, 5180):
        before = http(port, "/api/snapshot")
        record("baseline", port=port, snapshot=before)
        if not any(x.get("type_name") == "QosTestData" for x in before["adapters"]["adapters"]):
            raise RuntimeError(f"{port} 尚未加载 QosTestData")
        response = http(port, "/api/chat/sessions", {"title": f"Q07-后建Reader-{port}-{STAMP[-6:]}"})
        record("session", port=port, response=response)
        if not response.get("ok") or "session_id" not in response:
            raise RuntimeError("创建测试对话失败")
        SID[port] = response["session_id"]
        print("SESSION", port, SID[port], flush=True)

    for port in (5179, 5180):
        pid = identifier(ask(port, "在 DDS 域 200 创建一个域参与者。",
                             "create_domain_participant", {"domain_id": 200}), "participant_id")
        STATE[port] = {"participant_id": pid}
        ask(port, f"把 QosTestData 类型注册到 participant_id={pid}。",
            "register_type_adapter", {"participant_id": pid, "type_name": "QosTestData"})
        tid = identifier(ask(port,
            f"在 participant_id={pid} 创建名为 {TOPIC} 的 Topic，类型为 QosTestData，QoS 为 "
            + json.dumps(QOS, ensure_ascii=False) + "。", "create_topic",
            {"participant_id": pid, "topic_name": TOPIC, "type_name": "QosTestData", "qos": QOS}), "topic_id")
        STATE[port]["topic_id"] = tid
        kind = "publisher" if port == 5179 else "subscriber"
        eid = identifier(ask(port, f"在 participant_id={pid} 创建一个 {kind}。",
                             f"create_{kind}", {"participant_id": pid}), f"{kind}_id")
        STATE[port][f"{kind}_id"] = eid

    sender, receiver = STATE[5179], STATE[5180]
    wid = identifier(ask(5179,
        f"为 publisher_id={sender['publisher_id']} 和 topic_id={sender['topic_id']} 创建 DataWriter，使用 Topic 的 QoS。",
        "create_datawriter", {"publisher_id": sender["publisher_id"], "topic_id": sender["topic_id"]}), "writer_id")
    sender["writer_id"] = wid
    wqos = ask(5179, f"查询 writer_id={wid} 最终生效的 QoS。", "get_datawriter_qos", {"writer_id": wid})
    if not check_subset(wqos.get("qos"), QOS):
        raise RuntimeError("Writer QoS 与 Q07 不一致")

    # 关键断言：这里还没有创建 Reader，快照留证后才逐条发布。
    for port in (5179, 5180):
        snap = http(port, "/api/snapshot")
        record("before_publish", port=port, snapshot=snap)
        entries = snap["participants"]["result"]["participants"]
        participant = next(x for x in entries if x["participant_id"] == STATE[port]["participant_id"])
        if participant["reader_count"] != 0:
            raise RuntimeError("发布前测试 Participant 已有 Reader")
    for key, seq in [(71, 1), (72, 101), (71, 2), (72, 102), (71, 3), (72, 103)]:
        data = {"id": key, "sample_no": seq, "value": float(seq), "name": f"late-{key}-{seq}"}
        ask(5179, f"通过 writer_id={wid} 发布数据：" + json.dumps(data),
            "publish_data", {"writer_id": wid, "data": data})
    record("all_six_published_before_reader")
    print("MILESTONE six samples published; Reader has not been created", flush=True)

    rid = identifier(ask(5180,
        f"为 subscriber_id={receiver['subscriber_id']} 和 topic_id={receiver['topic_id']} 创建 DataReader，使用 Topic 的 QoS。",
        "create_datareader", {"subscriber_id": receiver["subscriber_id"], "topic_id": receiver["topic_id"]}), "reader_id")
    receiver["reader_id"] = rid
    rqos = ask(5180, f"查询 reader_id={rid} 最终生效的 QoS。", "get_datareader_qos", {"reader_id": rid})
    if not check_subset(rqos.get("qos"), QOS):
        raise RuntimeError("Reader QoS 与 Q07 不一致")
    ask(5180, f"查询 reader_id={rid} 的匹配状态和 QoS 不兼容状态。",
        "get_datareader_status", {"reader_id": rid})
    received = []
    for n in range(5):
        result = ask(5180, f"从 reader_id={rid} 立即接收一条数据，timeout_ms=0。",
                     "take_data", {"reader_id": rid, "timeout_ms": 0})
        received.append(result)
    STATE["received"] = received
    expected_pairs = {(71, 2), (71, 3), (72, 102), (72, 103)}
    actual_pairs = [(r.get("data", {}).get("id"), r.get("data", {}).get("sample_no"))
                    for r in received if isinstance(r.get("data"), dict)]
    if len(actual_pairs) != 4 or set(actual_pairs) != expected_pairs:
        raise RuntimeError(f"历史样本不符：{actual_pairs}")
    for result in received:
        if isinstance(result.get("data"), dict):
            data = result["data"]
            if data["value"] != data["sample_no"] or data["name"] != f"late-{data['id']}-{data['sample_no']}":
                raise RuntimeError("样本字段不一致")
    if received[-1].get("return_code") != "NO_DATA" or received[-1].get("has_data") is not False:
        raise RuntimeError("第五次没有明确返回 NO_DATA")
    STATE["behavior_passed"] = True
    print("MILESTONE history behavior passed", flush=True)

    for port, kind in [(5180, "datareader"), (5179, "datawriter"),
                       (5180, "subscriber"), (5179, "publisher"),
                       (5180, "topic"), (5179, "topic"),
                       (5180, "domain_participant"), (5179, "domain_participant")]:
        key = {"datareader": "reader_id", "datawriter": "writer_id",
               "domain_participant": "participant_id"}.get(kind, kind + "_id")
        ask(port, f"删除 {kind}，{key}={STATE[port][key]}。", "delete_" + kind, {key: STATE[port][key]})
    STATE["cleanup_passed"] = True


if __name__ == "__main__":
    print("LOG", LOG, flush=True)
    try:
        main()
        STATE["status"] = "passed"
    except Exception as exc:
        STATE["status"] = "stopped"
        STATE["error"] = str(exc)
        record("stopped", error=str(exc))
        print("STOPPED", repr(exc), flush=True)
    finally:
        for port in (5179, 5180):
            try:
                record("final_snapshot", port=port, snapshot=http(port, "/api/snapshot"))
            except Exception as exc:
                record("final_snapshot_error", port=port, error=str(exc))
        SUMMARY.write_text(json.dumps(STATE, ensure_ascii=False, indent=2), encoding="utf-8")
        print("SUMMARY", SUMMARY, flush=True)
