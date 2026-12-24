// 早期单 Participant DDSService 原型 dds_service.cpp
/*
  职责与状态：
  - 演示最初的 localhost TCP -> ZRDDS DomainParticipant 最小链路；
  - 进程内最多保存一个 Participant，只支持 create/delete/shutdown；
  - 不属于当前 DDSService.vcxproj，当前完整实现位于 DDSService/ 目录；
  - 保留它仅用于对照早期协议和最小故障排查，不应与正式服务同时启动。
*/
#include "DomainParticipantFactory.h"
#include "DomainParticipant.h"
#include "DefaultQos.h"
#include "ZRSleep.h"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <iostream>
#include <sstream>
#include <string>
#include <ctime>

#pragma comment(lib, "Ws2_32.lib")

using namespace DDS;

static const unsigned short SERVICE_PORT = 45890;
// 原型只有一个全局句柄；正式实现已改为 DomainParticipantManager 的记录表。
static DomainParticipant* g_participant = NULL;

static void log_message(const std::string& message)
{
    std::time_t now = std::time(NULL);
    std::tm local_time = {};
    localtime_s(&local_time, &now);

    char timestamp[32] = {};
    std::strftime(
        timestamp,
        sizeof(timestamp),
        "%Y-%m-%d %H:%M:%S",
        &local_time);

    std::cout << "[" << timestamp << "] "
              << message << std::endl;
}

static bool send_line(SOCKET client, const std::string& text)
{
    const std::string line = text + "\n";
    return send(client, line.c_str(), static_cast<int>(line.size()), 0)
        == static_cast<int>(line.size());
}

static void destroy_participant()
{
    // 原型采用级联删除；正式服务为保证资源 ID 可控，采用严格的显式逆序删除。
    if (g_participant == NULL)
    {
        log_message("delete_participant: no active participant");
        return;
    }

    log_message("delete_participant: deleting contained entities");
    ReturnCode_t result =
        g_participant->delete_contained_entities();
    log_message(
        "delete_contained_entities return_code="
        + std::to_string(static_cast<int>(result)));

    log_message("delete_participant: deleting DomainParticipant");
    result = TheParticipantFactory->delete_participant(g_participant);
    log_message(
        "delete_participant return_code="
        + std::to_string(static_cast<int>(result)));

    if (result == RETCODE_OK)
    {
        g_participant = NULL;
    }

    // Give ZRDDS discovery/transport threads time to observe the deletion.
    ZRSleep(100);
}

static std::string handle_command(const std::string& line, bool& stop_service)
{
    // 原型命令是一行一个操作，不包含当前服务使用的 request_id。
    std::istringstream command(line);
    std::string operation;
    command >> operation;

    if (operation == "create_participant")
    {
        int domain_id = -1;
        command >> domain_id;

        log_message(
            "received create_participant, domain_id="
            + std::to_string(domain_id));

        if (domain_id < 0 || domain_id > 232)
        {
            return "{\"ok\":false,\"error\":\"domain_id must be between 0 and 232\"}";
        }
        if (g_participant != NULL)
        {
            return "{\"ok\":false,\"error\":\"a participant is already active\"}";
        }

        g_participant = TheParticipantFactory->create_participant(
            static_cast<DomainId_t>(domain_id),
            DOMAINPARTICIPANT_QOS_DEFAULT,
            NULL,
            STATUS_MASK_NONE);

        if (g_participant == NULL)
        {
            log_message("create_participant failed");
            return "{\"ok\":false,\"error\":\"create_participant failed\"}";
        }

        log_message("create_participant succeeded");

        return "{\"ok\":true,\"operation\":\"create_participant\",\"domain_id\":"
            + std::to_string(domain_id) + "}";
    }

    if (operation == "delete_participant")
    {
        log_message("received delete_participant");
        destroy_participant();
        return "{\"ok\":true,\"operation\":\"delete_participant\"}";
    }

    if (operation == "shutdown")
    {
        log_message("received shutdown");
        destroy_participant();
        stop_service = true;
        return "{\"ok\":true,\"operation\":\"shutdown\"}";
    }

    return "{\"ok\":false,\"error\":\"unknown operation\"}";
}

int main()
{
    // 此入口仅用于独立编译原型文件；当前解决方案应启动 DDSService 项目。
    if (TheParticipantFactory == NULL)
    {
        std::cerr << "TheParticipantFactory is unavailable" << std::endl;
        return 1;
    }

    WSADATA wsa_data;
    if (WSAStartup(MAKEWORD(2, 2), &wsa_data) != 0)
    {
        std::cerr << "WSAStartup failed" << std::endl;
        return 1;
    }

    SOCKET server = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server == INVALID_SOCKET)
    {
        std::cerr << "socket failed" << std::endl;
        WSACleanup();
        return 1;
    }

    sockaddr_in address = {};
    address.sin_family = AF_INET;
    address.sin_port = htons(SERVICE_PORT);
    inet_pton(AF_INET, "127.0.0.1", &address.sin_addr);

    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address))
        == SOCKET_ERROR
        || listen(server, 8) == SOCKET_ERROR)
    {
        std::cerr << "bind/listen failed, error=" << WSAGetLastError() << std::endl;
        closesocket(server);
        WSACleanup();
        return 1;
    }

    std::cerr << "DDS service listening on 127.0.0.1:" << SERVICE_PORT << std::endl;
    log_message("DDS service started");

    bool stop_service = false;
    while (!stop_service)
    {
        SOCKET client = accept(server, NULL, NULL);
        if (client == INVALID_SOCKET)
        {
            break;
        }

        log_message("client connected");

        std::string pending;
        char buffer[512];
        int received = 0;
        while (!stop_service
               && (received = recv(client, buffer, sizeof(buffer), 0)) > 0)
        {
            pending.append(buffer, received);
            std::size_t newline = std::string::npos;
            while ((newline = pending.find('\n')) != std::string::npos)
            {
                const std::string line = pending.substr(0, newline);
                pending.erase(0, newline + 1);
                if (!send_line(client, handle_command(line, stop_service)))
                {
                    break;
                }
            }
        }

        shutdown(client, SD_BOTH);
        closesocket(client);
        log_message("client disconnected");
    }

    closesocket(server);
    log_message("DDS service stopping");
    destroy_participant();
    TheParticipantFactory->finalize_instance();
    WSACleanup();
    return 0;
}
