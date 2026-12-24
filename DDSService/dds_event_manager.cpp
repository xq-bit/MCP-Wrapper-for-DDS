// DDS 事件缓冲：有界、可重放、按游标读取；不持有 DDS 对象。
#include "dds_event_manager.h"
#include <chrono>
#include <sstream>

// 创建有界事件缓存；capacity 为 0 时提升为 1，避免永远无法读取事件。
DdsEventManager::DdsEventManager(std::size_t capacity)
    : capacity_(capacity == 0 ? 1 : capacity), next_event_id_(1),
      stream_id_(std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count()))
{
}

// 追加一条事件并分配单调递增编号；超出数量或总字节上限时淘汰最旧事件。
void DdsEventManager::push(const std::string& event_json)
{
    // push 可能来自订阅后台线程；锁只保护事件容器，不应在锁内执行 DDS 或网络操作。
    std::lock_guard<std::mutex> lock(mutex_);
    const auto id = next_event_id_++;
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    std::string entry = "{\"event_id\":" + std::to_string(id) +
        ",\"timestamp_ms\":" + std::to_string(now) + ",\"event\":" + event_json + "}";
    bytes_ += entry.size();
    events_.push_back(std::make_pair(id, entry));
    ++pushed_;
    while (events_.size() > capacity_ || bytes_ > 4 * 1024 * 1024)
    {
        bytes_ -= events_.front().second.size();
        events_.pop_front();
        ++evicted_;
    }
    condition_.notify_all();
}

// 在事件锁内复制监控数值，调用方不会接触事件正文和内部队列。
EventMetrics DdsEventManager::metrics() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    EventMetrics result;
    result.capacity = capacity_;
    result.buffered = events_.size();
    result.buffered_bytes = bytes_;
    result.pushed = pushed_;
    result.evicted = evicted_;
    return result;
}

// 调用方持有 mutex_ 时，把指定游标之后的事件编码为一行 JSON。
std::string DdsEventManager::build_event_batch_locked(unsigned long long after,
                                                       std::size_t limit,
                                                       unsigned long long* next_cursor) const
{
    if (limit == 0 || limit > 32) limit = 32;
    if (after >= next_event_id_) after = 0;
    const auto oldest = events_.empty() ? next_event_id_ : events_.front().first;
    const auto lost = after + 1 < oldest ? oldest - after - 1 : 0;
    std::ostringstream items;
    std::size_t count = 0;
    auto cursor = after;
    for (const auto& item : events_)
    {
        if (item.first <= after) continue;
        if (count++) items << ",";
        items << item.second;
        cursor = item.first;
        if (count == limit) break;
    }
    if (next_cursor != NULL)
        *next_cursor = cursor;
    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"event_batch\",\"stream_id\":\""
             << stream_id_ << "\",\"next_cursor\":" << cursor
             << ",\"lost_events\":" << lost << ",\"events\":[" << items.str() << "]}";
    return response.str();
}

// 等待新事件；事件到达后立即返回，没有事件时最多等待 timeout_ms。
std::string DdsEventManager::wait_for_events(unsigned long long& after,
                                              std::size_t limit,
                                              unsigned long timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (after >= next_event_id_) after = 0;
    condition_.wait_for(lock, std::chrono::milliseconds(timeout_ms), [this, after]()
    {
        return stopping_ || next_event_id_ > after;
    });
    if (stopping_)
        return std::string();

    unsigned long long cursor = after;
    const std::string response = build_event_batch_locked(after, limit, &cursor);
    after = cursor;
    return response;
}

// 标记服务停止并唤醒所有持久事件连接。
void DdsEventManager::stop()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    condition_.notify_all();
}

// 返回当前事件流标识；进程重启后该标识会变化。
std::string DdsEventManager::stream_id() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return stream_id_;
}
