// DDSService 主程序模块 main.cpp
/*
  职责：
  - 解析服务端口并初始化 Winsock；
  - 初始化 Participant 管理器；
  - 创建并连接各独立资源管理器；
  - 创建不持有实体的跨模块 Coordinator；
  - 创建异步任务管理器并在退出前停止 worker；
  - 创建统一资源监控管理器；
  - 创建 TCP 监听端口并接受客户端连接；
  - 将请求分发到协议和 IDL 模块；
  - 服务退出时按依赖逆序清理资源。
*/
// DDSService process entry point. Capability implementations are split into
// resource managers, coordination, protocol, IDL pipeline, tasks and cleanup modules.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#include <ws2tcpip.h>
#include <iostream>
#include <memory>
#include <cstdlib>
#include <string>
#include <sstream>
#include <thread>
#include <vector>

#include "DomainParticipantFactory.h"
#include "dds_service_coordinator.h"
#include "idl_request_handler.h"
#include "dds_service_modules.h"
#include "dds_service_registry.h"
#include "type_adapter_manager.h"
#include "topic_manager.h"
#include "publication_manager.h"
#include "subscription_manager.h"
#include "task_manager.h"
#include "dds_event_manager.h"
#include "resource_metrics.h"

#pragma comment(lib, "Ws2_32.lib")

using namespace DDS;
static const unsigned short SERVICE_PORT = 45890; // 默认端口

// 解析端口文本并检查其是否位于 1..65535。
static bool parse_port_value(const char* text, unsigned long& value)
{
    if (text == NULL || *text == '\0')
        return false;
    char* end = NULL;
    const unsigned long parsed = std::strtoul(text, &end, 10); // 转换为数字
    // 校验不合法的端口值
    if (end == text || *end != '\0' || parsed < 1 || parsed > 65535)
        return false;
    // 保存到value中
    value = parsed;
    return true;
}

// 按“默认值、环境变量、命令行参数”的优先级解析服务监听端口。
// argc/argv 来自主程序入口；成功时把最终端口写入 port。
static bool parse_service_port(int argc, char** argv, unsigned short& port)
{
    // 优先级：默认值 < DDS_SERVICE_PORT 环境变量 < --port 命令行参数。
    unsigned long value = SERVICE_PORT;
    const char* environment = std::getenv("DDS_SERVICE_PORT"); // 从环境变量获取端口
    if (environment != NULL && *environment != '\0' && !parse_port_value(environment, value))
        return false;
    for (int index = 1; index < argc; ++index)
    {
        if (std::string(argv[index]) != "--port")
            continue;
        if (index + 1 >= argc || !parse_port_value(argv[++index], value))
            return false;
    }
    // 把合法端口保存到port
    port = static_cast<unsigned short>(value);
    return true;
}

// DDSService 进程入口：组装各资源管理器，启动 TCP 控制平面，
// 循环处理请求，并在退出时按依赖逆序停止线程、删除实体和释放 DDS 工厂。
// 返回值：0 表示正常退出，1/2 表示 DDS、网络或启动参数初始化失败。
int main(int argc, char** argv)
{
    // 1. 在创建任何 DDS 或网络资源前完成配置校验。
    unsigned short service_port = SERVICE_PORT;
    // 根据环境变量或启动参数处理端口
    if (!parse_service_port(argc, argv, service_port))
    {
        std::cerr << "invalid service port; use --port 1..65535" << std::endl;
        return 2;
    }
    // 检查DDS工厂状态
    if (TheParticipantFactory == NULL)
    {
        std::cerr << "TheParticipantFactory is unavailable" << std::endl;
        return 1;
    }

    // 2. 按依赖顺序组装资源管理器
    //    直接依赖通过构造函数引用建立，反向生命周期检查集中到 Coordinator。

    // 域参与者管理器
    g_participant_manager.reset(new DomainParticipantManager(TheParticipantFactory, &log_message));
    // 事件管理器
    g_event_manager.reset(new DdsEventManager());
    // 数据类型适配器管理器
    g_adapter_manager.reset(new TypeAdapterManager(&log_message, *g_participant_manager));
    // 主题管理器
    g_topic_manager.reset(new TopicManager(*g_participant_manager, *g_adapter_manager));
    // 发布者管理器
    g_publication_manager.reset(new PublicationManager(*g_participant_manager, *g_topic_manager, *g_adapter_manager));
    // 订阅者管理器
    g_subscription_manager.reset(new SubscriptionManager(*g_participant_manager, *g_topic_manager, *g_adapter_manager, *g_event_manager));
    // bind/WSA 失败等提前退出路径也必须先停止后台线程。
    struct ReaderThreadGuard {
        ~ReaderThreadGuard() { if (g_subscription_manager) g_subscription_manager->stop_receivers(); }
    } reader_thread_guard;
    // 跨模块协调器
    g_coordinator.reset(new DdsServiceCoordinator(
        *g_participant_manager,
        *g_topic_manager,
        *g_publication_manager,
        *g_subscription_manager,
        *g_adapter_manager,
        &log_message));
    // 任务管理器
    // 多 Worker 允许不同 Reader 的 WaitSet 接收任务同时等待。
    g_task_manager.reset(new TaskManager(16, 256, &log_message, 16));
    // 资源监控只持有各 Manager 的引用，必须在依赖都创建后再构造。
    g_metrics_manager.reset(new ResourceMetricsManager(
        *g_participant_manager,
        *g_topic_manager,
        *g_publication_manager,
        *g_subscription_manager,
        *g_adapter_manager,
        *g_task_manager,
        *g_event_manager));

    // 3. 初始化本机控制平面的 Winsock/TCP 监听端口。
    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0) return 1;
    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == INVALID_SOCKET) { WSACleanup(); return 1; }
    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(service_port);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == SOCKET_ERROR || listen(server, 8) == SOCKET_ERROR)
    {
        std::cerr << "bind/listen failed, error=" << WSAGetLastError() << std::endl;
        closesocket(server);
        WSACleanup();
        return 1;
    }
    std::cout << "DDS service listening on 127.0.0.1:" << service_port << std::endl;
    log_message("DDS service started, control_port=" + std::to_string(service_port));
    // 4. 同步接受连接。每条连接处理一个请求，然后关闭连接；DDS 实体继续常驻。
    // 普通控制请求仍按请求顺序处理；subscribe_events 会转交独立线程，避免长期连接阻塞控制面。
    bool stop_service = false;
    // 每个持久事件连接独立运行，避免长期等待阻塞普通控制请求。
    std::vector<std::thread> event_threads;
    while (!stop_service)
    {
        SOCKET client = accept(server, NULL, NULL);
        if (client == INVALID_SOCKET) break;
        std::string line;
        if (receive_line(client, line))
        {
            std::istringstream request(line);
            std::string operation;
            request >> operation;
            if (operation == "subscribe_events")
            {
                long long parsed_after = 0;
                std::string extra;
                if (!(request >> parsed_after) || parsed_after < 0 || request >> extra)
                {
                    send_line(client, "{\"ok\":false,\"error\":\"subscribe_events requires one cursor\"}");
                    shutdown(client, SD_BOTH);
                    closesocket(client);
                    continue;
                }
                const unsigned long long after = static_cast<unsigned long long>(parsed_after);
                event_threads.emplace_back([client, after]()
                {
                    stream_events(client, after);
                    shutdown(client, SD_BOTH);
                    closesocket(client);
                });
                // 事件线程已经接管 socket，主循环不能再次关闭。
                client = INVALID_SOCKET;
            }
            // PREPARE 只接收定长正文并提交后台编译，连接会立即收到 accepted。
            if (line.rfind("PREPARE ", 0) == 0)
                IdlRequestHandler::handle_prepare(client, line, &receive_all, &send_line, &log_message);
            else if (client != INVALID_SOCKET && operation != "subscribe_events")
                send_line(client, handle_command(line, stop_service));
        }
        if (client != INVALID_SOCKET)
        {
            shutdown(client, SD_BOTH);
            closesocket(client);
        }
    }
    // 5. shutdown 或监听失败后，按 DDS 依赖逆序释放所有资源。
    closesocket(server);
    if (g_event_manager) g_event_manager->stop();
    for (std::vector<std::thread>::iterator it = event_threads.begin();
         it != event_threads.end(); ++it)
        if (it->joinable()) it->join();
    // 先停止 worker，确保清理 Manager 时没有后台任务仍在访问 DDS 句柄。
    if (g_task_manager) g_task_manager->shutdown();
    g_subscription_manager->stop_receivers();
    cleanup_all();
    g_metrics_manager.reset();
    g_task_manager.reset();
    g_coordinator.reset();
    g_subscription_manager.reset();
    g_event_manager.reset();
    g_publication_manager.reset();
    g_topic_manager.reset();
    g_adapter_manager.reset();
    g_participant_manager.reset();
    // 所有 Participant 删除后终结 ZRDDS 工厂。
    TheParticipantFactory->finalize_instance();
    WSACleanup();
    return 0;
}
