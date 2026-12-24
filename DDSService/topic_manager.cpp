// Topic 模块 topic_manager.cpp
/*
  职责：
  - 创建和删除本地 Topic；
  - 查询本地 Topic；
  - 读取 Topic QoS 和一致性状态；
  - 校验 Topic 与类型名称；
  - 检查 Writer、Reader 依赖后执行删除；
  - 向其他模块提供 Topic 记录查询。
*/
#include "topic_manager.h"

#include "dds_service_modules.h"
#include "dds_service_registry.h"
#include "domain_participant_manager.h"
#include "qos_config.h"
#include "service_utils.h"
#include "type_adapter_manager.h"
#include "DefaultQos.h"
#include "DomainParticipant.h"
#include "Topic.h"
#include "TopicBuiltinTopicData.h"
#include "discovery_utils.h"

#include <cstdlib>
#include <set>
#include <sstream>

using namespace DDS;

// DDS 实体依赖方向：Participant -> Topic/Publisher/Subscriber -> Writer/Reader。
// 因此 Topic 可独立于 Publisher/Subscriber 创建，但被端点引用时不能删除。
TopicManager::TopicManager(
    DomainParticipantManager& participants, TypeAdapterManager& adapters)
    : participants_(participants), adapters_(adapters), next_id_(1) {}

// 按本地 Topic 编号查找记录，返回指针。
TopicRecord* TopicManager::find(int topic_id)
{
    std::map<int, TopicRecord>::iterator it = topics_.find(topic_id);
    return it == topics_.end() ? NULL : &it->second;
}
// const 查找版本，用于跨模块只读依赖检查。
const TopicRecord* TopicManager::find(int topic_id) const
{
    std::map<int, TopicRecord>::const_iterator it = topics_.find(topic_id);
    return it == topics_.end() ? NULL : &it->second;
}
// 在指定 Participant 内按 DDS Topic 名称查找本地 Topic。
TopicRecord* TopicManager::find_by_name(int participant_id, const std::string& name)
{
    // Topic 名称只要求在同一个 Participant 内唯一。
    // 遍历查询
    for (std::map<int, TopicRecord>::iterator it = topics_.begin(); it != topics_.end(); ++it)
        if (it->second.participant_id == participant_id && it->second.topic_name == name) return &it->second;
    return NULL;
}
// const版本
const TopicRecord* TopicManager::find_by_name(int participant_id, const std::string& name) const
{
    for (std::map<int, TopicRecord>::const_iterator it = topics_.begin(); it != topics_.end(); ++it)
        if (it->second.participant_id == participant_id && it->second.topic_name == name) return &it->second;
    return NULL;
}
bool TopicManager::empty() const { return topics_.empty(); }
// 返回本服务创建且尚未删除的 Topic 数量。
std::size_t TopicManager::size() const { return topics_.size(); }
int TopicManager::first_id() const { return topics_.empty() ? 0 : topics_.begin()->first; }
// 返回id集合
std::vector<int> TopicManager::ids() const
{
    std::vector<int> result;
    for (std::map<int, TopicRecord>::const_iterator it = topics_.begin(); it != topics_.end(); ++it) result.push_back(it->first);
    return result;
}
// 返回所有topic使用的类型适配器集合
std::vector<std::string> TopicManager::active_adapter_types() const
{
    // set 去重后返回，供 AdapterManager 判断哪些 DLL 正被 Topic 使用。
    std::set<std::string> unique;
    for (std::map<int, TopicRecord>::const_iterator it = topics_.begin(); it != topics_.end(); ++it) unique.insert(it->second.adapter_type);
    return std::vector<std::string>(unique.begin(), unique.end());
}

// 校验 Participant、类型和重名条件后创建原生 Topic，并保存本地记录。
std::string TopicManager::create(int participant_id, const std::string& type_name, const std::string& topic_name, const std::string& qos_json)
{
    // 获取指定域参与者
    ParticipantRecord* participant = participants_.find(participant_id);
    if (!participant) return "{\"ok\":false,\"error\":\"participant not found\"}";
    // 检查数据类型是否已经加载
    if (adapters_.find(type_name) == NULL) return "{\"ok\":false,\"error\":\"adapter is not loaded\"}";
    // 校验数据类型名
    if (!ServiceUtils::valid_type_name(type_name)) return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"type_name is invalid\"}";
    // 校验topic名
    if (!ServiceUtils::valid_topic_name(topic_name)) return "{\"ok\":false,\"error\":\"topic_name is invalid\"}";
    // 校验是否已经存在同名topic
    if (find_by_name(participant_id, topic_name) != NULL || participant->participant->lookup_topicdescription(topic_name.c_str()) != NULL)
        return "{\"ok\":false,\"stage\":\"duplicate_topic\",\"error\":\"a local topic with this name already exists\"}";
    // 为简化调用链，Topic 创建可以补做一次幂等的类型注册。
    if (!adapters_.is_registered(type_name, participant_id))
    {
        const std::string registration = adapters_.register_type(type_name, participant_id, participant->participant);
        // 类型注册失败时返回类型注册错误信息
        if (registration.find("\"ok\":true") == std::string::npos) return registration;
    }
    // 以 Participant 的当前默认值为基线，只覆盖调用方显式给出的策略。
    TopicQos requested_qos;
    // 获取域参与者默认qos
    const ReturnCode_t default_qos_result = participant->participant->get_default_topic_qos(requested_qos);
    if (default_qos_result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_default_qos\",\"error\":\"get_default_topic_qos failed\",\"return_code\":" +
            std::to_string(static_cast<int>(default_qos_result)) + "}";
    std::string qos_error;
    // 调用 QosConfig 模块把json处理成Qos对象，有错误信息则返回错误信息
    if (!QosConfig::apply_topic(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";

    Topic* native_topic = participant->participant->create_topic(
        topic_name.c_str(), adapters_.dds_type_name(type_name), requested_qos, NULL, STATUS_MASK_NONE);
    if (!native_topic) return "{\"ok\":false,\"error\":\"create_topic failed\"}";
    // 创建后读取原生对象做后置条件检查；不一致时立即回滚原生 Topic。
    const char* actual_name = native_topic->get_name();
    const char* actual_type = native_topic->get_type_name();
    if (actual_name == NULL || actual_type == NULL || topic_name != actual_name || type_name != actual_type)
    {
        const ReturnCode_t cleanup = participant->participant->delete_topic(native_topic);
        return "{\"ok\":false,\"stage\":\"postcondition_failed\",\"error\":\"created Topic attributes do not match the request\",\"cleanup_return_code\":" + std::to_string(static_cast<int>(cleanup)) + "}";
    }
    // 创建一条新的记录
    TopicRecord record;
    record.id = next_id_++;
    record.participant_id = participant_id;
    record.topic = native_topic;
    record.topic_name = actual_name;
    record.adapter_type = actual_type;
    record.has_custom_qos = !qos_json.empty() && qos_json != "{}";
    topics_[record.id] = record; // 保存到 map 中
    // 检查 Qos状态是否正常
    TopicQos actual_qos;
    const ReturnCode_t actual_qos_result = native_topic->get_qos(actual_qos);
    // 不正确时回滚
    if (actual_qos_result != DDS_RETCODE_OK)
    {
        topics_.erase(record.id);
        const ReturnCode_t cleanup = participant->participant->delete_topic(native_topic);
        return "{\"ok\":false,\"stage\":\"postcondition_failed\",\"error\":\"get created Topic QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(actual_qos_result)) +
            ",\"cleanup_return_code\":" + std::to_string(static_cast<int>(cleanup)) + "}";
    }
    log_message("topic created, id=" + std::to_string(record.id) + ", name=" + topic_name + ", type=" + type_name);
    return "{\"ok\":true,\"operation\":\"create_topic\",\"topic_id\":" + std::to_string(record.id) + ",\"participant_id\":" + std::to_string(participant_id) + ",\"topic_name\":\"" + ServiceUtils::escape_json(topic_name) + "\",\"type_name\":\"" + ServiceUtils::escape_json(type_name) + "\",\"qos\":" + QosConfig::topic_to_json(actual_qos) + "}";
}

// ZRDDS 的销毁函数只释放结构体内部动态字段，外层 calloc 内存仍需 std::free。
static TopicBuiltinTopicData* allocate_topic_data() { return static_cast<TopicBuiltinTopicData*>(std::calloc(1, sizeof(TopicBuiltinTopicData))); }
static void release_topic_data(TopicBuiltinTopicData* data) { if (data != NULL) { DDS_TopicBuiltinTopicDataDestroy(data); std::free(data); } }

// 列出指定 Participant 当前管理的本地 Topic。
std::string TopicManager::list(int participant_id)
{
    ParticipantRecord* participant = participants_.find(participant_id);
    if (participant == NULL) return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"participant not found\"}";
    // entries 用于保存每一个topic的json信息
    std::vector<std::string> entries;
    // list_topics is intentionally a local resource query.  DDS discovery
    // is a separate concern and must not make another service's Topic appear
    // in this Participant's manageable Topic list.
    for (std::map<int, TopicRecord>::const_iterator it = topics_.begin(); it != topics_.end(); ++it)
    {
        if (it->second.participant_id != participant_id)
            continue;
        TopicQos qos;
        if (it->second.topic->get_qos(qos) != DDS_RETCODE_OK)
            return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get Topic QoS failed\"}";
        entries.push_back("{\"topic_id\":" + std::to_string(it->second.id) + ",\"topic_name\":\"" + ServiceUtils::escape_json(it->second.topic_name) + "\",\"type_name\":\"" + ServiceUtils::escape_json(it->second.adapter_type) + "\",\"scope\":\"local\",\"queryable\":true,\"manageable\":true,\"qos\":" + QosConfig::topic_to_json(qos) + "}");
    }
    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_topics\",\"participant_id\":" << participant_id << ",\"count\":" << entries.size() << ",\"topics\":[";
    for (std::size_t i = 0; i < entries.size(); ++i) { if (i != 0) response << ","; response << entries[i]; }
    return response.str() + "]}";
}

// 查找远端 topic
std::string TopicManager::list_discovered(int participant_id)
{
    ParticipantRecord* participant = participants_.find(participant_id);
    if (participant == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"participant not found\"}";

    InstanceHandleSeq handles;
    const ReturnCode_t rc = participant->participant->get_discovered_topics(handles);
    if (rc != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_discovered_topics\",\"error\":\"get_discovered_topics failed\",\"return_code\":" +
            std::to_string(static_cast<int>(rc)) + "}";
    // entries 用于保存每一个topic的json信息
    std::vector<std::string> entries;
    int skipped = 0; // 因失败而跳过的数量
    for (ULong i = 0; i < handles.length(); ++i)
    {
        // 分配一个空间用来保存信息
        TopicBuiltinTopicData* data = allocate_topic_data();
        if (data == NULL)
            return "{\"ok\":false,\"stage\":\"allocation\",\"error\":\"failed to allocate TopicBuiltinTopicData\"}";
        DDS_TopicBuiltinTopicDataInitial(data);
        const ReturnCode_t data_rc = participant->participant->get_discovered_topic_data(*data, handles[i]);
        // owned 用于过滤掉属于本服务的
        bool owned = false;
        for (const auto& item : topics_)
            if (item.second.topic->get_instance_handle() == handles[i]) owned = true;
        if (data_rc == DDS_RETCODE_OK && data->topic_name != NULL && data->type_name != NULL && !owned)
        {
            entries.push_back("{\"handle\":\"" + DiscoveryUtils::handle_text(handles[i]) +
                "\",\"topic_name\":\"" + ServiceUtils::escape_json(data->topic_name) +
                "\",\"type_name\":\"" + ServiceUtils::escape_json(data->type_name) +
                "\",\"scope\":\"discovered\",\"queryable\":true,\"manageable\":false}");
        }
        if (data_rc != DDS_RETCODE_OK) ++skipped;
        release_topic_data(data);
    }

    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_discovered_topics\",\"participant_id\":"
        << participant_id << ",\"skipped_count\":" << skipped
        << ",\"count\":" << entries.size() << ",\"topics\":[";
    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        if (i != 0)
            response << ",";
        response << entries[i];
    }
    return response.str() + "]}";
}

// 对已创建的topic设置qos
std::string TopicManager::set_qos(int topic_id, const std::string& qos_json)
{
    TopicRecord* record = find(topic_id);
    if (record == NULL)
        return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"topic not found\"}";

    TopicQos requested_qos;
    ReturnCode_t result = record->topic->get_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get Topic QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    std::string qos_error;
    if (!QosConfig::apply_topic(qos_json, requested_qos, qos_error))
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"" +
            ServiceUtils::escape_json(qos_error) + "\"}";

    result = record->topic->set_qos(requested_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"set_qos\",\"error\":\"set Topic QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";

    TopicQos actual_qos;
    result = record->topic->get_qos(actual_qos);
    if (result != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get updated Topic QoS failed\",\"return_code\":" +
            std::to_string(static_cast<int>(result)) + "}";
    record->has_custom_qos = true;
    log_message("topic qos updated, id=" + std::to_string(topic_id));
    return "{\"ok\":true,\"operation\":\"set_topic_qos\",\"topic_id\":" +
        std::to_string(topic_id) + ",\"qos\":" + QosConfig::topic_to_json(actual_qos) + "}";
}

// 查询某个topic详细信息
std::string TopicManager::info(int participant_id, const std::string& topic_name)
{
    ParticipantRecord* participant = participants_.find(participant_id);
    if (participant == NULL) return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"participant not found\"}";
    if (!ServiceUtils::valid_topic_name(topic_name)) return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"topic_name is invalid\"}";
    TopicRecord* local = find_by_name(participant_id, topic_name);
    if (local != NULL)
    {
        TopicQos qos;
        if (local->topic->get_qos(qos) != DDS_RETCODE_OK) return "{\"ok\":false,\"stage\":\"get_qos\",\"error\":\"get_qos failed\"}";
        InconsistentTopicStatus status = {};
        if (local->topic->get_inconsistent_topic_status(status) != DDS_RETCODE_OK) return "{\"ok\":false,\"stage\":\"get_inconsistent_topic_status\",\"error\":\"get_inconsistent_topic_status failed\"}";
        return "{\"ok\":true,\"operation\":\"topic_info\",\"topic_id\":" + std::to_string(local->id) + ",\"participant_id\":" + std::to_string(participant_id) + ",\"topic_name\":\"" + ServiceUtils::escape_json(local->topic_name) + "\",\"type_name\":\"" + ServiceUtils::escape_json(local->adapter_type) + "\",\"kind\":\"topic\",\"scope\":\"local\",\"queryable\":true,\"manageable\":true,\"qos\":" + QosConfig::topic_to_json(qos) + ",\"inconsistent_topic_total_count\":" + std::to_string(static_cast<unsigned long>(status.total_count)) + "}";
    }
    // 本地 Map 未找到时只读查询 DDS 发现数据。远端 Topic 可查看但不可用本地 ID 删除。
    InstanceHandleSeq handles;
    const ReturnCode_t rc = participant->participant->get_discovered_topics(handles);
    if (rc != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"get_discovered_topics\",\"error\":\"get_discovered_topics failed\",\"return_code\":" + std::to_string(static_cast<int>(rc)) + "}";
    for (ULong i = 0; i < handles.length(); ++i)
    {
        TopicBuiltinTopicData* data = allocate_topic_data();
        if (data == NULL) return "{\"ok\":false,\"stage\":\"allocation\",\"error\":\"failed to allocate TopicBuiltinTopicData\"}";
        DDS_TopicBuiltinTopicDataInitial(data);
        const ReturnCode_t data_rc = participant->participant->get_discovered_topic_data(*data, handles[i]);
        if (data_rc == DDS_RETCODE_OK && data->topic_name != NULL && topic_name == data->topic_name)
        {
            const std::string result = "{\"ok\":true,\"operation\":\"topic_info\",\"topic_id\":null,\"participant_id\":" + std::to_string(participant_id) +
                ",\"topic_name\":\"" + ServiceUtils::escape_json(data->topic_name) + "\",\"type_name\":\"" + ServiceUtils::escape_json(data->type_name == NULL ? "" : data->type_name) +
                "\",\"kind\":\"topic\",\"scope\":\"remote\",\"queryable\":true,\"manageable\":false}";
            release_topic_data(data);
            return result;
        }
        release_topic_data(data);
    }
    return "{\"ok\":false,\"stage\":\"not_found\",\"error\":\"no local or discovered topic with this name\"}";
}

// 删除已确认没有读写端点引用的 Topic。
std::string TopicManager::remove_unchecked(int topic_id)
{
    // 调用前， Coordinator 已检查端点引用；这里只删除本模块持有的原生 Topic。
    TopicRecord* topic = find(topic_id);
    if (!topic) return "{\"ok\":false,\"error\":\"topic not found\"}";
    ParticipantRecord* participant = participants_.find(topic->participant_id);
    if (!participant) return "{\"ok\":false,\"error\":\"topic participant not found\"}";
    const ReturnCode_t result = participant->participant->delete_topic(topic->topic);
    if (result != DDS_RETCODE_OK) return "{\"ok\":false,\"error\":\"delete_topic failed\",\"return_code\":" + std::to_string(static_cast<int>(result)) + "}";
    const std::string name = topic->topic_name;
    const std::string type = topic->adapter_type;
    topics_.erase(topic_id); // 从map中删除
    log_message("topic deleted, id=" + std::to_string(topic_id) + ", name=" + name + ", type=" + type);
    return "{\"ok\":true,\"operation\":\"delete_topic\",\"topic_id\":" + std::to_string(topic_id) + "}";
}
