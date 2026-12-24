// DDS 事件模块 dds_event_manager.h
/*
  职责：
  - 保存 DDS Listener 产生的事件；
  - 为 TCP 协议提供一次性查询和持久事件推送接口；
  - 不持有任何 DDS 实体，也不负责网络连接；
  - 事件由 DDSService 的订阅模块写入，再由 TCP 事件连接和 Web API 转发到浏览器。
*/
#pragma once

#include <cstddef>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <utility>

// Listener 事件缓存的只读统计快照。
struct EventMetrics
{
    std::size_t capacity = 0;
    std::size_t buffered = 0;
    std::size_t buffered_bytes = 0;
    unsigned long long pushed = 0;
    unsigned long long evicted = 0;
};

class DdsEventManager
{
public:
    explicit DdsEventManager(std::size_t capacity = 512);

    // 转发线程写入；最多保留 capacity 条且总计不超过 4 MB。
    void push(const std::string& event_json);

    // 在事件到达、服务停止或超时前等待；用于持久事件连接，返回后更新游标。
    // 返回空字符串表示服务正在停止，调用方应关闭连接。
    std::string wait_for_events(unsigned long long& after, std::size_t max_events,
                                unsigned long timeout_ms);
    // 唤醒所有等待中的事件连接，使服务可以安全退出。
    void stop();
    // 返回本次 DDSService 实例的事件流标识。
    std::string stream_id() const;
    // 返回当前缓存占用和累计事件数量。
    EventMetrics metrics() const;

private:
    // 调用方必须持有 mutex_；把游标之后的事件生成为一行 JSON 批次。
    std::string build_event_batch_locked(unsigned long long after,
                                         std::size_t max_events,
                                         unsigned long long* next_cursor) const;

    const std::size_t capacity_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<std::pair<unsigned long long, std::string> > events_;
    unsigned long long next_event_id_;
    std::size_t bytes_ = 0;
    unsigned long long pushed_ = 0;
    unsigned long long evicted_ = 0;
    std::string stream_id_;
    bool stopping_ = false;
};
