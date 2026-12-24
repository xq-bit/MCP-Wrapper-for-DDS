// 全局注册表模块 dds_service_registry.h
/*
  职责：
  - 声明各资源管理器的全局实例；
  - 声明跨模块 Coordinator 实例；
  - 声明资源监控管理器实例；
  - 声明统一日志接口；
  - 不保存任何 DDS 实体记录。
*/
#pragma once

#include <memory>
#include <mutex>
#include <string>

// ReturnCode_t.h declares the vendor-neutral DDS_RETCODE_* enum values.
// Keep this registry header independent from the C++ wrapper constants.
#include "ReturnCode_t.h"

#include "domain_participant_manager.h"
#include "dds_service_coordinator.h"
#include "publication_manager.h"
#include "subscription_manager.h"
#include "topic_manager.h"
#include "type_adapter_manager.h"
#include "task_manager.h"
#include "dds_event_manager.h"
#include "resource_metrics.h"

// 这些全局变量只负责让协议入口访问组合根创建的 Manager。
// 每类资源的记录仍只保存在对应 Manager 内，不构成第二套全局状态表。
extern std::unique_ptr<TopicManager> g_topic_manager;
extern std::unique_ptr<PublicationManager> g_publication_manager;
extern std::unique_ptr<SubscriptionManager> g_subscription_manager;
extern std::unique_ptr<TypeAdapterManager> g_adapter_manager;
extern std::unique_ptr<DomainParticipantManager> g_participant_manager;
extern std::unique_ptr<DdsServiceCoordinator> g_coordinator;
extern std::unique_ptr<TaskManager> g_task_manager;
extern std::unique_ptr<DdsEventManager> g_event_manager;
extern std::unique_ptr<ResourceMetricsManager> g_metrics_manager;

// 后台任务和 TCP 请求访问 DDS Manager 时使用同一把锁，避免删除与 take 并发。
// 任务状态查询不需要此锁，因此长时间等待数据时仍可查询或取消任务。
extern std::mutex g_dds_operation_mutex;

// 统一辅助接口，供不应依赖其他 Manager 实现细节的模块调用。
void log_message(const std::string& message);
