// 全局注册表模块 dds_service_registry.cpp
/*
  职责：
  - 保存各独立资源管理器的全局实例；
  - 记录服务运行日志；
  - 保存不拥有实体状态的跨模块 Coordinator。
  - 保存只读汇总指标的资源监控管理器。
*/
#include "dds_service_registry.h"

#include <ctime>
#include <iostream>
#include <mutex>

using namespace DDS;

std::unique_ptr<TopicManager> g_topic_manager;
std::unique_ptr<PublicationManager> g_publication_manager;
std::unique_ptr<SubscriptionManager> g_subscription_manager;
std::unique_ptr<TypeAdapterManager> g_adapter_manager;
std::unique_ptr<DomainParticipantManager> g_participant_manager;
std::unique_ptr<DdsServiceCoordinator> g_coordinator;
std::unique_ptr<TaskManager> g_task_manager;
std::unique_ptr<DdsEventManager> g_event_manager;
std::unique_ptr<ResourceMetricsManager> g_metrics_manager;
std::mutex g_dds_operation_mutex;
namespace
{
std::mutex g_log_mutex;
}

// 统一日志
void log_message(const std::string& message)
{
    // 所有模块最终走同一日志格式；std::endl 同时刷新缓冲区，便于实时观察测试。
    std::time_t now = std::time(NULL);
    std::tm local_time = {};
    localtime_s(&local_time, &now);
    char timestamp[32] = {};
    std::strftime(timestamp, sizeof(timestamp), "%Y-%m-%d %H:%M:%S", &local_time);
    std::lock_guard<std::mutex> lock(g_log_mutex);
    std::cout << "[" << timestamp << "] " << message << std::endl;
}
