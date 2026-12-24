// 发布模块 publication_manager.h
/*
  职责：
  - 定义 Publisher、DataWriter 记录；
  - 声明发布资源的创建、删除和查询接口；
  - 声明按 Writer 选择 TypeAdapter 的 JSON 发布接口。
*/
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace DDS
{
class DataWriter;
class DomainParticipant;
class Publisher;
}

struct PublisherRecord
{
    // DDSService 本地 Publisher ID。
    int id = 0;
    // 创建该 Publisher 的 Participant。
    int participant_id = 0;
    // 原生 DDS Publisher，由所属 Participant 删除。
    DDS::Publisher* publisher = NULL;
};

struct WriterRecord
{
    // DDSService 本地 DataWriter ID，是 publish_data 的路由入口。
    int id = 0;
    int publisher_id = 0;
    int topic_id = 0;
    DDS::DataWriter* writer = NULL; // 原生 Writer，由 Publisher 删除。
    // Writer 创建时从 Topic 固化的数据类型；发布时据此选择 Adapter DLL。
    std::string adapter_type;
};

class DomainParticipantManager;
class TopicManager;
class TypeAdapterManager;

// Owns Publishers and DataWriters. Topic and Adapter objects are obtained via
// their managers, so this module does not maintain duplicate resource state.
class PublicationManager
{
public:
    // 三个依赖均为非拥有引用，生命周期由 dds_service_registry 统一保证。
    PublicationManager(
        DomainParticipantManager& participants,
        TopicManager& topics,
        TypeAdapterManager& adapters);

    // find 接口供其他模块做依赖检查，不复制或转移原生对象所有权。
    PublisherRecord* find_publisher(int publisher_id);
    // const 版本用于跨模块查询，不允许修改 Publisher 记录。
    const PublisherRecord* find_publisher(int publisher_id) const;
    WriterRecord* find_writer(int writer_id);
    // const 版本用于发布前的只读路由检查。
    const WriterRecord* find_writer(int writer_id) const;
    bool empty_publishers() const;
    bool empty_writers() const;
    // 返回发布侧两类本地实体数量，供统一资源监控读取。
    std::size_t publisher_count() const;
    std::size_t writer_count() const;
    int first_publisher_id() const;
    int first_writer_id() const;
    // 按 Participant 汇总本模块资源，供 Participant 删除校验与状态查询使用。
    std::vector<int> publisher_ids(int participant_id) const;
    std::vector<int> writer_ids(int participant_id) const;
    bool has_writer_for_topic(int topic_id) const;

    // 查询指定 Publisher 直接拥有的 DataWriter；只返回本服务创建并管理的实体。
    std::string list_writers(int publisher_id) const;
    // QoS 始终从原生实体读取；状态查询返回匹配、不兼容、Deadline 和 Liveliness。
    std::string publisher_qos(int publisher_id) const;
    // 设置 Publisher QoS；返回 native DDS 实际生效值。
    std::string set_publisher_qos(int publisher_id, const std::string& qos_json);
    std::string writer_qos(int writer_id) const;
    // 设置 Writer QoS；已有匹配关系可能使 DDS 拒绝某些策略组合。
    std::string set_writer_qos(int writer_id, const std::string& qos_json);
    std::string writer_status(int writer_id) const;

    // 返回值均为 TCP 层可直接发送的 JSON 文本。
    std::string create_publisher(int participant_id, const std::string& qos_json);
    // Publisher 下仍有 Writer 时拒绝删除。
    std::string delete_publisher(int publisher_id);
    // Publisher 与 Topic 必须属于同一 Participant；Writer 继承 Topic 的 Adapter 类型。
    std::string create_writer(int publisher_id, int topic_id, const std::string& qos_json);
    std::string delete_writer(int writer_id);
    // 只负责按 writer_id 路由；JSON 到 IDL 样本的转换由 TypeAdapter DLL 完成。
    std::string publish_json(int writer_id, const std::string& json);

private:
    DomainParticipantManager& participants_;
    TopicManager& topics_;
    TypeAdapterManager& adapters_;
    // 发布侧资源只在本 Manager 中保存，不与全局状态表重复。
    std::map<int, PublisherRecord> publishers_;
    std::map<int, WriterRecord> writers_;
    int next_publisher_id_;
    int next_writer_id_;
};
