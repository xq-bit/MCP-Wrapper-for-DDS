// 订阅模块 subscription_manager.h
/*
  职责：
  - 定义 Subscriber、DataReader 记录；
  - 声明订阅资源的创建、删除和查询接口；
  - 声明按 Reader 选择 TypeAdapter 的 JSON 接收接口。
*/
#pragma once

#include <cstddef>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <thread>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace DDS
{
class DataReader;
class ReadCondition;
class DomainParticipant;
class Subscriber;
}

// 一个 Reader 的等待与取样运行状态。ReadCondition 由原生 Reader 创建和删除；
// 同一 Reader 只允许一种接收操作占用它，不同 Reader 可独立并行等待。
struct ReaderWaitState
{
    DDS::DataReader* reader = NULL;
    DDS::ReadCondition* condition = NULL;
    int reader_id = 0;
    int topic_id = 0;
    std::string adapter_type;
    std::atomic<bool> streaming{false};
    std::atomic<bool> stop_streaming{false};
    std::atomic<bool> deleting{false};
    std::mutex sample_mutex;
    std::mutex lifecycle_mutex;
    std::condition_variable lifecycle_changed;
    int active_waits = 0;
    std::thread stream_thread;
};

struct SubscriberRecord
{
    // DDSService 本地 Subscriber ID。
    int id = 0;
    // 创建该 Subscriber 的 Participant。
    int participant_id = 0;
    // 原生 DDS Subscriber，由所属 Participant 删除。
    DDS::Subscriber* subscriber = NULL;
};

struct ReaderRecord
{
    // DDSService 本地 DataReader ID，是 take_data 的路由入口。
    int id = 0;
    int subscriber_id = 0;
    int topic_id = 0;
    DDS::DataReader* reader = NULL; // 原生 Reader，由 Subscriber 删除。
    // Reader 创建时从 Topic 固化的数据类型；接收时据此选择 Adapter DLL。
    std::string adapter_type;
    // 等待状态使用 shared_ptr，使异步任务退出前对象不会失效。
    std::shared_ptr<ReaderWaitState> wait_state;
};

class DomainParticipantManager;
class TopicManager;
class TypeAdapterManager;
class DdsEventManager;

// Owns Subscribers and DataReaders. JSON decoding is delegated to the
// TypeAdapter selected when each Reader is created.
class SubscriptionManager
{
public:
    // 依赖均为非拥有引用；所有 Reader 线程必须先于这些依赖停止。
    SubscriptionManager(
        DomainParticipantManager& participants,
        TopicManager& topics,
        TypeAdapterManager& adapters,
        DdsEventManager& events);
    ~SubscriptionManager();
    // 停止所有 Reader 的持续接收线程；服务退出和异常启动路径都会调用。
    void stop_receivers();
    // enabled=true 后后台线程自动取样并推送事件；false 后恢复手动 take_data。
    // 切换模式不会修改 Reader 的 DDS QoS。
    std::string set_streaming(int reader_id, bool enabled);

    // find 接口只暴露受本 Manager 管理的记录，不转移对象所有权。
    SubscriberRecord* find_subscriber(int subscriber_id);
    const SubscriberRecord* find_subscriber(int subscriber_id) const;
    ReaderRecord* find_reader(int reader_id);
    const ReaderRecord* find_reader(int reader_id) const;
    bool empty_subscribers() const;
    bool empty_readers() const;
    // 返回订阅侧实体和接收工作状态数量，供统一资源监控读取。
    std::size_t subscriber_count() const;
    std::size_t reader_count() const;
    std::size_t streaming_reader_count() const;
    std::size_t active_wait_count() const;
    int first_subscriber_id() const;
    int first_reader_id() const;
    // 按 Participant 汇总本模块资源，供 Participant 删除校验与状态查询使用。
    std::vector<int> subscriber_ids(int participant_id) const;
    std::vector<int> reader_ids(int participant_id) const;
    bool has_reader_for_topic(int topic_id) const;

    // 查询指定 Subscriber 直接拥有的 DataReader；只返回本服务创建并管理的实体。
    std::string list_readers(int subscriber_id) const;
    // QoS 始终从原生实体读取；状态查询返回匹配、不兼容、Deadline 和 Liveliness。
    std::string subscriber_qos(int subscriber_id) const;
    std::string set_subscriber_qos(int subscriber_id, const std::string& qos_json);
    std::string reader_qos(int reader_id) const;
    std::string set_reader_qos(int reader_id, const std::string& qos_json);
    std::string reader_status(int reader_id) const;

    // 返回值均为 TCP 层可直接发送的 JSON 文本。
    std::string create_subscriber(int participant_id, const std::string& qos_json);
    // Subscriber 下仍有 Reader 时拒绝删除。
    std::string delete_subscriber(int subscriber_id);
    // Subscriber 与 Topic 必须属于同一 Participant；Reader 继承 Topic 的 Adapter 类型。
    std::string create_reader(int subscriber_id, int topic_id, const std::string& qos_json);
    std::string delete_reader(int reader_id);
    // 只执行一次非阻塞 take；等待和超时由 TaskManager 负责。
    std::string take_json_once(int reader_id, bool log_no_data = true);
    // 使用 ReadCondition + WaitSet 等待样本；不同 Reader 的调用可并行执行。
    std::string wait_take_json(
        int reader_id,
        unsigned long timeout_ms,
        const std::function<bool()>& cancelled,
        const std::function<void(int)>& report_progress);
    // 同步入口只取样一次。
    std::string take_json(int reader_id);
private:
    // 持续接收线程阻塞在该 Reader 的 WaitSet 上，唤醒后批量转发样本。
    void stream_reader(const std::shared_ptr<ReaderWaitState>& state);
    // 停止并回收一个 Reader 的持续接收线程。
    void stop_stream(const std::shared_ptr<ReaderWaitState>& state);
    // 对指定运行状态执行一次取样；调用者负责等待数据到达。
    std::string take_from_state(
        const std::shared_ptr<ReaderWaitState>& state,
        bool log_no_data,
        bool allow_streaming);
    DomainParticipantManager& participants_;
    TopicManager& topics_;
    TypeAdapterManager& adapters_;
    DdsEventManager& events_;
    // 订阅侧资源只在本 Manager 中保存，不与全局状态表重复。
    std::map<int, SubscriberRecord> subscribers_;
    std::map<int, ReaderRecord> readers_;
    int next_subscriber_id_;
    int next_reader_id_;
};
