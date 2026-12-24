// 服务清理模块 service_cleanup.cpp
/*
  职责：
  - 按 DDS 实体依赖的逆序释放资源；
  - 依次清理 Writer、Reader、Publisher、Subscriber、Topic；
  - 删除 Participant 后再卸载 TypeAdapter；
  - 记录无法继续清理时的错误响应。
*/
// Release entities in the inverse dependency order before unloading adapters.
#include "dds_service_modules.h"
#include "dds_service_coordinator.h"
#include "dds_service_registry.h"

namespace
{
// 判断一个清理响应是否成功；失败时记录原因并让调用方停止继续删除。
bool cleanup_succeeded(const char* resource, const std::string& response)
{
    if (response.find("\"ok\":true") != std::string::npos)
        return true;
    log_message(std::string(resource) + " cleanup stopped: " + response);
    return false;
}
} // namespace

// 按叶子到根的依赖顺序清理所有 DDS 实体和 TypeAdapter。
void cleanup_all()
{
    // DDS 删除顺序必须从叶子到根：端点 -> Pub/Sub -> Topic -> Participant。
    // 每轮重新读取 first_*，因为成功删除后对应 Map 已发生变化。
    while (g_publication_manager && !g_publication_manager->empty_writers())
        if (!cleanup_succeeded(
                "DataWriter",
                delete_writer(g_publication_manager->first_writer_id())))
            break;
    while (g_subscription_manager && !g_subscription_manager->empty_readers())
        if (!cleanup_succeeded(
                "DataReader",
                delete_reader(g_subscription_manager->first_reader_id())))
            break;
    while (g_publication_manager && !g_publication_manager->empty_publishers())
        if (!cleanup_succeeded(
                "Publisher",
                delete_publisher(g_publication_manager->first_publisher_id())))
            break;
    while (g_subscription_manager && !g_subscription_manager->empty_subscribers())
        if (!cleanup_succeeded(
                "Subscriber",
                delete_subscriber(g_subscription_manager->first_subscriber_id())))
            break;
    while (g_topic_manager && !g_topic_manager->empty())
        if (!cleanup_succeeded(
                "Topic",
                g_coordinator->delete_topic(g_topic_manager->first_id())))
            break;
    while (g_participant_manager && !g_participant_manager->empty())
    {
        const int participant_id = g_participant_manager->first_id();
        const std::string response = g_coordinator->delete_participant(participant_id);
        // 删除失败时停止 Participant 循环，避免同一记录导致无限循环。
        if (!cleanup_succeeded("DomainParticipant", response))
            break;
    }
    while (g_adapter_manager && !g_adapter_manager->empty())
    {
        // 正常情况下 Topic 已全部删除，active_types 应为空；仍显式查询以保护顺序约束。
        if (!cleanup_succeeded(
                "TypeAdapter",
                g_coordinator->unload_adapter(g_adapter_manager->first_type_name())))
            break;
    }
}
