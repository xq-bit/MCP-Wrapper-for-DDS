// TCP 协议模块 service_protocol.cpp
/*
  职责：
  - 解析普通命令；
  - 根据操作名称分发功能；
  - 解析命令参数；
  - 调用具体模块；
  - 将跨模块操作交给 DdsServiceCoordinator；
  - 发送 JSON 响应；
  - 处理 shutdown；
  - 接收一行文本；
  - 发送一行文本；
  - 接收 PREPARE 的定长数据
*/
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include "dds_service_modules.h"
#include "dds_service_coordinator.h"
#include "dds_service_registry.h"
#include "idl_request_handler.h"
#include <algorithm>
#include <chrono>
#include <mutex>
#include <sstream>
#include <string>
using namespace DDS;

namespace
{

// TCP 协议层不拥有 DDS 实体，也不直接保存资源 Map。它只解析请求、校验
// 基本格式并调用 Manager；实体生命周期和 DDS 原生 API 仍由对应 Manager 负责。

// 创建实体命令把可选 QoS JSON 放在固定位置参数之后。JSON 内部可以包含空格，
// 因此不能继续用 operator>> 拆分，而是读取并裁剪这一行剩余的全部文本。
std::string remaining_qos_json(std::istringstream& command)
{
    std::string json;
    std::getline(command, json);
    const std::size_t first = json.find_first_not_of(" \t\r");
    if (first == std::string::npos)
        return "{}";
    json.erase(0, first);
    const std::size_t last = json.find_last_not_of(" \t\r");
    if (last != std::string::npos)
        json.erase(last + 1);
    return json;
}

std::string submit_take_task(
    int reader_id,
    unsigned long timeout_ms,
    const std::string& request_id)
{
    if (!g_task_manager)
        return "{\"ok\":false,\"status\":\"failed\",\"error_code\":\"SERVICE_UNAVAILABLE\",\"error\":\"task manager is unavailable\",\"retryable\":true}";

    // 接受任务前先验证 Reader；真正执行时仍会再次查询，防止排队期间资源被删除。
    {
        std::lock_guard<std::mutex> lock(g_dds_operation_mutex);
        if (!g_subscription_manager ||
            g_subscription_manager->find_reader(reader_id) == NULL)
            return "{\"ok\":false,\"status\":\"failed\",\"error_code\":\"NOT_FOUND\",\"error\":\"reader not found\",\"retryable\":false}";
    }

    const std::string signature =
        std::to_string(reader_id) + ":" + std::to_string(timeout_ms);
    return g_task_manager->submit(
        "take_data",
        request_id,
        signature,
        [reader_id, timeout_ms](TaskContext& context) -> std::string
        {
            if (!g_subscription_manager)
                return "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}";
            return g_subscription_manager->wait_take_json(
                reader_id,
                timeout_ms,
                [&context]() { return context.cancellation_requested(); },
                [&context](int progress) { context.report_progress(progress); });
        });
}

} // namespace

// 普通请求格式为：operation 后跟零个或多个空格分隔参数，响应始终是一行 JSON。
// 本函数只做协议解析与路由；实体存在性和 DDS 前置条件由具体 Manager 判断。
static std::string handle_command_impl(const std::string& line, bool& stop_service)
{
    std::istringstream command(line);
    std::string operation;
    command >> operation;

    // 任务查询不访问 DDS Manager，因此不会被后台 take 的短临界区阻塞。
    if (operation == "get_task_status")
    {
        std::string task_id, extra;
        command >> task_id;
        if (task_id.empty() || command >> extra)
            return "{\"ok\":false,\"error_code\":\"INVALID_ARGUMENT\",\"error\":\"one task_id is required\"}";
        return g_task_manager.get() == NULL
            ? "{\"ok\":false,\"error\":\"task manager is unavailable\"}"
            : g_task_manager->status(task_id);
    }
    if (operation == "list_tasks")
        return g_task_manager.get() == NULL
            ? "{\"ok\":false,\"error\":\"task manager is unavailable\"}"
            : g_task_manager->list();
    if (operation == "cancel_task")
    {
        std::string task_id, extra;
        command >> task_id;
        if (task_id.empty() || command >> extra)
            return "{\"ok\":false,\"error_code\":\"INVALID_ARGUMENT\",\"error\":\"one task_id is required\"}";
        return g_task_manager.get() == NULL
            ? "{\"ok\":false,\"error\":\"task manager is unavailable\"}"
            : g_task_manager->cancel(task_id);
    }
    if (operation == "wait_task")
    {
        std::string task_id, extra;
        long long timeout_ms = 0;
        command >> task_id >> timeout_ms;
        if (task_id.empty() || command.fail() || command >> extra ||
            timeout_ms < 0 || timeout_ms > 60000)
            return "{\"ok\":false,\"error_code\":\"INVALID_ARGUMENT\",\"error\":\"wait_task requires task_id and timeout_ms 0..60000\"}";
        return g_task_manager.get() == NULL
            ? "{\"ok\":false,\"error\":\"task manager is unavailable\"}"
            : g_task_manager->wait(task_id, static_cast<unsigned long>(timeout_ms));
    }
    if (operation == "take_json")
    {
        int id = 0;
        long long requested_timeout = 0;
        std::string request_id, extra;
        if (!(command >> id) || id <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"take_json requires reader_id and timeout_ms 0..600000\"}";
        command >> std::ws;
        if (command.eof())
        {
            std::lock_guard<std::mutex> lock(g_dds_operation_mutex);
            return take_json(id);
        }
        if (!(command >> requested_timeout))
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"timeout_ms must be an integer\"}";
        if (requested_timeout < 0 || requested_timeout > 600000)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"timeout_ms must be between 0 and 600000\"}";
        if (requested_timeout == 0)
        {
            if (command >> extra)
                return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"unexpected take_json arguments\"}";
            std::lock_guard<std::mutex> lock(g_dds_operation_mutex);
            return take_json(id);
        }
        if (!(command >> request_id) || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"asynchronous take_json requires one request_id\"}";

        return submit_take_task(id, static_cast<unsigned long>(requested_timeout), request_id);
    }
    if (operation == "shutdown")
    {
        stop_service = true;
        return "{\"ok\":true,\"operation\":\"shutdown\"}";
    }

    // 其余操作是短同步 DDS 调用。此锁保护 Manager Map 和原生 DDS 句柄；
    // WaitSet 等待和 IDL 编译不会持有它。
    std::lock_guard<std::mutex> dds_lock(g_dds_operation_mutex);
    if (operation == "get_resource_metrics")
    {
        std::string extra;
        if (command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_resource_metrics does not accept arguments\"}";
        return g_metrics_manager
            ? g_metrics_manager->snapshot()
            : "{\"ok\":false,\"error\":\"resource metrics manager is unavailable\"}";
    }
    if (operation == "set_reader_streaming")
    {
        int id = 0, enabled = -1;
        std::string extra;
        if (!(command >> id >> enabled) || id <= 0 || (enabled != 0 && enabled != 1) || command >> extra)
            return "{\"ok\":false,\"error\":\"set_reader_streaming requires reader_id and enabled 0/1\"}";
        return g_subscription_manager->set_streaming(id, enabled == 1);
    }
    if (operation == "list_discovered_participants")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"error\":\"positive participant_id required\"}";
        return g_participant_manager->list_discovered(id);
    }
    if (operation == "load_adapter")
    {
        // DLL 路径可能包含空格，因此读取该行剩余部分而不是使用 operator>>。
        std::string path;
        std::getline(command, path);
        const std::size_t first = path.find_first_not_of(" \t\r");
        if (first == std::string::npos)
            return "{\"ok\":false,\"error\":\"dll_path is required\"}";
        path.erase(0, first);
        return g_adapter_manager->load(path);
    }
    if (operation == "adapter_status")
        return g_adapter_manager->status();
    if (operation == "adapter_schema")
    {
        std::string type_name;
        command >> type_name;
        return g_adapter_manager->schema(type_name);
    }
    if (operation == "unload_adapter")
    {
        std::string type;
        command >> type;
        // Adapter 不拥有 Topic；卸载前从 TopicManager 获取当前引用类型快照。
        return g_coordinator->unload_adapter(type);
    }
    if (operation == "create_participant")
    {
        int domain = -1;
        std::string extra;
        if (!(command >> domain) || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"create_participant requires one domain_id\"}";
        return g_coordinator->create_participant(domain);
    }
    if (operation == "list_domains")
    {
        std::string extra;
        if (command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"list_domains does not accept arguments\"}";
        return g_coordinator->list_domains();
    }
    if (operation == "list_participants")
    {
        int domain = -1;
        std::string extra;
        if (!(command >> domain) || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"list_participants requires one domain filter\"}";
        return g_coordinator->list_participants(domain);
    }
    if (operation == "get_participant")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_participant requires one positive participant_id\"}";
        return g_coordinator->get_participant(id);
    }
    if (operation == "get_participant_entities")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_participant_entities requires one positive participant_id\"}";
        return g_coordinator->get_participant_entities(id);
    }
    if (operation == "delete_participant")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"delete_participant requires one positive participant_id\"}";
        return g_coordinator->delete_participant(id);
    }
    if (operation == "register_type")
    {
        std::string type;
        int participant = 0;
        command >> type >> participant;
        // 将本地 participant_id 解析成原生句柄后交给 DLL 的 register_type。
        return g_coordinator->register_type(type, participant);
    }
    if (operation == "create_topic")
    {
        int participant = 0;
        std::string type, name;
        if (!(command >> participant >> type >> name) || participant <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"create_topic requires participant_id, type_name and topic_name\"}";
        return g_coordinator->create_topic(
            participant, type, name, remaining_qos_json(command));
    }
    if (operation == "list_topics")
    {
        int participant = 0;
        command >> participant;
        return g_coordinator->list_topics(participant);
    }
    if (operation == "list_discovered_topics")
    {
        int participant = 0;
        std::string extra;
        if (!(command >> participant) || participant <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"list_discovered_topics requires one positive participant_id\"}";
        return g_coordinator->list_discovered_topics(participant);
    }
    if (operation == "topic_info")
    {
        int participant = 0;
        std::string name;
        command >> participant >> name;
        return g_coordinator->topic_info(participant, name);
    }
    if (operation == "set_topic_qos")
    {
        int id = 0;
        if (!(command >> id) || id <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"set_topic_qos requires a positive topic_id\"}";
        return g_coordinator->set_topic_qos(id, remaining_qos_json(command));
    }
    if (operation == "delete_topic")
    {
        int id = 0;
        command >> id;
        return g_coordinator->delete_topic(id);
    }
    if (operation == "create_publisher")
    {
        int participant = 0;
        if (!(command >> participant) || participant <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"create_publisher requires a positive participant_id\"}";
        return create_publisher(participant, remaining_qos_json(command));
    }
    if (operation == "list_datawriters")
    {
        int publisher = 0;
        std::string extra;
        if (!(command >> publisher) || publisher <= 0 || command >> extra)
            return "{\"ok\":false,\"error\":\"list_datawriters requires one positive publisher_id\"}";
        return list_writers(publisher);
    }
    if (operation == "get_publisher_qos")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_publisher_qos requires one positive publisher_id\"}";
        return get_publisher_qos(id);
    }
    if (operation == "set_publisher_qos")
    {
        int id = 0;
        if (!(command >> id) || id <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"set_publisher_qos requires a positive publisher_id\"}";
        return set_publisher_qos(id, remaining_qos_json(command));
    }
    if (operation == "get_datawriter_qos")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_datawriter_qos requires one positive writer_id\"}";
        return get_writer_qos(id);
    }
    if (operation == "set_datawriter_qos")
    {
        int id = 0;
        if (!(command >> id) || id <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"set_datawriter_qos requires a positive writer_id\"}";
        return set_writer_qos(id, remaining_qos_json(command));
    }
    if (operation == "get_datawriter_status")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_datawriter_status requires one positive writer_id\"}";
        return get_writer_status(id);
    }
    if (operation == "delete_publisher")
    {
        int id = 0;
        command >> id;
        return delete_publisher(id);
    }
    if (operation == "create_subscriber")
    {
        int participant = 0;
        if (!(command >> participant) || participant <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"create_subscriber requires a positive participant_id\"}";
        return create_subscriber(participant, remaining_qos_json(command));
    }
    if (operation == "list_datareaders")
    {
        int subscriber = 0;
        std::string extra;
        if (!(command >> subscriber) || subscriber <= 0 || command >> extra)
            return "{\"ok\":false,\"error\":\"list_datareaders requires one positive subscriber_id\"}";
        return list_readers(subscriber);
    }
    if (operation == "get_subscriber_qos")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_subscriber_qos requires one positive subscriber_id\"}";
        return get_subscriber_qos(id);
    }
    if (operation == "set_subscriber_qos")
    {
        int id = 0;
        if (!(command >> id) || id <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"set_subscriber_qos requires a positive subscriber_id\"}";
        return set_subscriber_qos(id, remaining_qos_json(command));
    }
    if (operation == "get_datareader_qos")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_datareader_qos requires one positive reader_id\"}";
        return get_reader_qos(id);
    }
    if (operation == "set_datareader_qos")
    {
        int id = 0;
        if (!(command >> id) || id <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"set_datareader_qos requires a positive reader_id\"}";
        return set_reader_qos(id, remaining_qos_json(command));
    }
    if (operation == "get_datareader_status")
    {
        int id = 0;
        std::string extra;
        if (!(command >> id) || id <= 0 || command >> extra)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"get_datareader_status requires one positive reader_id\"}";
        return get_reader_status(id);
    }
    if (operation == "delete_subscriber")
    {
        int id = 0;
        command >> id;
        return delete_subscriber(id);
    }
    if (operation == "create_datawriter")
    {
        int publisher = 0, topic = 0;
        if (!(command >> publisher >> topic) || publisher <= 0 || topic <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"create_datawriter requires positive publisher_id and topic_id\"}";
        return create_writer(publisher, topic, remaining_qos_json(command));
    }
    if (operation == "delete_datawriter")
    {
        int id = 0;
        command >> id;
        return delete_writer(id);
    }
    if (operation == "create_datareader")
    {
        int subscriber = 0, topic = 0;
        if (!(command >> subscriber >> topic) || subscriber <= 0 || topic <= 0)
            return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"create_datareader requires positive subscriber_id and topic_id\"}";
        return create_reader(subscriber, topic, remaining_qos_json(command));
    }
    if (operation == "delete_datareader")
    {
        int id = 0;
        command >> id;
        return delete_reader(id);
    }
    if (operation == "publish_json")
    {
        int id = 0;
        command >> id;
        std::string json;
        // JSON 内可包含空格，所以保留 writer_id 后的全部字符。
        std::getline(command, json);
        const std::size_t first = json.find_first_not_of(" \t\r");
        if (first != std::string::npos)
            json.erase(0, first);
        return publish_json(id, json);
    }
    return "{\"ok\":false,\"error\":\"unknown operation\"}";
}

// 为普通命令统一测量控制面耗时与字节数，再调用实际协议分发函数。
std::string handle_command(const std::string& line, bool& stop_service)
{
    std::istringstream parser(line);
    std::string operation;
    parser >> operation;
    const auto started = std::chrono::steady_clock::now();
    const std::string response = handle_command_impl(line, stop_service);
    const unsigned long long duration_us = static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - started).count());
    if (g_metrics_manager)
    {
        g_metrics_manager->record_operation(
            operation,
            response.find("\"ok\":true") != std::string::npos,
            duration_us,
            line.size(),
            response.size());
    }
    return response;
}

bool send_line(SOCKET client, const std::string& text)
{
    // 普通响应以换行作为帧边界；调用方无需自行添加换行。
    const std::string line = (!text.empty() && text[text.size() - 1] == '\n') ? text : text + "\n";
    // send 和 recv 一样允许短写，尤其是状态列表较大时不能假设一次写完。
    std::size_t sent = 0;
    while (sent < line.size())
    {
        const int chunk = send(
            client,
            line.data() + sent,
            static_cast<int>(line.size() - sent),
            0);
        if (chunk <= 0)
            return false;
        sent += static_cast<std::size_t>(chunk);
    }
    return true;
}

// 为一个 TCP 客户端提供持续事件流；连接建立后只在事件到达或心跳时发送数据。
bool stream_events(SOCKET client, unsigned long long after)
{
    if (!g_event_manager)
    {
        send_line(client, "{\"ok\":false,\"error\":\"event manager is unavailable\"}");
        return false;
    }

    const std::string connected =
        "{\"ok\":true,\"operation\":\"subscribe_events\",\"stream_id\":\"" +
        g_event_manager->stream_id() + "\",\"next_cursor\":" + std::to_string(after) + "}";
    if (!send_line(client, connected))
        return false;

    while (true)
    {
        // 30 秒超时只用于发送心跳，避免客户端无法判断连接是否仍然有效。
        const std::string batch = g_event_manager->wait_for_events(after, 32, 30000);
        if (batch.empty())
            return true; // 服务正在停止。
        if (!send_line(client, batch))
            return false; // 浏览器关闭 SSE 连接。
    }
}

bool receive_line(SOCKET client, std::string& line)
{
    // 逐字节读取实现简单且适合低频控制协议；4096 上限防止无界内存增长。
    line.clear();
    char ch = 0;
    while (line.size() < 4096)
    {
        if (recv(client, &ch, 1, 0) != 1)
            return false;
        if (ch == '\n')
            return true;
        line += ch;
    }
    return false;
}

bool receive_all(SOCKET client, char* buffer, size_t size)
{
    // recv 可能短读，循环直到取得 PREPARE 头声明的全部 IDL 字节。
    while (size > 0)
    {
        const int received = recv(client, buffer, static_cast<int>(size), 0);
        if (received <= 0)
            return false;
        buffer += received;
        size -= static_cast<size_t>(received);
    }
    return true;
}
