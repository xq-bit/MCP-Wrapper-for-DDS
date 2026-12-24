// 资源监控模块 resource_metrics.cpp
/*
  职责：
  - 从各资源管理器读取数量快照；
  - 从 Windows 读取当前 DDSService 进程资源占用；
  - 生成供 MCP 和 Web 前端直接使用的结构化监控结果。
*/
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include "resource_metrics.h"

#include "dds_event_manager.h"
#include "domain_participant_manager.h"
#include "publication_manager.h"
#include "service_utils.h"
#include "subscription_manager.h"
#include "task_manager.h"
#include "topic_manager.h"
#include "type_adapter_manager.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

#pragma comment(lib, "Psapi.lib")

namespace
{

// FILETIME 使用 100ns 为单位，把高低 32 位合并成便于计算的整数。
unsigned long long file_time_value(const FILETIME& value)
{
    ULARGE_INTEGER result;
    result.LowPart = value.dwLowDateTime;
    result.HighPart = value.dwHighDateTime;
    return result.QuadPart;
}

// 统计当前进程的线程数量；快照创建失败时返回 0，不影响其他指标。
unsigned long process_thread_count(DWORD process_id)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return 0;

    unsigned long count = 0;
    THREADENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    if (Thread32First(snapshot, &entry))
    {
        do
        {
            if (entry.th32OwnerProcessID == process_id)
                ++count;
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return count;
}

} // namespace

// 保存各 Manager 的非拥有引用；它们由 main 按固定顺序创建和销毁。
ResourceMetricsManager::ResourceMetricsManager(
    DomainParticipantManager& participants,
    TopicManager& topics,
    PublicationManager& publication,
    SubscriptionManager& subscription,
    TypeAdapterManager& adapters,
    TaskManager& tasks,
    DdsEventManager& events)
    : participants_(participants), topics_(topics), publication_(publication),
      subscription_(subscription), adapters_(adapters), tasks_(tasks), events_(events),
      started_at_(std::chrono::steady_clock::now()),
      last_cpu_sample_(started_at_)
{
}

// 累加控制面指标。监控不记录具体参数，避免复制 IDL 或样本正文。
void ResourceMetricsManager::record_operation(
    const std::string& operation,
    bool succeeded,
    unsigned long long duration_us,
    std::size_t request_bytes,
    std::size_t response_bytes)
{
    std::lock_guard<std::mutex> lock(mutex_);
    OperationMetrics& item = operations_[operation.empty() ? "unknown" : operation];
    ++item.requests;
    if (succeeded)
        ++item.succeeded;
    else
        ++item.failed;
    item.total_duration_us += duration_us;
    item.max_duration_us = (std::max)(item.max_duration_us, duration_us);
    item.request_bytes += request_bytes;
    item.response_bytes += response_bytes;
}

// 创建一次自洽监控快照。调用方应在读取 DDS Manager 时持有全局 DDS 操作锁。
std::string ResourceMetricsManager::snapshot()
{
    const auto now = std::chrono::steady_clock::now();
    const unsigned long long uptime_ms = static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now - started_at_).count());

    HANDLE process = GetCurrentProcess();
    const DWORD process_id = GetCurrentProcessId();
    PROCESS_MEMORY_COUNTERS_EX memory = {};
    memory.cb = sizeof(memory);
    const bool has_memory = GetProcessMemoryInfo(
        process,
        reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory),
        sizeof(memory)) != FALSE;

    DWORD handle_count = 0;
    GetProcessHandleCount(process, &handle_count);

    FILETIME created = {}, exited = {}, kernel = {}, user = {};
    unsigned long long cpu_time = 0;
    if (GetProcessTimes(process, &created, &exited, &kernel, &user))
        cpu_time = file_time_value(kernel) + file_time_value(user);

    double cpu_percent = 0.0;
    std::map<std::string, OperationMetrics> operations;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto wall_100ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            now - last_cpu_sample_).count() / 100;
        SYSTEM_INFO system = {};
        GetSystemInfo(&system);
        if (last_cpu_time_100ns_ != 0 && wall_100ns > 0 && system.dwNumberOfProcessors > 0)
        {
            cpu_percent = 100.0 * static_cast<double>(cpu_time - last_cpu_time_100ns_) /
                static_cast<double>(wall_100ns * system.dwNumberOfProcessors);
            cpu_percent = (std::max)(0.0, (std::min)(100.0, cpu_percent));
        }
        last_cpu_time_100ns_ = cpu_time;
        last_cpu_sample_ = now;
        operations = operations_;
    }

    const TaskMetrics task = tasks_.metrics();
    const EventMetrics event = events_.metrics();

    unsigned long long total_requests = 0;
    unsigned long long total_succeeded = 0;
    unsigned long long total_failed = 0;
    unsigned long long total_request_bytes = 0;
    unsigned long long total_response_bytes = 0;
    std::ostringstream operation_items;
    operation_items << std::fixed << std::setprecision(3);
    bool first = true;
    for (const auto& entry : operations)
    {
        const OperationMetrics& item = entry.second;
        total_requests += item.requests;
        total_succeeded += item.succeeded;
        total_failed += item.failed;
        total_request_bytes += item.request_bytes;
        total_response_bytes += item.response_bytes;
        if (!first) operation_items << ",";
        first = false;
        operation_items << "{\"operation\":\"" << ServiceUtils::escape_json(entry.first)
            << "\",\"requests\":" << item.requests
            << ",\"succeeded\":" << item.succeeded
            << ",\"failed\":" << item.failed
            << ",\"average_duration_ms\":"
            << (item.requests == 0 ? 0.0 :
                static_cast<double>(item.total_duration_us) / item.requests / 1000.0)
            << ",\"max_duration_ms\":"
            << static_cast<double>(item.max_duration_us) / 1000.0
            << ",\"request_bytes\":" << item.request_bytes
            << ",\"response_bytes\":" << item.response_bytes << "}";
    }

    std::ostringstream response;
    response << std::fixed << std::setprecision(2)
        << "{\"ok\":true,\"operation\":\"get_resource_metrics\""
        << ",\"service\":{\"pid\":" << process_id
        << ",\"uptime_ms\":" << uptime_ms
        << ",\"cpu_percent\":" << cpu_percent
        << ",\"working_set_bytes\":" << (has_memory ? memory.WorkingSetSize : 0)
        << ",\"peak_working_set_bytes\":" << (has_memory ? memory.PeakWorkingSetSize : 0)
        << ",\"private_bytes\":" << (has_memory ? memory.PrivateUsage : 0)
        << ",\"thread_count\":" << process_thread_count(process_id)
        << ",\"handle_count\":" << handle_count << "}"
        << ",\"dds_resources\":{\"domain_count\":" << participants_.domain_count()
        << ",\"participant_count\":" << participants_.size()
        << ",\"topic_count\":" << topics_.size()
        << ",\"publisher_count\":" << publication_.publisher_count()
        << ",\"subscriber_count\":" << subscription_.subscriber_count()
        << ",\"writer_count\":" << publication_.writer_count()
        << ",\"reader_count\":" << subscription_.reader_count()
        << ",\"adapter_count\":" << adapters_.size()
        << ",\"type_registration_count\":" << adapters_.registration_count()
        << ",\"streaming_reader_count\":" << subscription_.streaming_reader_count()
        << ",\"active_reader_wait_count\":" << subscription_.active_wait_count() << "}"
        << ",\"tasks\":{\"queue_capacity\":" << task.queue_capacity
        << ",\"retained_capacity\":" << task.retained_capacity
        << ",\"worker_count\":" << task.worker_count
        << ",\"retained\":" << task.retained
        << ",\"queued\":" << task.queued
        << ",\"running\":" << task.running
        << ",\"succeeded\":" << task.succeeded
        << ",\"failed\":" << task.failed
        << ",\"cancelled\":" << task.cancelled << "}"
        << ",\"events\":{\"capacity\":" << event.capacity
        << ",\"buffered\":" << event.buffered
        << ",\"buffered_bytes\":" << event.buffered_bytes
        << ",\"pushed\":" << event.pushed
        << ",\"evicted\":" << event.evicted << "}"
        << ",\"control_plane\":{\"requests\":" << total_requests
        << ",\"succeeded\":" << total_succeeded
        << ",\"failed\":" << total_failed
        << ",\"request_bytes\":" << total_request_bytes
        << ",\"response_bytes\":" << total_response_bytes
        << ",\"operations\":[" << operation_items.str() << "]}}";
    return response.str();
}
