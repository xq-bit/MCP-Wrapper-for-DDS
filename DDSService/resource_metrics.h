// 资源监控模块 resource_metrics.h
/*
  职责：
  - 汇总各 Manager 当前管理的 DDS 实体数量；
  - 汇总异步任务队列和 Listener 事件缓存状态；
  - 读取 DDSService 进程的 CPU、内存、线程和句柄信息；
  - 统计控制面操作次数、成功率、耗时和传输字节数；
  - 只读取资源状态，不拥有或修改任何 DDS 实体。
*/
#pragma once

#include <cstddef>
#include <chrono>
#include <map>
#include <mutex>
#include <string>

class DomainParticipantManager;
class TopicManager;
class PublicationManager;
class SubscriptionManager;
class TypeAdapterManager;
class TaskManager;
class DdsEventManager;

// 一种控制面操作的累计统计。所有数值从 DDSService 本次启动开始累计。
struct OperationMetrics
{
    unsigned long long requests = 0;
    unsigned long long succeeded = 0;
    unsigned long long failed = 0;
    // 内部按微秒累计，输出时再转换为毫秒，避免快速查询全部显示为 0 ms。
    unsigned long long total_duration_us = 0;
    unsigned long long max_duration_us = 0;
    unsigned long long request_bytes = 0;
    unsigned long long response_bytes = 0;
};

class ResourceMetricsManager
{
public:
    ResourceMetricsManager(
        DomainParticipantManager& participants,
        TopicManager& topics,
        PublicationManager& publication,
        SubscriptionManager& subscription,
        TypeAdapterManager& adapters,
        TaskManager& tasks,
        DdsEventManager& events);

    // 记录一次 TCP 控制命令的结果；不保存参数正文或业务数据。
    void record_operation(
        const std::string& operation,
        bool succeeded,
        unsigned long long duration_us,
        std::size_t request_bytes,
        std::size_t response_bytes);

    // 返回服务、DDS 实体、任务、事件和操作统计组成的统一 JSON 快照。
    std::string snapshot();

private:
    DomainParticipantManager& participants_;
    TopicManager& topics_;
    PublicationManager& publication_;
    SubscriptionManager& subscription_;
    TypeAdapterManager& adapters_;
    TaskManager& tasks_;
    DdsEventManager& events_;

    const std::chrono::steady_clock::time_point started_at_;
    mutable std::mutex mutex_;
    std::map<std::string, OperationMetrics> operations_;
    unsigned long long last_cpu_time_100ns_ = 0;
    std::chrono::steady_clock::time_point last_cpu_sample_;
};
