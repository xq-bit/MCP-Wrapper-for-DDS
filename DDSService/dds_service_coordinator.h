// DDSService 跨模块协调层 dds_service_coordinator.h
/*
  职责：
  - 组合 Participant、Topic、发布、订阅和 TypeAdapter 管理器；
  - 汇总 Participant 的下游资源和已注册类型；
  - 在删除 Participant、Topic 或卸载 Adapter 前执行跨模块前置条件检查；
  - 为协议层提供需要访问多个 Manager 的完整业务操作。

  Coordinator 不拥有任何 DDS 实体，也不保存第二套资源 Map。各实体生命周期仍由
  对应 Manager 管理；本类只负责确定调用顺序和聚合查询结果。
*/
#pragma once

#include <string>
#include <vector>

class DomainParticipantManager;
class PublicationManager;
class SubscriptionManager;
class TopicManager;
class TypeAdapterManager;

// Participant 删除检查所需的下游资源 ID 快照。
struct ParticipantDependencies
{
    std::vector<int> topic_ids;
    std::vector<int> publisher_ids;
    std::vector<int> subscriber_ids;
    std::vector<int> writer_ids;
    std::vector<int> reader_ids;

    // 判断五类下游实体是否都已清空，供 Participant 删除前置检查使用。
    bool empty() const;
};

class DdsServiceCoordinator
{
public:
    typedef void (*LogCallback)(const std::string& message);

    DdsServiceCoordinator(
        DomainParticipantManager& participants,
        TopicManager& topics,
        PublicationManager& publication,
        SubscriptionManager& subscription,
        TypeAdapterManager& adapters,
        LogCallback logger);

    // 域与 Participant 接口。其中列表、详情和删除需要聚合其他 Manager 的状态。
    std::string list_domains();
    std::string create_participant(int domain_id);
    // 查询本服务管理的 Participant；domain_filter 为负数时查询全部域。
    std::string list_participants(int domain_filter);
    std::string get_participant(int participant_id);
    std::string get_participant_entities(int participant_id);
    std::string delete_participant(int participant_id);

    // 类型注册需要同时解析 Participant 本地 ID 和 Adapter 类型名。
    std::string register_type(const std::string& type_name, int participant_id);

    // Topic 创建依赖 Participant 与 Adapter；删除还要检查发布/订阅端点。
    std::string create_topic(
        int participant_id,
        const std::string& type_name,
        const std::string& topic_name,
        const std::string& qos_json);
    std::string list_topics(int participant_id);
    std::string list_discovered_topics(int participant_id);
    // 查询指定 Participant 下的本地 Topic，不包含远端发现结果。
    std::string topic_info(int participant_id, const std::string& topic_name);
    std::string set_topic_qos(int topic_id, const std::string& qos_json);
    std::string delete_topic(int topic_id);

    // Adapter 卸载前需要确认没有 Topic 仍引用该类型。
    std::string unload_adapter(const std::string& requested_type);

private:
    ParticipantDependencies dependencies(int participant_id) const;
    void log(const std::string& message) const;

    DomainParticipantManager& participants_;
    TopicManager& topics_;
    PublicationManager& publication_;
    SubscriptionManager& subscription_;
    TypeAdapterManager& adapters_;
    LogCallback logger_;
};
