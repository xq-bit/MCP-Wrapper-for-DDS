// Topic 模块 topic_manager.h
/*
  职责：
  - 定义 Topic 记录；
  - 声明 Topic 创建、删除、查询接口；
  - list 查询只返回本服务管理的本地 Topic；
  - 声明按 Participant 和名称查找 Topic 的接口；
  - 声明端点依赖检查回调。
*/
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace DDS
{
class DomainParticipant;
class Topic;
}

class DomainParticipantManager;
class TypeAdapterManager;

// Topic记录
struct TopicRecord
{
    // DDSService 分配的进程内 Topic ID，不是 DDS 全局标识。
    int id = 0;
    // Topic 所属的本地 Participant ID。
    int participant_id = 0;
    // 原生 DDS Topic；由所属 Participant 创建和删除。
    DDS::Topic* topic = NULL;
    // DDS 网络中参与匹配的 Topic 名称。
    std::string topic_name;
    // 创建 Topic 时选择的数据类型，也用于 Writer/Reader 选择 TypeAdapter。
    std::string adapter_type;
    // 只有显式设置过 Topic QoS 时，后续 Writer/Reader 才从 Topic 复制兼容策略。
    bool has_custom_qos = false;
};

// Owns Topic records and the complete Topic lifecycle. Other modules obtain
// Topic objects through this public interface instead of accessing a shared map.
class TopicManager
{
public:
    TopicManager(DomainParticipantManager& participants, TypeAdapterManager& adapters);

    // 只查询本 DDSService 创建并仍在管理的本地 Topic。
    TopicRecord* find(int topic_id);
    // const 版本只读查找，不转移 Topic 所有权。
    const TopicRecord* find(int topic_id) const;
    // 按 Participant 和 DDS Topic 名称查找本地 Topic。
    TopicRecord* find_by_name(int participant_id, const std::string& topic_name);
    // const 版本用于查询和依赖检查。
    const TopicRecord* find_by_name(int participant_id, const std::string& topic_name) const;
    bool empty() const;
    // 返回当前由本 Manager 管理的本地 Topic 数量。
    std::size_t size() const;
    // 返回清理顺序所需的第一个本地 ID；空表返回 0。
    int first_id() const;
    // 返回快照，供依赖检查和关闭服务时的逆序清理使用。
    std::vector<int> ids() const;
    // 返回当前所有 Topic 正在引用的 Adapter 类型集合，用于阻止提前卸载 DLL。
    std::vector<std::string> active_adapter_types() const;

    // 创建函数，创建前要求 Participant 存在、类型已注册，且同一 Participant 下名称不重复。
    std::string create(
        int participant_id,
        const std::string& type_name,
        const std::string& topic_name,
        const std::string& qos_json);
    // participant_id 指定查询范围；结果不包含网络发现到的远端 Topic。
    std::string list(int participant_id);
    // 读取 ZRDDS 的发现缓存，列出该 Participant 看到的远端 Topic。
    // 结果只读且不可用于本地删除或创建端点。
    std::string list_discovered(int participant_id);
    // 查询本地 Topic；必要时可利用 DDS 内建主题信息补充原生属性。
    // 返回指定 Participant 下 Topic 的完整信息和最终 QoS。
    std::string info(int participant_id, const std::string& topic_name);
    // 修改已有 Topic 的 QoS，并返回 DDS 实体实际接受的配置。
    std::string set_qos(int topic_id, const std::string& qos_json);
    // Coordinator 确认没有 Writer/Reader 后调用；不得由协议层直接调用。
    std::string remove_unchecked(int topic_id);

private:
    DomainParticipantManager& participants_;
    TypeAdapterManager& adapters_;
    // Topic 生命周期的唯一状态表。
    std::map<int, TopicRecord> topics_;
    int next_id_;
};
