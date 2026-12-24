// DDSService 跨模块协调层 dds_service_coordinator.cpp
/*
  职责：
  - 实现跨资源查询与严格删除顺序；
  - 保证 Manager 之间通过公开接口交互，不访问彼此内部 Map；
  - 生成 Participant 聚合查询的 JSON 响应；
  - 将单资源的实际创建和删除委托回对应 Manager。
*/
#include "dds_service_coordinator.h"

#include <set>
#include <sstream>

#include "domain_participant_manager.h"
#include "publication_manager.h"
#include "ReturnCode_t.h"
#include "service_utils.h"
#include "subscription_manager.h"
#include "topic_manager.h"
#include "type_adapter_manager.h"

namespace
{
std::string int_array(const std::vector<int>& values)
{
    std::string result = "[";
    for (std::size_t index = 0; index < values.size(); ++index)
    {
        if (index != 0)
            result += ",";
        result += std::to_string(values[index]);
    }
    return result + "]";
}

std::string string_array(const std::vector<std::string>& values)
{
    std::string result = "[";
    for (std::size_t index = 0; index < values.size(); ++index)
    {
        if (index != 0)
            result += ",";
        result += "\"" + ServiceUtils::escape_json(values[index]) + "\"";
    }
    return result + "]";
}

std::string dependency_json(const ParticipantDependencies& dependencies)
{
    return "{\"topic_ids\":" + int_array(dependencies.topic_ids) +
        ",\"publisher_ids\":" + int_array(dependencies.publisher_ids) +
        ",\"subscriber_ids\":" + int_array(dependencies.subscriber_ids) +
        ",\"writer_ids\":" + int_array(dependencies.writer_ids) +
        ",\"reader_ids\":" + int_array(dependencies.reader_ids) + "}";
}
} // namespace

bool ParticipantDependencies::empty() const
{
    return topic_ids.empty() && publisher_ids.empty() && subscriber_ids.empty() &&
        writer_ids.empty() && reader_ids.empty();
}

DdsServiceCoordinator::DdsServiceCoordinator(
    DomainParticipantManager& participants,
    TopicManager& topics,
    PublicationManager& publication,
    SubscriptionManager& subscription,
    TypeAdapterManager& adapters,
    LogCallback logger)
    : participants_(participants),
      topics_(topics),
      publication_(publication),
      subscription_(subscription),
      adapters_(adapters),
      logger_(logger)
{
}

void DdsServiceCoordinator::log(const std::string& message) const
{
    if (logger_ != NULL)
        logger_(message);
}

ParticipantDependencies DdsServiceCoordinator::dependencies(int participant_id) const
{
    ParticipantDependencies result;
    const std::vector<int> topic_ids = topics_.ids();
    for (std::vector<int>::const_iterator it = topic_ids.begin(); it != topic_ids.end(); ++it)
    {
        const TopicRecord* topic = topics_.find(*it);
        if (topic != NULL && topic->participant_id == participant_id)
            result.topic_ids.push_back(*it);
    }
    result.publisher_ids = publication_.publisher_ids(participant_id);
    result.writer_ids = publication_.writer_ids(participant_id);
    result.subscriber_ids = subscription_.subscriber_ids(participant_id);
    result.reader_ids = subscription_.reader_ids(participant_id);
    return result;
}

std::string DdsServiceCoordinator::list_domains()
{
    return participants_.list_domains();
}

std::string DdsServiceCoordinator::create_participant(int domain_id)
{
    return participants_.create_participant(domain_id);
}

std::string DdsServiceCoordinator::list_participants(int domain_filter)
{
    if (domain_filter < -1 || domain_filter > 232)
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"domain_id must be omitted or between 0 and 232\"}";

    std::ostringstream items;
    items << "[";
    std::size_t count = 0;
    const std::vector<int> participant_ids = participants_.ids();
    for (std::vector<int>::const_iterator it = participant_ids.begin();
         it != participant_ids.end(); ++it)
    {
        const ParticipantRecord* participant = participants_.find(*it);
        if (participant == NULL ||
            (domain_filter >= 0 && participant->domain_id != domain_filter))
            continue;
        if (count != 0)
            items << ",";
        const ParticipantDependencies owned = dependencies(*it);
        const std::vector<std::string> types = adapters_.registered_types(*it);
        items << "{\"participant_id\":" << *it
              << ",\"domain_id\":" << participant->domain_id
              << ",\"state\":\"enabled\",\"topic_count\":" << owned.topic_ids.size()
              << ",\"publisher_count\":" << owned.publisher_ids.size()
              << ",\"subscriber_count\":" << owned.subscriber_ids.size()
              << ",\"writer_count\":" << owned.writer_ids.size()
              << ",\"reader_count\":" << owned.reader_ids.size()
              << ",\"registered_type_count\":" << types.size() << "}";
        ++count;
    }
    items << "]";
    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_domain_participants\",\"count\":"
             << count << ",\"participants\":" << items.str() << "}";
    return response.str();
}

std::string DdsServiceCoordinator::get_participant(int participant_id)
{
    const ParticipantRecord* participant = participants_.find(participant_id);
    if (participant == NULL)
        return "{\"ok\":false,\"error\":\"participant not found\"}";

    const ParticipantDependencies owned = dependencies(participant_id);
    const std::vector<std::string> types = adapters_.registered_types(participant_id);
    return "{\"ok\":true,\"operation\":\"get_domain_participant\",\"participant_id\":" +
        std::to_string(participant_id) +
        ",\"domain_id\":" + std::to_string(participant->domain_id) +
        ",\"state\":\"enabled\",\"registered_types\":" + string_array(types) +
        ",\"topic_count\":" + std::to_string(owned.topic_ids.size()) +
        ",\"publisher_count\":" + std::to_string(owned.publisher_ids.size()) +
        ",\"subscriber_count\":" + std::to_string(owned.subscriber_ids.size()) +
        ",\"writer_count\":" + std::to_string(owned.writer_ids.size()) +
        ",\"reader_count\":" + std::to_string(owned.reader_ids.size()) + "}";
}

std::string DdsServiceCoordinator::get_participant_entities(int participant_id)
{
    if (participants_.find(participant_id) == NULL)
        return "{\"ok\":false,\"error\":\"participant not found\"}";

    return "{\"ok\":true,\"operation\":\"get_domain_participant_entities\",\"participant_id\":" +
        std::to_string(participant_id) +
        ",\"entities\":" + dependency_json(dependencies(participant_id)) +
        ",\"registered_types\":" + string_array(adapters_.registered_types(participant_id)) + "}";
}

std::string DdsServiceCoordinator::delete_participant(int participant_id)
{
    ParticipantRecord* participant = participants_.find(participant_id);
    if (participant == NULL)
        return "{\"ok\":false,\"error\":\"participant not found\"}";

    const ParticipantDependencies owned = dependencies(participant_id);
    if (!owned.empty())
    {
        log("delete participant rejected by coordinator, participant_id=" +
            std::to_string(participant_id) + ", reason=owned_entities");
        return "{\"ok\":false,\"error\":\"participant still owns DDS entities\",\"participant_id\":" +
            std::to_string(participant_id) +
            ",\"blocking_entities\":" + dependency_json(owned) +
            ",\"hint\":\"delete readers, writers, publishers, subscribers and topics first\"}";
    }

    std::string failed_type;
    const int unregister_code = adapters_.unregister_types(
        participant_id, participant->participant, failed_type);
    if (unregister_code != DDS_RETCODE_OK)
    {
        log("delete participant failed during type unregister, participant_id=" +
            std::to_string(participant_id) + ", type=" + failed_type +
            ", return_code=" + std::to_string(unregister_code));
        return "{\"ok\":false,\"error\":\"failed to unregister a DDS type\",\"return_code\":" +
            std::to_string(unregister_code) + ",\"participant_id\":" +
            std::to_string(participant_id) + ",\"type_name\":\"" +
            ServiceUtils::escape_json(failed_type) + "\"}";
    }

    return participants_.delete_participant_unchecked(participant_id);
}

std::string DdsServiceCoordinator::register_type(
    const std::string& type_name, int participant_id)
{
    ParticipantRecord* participant = participants_.find(participant_id);
    return adapters_.register_type(
        type_name, participant_id, participant == NULL ? NULL : participant->participant);
}

std::string DdsServiceCoordinator::create_topic(
    int participant_id,
    const std::string& type_name,
    const std::string& topic_name,
    const std::string& qos_json)
{
    return topics_.create(participant_id, type_name, topic_name, qos_json);
}

std::string DdsServiceCoordinator::list_topics(int participant_id)
{
    return topics_.list(participant_id);
}

std::string DdsServiceCoordinator::list_discovered_topics(int participant_id)
{
    return topics_.list_discovered(participant_id);
}

std::string DdsServiceCoordinator::topic_info(
    int participant_id, const std::string& topic_name)
{
    return topics_.info(participant_id, topic_name);
}

std::string DdsServiceCoordinator::set_topic_qos(
    int topic_id, const std::string& qos_json)
{
    return topics_.set_qos(topic_id, qos_json);
}

std::string DdsServiceCoordinator::delete_topic(int topic_id)
{
    if (publication_.has_writer_for_topic(topic_id) ||
        subscription_.has_reader_for_topic(topic_id))
    {
        log("delete topic rejected by coordinator, topic_id=" +
            std::to_string(topic_id) + ", reason=data_endpoints");
        return "{\"ok\":false,\"error\":\"topic still has data endpoints\"}";
    }
    return topics_.remove_unchecked(topic_id);
}

std::string DdsServiceCoordinator::unload_adapter(const std::string& requested_type)
{
    const std::vector<std::string> types = topics_.active_adapter_types();
    const std::set<std::string> active_types(types.begin(), types.end());
    return adapters_.unload(requested_type, active_types);
}
