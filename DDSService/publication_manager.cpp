// 发布模块 publication_manager.cpp
/*
  职责：
  - 创建和删除 Publisher；
  - 创建和删除 DataWriter；
  - 保存 Writer 与 Topic、TypeAdapter 的关联；
  - 将 JSON 发布请求转交给对应 TypeAdapter；
  - 向 Participant 生命周期检查提供发布实体查询。
*/
#include "publication_manager.h"

#include "dds_service_modules.h"
#include "dds_service_registry.h"
#include "qos_config.h"
#include "DefaultQos.h"
#include "service_utils.h"
#include "topic_manager.h"

#include "DomainParticipant.h"
#include "Publisher.h"
#include "DataWriter.h"
#include "Topic.h"
#include <sstream>

using namespace DDS;

PublicationManager::PublicationManager(
    DomainParticipantManager& participants, TopicManager& topics, TypeAdapterManager& adapters)
    : participants_(participants), topics_(topics), adapters_(adapters),
      next_publisher_id_(1), next_writer_id_(1) {}

// find_* 返回 Map 内元素地址；只在对应记录未被 erase 时有效。
// 按本地 Publisher 编号查找记录，不转移原生对象所有权。
PublisherRecord* PublicationManager::find_publisher(int id)
{
    std::map<int, PublisherRecord>::iterator it = publishers_.find(id);
    return it == publishers_.end() ? NULL : &it->second;
}
const PublisherRecord* PublicationManager::find_publisher(int id) const
{
    std::map<int, PublisherRecord>::const_iterator it = publishers_.find(id);
    return it == publishers_.end() ? NULL : &it->second;
}
// 按本地 Writer 编号查找记录，供发布和依赖检查使用。
WriterRecord* PublicationManager::find_writer(int id)
{
    std::map<int, WriterRecord>::iterator it = writers_.find(id);
    return it == writers_.end() ? NULL : &it->second;
}
const WriterRecord* PublicationManager::find_writer(int id) const
{
    std::map<int, WriterRecord>::const_iterator it = writers_.find(id);
    return it == writers_.end() ? NULL : &it->second;
}
bool PublicationManager::empty_publishers() const { return publishers_.empty(); }
bool PublicationManager::empty_writers() const { return writers_.empty(); }
// 返回本服务创建且尚未删除的 Publisher 数量。
std::size_t PublicationManager::publisher_count() const { return publishers_.size(); }
// 返回本服务创建且尚未删除的 DataWriter 数量。
std::size_t PublicationManager::writer_count() const { return writers_.size(); }
int PublicationManager::first_publisher_id() const { return publishers_.empty() ? 0 : publishers_.begin()->first; }
int PublicationManager::first_writer_id() const { return writers_.empty() ? 0 : writers_.begin()->first; }
bool PublicationManager::has_writer_for_topic(int topic_id) const
{
    // TopicManager 在删除 Topic 前通过此查询检查发布侧引用。
    for (std::map<int, WriterRecord>::const_iterator it = writers_.begin(); it != writers_.end(); ++it)
        if (it->second.topic_id == topic_id) return true;
    return false;
}
std::vector<int> PublicationManager::publisher_ids(int participant_id) const
{
    std::vector<int> result;
    for (std::map<int, PublisherRecord>::const_iterator it = publishers_.begin(); it != publishers_.end(); ++it)
        if (it->second.participant_id == participant_id) result.push_back(it->first);
    return result;
}
std::vector<int> PublicationManager::writer_ids(int participant_id) const
{
    // Writer 不重复保存 participant_id，通过所属 Publisher 反查其 Participant。
    std::vector<int> result;
    for (std::map<int, WriterRecord>::const_iterator it = writers_.begin(); it != writers_.end(); ++it)
    {
        const PublisherRecord* publisher = find_publisher(it->second.publisher_id);
        if (publisher != NULL && publisher->participant_id == participant_id) result.push_back(it->first);
    }
    return result;
}

std::string PublicationManager::list_writers(int publisher_id) const
{
    const PublisherRecord* publisher = find_publisher(publisher_id);
    if (publisher == NULL)
        return "{\"ok\":false,\"error\":\"publisher not found\"}";

    std::ostringstream items;
    int count = 0;
    for (std::map<int, WriterRecord>::const_iterator it = writers_.begin();
         it != writers_.end(); ++it)
    {
        const WriterRecord& writer = it->second;
        if (writer.publisher_id != publisher_id)
            continue;
        DataWriterQos qos;
        if (writer.writer->get_qos(qos) != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get DataWriter QoS failed\"}";
        if (count != 0)
            items << ",";
        items << "{\"writer_id\":" << writer.id
              << ",\"publisher_id\":" << writer.publisher_id
              << ",\"topic_id\":" << writer.topic_id
              << ",\"type_name\":\"" << ServiceUtils::escape_json(writer.adapter_type)
              << "\",\"qos\":" << QosConfig::writer_to_json(qos) << "}";
        ++count;
    }

    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_datawriters\",\"publisher_id\":"
             << publisher_id << ",\"participant_id\":" << publisher->participant_id
             << ",\"count\":" << count << ",\"writers\":[" << items.str() << "]}";
    return response.str();
}

std::string PublicationManager::publisher_qos(int publisher_id) const
{
    const PublisherRecord* publisher = find_publisher(publisher_id);
    if (publisher == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"publisher not found\"}";
    PublisherQos qos;
    const ReturnCode_t result = publisher->publisher->get_qos(qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get Publisher QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    return "{\"ok\":true,\"operation\":\"get_publisher_qos\",\"publisher_id\":" +
        std::to_string(publisher_id) + ",\"qos\":" + QosConfig::publisher_to_json(qos) + "}";
}

std::string PublicationManager::set_publisher_qos(int publisher_id, const std::string& qos_json)
{
    PublisherRecord* record = find_publisher(publisher_id);
    if (record == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"publisher not found\"}";

    PublisherQos requested_qos;
    ReturnCode_t result = record->publisher->get_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get Publisher QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string qos_error;
    if (!QosConfig::apply_publisher(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    result = record->publisher->set_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"set_qos\",\"error\":\"set Publisher QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    PublisherQos actual_qos;
    result = record->publisher->get_qos(actual_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get updated Publisher QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    log_message("publisher qos updated, id=" + std::to_string(publisher_id));
    return "{\"ok\":true,\"operation\":\"set_publisher_qos\",\"publisher_id\":" +
        std::to_string(publisher_id) + ",\"qos\":" + QosConfig::publisher_to_json(actual_qos) + "}";
}

std::string PublicationManager::writer_qos(int writer_id) const
{
    const WriterRecord* writer = find_writer(writer_id);
    if (writer == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"writer not found\"}";
    DataWriterQos qos;
    const ReturnCode_t result = writer->writer->get_qos(qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get DataWriter QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    return "{\"ok\":true,\"operation\":\"get_datawriter_qos\",\"writer_id\":" +
        std::to_string(writer_id) + ",\"qos\":" + QosConfig::writer_to_json(qos) + "}";
}

std::string PublicationManager::set_writer_qos(int writer_id, const std::string& qos_json)
{
    WriterRecord* record = find_writer(writer_id);
    if (record == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"writer not found\"}";

    DataWriterQos requested_qos;
    ReturnCode_t result = record->writer->get_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get DataWriter QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string qos_error;
    if (!QosConfig::apply_writer(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    result = record->writer->set_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"set_qos\",\"error\":\"set DataWriter QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    DataWriterQos actual_qos;
    result = record->writer->get_qos(actual_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get updated DataWriter QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    log_message("datawriter qos updated, id=" + std::to_string(writer_id));
    return "{\"ok\":true,\"operation\":\"set_datawriter_qos\",\"writer_id\":" +
        std::to_string(writer_id) + ",\"qos\":" + QosConfig::writer_to_json(actual_qos) + "}";
}

std::string PublicationManager::writer_status(int writer_id) const
{
    const WriterRecord* writer = find_writer(writer_id);
    if (writer == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"writer not found\"}";

    PublicationMatchedStatus matched = {};
    OfferedIncompatibleQosStatus incompatible = {};
    ReturnCode_t result = writer->writer->get_publication_matched_status(matched);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get publication matched status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    result = writer->writer->get_offered_incompatible_qos_status(incompatible);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get offered incompatible QoS status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string response = "{\"ok\":true,\"operation\":\"get_datawriter_status\",\"writer_id\":" +
        std::to_string(writer_id) +
        ",\"publication_matched\":{\"total_count\":" + std::to_string(matched.total_count) +
        ",\"total_count_change\":" + std::to_string(matched.total_count_change) +
        ",\"current_count\":" + std::to_string(matched.current_count) +
        ",\"current_count_change\":" + std::to_string(matched.current_count_change) + "}" +
        ",\"offered_incompatible_qos\":{\"total_count\":" + std::to_string(incompatible.total_count) +
        ",\"total_count_change\":" + std::to_string(incompatible.total_count_change) +
        ",\"last_policy_id\":" + std::to_string(static_cast<int>(incompatible.last_policy_id)) +
        ",\"last_policy_name\":\"" + QosConfig::policy_name(incompatible.last_policy_id) + "\"}";
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    OfferedDeadlineMissedStatus deadline = {};
    result = writer->writer->get_offered_deadline_missed_status(deadline);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get offered deadline status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    response += ",\"offered_deadline_missed\":{\"total_count\":" +
        std::to_string(deadline.total_count) + ",\"total_count_change\":" +
        std::to_string(deadline.total_count_change) + "}";
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    LivelinessLostStatus liveliness = {};
    result = writer->writer->get_liveliness_lost_status(liveliness);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_status\",\"error\":\"get liveliness lost status failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    response += ",\"liveliness_lost\":{\"total_count\":" +
        std::to_string(liveliness.total_count) + ",\"total_count_change\":" +
        std::to_string(liveliness.total_count_change) + "}";
#endif
    return response + "}";
}

// 从 Participant 默认 QoS 创建 Publisher 并登记本地编号。
std::string PublicationManager::create_publisher(
    int participant_id, const std::string& qos_json)
{
    // Publisher 必须由其所属原生 Participant 创建，Manager 仅在创建成功后写入 Map。
    ParticipantRecord* participant = participants_.find(participant_id);
    if (!participant) return "{\"ok\":false,\"error\":\"participant not found\"}";
    PublisherQos requested_qos;
    const ReturnCode_t default_qos_result =
        participant->participant->get_default_publisher_qos(requested_qos);
    if (default_qos_result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_default_qos\",\"error\":\"get_default_publisher_qos failed\",\"return_code\":" +
            std::to_string(static_cast<int>(default_qos_result)) + "}";
    std::string qos_error;
    if (!QosConfig::apply_publisher(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    Publisher* publisher = participant->participant->create_publisher(requested_qos, NULL, STATUS_MASK_NONE);
    if (!publisher) return "{\"ok\":false,\"error\":\"create_publisher failed\"}";
    PublisherRecord record;
    record.id = next_publisher_id_++;
    record.participant_id = participant_id;
    record.publisher = publisher;
    publishers_[record.id] = record;
    PublisherQos actual_qos;
    const ReturnCode_t actual_qos_result = publisher->get_qos(actual_qos);
    if (actual_qos_result != DDS_RETCODE_OK)
    {
        publishers_.erase(record.id);
        const ReturnCode_t cleanup = participant->participant->delete_publisher(publisher);
        return "{\"ok\":false,\"stage\":\"postcondition_failed\",\"error\":\"get created Publisher QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(actual_qos_result)) +
            ",\"cleanup_return_code\":" + std::to_string(static_cast<int>(cleanup)) + "}";
    }
    log_message("publisher created, id=" + std::to_string(record.id) + ", participant=" + std::to_string(participant_id));
    return "{\"ok\":true,\"operation\":\"create_publisher\",\"publisher_id\":" + std::to_string(record.id) + ",\"qos\":" + QosConfig::publisher_to_json(actual_qos) + "}";
}

// 校验 Publisher 与 Topic 归属后创建 DataWriter，并保存 Adapter 类型。
std::string PublicationManager::create_writer(
    int publisher_id, int topic_id, const std::string& qos_json)
{
    // 两个上游实体必须存在且属于同一 Participant，否则 DDS 匹配关系无效。
    PublisherRecord* publisher = find_publisher(publisher_id);
    const TopicRecord* topic = topics_.find(topic_id);
    if (!publisher) return "{\"ok\":false,\"error\":\"publisher not found\"}";
    if (!topic) return "{\"ok\":false,\"error\":\"topic not found\"}";
    if (publisher->participant_id != topic->participant_id) return "{\"ok\":false,\"error\":\"publisher and topic belong to different participants\"}";
    DataWriterQos requested_qos;
    ReturnCode_t qos_result =
        publisher->publisher->get_default_datawriter_qos(requested_qos);
    if (qos_result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_default_qos\",\"error\":\"get_default_datawriter_qos failed\",\"return_code\":" +
            std::to_string(static_cast<int>(qos_result)) + "}";
    // 仅显式设置过 Topic QoS 时继承 Topic/Endpoint 共有策略，保持旧调用路径的默认行为不变。
    if (topic->has_custom_qos)
    {
        TopicQos topic_qos;
        qos_result = topic->topic->get_qos(topic_qos);
        if (qos_result != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"get_topic_qos\",\"error\":\"get Topic QoS failed\",\"return_code\":" +
                std::to_string(static_cast<int>(qos_result)) + "}";
        qos_result = publisher->publisher->copy_from_topic_qos(requested_qos, topic_qos);
        if (qos_result != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"copy_topic_qos\",\"error\":\"copy_from_topic_qos failed\",\"return_code\":" +
                std::to_string(static_cast<int>(qos_result)) + "}";
    }
    std::string qos_error;
    if (!QosConfig::apply_writer(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";
    DataWriter* writer = publisher->publisher->create_datawriter(
        topic->topic, requested_qos, NULL, STATUS_MASK_NONE);
    if (!writer) return "{\"ok\":false,\"error\":\"create_datawriter failed\"}";
    WriterRecord record;
    record.id = next_writer_id_++;
    record.publisher_id = publisher_id;
    record.topic_id = topic_id;
    record.writer = writer;
    // 固化 Adapter 选择。之后发布无需再接收 type_name 或 Topic 参数。
    record.adapter_type = topic->adapter_type;
    writers_[record.id] = record;
    DataWriterQos actual_qos;
    const ReturnCode_t actual_qos_result = writer->get_qos(actual_qos);
    if (actual_qos_result != DDS_RETCODE_OK)
    {
        writers_.erase(record.id);
        const ReturnCode_t cleanup = publisher->publisher->delete_datawriter(writer);
        return "{\"ok\":false,\"stage\":\"postcondition_failed\",\"error\":\"get created DataWriter QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(actual_qos_result)) +
            ",\"cleanup_return_code\":" + std::to_string(static_cast<int>(cleanup)) + "}";
    }
    log_message("datawriter created, id=" + std::to_string(record.id) + ", topic=" + std::to_string(topic_id) + ", adapter=" + record.adapter_type);
    return "{\"ok\":true,\"operation\":\"create_datawriter\",\"writer_id\":" + std::to_string(record.id) + ",\"qos\":" + QosConfig::writer_to_json(actual_qos) + "}";
}

// 删除 DataWriter；失败时保留记录以便重试。
std::string PublicationManager::delete_writer(int writer_id)
{
    // 先调用原生删除；只有 DDS 返回成功才移除本地记录，保证状态与 DDS 一致。
    WriterRecord* record = find_writer(writer_id);
    if (!record) return "{\"ok\":false,\"error\":\"writer not found\"}";
    PublisherRecord* publisher = find_publisher(record->publisher_id);
    if (!publisher) return "{\"ok\":false,\"error\":\"writer publisher not found\"}";
    const ReturnCode_t result = publisher->publisher->delete_datawriter(record->writer);
    if (result != DDS_RETCODE_OK) return "{\"ok\":false,\"error\":\"delete_datawriter failed\",\"return_code\":" + std::to_string(static_cast<int>(result)) + "}";
    writers_.erase(writer_id);
    log_message("datawriter deleted, id=" + std::to_string(writer_id));
    return "{\"ok\":true,\"operation\":\"delete_datawriter\",\"writer_id\":" + std::to_string(writer_id) + "}";
}

// 仅在没有 Writer 依赖时删除 Publisher。
std::string PublicationManager::delete_publisher(int publisher_id)
{
    PublisherRecord* record = find_publisher(publisher_id);
    if (!record) return "{\"ok\":false,\"error\":\"publisher not found\"}";
    // 采用严格生命周期：不隐式级联删除 Writer，让调用方明确控制清理顺序。
    for (std::map<int, WriterRecord>::const_iterator it = writers_.begin(); it != writers_.end(); ++it)
        if (it->second.publisher_id == publisher_id) return "{\"ok\":false,\"error\":\"publisher still has writers\"}";
    ParticipantRecord* participant = participants_.find(record->participant_id);
    if (!participant) return "{\"ok\":false,\"error\":\"publisher participant not found\"}";
    const ReturnCode_t result = participant->participant->delete_publisher(record->publisher);
    if (result != DDS_RETCODE_OK) return "{\"ok\":false,\"error\":\"delete_publisher failed\",\"return_code\":" + std::to_string(static_cast<int>(result)) + "}";
    const int participant_id = record->participant_id;
    publishers_.erase(publisher_id);
    log_message("publisher deleted, id=" + std::to_string(publisher_id) + ", participant=" + std::to_string(participant_id));
    return "{\"ok\":true,\"operation\":\"delete_publisher\",\"publisher_id\":" + std::to_string(publisher_id) + "}";
}

// 通过 Writer 选择 Adapter，将 JSON 转为强类型样本后写入 DDS。
std::string PublicationManager::publish_json(int writer_id, const std::string& json)
{
    // 路由链：writer_id -> WriterRecord.adapter_type -> LoadedAdapter.publish_json。
    WriterRecord* writer = find_writer(writer_id);
    if (!writer) return "{\"ok\":false,\"error\":\"writer not found\"}";
    std::string error_response;
    const int code = adapters_.publish_json(writer->adapter_type, writer->writer, json, error_response);
    if (code != DDS_RETCODE_OK)
    {
        log_message("publish_json failed, writer=" + std::to_string(writer_id) + ", adapter=" + writer->adapter_type + ", return_code=" + std::to_string(code));
        return error_response;
    }
    log_message("publish_json routed, writer=" + std::to_string(writer_id) + ", adapter=" + writer->adapter_type);
    return "{\"ok\":true,\"operation\":\"publish_json\",\"writer_id\":" + std::to_string(writer_id) + "}";
}

// 以下薄包装是 service_protocol.cpp 使用的稳定入口；业务状态仍只在 Manager 内。
// 空指针分支只会出现在服务尚未完成组合或已经开始清理时。
std::string create_publisher(int participant_id, const std::string& qos_json)
{
    return !g_publication_manager
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->create_publisher(participant_id, qos_json);
}

std::string list_writers(int publisher_id)
{
    return !g_publication_manager
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->list_writers(publisher_id);
}

std::string get_publisher_qos(int publisher_id)
{
    return !g_publication_manager
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->publisher_qos(publisher_id);
}

std::string set_publisher_qos(int publisher_id, const std::string& qos_json)
{
    return !g_publication_manager
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->set_publisher_qos(publisher_id, qos_json);
}

std::string get_writer_qos(int writer_id)
{
    return !g_publication_manager
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->writer_qos(writer_id);
}

std::string set_writer_qos(int writer_id, const std::string& qos_json)
{
    return g_publication_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->set_writer_qos(writer_id, qos_json);
}

std::string get_writer_status(int writer_id)
{
    return g_publication_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->writer_status(writer_id);
}

std::string delete_publisher(int publisher_id)
{
    return g_publication_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->delete_publisher(publisher_id);
}

std::string create_writer(
    int publisher_id, int topic_id, const std::string& qos_json)
{
    return g_publication_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->create_writer(publisher_id, topic_id, qos_json);
}

std::string delete_writer(int writer_id)
{
    return g_publication_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->delete_writer(writer_id);
}

std::string publish_json(int writer_id, const std::string& json)
{
    return g_publication_manager.get() == NULL
        ? "{\"ok\":false,\"error\":\"publication manager is unavailable\"}"
        : g_publication_manager->publish_json(writer_id, json);
}
