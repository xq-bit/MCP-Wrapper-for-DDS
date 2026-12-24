// 公共模块接口 dds_service_modules.h
/*
  职责：
  - 暴露发布与订阅模块的协议兼容入口；
  - 声明 Publisher、Subscriber、Writer、Reader 操作；
  - 声明 JSON 数据发布与接收操作；
  - 跨模块 Participant、Topic 和 Adapter 操作由 Coordinator 直接提供；
  - 声明服务清理和 TCP 协议辅助函数。
*/
// 公共模块接口 dds_service_modules.h
#pragma once
#include <cstddef>
#include <string>
// DDS 功能模块的协议适配入口。参数中的 ID 都是 DDSService 本地 ID；
// 返回值是已经序列化的一行 JSON，不是原生 DDS ReturnCode_t。
std::string create_publisher(int participant_id, const std::string& qos_json);
std::string list_writers(int publisher_id);
std::string get_publisher_qos(int publisher_id);
std::string set_publisher_qos(int publisher_id, const std::string& qos_json);
std::string get_writer_qos(int writer_id);
std::string set_writer_qos(int writer_id, const std::string& qos_json);
std::string get_writer_status(int writer_id);
std::string delete_publisher(int publisher_id);
std::string create_writer(int publisher_id, int topic_id, const std::string& qos_json);
std::string delete_writer(int writer_id);
std::string publish_json(int writer_id, const std::string& json);
std::string create_subscriber(int participant_id, const std::string& qos_json);
std::string list_readers(int subscriber_id);
std::string get_subscriber_qos(int subscriber_id);
std::string set_subscriber_qos(int subscriber_id, const std::string& qos_json);
std::string get_reader_qos(int reader_id);
std::string set_reader_qos(int reader_id, const std::string& qos_json);
std::string get_reader_status(int reader_id);
std::string delete_subscriber(int subscriber_id);
std::string create_reader(int subscriber_id, int topic_id, const std::string& qos_json);
std::string delete_reader(int reader_id);
std::string take_json(int reader_id);
// 服务退出时按依赖逆序清理全部本地资源。
void cleanup_all();

// Resident service transport and command dispatch.
// TCP 服务协议声明
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
// 解析普通单行命令；shutdown 命令会把 stop_service 置为 true。
std::string handle_command(const std::string& line, bool& stop_service);
// send_line/receive_line 使用换行分帧；receive_all 用于 PREPARE 定长正文。
bool send_line(SOCKET client, const std::string& text);
bool receive_line(SOCKET client, std::string& line);
bool receive_all(SOCKET client, char* buffer, size_t size);
// 建立持续事件连接；服务端在事件到达时主动向客户端发送 JSON 行。
bool stream_events(SOCKET client, unsigned long long after);
