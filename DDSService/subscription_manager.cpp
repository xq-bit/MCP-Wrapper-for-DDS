// 订阅模块 subscription_manager.cpp
/*
  职责：
  - 创建和删除 Subscriber；
  - 创建和删除 DataReader；
  - 保存 Reader 与 Topic、TypeAdapter 的关联；
  - 将同步接收请求转交给对应 TypeAdapter；
  - 使用每个 Reader 独立的 WaitSet 完成持续接收和有限超时接收；
  - 向 Participant 生命周期检查提供订阅实体查询。
*/
#include "subscription_manager.h"

#include "dds_service_modules.h"
#include "dds_service_registry.h"
#include "dds_event_manager.h"
#include "qos_config.h"
#include "DefaultQos.h"
#include "service_utils.h"
#include "topic_manager.h"

#include "DomainParticipant.h"
#include "Subscriber.h"
#include "DataReader.h"
#include "ReadCondition.h"
#include "WaitSet.h"
#include "Topic.h"
#include "TopicDescription.h"
#include "SampleLostStatus.h"
#include "SampleRejectedStatus.h"
#include <algorithm>
#include <mutex>
#include <sstream>
#include <vector>
#include <windows.h>

using namespace DDS;

namespace
{

// 把毫秒转换为 DDS Duration_t，供 WaitSet 有限等待使用。
Duration_t wait_duration(unsigned long milliseconds)
{
    Duration_t duration;
    duration.sec = static_cast<Long>(milliseconds / 1000UL);
    duration.nanosec = static_cast<ULong>((milliseconds % 1000UL) * 1000000UL);
    return duration;
}

// Convert the vendor enum to a stable protocol value.  The numeric enum is
// intentionally also returned so callers can diagnose future SDK extensions.
const char* sample_rejected_reason_name(DDS_SampleRejectedStatusKind reason)
{
    switch (reason)
    {
    case DDS_REJECTED_BY_INSTANCE_LIMIT: return "BY_INSTANCE_LIMIT";
    case DDS_REJECTED_BY_SAMPLES_LIMIT: return "BY_SAMPLES_LIMIT";
    case DDS_REJECTED_BY_SAMPLES_PER_INSTANCE_LIMIT: return "BY_SAMPLES_PER_INSTANCE_LIMIT";
    case DDS_NOT_REJECTED: return "NOT_REJECTED";
    default: return "UNKNOWN";
    }
}
}

SubscriptionManager::SubscriptionManager(
    DomainParticipantManager& participants, TopicManager& topics, TypeAdapterManager& adapters,
    DdsEventManager& events)
    : participants_(participants), topics_(topics), adapters_(adapters), events_(events),
      next_subscriber_id_(1), next_reader_id_(1) {}

SubscriptionManager::~SubscriptionManager() { stop_receivers(); }

// 请求所有 Reader 接收线程停止并等待其退出。
void SubscriptionManager::stop_receivers()
{
    for (auto& item : readers_)
    {
        item.second.wait_state->deleting.store(true);
        stop_stream(item.second.wait_state);
    }
}

std::string SubscriptionManager::set_streaming(int reader_id, bool enabled)
{
    ReaderRecord* record = find_reader(reader_id);
    if (!record) return "{\"ok\":false,\"error\":\"reader not found\"}";
    const std::shared_ptr<ReaderWaitState> state = record->wait_state;
    if (enabled == state->streaming.load())
    {
        // WaitSet 线程可能已经因底层错误退出，但 std::thread 仍需要 join。
        // 再次关闭持续接收时顺便完成回收，避免把失效线程留到 Reader 删除阶段。
        if (!enabled && state->stream_thread.joinable())
            stop_stream(state);
        return "{\"ok\":true,\"operation\":\"set_reader_streaming\",\"reader_id\":" +
            std::to_string(reader_id) + ",\"enabled\":" + (enabled ? "true}" : "false}");
    }
    if (enabled)
    {
        {
            std::lock_guard<std::mutex> lock(state->lifecycle_mutex);
            if (state->active_waits != 0)
                return "{\"ok\":false,\"error_code\":\"PRECONDITION_NOT_MET\",\"error\":\"reader has an active take task\"}";
        }
        if (state->stream_thread.joinable())
            state->stream_thread.join();
        state->stop_streaming.store(false);
        state->streaming.store(true);
        state->stream_thread = std::thread(&SubscriptionManager::stream_reader, this, state);
    }
    else
    {
        stop_stream(state);
    }
    log_message("reader streaming " + std::string(enabled ? "started" : "stopped") +
        ", reader=" + std::to_string(reader_id));
    return "{\"ok\":true,\"operation\":\"set_reader_streaming\",\"reader_id\":" +
        std::to_string(reader_id) + ",\"enabled\":" + (enabled ? "true}" : "false}");
}

// find_* 返回 Map 内元素地址；只在对应记录未被 erase 时有效。
// 按本地 Subscriber 编号查找记录。
SubscriberRecord* SubscriptionManager::find_subscriber(int id)
{
    std::map<int, SubscriberRecord>::iterator it = subscribers_.find(id);
    return it == subscribers_.end() ? NULL : &it->second;
}
const SubscriberRecord* SubscriptionManager::find_subscriber(int id) const
{
    std::map<int, SubscriberRecord>::const_iterator it = subscribers_.find(id);
    return it == subscribers_.end() ? NULL : &it->second;
}
// 按本地 Reader 编号查找记录，供手动取样和事件线程路由。
ReaderRecord* SubscriptionManager::find_reader(int id)
{
    std::map<int, ReaderRecord>::iterator it = readers_.find(id);
    return it == readers_.end() ? NULL : &it->second;
}
const ReaderRecord* SubscriptionManager::find_reader(int id) const
{
    std::map<int, ReaderRecord>::const_iterator it = readers_.find(id);
    return it == readers_.end() ? NULL : &it->second;
}
bool SubscriptionManager::empty_subscribers() const { return subscribers_.empty(); }
bool SubscriptionManager::empty_readers() const { return readers_.empty(); }
// 返回本服务创建且尚未删除的 Subscriber 数量。
std::size_t SubscriptionManager::subscriber_count() const { return subscribers_.size(); }
// 返回本服务创建且尚未删除的 DataReader 数量。
std::size_t SubscriptionManager::reader_count() const { return readers_.size(); }
// 统计已经开启持续接收模式的 Reader。
std::size_t SubscriptionManager::streaming_reader_count() const
{
    std::size_t count = 0;
    for (const auto& item : readers_)
        if (item.second.wait_state->streaming.load()) ++count;
    return count;
}
// 汇总所有 Reader 当前占用的有限等待任务数量。
std::size_t SubscriptionManager::active_wait_count() const
{
    std::size_t count = 0;
    for (const auto& item : readers_)
    {
        const std::shared_ptr<ReaderWaitState>& state = item.second.wait_state;
        std::lock_guard<std::mutex> lock(state->lifecycle_mutex);
        count += static_cast<std::size_t>(state->active_waits);
    }
    return count;
}
int SubscriptionManager::first_subscriber_id() const { return subscribers_.empty() ? 0 : subscribers_.begin()->first; }
int SubscriptionManager::first_reader_id() const { return readers_.empty() ? 0 : readers_.begin()->first; }
bool SubscriptionManager::has_reader_for_topic(int topic_id) const
{
    // TopicManager 在删除 Topic 前通过此查询检查订阅侧引用。
    for (std::map<int, ReaderRecord>::const_iterator it = readers_.begin(); it != readers_.end(); ++it)
        if (it->second.topic_id == topic_id) return true;
    return false;
}
std::vector<int> SubscriptionManager::subscriber_ids(int participant_id) const
{
    std::vector<int> result;
    for (std::map<int, SubscriberRecord>::const_iterator it = subscribers_.begin(); it != subscribers_.end(); ++it)
        if (it->second.participant_id == participant_id) result.push_back(it->first);
    return result;
}
std::vector<int> SubscriptionManager::reader_ids(int participant_id) const
{
    // Reader 不重复保存 participant_id，通过所属 Subscriber 反查其 Participant。
    std::vector<int> result;
    for (std::map<int, ReaderRecord>::const_iterator it = readers_.begin(); it != readers_.end(); ++it)
    {
        const SubscriberRecord* subscriber = find_subscriber(it->second.subscriber_id);
        if (subscriber != NULL && subscriber->participant_id == participant_id) result.push_back(it->first);
    }
    return result;
}

std::string SubscriptionManager::list_readers(int subscriber_id) const
{
    const SubscriberRecord* subscriber = find_subscriber(subscriber_id);
    if (subscriber == NULL)
        return "{\"ok\":false,\"error\":\"subscriber not found\"}";

    std::ostringstream items;
    int count = 0;
    for (std::map<int, ReaderRecord>::const_iterator it = readers_.begin();
         it != readers_.end(); ++it)
    {
        const ReaderRecord& reader = it->second;
        if (reader.subscriber_id != subscriber_id)
            continue;
        DataReaderQos qos;
        if (reader.reader->get_qos(qos) != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get DataReader QoS failed\"}";
        if (count != 0)
            items << ",";
        items << "{\"reader_id\":" << reader.id
              << ",\"subscriber_id\":" << reader.subscriber_id
              << ",\"topic_id\":" << reader.topic_id
              << ",\"streaming\":" << (reader.wait_state->streaming.load() ? "true" : "false")
              << ",\"type_name\":\"" << ServiceUtils::escape_json(reader.adapter_type)
              << "\",\"qos\":" << QosConfig::reader_to_json(qos) << "}";
        ++count;
    }

    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_datareaders\",\"subscriber_id\":"
             << subscriber_id << ",\"participant_id\":" << subscriber->participant_id
             << ",\"count\":" << count << ",\"readers\":[" << items.str() << "]}";
    return response.str();
}

std::string SubscriptionManager::subscriber_qos(int subscriber_id) const
{
    const SubscriberRecord* subscriber = find_subscriber(subscriber_id);
    if (subscriber == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"subscriber not found\"}";
    SubscriberQos qos;
    const ReturnCode_t result = subscriber->subscriber->get_qos(qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get Subscriber QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    return "{\"ok\":true,\"operation\":\"get_subscriber_qos\",\"subscriber_id\":" +
        std::to_string(subscriber_id) + ",\"qos\":" + QosConfig::subscriber_to_json(qos) + "}";
}

std::string SubscriptionManager::set_subscriber_qos(int subscriber_id, const std::string& qos_json)
{
    SubscriberRecord* record = find_subscriber(subscriber_id);
    if (record == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"subscriber not found\"}";

    SubscriberQos requested_qos;
    ReturnCode_t result = record->subscriber->get_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get Subscriber QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string qos_error;
    if (!QosConfig::apply_subscriber(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    result = record->subscriber->set_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"set_qos\",\"error\":\"set Subscriber QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    SubscriberQos actual_qos;
    result = record->subscriber->get_qos(actual_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get updated Subscriber QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    log_message("subscriber qos updated, id=" + std::to_string(subscriber_id));
    return "{\"ok\":true,\"operation\":\"set_subscriber_qos\",\"subscriber_id\":" +
        std::to_string(subscriber_id) + ",\"qos\":" + QosConfig::subscriber_to_json(actual_qos) + "}";
}

std::string SubscriptionManager::reader_qos(int reader_id) const
{
    const ReaderRecord* reader = find_reader(reader_id);
    if (reader == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"reader not found\"}";
    DataReaderQos qos;
    const ReturnCode_t result = reader->reader->get_qos(qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get DataReader QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    return "{\"ok\":true,\"operation\":\"get_datareader_qos\",\"reader_id\":" +
        std::to_string(reader_id) + ",\"qos\":" + QosConfig::reader_to_json(qos) + "}";
}

std::string SubscriptionManager::set_reader_qos(int reader_id, const std::string& qos_json)
{
    ReaderRecord* record = find_reader(reader_id);
    if (record == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"reader not found\"}";

    DataReaderQos requested_qos;
    ReturnCode_t result = record->reader->get_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get DataReader QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string qos_error;
    if (!QosConfig::apply_reader(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    result = record->reader->set_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"set_qos\",\"error\":\"set DataReader QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    DataReaderQos actual_qos;
    result = record->reader->get_qos(actual_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get updated DataReader QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    log_message("datareader qos updated, id=" + std::to_string(reader_id));
    return "{\"ok\":true,\"operation\":\"set_datareader_qos\",\"reader_id\":" +
        std::to_string(reader_id) + ",\"qos\":" + QosConfig::reader_to_json(actual_qos) + "}";
}

std::string SubscriptionManager::reader_status(int reader_id) const
{
    const ReaderRecord* reader = find_reader(reader_id);
    if (reader == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"reader not found\"}";

    SubscriptionMatchedStatus matched = {};
    RequestedIncompatibleQosStatus incompatible = {};
    ReturnCode_t result = reader->reader->get_subscription_matched_status(matched);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get subscription matched status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    result = reader->reader->get_requested_incompatible_qos_status(incompatible);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get requested incompatible QoS status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string response = "{\"ok\":true,\"operation\":\"get_datareader_status\",\"reader_id\":" +
        std::to_string(reader_id) +
        ",\"subscription_matched\":{\"total_count\":" + std::to_string(matched.total_count) +
        ",\"total_count_change\":" + std::to_string(matched.total_count_change) +
        ",\"current_count\":" + std::to_string(matched.current_count) +
        ",\"current_count_change\":" + std::to_string(matched.current_count_change) + "}" +
        ",\"requested_incompatible_qos\":{\"total_count\":" + std::to_string(incompatible.total_count) +
        ",\"total_count_change\":" + std::to_string(incompatible.total_count_change) +
        ",\"last_policy_id\":" + std::to_string(static_cast<int>(incompatible.last_policy_id)) +
        ",\"last_policy_name\":\"" + QosConfig::policy_name(incompatible.last_policy_id) + "\"}";

    // Resource-limits behavior is only useful to clients when the Reader
    // exposes why samples were rejected or lost.  These status APIs are part
    // of the base DataReader interface and do not require a listener.
    SampleRejectedStatus rejected = {};
    result = reader->reader->get_sample_rejected_status(rejected);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get sample rejected status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    SampleLostStatus lost = {};
    result = reader->reader->get_sample_lost_status(lost);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get sample lost status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    response += ",\"sample_rejected\":{\"total_count\":" +
        std::to_string(rejected.total_count) +
        ",\"total_count_change\":" + std::to_string(rejected.total_count_change) +
        ",\"last_reason\":" + std::to_string(static_cast<int>(rejected.last_reason)) +
        ",\"last_reason_name\":\"" + sample_rejected_reason_name(rejected.last_reason) + "\"}";
    response += ",\"sample_lost\":{\"total_count\":" +
        std::to_string(lost.total_count) +
        ",\"total_count_change\":" + std::to_string(lost.total_count_change) + "}";
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    RequestedDeadlineMissedStatus deadline = {};
    result = reader->reader->get_requested_deadline_missed_status(deadline);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get requested deadline status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    response += ",\"requested_deadline_missed\":{\"total_count\":" +
        std::to_string(deadline.total_count) + ",\"total_count_change\":" +
        std::to_string(deadline.total_count_change) + "}";
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    LivelinessChangedStatus liveliness = {};
    result = reader->reader->get_liveliness_changed_status(liveliness);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get liveliness changed status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    response += ",\"liveliness_changed\":{\"alive_count\":" +
        std::to_string(liveliness.alive_count) + ",\"not_alive_count\":" +
        std::to_string(liveliness.not_alive_count) + ",\"alive_count_change\":" +
        std::to_string(liveliness.alive_count_change) + ",\"not_alive_count_change\":" +
        std::to_string(liveliness.not_alive_count_change) + "}";
#endif
    return response + "}";
}

std::string SubscriptionManager::create_subscriber(
    int participant_id, const std::string& qos_json)
{
    // Subscriber 必须由其所属原生 Participant 创建，成功后才分配本地 ID。
    ParticipantRecord* participant = participants_.find(participant_id);
    if (!participant) return "{\"ok\":false,\"error\":\"participant not found\"}";
    SubscriberQos requested_qos;
    const ReturnCode_t default_qos_result =
        participant->participant->get_default_subscriber_qos(requested_qos);
    if (default_qos_result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_default_qos\",\"error\":\"get_default_subscriber_qos failed\",\"return_code\":" +
            std::to_string(static_cast<int>(default_qos_result)) + "}";
    std::string qos_error;
    if (!QosConfig::apply_subscriber(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    Subscriber* subscriber = participant->participant->create_subscriber(
        requested_qos, NULL, STATUS_MASK_NONE);
    if (!subscriber) return "{\"ok\":false,\"error\":\"create_subscriber failed\"}";
    SubscriberRecord record;
    record.id = next_subscriber_id_++;
    record.participant_id = participant_id;
    record.subscriber = subscriber;
    subscribers_[record.id] = record;
    SubscriberQos actual_qos;
    const ReturnCode_t actual_qos_result = subscriber->get_qos(actual_qos);
    if (actual_qos_result != DDS_RETCODE_OK)
    {
        subscribers_.erase(record.id);
        const ReturnCode_t cleanup = participant->participant->delete_subscriber(subscriber);
        return "{\"ok\":false,\"stage\":\"postcondition_failed\",\"error\":\"get created Subscriber QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(actual_qos_result)) +
            ",\"cleanup_return_code\":" + std::to_string(static_cast<int>(cleanup)) + "}";
    }
    log_message("subscriber created, id=" + std::to_string(record.id) + ", participant=" + std::to_string(participant_id));
    return "{\"ok\":true,\"operation\":\"create_subscriber\",\"subscriber_id\":" + std::to_string(record.id) + ",\"qos\":" + QosConfig::subscriber_to_json(actual_qos) + "}";
}

std::string SubscriptionManager::create_reader(
    int subscriber_id, int topic_id, const std::string& qos_json)
{
    // Subscriber 与 Topic 跨 Participant 时拒绝创建，避免非法实体组合。
    SubscriberRecord* subscriber = find_subscriber(subscriber_id);
    const TopicRecord* topic = topics_.find(topic_id);
    if (!subscriber) return "{\"ok\":false,\"error\":\"subscriber not found\"}";
    if (!topic) return "{\"ok\":false,\"error\":\"topic not found\"}";
    if (subscriber->participant_id != topic->participant_id) return "{\"ok\":false,\"error\":\"subscriber and topic belong to different participants\"}";
    // ZRDDS create_datareader 接收 TopicDescription*；Topic 是其具体派生类型。
    DataReaderQos requested_qos;
    ReturnCode_t qos_result =
        subscriber->subscriber->get_default_datareader_qos(requested_qos);
    if (qos_result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_default_qos\",\"error\":\"get_default_datareader_qos failed\",\"return_code\":" +
            std::to_string(static_cast<int>(qos_result)) + "}";
    // 仅显式设置过 Topic QoS 时继承 Topic/Endpoint 共有策略，保持旧调用路径的默认行为不变。
    if (topic->has_custom_qos)
    {
        TopicQos topic_qos;
        qos_result = topic->topic->get_qos(topic_qos);
        if (qos_result != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"get_topic_qos\",\"error\":\"get Topic QoS failed\",\"return_code\":" +
                std::to_string(static_cast<int>(qos_result)) + "}";
        qos_result = subscriber->subscriber->copy_from_topic_qos(requested_qos, topic_qos);
        if (qos_result != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"copy_topic_qos\",\"error\":\"copy_from_topic_qos failed\",\"return_code\":" +
                std::to_string(static_cast<int>(qos_result)) + "}";
    }
    std::string qos_error;
    if (!QosConfig::apply_reader(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    TopicDescription* description = static_cast<TopicDescription*>(topic->topic);
    DataReader* reader = subscriber->subscriber->create_datareader(
        description, requested_qos, NULL, STATUS_MASK_NONE);
    if (!reader) return "{\"ok\":false,\"error\":\"create_datareader failed\"}";
    ReadCondition* condition = reader->create_readcondition(
        NOT_READ_SAMPLE_STATE, ANY_VIEW_STATE, ANY_INSTANCE_STATE);
    if (!condition)
    {
        subscriber->subscriber->delete_datareader(reader);
        return "{\"ok\":false,\"error\":\"create_readcondition failed\"}";
    }
    ReaderRecord record;
    record.id = next_reader_id_++;
    record.subscriber_id = subscriber_id;
    record.topic_id = topic_id;
    record.reader = reader;
    // 固化 Adapter 选择。之后接收只需 reader_id 和超时参数。
    record.adapter_type = topic->adapter_type;
    record.wait_state.reset(new ReaderWaitState());
    record.wait_state->reader = reader;
    record.wait_state->condition = condition;
    record.wait_state->reader_id = record.id;
    record.wait_state->topic_id = topic_id;
    record.wait_state->adapter_type = record.adapter_type;
    readers_[record.id] = record;
    DataReaderQos actual_qos;
    const ReturnCode_t actual_qos_result = reader->get_qos(actual_qos);
    if (actual_qos_result != DDS_RETCODE_OK)
    {
        reader->delete_readcondition(condition);
        readers_.erase(record.id);
        const ReturnCode_t cleanup = subscriber->subscriber->delete_datareader(reader);
        return "{\"ok\":false,\"stage\":\"postcondition_failed\",\"error\":\"get created DataReader QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(actual_qos_result)) +
            ",\"cleanup_return_code\":" + std::to_string(static_cast<int>(cleanup)) + "}";
    }
    log_message("datareader created, id=" + std::to_string(record.id) + ", topic=" + std::to_string(topic_id) + ", adapter=" + record.adapter_type);
    return "{\"ok\":true,\"operation\":\"create_datareader\",\"reader_id\":" + std::to_string(record.id) + ",\"qos\":" + QosConfig::reader_to_json(actual_qos) + "}";
}

std::string SubscriptionManager::delete_reader(int reader_id)
{
    // 原生删除成功后再 erase，避免失败时丢失可重试的句柄。
    ReaderRecord* record = find_reader(reader_id);
    if (!record) return "{\"ok\":false,\"error\":\"reader not found\"}";
    SubscriberRecord* subscriber = find_subscriber(record->subscriber_id);
    if (!subscriber) return "{\"ok\":false,\"error\":\"reader subscriber not found\"}";
    const std::shared_ptr<ReaderWaitState> state = record->wait_state;
    state->deleting.store(true);
    stop_stream(state);
    {
        std::unique_lock<std::mutex> lock(state->lifecycle_mutex);
        state->lifecycle_changed.wait(lock, [state]() { return state->active_waits == 0; });
    }
    const ReturnCode_t condition_result = record->reader->delete_readcondition(state->condition);
    if (condition_result != DDS_RETCODE_OK)
    {
        state->deleting.store(false);
        return "{\"ok\":false,\"error\":\"delete_readcondition failed\",\"return_code\":" +
            std::to_string(static_cast<int>(condition_result)) + "}";
    }
    state->condition = NULL;
    const ReturnCode_t result = subscriber->subscriber->delete_datareader(record->reader);
    if (result != DDS_RETCODE_OK)
    {
        state->condition = record->reader->create_readcondition(
            NOT_READ_SAMPLE_STATE, ANY_VIEW_STATE, ANY_INSTANCE_STATE);
        state->deleting.store(false);
        return "{\"ok\":false,\"error\":\"delete_datareader failed\",\"return_code\":" + std::to_string(static_cast<int>(result)) + "}";
    }
    readers_.erase(reader_id);
    log_message("datareader deleted, id=" + std::to_string(reader_id));
    return "{\"ok\":true,\"operation\":\"delete_datareader\",\"reader_id\":" + std::to_string(reader_id) + "}";
}

// 仅在没有 Reader 依赖时删除 Subscriber。
std::string SubscriptionManager::delete_subscriber(int subscriber_id)
{
    SubscriberRecord* record = find_subscriber(subscriber_id);
    if (!record) return "{\"ok\":false,\"error\":\"subscriber not found\"}";
    // 采用严格生命周期，不在删除 Subscriber 时隐式级联删除 Reader。
    for (std::map<int, ReaderRecord>::const_iterator it = readers_.begin(); it != readers_.end(); ++it)
        if (it->second.subscriber_id == subscriber_id) return "{\"ok\":false,\"error\":\"subscriber still has readers\"}";
    ParticipantRecord* participant = participants_.find(record->participant_id);
    if (!participant) return "{\"ok\":false,\"error\":\"subscriber participant not found\"}";
    const ReturnCode_t result = participant->participant->delete_subscriber(record->subscriber);
    if (result != DDS_RETCODE_OK) return "{\"ok\":false,\"error\":\"delete_subscriber failed\",\"return_code\":" + std::to_string(static_cast<int>(result)) + "}";
    const int participant_id = record->participant_id;
    subscribers_.erase(subscriber_id);
    log_message("subscriber deleted, id=" + std::to_string(subscriber_id) + ", participant=" + std::to_string(participant_id));
    return "{\"ok\":true,\"operation\":\"delete_subscriber\",\"subscriber_id\":" + std::to_string(subscriber_id) + "}";
}

std::string SubscriptionManager::take_json_once(int reader_id, bool log_no_data)
{
    ReaderRecord* record = find_reader(reader_id);
    if (!record) return "{\"ok\":false,\"error\":\"reader not found\"}";
    {
        std::lock_guard<std::mutex> lifecycle_lock(record->wait_state->lifecycle_mutex);
        if (record->wait_state->active_waits != 0)
            return "{\"ok\":false,\"error_code\":\"PRECONDITION_NOT_MET\",\"error\":\"reader has an active take task\"}";
    }
    return take_from_state(record->wait_state, log_no_data, false);
}

// 对已经取得生命周期保护的 Reader 执行一次非阻塞取样。
std::string SubscriptionManager::take_from_state(
    const std::shared_ptr<ReaderWaitState>& state,
    bool log_no_data,
    bool allow_streaming)
{
    if (state->deleting.load())
        return "{\"ok\":false,\"error\":\"reader is being deleted\"}";
    if (!allow_streaming && state->streaming.load())
        return "{\"ok\":false,\"error_code\":\"PRECONDITION_NOT_MET\",\"error\":\"reader is streaming; stop streaming before take_data\"}";

    std::lock_guard<std::mutex> sample_lock(state->sample_mutex);
    std::vector<char> buffer(64 * 1024, '\0');
    std::string error_response;
    const int code = adapters_.take_json(
        state->adapter_type, state->reader, buffer.data(), buffer.size(), error_response);
    if (code == DDS_RETCODE_NO_DATA)
    {
        if (log_no_data)
            log_message("take_json: no data, reader=" + std::to_string(state->reader_id));
        return "{\"ok\":true,\"operation\":\"take_json\",\"reader_id\":" +
            std::to_string(state->reader_id) +
            ",\"has_data\":false,\"return_code\":\"NO_DATA\"}";
    }
    if (code != DDS_RETCODE_OK)
    {
        log_message("take_json failed, reader=" + std::to_string(state->reader_id) +
            ", adapter=" + state->adapter_type + ", return_code=" + std::to_string(code));
        return error_response;
    }
    log_message("take_json succeeded, reader=" + std::to_string(state->reader_id));
    return "{\"ok\":true,\"operation\":\"take_json\",\"reader_id\":" +
        std::to_string(state->reader_id) + ",\"data\":" + buffer.data() + "}";
}

// 使用 Reader 的 ReadCondition 阻塞等待，收到数据、取消、删除或超时后返回。
std::string SubscriptionManager::wait_take_json(
    int reader_id,
    unsigned long timeout_ms,
    const std::function<bool()>& cancelled,
    const std::function<void(int)>& report_progress)
{
    std::shared_ptr<ReaderWaitState> state;
    {
        std::lock_guard<std::mutex> dds_lock(g_dds_operation_mutex);
        ReaderRecord* record = find_reader(reader_id);
        if (!record) return "{\"ok\":false,\"error\":\"reader not found\"}";
        state = record->wait_state;
        std::lock_guard<std::mutex> lifecycle_lock(state->lifecycle_mutex);
        if (state->deleting.load())
            return "{\"ok\":false,\"error\":\"reader is being deleted\"}";
        if (state->streaming.load())
            return "{\"ok\":false,\"error_code\":\"PRECONDITION_NOT_MET\",\"error\":\"reader is streaming; stop streaming before take_data\"}";
        if (state->active_waits != 0)
            return "{\"ok\":false,\"error_code\":\"PRECONDITION_NOT_MET\",\"error\":\"reader already has an active take task\"}";
        ++state->active_waits;
    }

    WaitSet waitset;
    const ReturnCode_t attach_result = waitset.attach_condition(state->condition);
    std::string response;
    if (attach_result != DDS_RETCODE_OK)
    {
        response = "{\"ok\":false,\"error\":\"attach read condition failed\",\"return_code\":" +
            std::to_string(static_cast<int>(attach_result)) + "}";
    }
    else
    {
        const ULONGLONG started = GetTickCount64();
        while (response.empty())
        {
            if ((cancelled && cancelled()) || state->deleting.load())
            {
                response = "{\"ok\":false,\"error_code\":\"CANCELLED\",\"error\":\"take task was cancelled\"}";
                break;
            }
            const ULONGLONG elapsed = GetTickCount64() - started;
            if (elapsed >= timeout_ms)
            {
                response = "{\"ok\":true,\"operation\":\"take_json\",\"reader_id\":" +
                    std::to_string(reader_id) + ",\"has_data\":false,\"return_code\":\"TIMEOUT\"}";
                break;
            }
            const unsigned long remaining = static_cast<unsigned long>(timeout_ms - elapsed);
            ConditionSeq active;
            const ReturnCode_t wait_result = waitset.wait(
                active, wait_duration((std::min)(remaining, 100UL)));
            if (wait_result == DDS_RETCODE_OK)
            {
                const std::string taken = take_from_state(state, false, false);
                if (taken.find("\"has_data\":false") == std::string::npos)
                    response = taken;
            }
            else if (wait_result != DDS_RETCODE_TIMEOUT)
            {
                response = "{\"ok\":false,\"error\":\"WaitSet wait failed\",\"return_code\":" +
                    std::to_string(static_cast<int>(wait_result)) + "}";
            }
            if (report_progress)
                report_progress(static_cast<int>((std::min)(99ULL,
                    (GetTickCount64() - started) * 100ULL / timeout_ms)));
        }
        waitset.detach_condition(state->condition);
    }

    {
        std::lock_guard<std::mutex> lifecycle_lock(state->lifecycle_mutex);
        --state->active_waits;
    }
    state->lifecycle_changed.notify_all();
    return response;
}

// 同步取样入口；只取一次，不在本函数内等待超时。
std::string SubscriptionManager::take_json(int reader_id)
{
    // 本模块不再保留第二套等待循环，避免绕过统一任务队列。
    return take_json_once(reader_id, true);
}

// 持续接收线程等待 ReadCondition，并把收到的样本推入事件缓存。
void SubscriptionManager::stream_reader(const std::shared_ptr<ReaderWaitState>& state)
{
    WaitSet waitset;
    const ReturnCode_t attached = waitset.attach_condition(state->condition);
    if (attached != DDS_RETCODE_OK)
    {
        events_.push("{\"type\":\"stream_error\",\"reader_id\":" +
            std::to_string(state->reader_id) + ",\"detail\":\"attach read condition failed\"}");
        state->streaming.store(false);
        return;
    }

    while (!state->stop_streaming.load() && !state->deleting.load())
    {
        ConditionSeq active;
        const ReturnCode_t wait_result = waitset.wait(active, wait_duration(100));
        if (wait_result == DDS_RETCODE_TIMEOUT)
            continue;
        if (wait_result != DDS_RETCODE_OK)
        {
            events_.push("{\"type\":\"stream_error\",\"reader_id\":" +
                std::to_string(state->reader_id) + ",\"detail\":\"WaitSet wait failed\"}");
            break;
        }
        for (int batch = 0; batch < 16; ++batch)
        {
            std::vector<char> buffer(64 * 1024, '\0');
            std::string error;
            int rc = DDS_RETCODE_ERROR;
            {
                std::lock_guard<std::mutex> sample_lock(state->sample_mutex);
                rc = adapters_.take_json(state->adapter_type, state->reader,
                    buffer.data(), buffer.size(), error);
            }
            if (rc == DDS_RETCODE_NO_DATA) break;
            const std::string prefix = "\"reader_id\":" + std::to_string(state->reader_id) +
                ",\"topic_id\":" + std::to_string(state->topic_id) +
                ",\"type_name\":\"" + ServiceUtils::escape_json(state->adapter_type) + "\"";
            if (rc != DDS_RETCODE_OK)
            {
                events_.push("{\"type\":\"stream_error\"," + prefix + ",\"result\":" + error + "}");
                state->stop_streaming.store(true);
                break;
            }
            events_.push("{\"type\":\"sample\"," + prefix + ",\"data\":" + buffer.data() + "}");
        }
    }
    waitset.detach_condition(state->condition);
    state->streaming.store(false);
}

// 通知持续接收线程退出，并等待它不再访问 Reader 和 ReadCondition。
void SubscriptionManager::stop_stream(const std::shared_ptr<ReaderWaitState>& state)
{
    state->stop_streaming.store(true);
    if (state->stream_thread.joinable())
        state->stream_thread.join();
    state->streaming.store(false);
}

// 以下薄包装是 service_protocol.cpp 使用的稳定入口；业务状态仍只在 Manager 内。
// 空指针分支只会出现在服务尚未完成组合或已经开始清理时。
std::string create_subscriber(int participant_id, const std::string& qos_json)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->create_subscriber(participant_id, qos_json);
}

std::string list_readers(int subscriber_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->list_readers(subscriber_id);
}

std::string get_subscriber_qos(int subscriber_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->subscriber_qos(subscriber_id);
}

std::string set_subscriber_qos(int subscriber_id, const std::string& qos_json)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->set_subscriber_qos(subscriber_id, qos_json);
}

std::string get_reader_qos(int reader_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->reader_qos(reader_id);
}

std::string set_reader_qos(int reader_id, const std::string& qos_json)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->set_reader_qos(reader_id, qos_json);
}

std::string get_reader_status(int reader_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->reader_status(reader_id);
}

std::string delete_subscriber(int subscriber_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->delete_subscriber(subscriber_id);
}

std::string create_reader(
    int subscriber_id, int topic_id, const std::string& qos_json)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->create_reader(subscriber_id, topic_id, qos_json);
}

std::string delete_reader(int reader_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->delete_reader(reader_id);
}

std::string take_json(int reader_id)
{
    return g_subscription_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"subscription manager is unavailable\"}"
        : g_subscription_manager->take_json(reader_id);
}
