// 域参与者管理模块 domain_participant_manager.h
/*
  职责：
  - 定义并保存 DomainParticipant 记录；
  - 声明原生 Participant 创建、删除和本地查询接口；
  - 直接调用 DDS DomainParticipantFactory 管理原生 Participant；
  - 不感知 Topic、发布、订阅或 TypeAdapter 模块。
*/
// 域参与者模块 domain_participant_manager.h/.cpp
#pragma once

#include <map>
#include <string>
#include <vector>

namespace DDS
{
class DomainParticipant;
class DomainParticipantFactory;
}

struct ParticipantRecord
{
    // DDSService 对外使用的本地句柄。它只在当前 DDSService 进程内有效。
    int id = 0;
    // 创建 Participant 时传给 DDS 的 Domain ID。
    int domain_id = -1;
    // ZRDDS 返回的原生对象；销毁记录前必须先由 Factory 删除该对象。
    DDS::DomainParticipant* participant = 0;
};

class DomainParticipantManager
{
public:
    // 日志由主程序注入，使本模块不依赖具体日志实现。
    typedef void (*LogCallback)(const std::string& message);

    // factory 必须在本 Manager 整个生命周期内有效。
    DomainParticipantManager(
        DDS::DomainParticipantFactory* factory,
        LogCallback logger);

    // 按本地 ID 查找记录。返回 NULL 表示该资源不是本服务创建或已被删除。
    ParticipantRecord* find(int participant_id);
    // const 重载供只读查询使用，不允许调用方修改管理器记录。
    const ParticipantRecord* find(int participant_id) const;
    // 以下轻量查询主要供服务清理和跨模块协调使用。
    bool empty() const;
    // 返回当前仍由本 Manager 持有的 Participant 数量。
    std::size_t size() const;
    // 返回本地 Participant 当前覆盖的不同 Domain 数量。
    std::size_t domain_count() const;
    // 返回用于清理的最小本地 ID；没有资源时返回 0。
    int first_id() const;
    // 返回本地 Participant ID 快照，不暴露内部 Map。
    std::vector<int> ids() const;

    // 列出本地 Participant
    std::string list_domains() const;
    // 发现远程 Participant
    std::string list_discovered(int participant_id);
    // 在 domain_id 域中创建 Participant，并分配进程内 participant_id。
    std::string create_participant(int domain_id);
    // Coordinator 完成依赖检查和类型注销后调用；不得由协议层直接调用。
    std::string delete_participant_unchecked(int participant_id);

private:
    // 把本模块运行信息交给主程序统一输出。
    void log(const std::string& message) const;

    DDS::DomainParticipantFactory* factory_; // ZRDDS 单例工厂，不由本类释放。
    LogCallback logger_;
    // Participant 是本模块唯一维护的一份状态；其他模块只能通过 find() 获取。
    std::map<int, ParticipantRecord> participants_;
    int next_participant_id_;
};
