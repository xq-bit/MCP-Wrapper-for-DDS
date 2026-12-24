// 域参与者模块 domain_participant_manager.h/.cpp
/*
  职责：
  - 创建域参与者；
  - 删除域参与者；
  - 查询参与者；
  - 分配 participant_id；
  - 管理 Participant 生命周期；
  - 将参与者聚合查询和跨模块依赖检查交给 DdsServiceCoordinator。
*/
#include "domain_participant_manager.h"

#include "DefaultQos.h"
#include "DomainParticipant.h"
#include "DomainParticipantFactory.h"
#include "ReturnCode_t.h"
#include "discovery_utils.h"
#include "ParticipantBuiltinTopicData.h"
#include <cstdlib>
#include <set>
#include <sstream>

using namespace DDS;

namespace
{
// JSON 拼接辅助函数仅服务于本模块的稳定响应格式。
std::string int_array(const std::vector<int>& values)
{
    // ID 来自服务内部整数，不需要字符串转义。
    std::string result = "[";
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        if (i != 0) result += ",";
        result += std::to_string(values[i]);
    }
    return result + "]";
}

// ZRDDS 的内建主题数据包含动态字段；初始化/销毁由 SDK 负责，外层内存由本模块释放。
ParticipantBuiltinTopicData* allocate_participant_data()
{
    return static_cast<ParticipantBuiltinTopicData*>(
        std::calloc(1, sizeof(ParticipantBuiltinTopicData)));
}

void release_participant_data(ParticipantBuiltinTopicData* data)
{
    if (data != NULL)
    {
        DDS_ParticipantBuiltinTopicDataDestroy(data);
        std::free(data);
    }
}

}

DomainParticipantManager::DomainParticipantManager(
    DomainParticipantFactory* factory,
    LogCallback logger)
    : factory_(factory), logger_(logger), next_participant_id_(1)
{
}

// 按本地编号查找 Participant；找不到时返回 NULL，所有权仍归管理器。
ParticipantRecord* DomainParticipantManager::find(int participant_id)
{
    // 返回 Map 内记录地址；成功删除 Participant 后该地址立即失效。
    std::map<int, ParticipantRecord>::iterator it = participants_.find(participant_id);
    return it == participants_.end() ? 0 : &it->second;
}

// const 查找版本，供只读查询和依赖检查使用。
const ParticipantRecord* DomainParticipantManager::find(int participant_id) const
{
    std::map<int, ParticipantRecord>::const_iterator it = participants_.find(participant_id);
    return it == participants_.end() ? 0 : &it->second;
}

bool DomainParticipantManager::empty() const { return participants_.empty(); }
std::size_t DomainParticipantManager::size() const { return participants_.size(); }
// 以 Domain ID 去重后返回本服务当前实际使用的域数量。
std::size_t DomainParticipantManager::domain_count() const
{
    std::set<int> domains;
    for (const auto& item : participants_)
        domains.insert(item.second.domain_id);
    return domains.size();
}
int DomainParticipantManager::first_id() const { return participants_.empty() ? 0 : participants_.begin()->first; }

// 返回当前 Participant 编号快照，避免调用方直接遍历内部 Map。
std::vector<int> DomainParticipantManager::ids() const
{
    std::vector<int> result;
    for (std::map<int, ParticipantRecord>::const_iterator it = participants_.begin();
         it != participants_.end(); ++it)
        result.push_back(it->first);
    return result;
}

void DomainParticipantManager::log(const std::string& message) const
{
    if (logger_ != 0) logger_(message);
}

// 查询本地 Participant 记录形成的域列表；不执行网络发现。
std::string DomainParticipantManager::list_domains() const
{
    std::map<int, std::vector<int> > domains;
    for (std::map<int, ParticipantRecord>::const_iterator it = participants_.begin();
         it != participants_.end(); ++it)
        domains[it->second.domain_id].push_back(it->first);

    std::ostringstream items;
    items << "[";
    bool first = true;
    for (std::map<int, std::vector<int> >::const_iterator it = domains.begin();
         it != domains.end(); ++it)
    {
        if (!first) items << ",";
        first = false;
        items << "{\"domain_id\":" << it->first
              << ",\"participant_count\":" << it->second.size()
              << ",\"participant_ids\":" << int_array(it->second) << "}";
    }
    items << "]";
    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_dds_domains\",\"count\":"
             << domains.size() << ",\"domains\":" << items.str() << "}";
    return response.str();
}

// 查询远端 Participant
std::string DomainParticipantManager::list_discovered(int participant_id)
{
    // 选用一个本地域参与者作为观察者（需要用这个参与者的远端发现函数get_discovered_participants)
    ParticipantRecord* observer = find(participant_id);
    if (!observer)
        return "{\"ok\":false,\"error\":\"participant not found\"}";
    InstanceHandleSeq handles;
    const auto rc = observer->participant->get_discovered_participants(handles);
    if (rc != DDS_RETCODE_OK)
        return "{\"ok\":false,\"stage\":\"discovery\",\"error\":\"get_discovered_participants "
               "failed\",\"return_code\":" +
               std::to_string(static_cast<int>(rc)) + "}";
    std::ostringstream items;
    int count = 0, skipped = 0;
    for (ULong i = 0; i < handles.length(); ++i)
    {
        // owned 用于过滤掉属于本服务的
        bool owned = false;
        for (const auto& item : participants_)
            if (item.second.participant->get_instance_handle() == handles[i])
                owned = true;
        if (owned)
            continue;
        ParticipantBuiltinTopicData* data = allocate_participant_data();
        if (!data)
            return "{\"ok\":false,\"error\":\"discovery allocation failed\"}";
        DDS_ParticipantBuiltinTopicDataInitial(data);
        if (observer->participant->get_discovered_participant_data(*data, handles[i]) != DDS_RETCODE_OK)
        {
            ++skipped;
            release_participant_data(data);
            continue;
        } // 发现项可能在枚举后离线；明确返回跳过数量。
        if (count++)
            items << ",";
        items << "{\"handle\":\"" << DiscoveryUtils::handle_text(handles[i])
              << "\",\"domain_id\":" << observer->domain_id << ",\"scope\":\"remote\",\"manageable\":false}";
        release_participant_data(data);
    }
    std::ostringstream response;
    response << "{\"ok\":true,\"operation\":\"list_discovered_participants\",\"observer_participant_id\":"
             << participant_id << ",\"domain_id\":" << observer->domain_id << ",\"count\":" << count
             << ",\"skipped_count\":" << skipped << ",\"participants\":[" << items.str() << "]}";
    return response.str();
}

// 调用 ZRDDS Factory 创建 Participant，并建立本地 ID 到原生指针的映射。
std::string DomainParticipantManager::create_participant(int domain_id)
{
    // 校验域号范围 0~232
    if (domain_id < 0 || domain_id > 232)
        return "{\"ok\":false,\"stage\":\"validation\",\"error\":\"domain_id must be between 0 and 232\"}";

    // 使用默认 QoS 创建实体；NULL 表示 ZRDDS 创建失败。
    DomainParticipant* participant = factory_ == NULL ? NULL : factory_->create_participant(
        static_cast<DomainId_t>(domain_id),
        DOMAINPARTICIPANT_QOS_DEFAULT,
        0,
        STATUS_MASK_NONE);
    if (participant == 0)
        return "{\"ok\":false,\"error\":\"create_domain_participant failed\"}";

    // 原生创建成功后分配本地 ID，并写入本模块唯一的状态表。
    ParticipantRecord record;
    record.id = next_participant_id_++;
    record.domain_id = domain_id;
    record.participant = participant;
    participants_[record.id] = record;
    log("participant created, id=" + std::to_string(record.id) +
        ", domain=" + std::to_string(domain_id));
    return "{\"ok\":true,\"operation\":\"create_domain_participant\",\"participant_id\":" +
        std::to_string(record.id) + ",\"domain_id\":" + std::to_string(domain_id) +
        ",\"state\":\"enabled\"}";
}

// 删除已由 Coordinator 完成依赖检查的 Participant，并移除本地记录
std::string DomainParticipantManager::delete_participant_unchecked(int participant_id)
{
    ParticipantRecord* participant = find(participant_id);
    if (participant == 0)
        return "{\"ok\":false,\"error\":\"participant not found\"}";

    // Coordinator 已完成下游依赖检查和类型注销；这里只操作本模块资源
    const int delete_code = factory_ == 0
        ? DDS_RETCODE_BAD_PARAMETER
        : factory_->delete_participant(participant->participant);
    if (delete_code != DDS_RETCODE_OK)
        return "{\"ok\":false,\"error\":\"delete_domain_participant failed\",\"return_code\":" +
            std::to_string(delete_code) + "}";

    // 删除成功后移除本地记录
    const int domain_id = participant->domain_id;
    participants_.erase(participant_id);
    log("participant deleted, id=" + std::to_string(participant_id) + ", domain=" + std::to_string(domain_id));
    return "{\"ok\":true,\"operation\":\"delete_domain_participant\",\"participant_id\":" +
        std::to_string(participant_id) + ",\"domain_id\":" + std::to_string(domain_id) +
        ",\"state\":\"deleted\"}";
}
