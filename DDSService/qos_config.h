// DDS QoS 配置模块 qos_config.h
/*
  职责：
  - 解析 MCP/DDSService 协议携带的结构化 QoS JSON；
  - 将第一期支持的策略写入 ZRDDS 原生 QoS 结构；
  - 统一校验枚举、Duration、History 和 ResourceLimits 的组合约束；
  - 把原生 QoS 序列化为稳定 JSON，供创建结果和查询接口返回；
  - 不保存实体状态，也不调用 create/delete 等生命周期接口。
*/
#pragma once

#include <string>

#include "DataReaderQos.h"
#include "DataWriterQos.h"
#include "PublisherQos.h"
#include "QosPolicyId_t.h"
#include "SubscriberQos.h"
#include "TopicQos.h"

namespace QosConfig
{
// 空字符串和空对象都表示“不覆盖 ZRDDS 默认 QoS”。
bool apply_topic(const std::string& json, DDS_TopicQos& qos, std::string& error);
bool apply_publisher(const std::string& json, DDS_PublisherQos& qos, std::string& error);
bool apply_subscriber(const std::string& json, DDS_SubscriberQos& qos, std::string& error);
bool apply_writer(const std::string& json, DDS_DataWriterQos& qos, std::string& error);
bool apply_reader(const std::string& json, DDS_DataReaderQos& qos, std::string& error);

// 返回值是完整 JSON 对象，可直接作为响应中的 qos 字段。
std::string topic_to_json(const DDS_TopicQos& qos);
std::string publisher_to_json(const DDS_PublisherQos& qos);
std::string subscriber_to_json(const DDS_SubscriberQos& qos);
std::string writer_to_json(const DDS_DataWriterQos& qos);
std::string reader_to_json(const DDS_DataReaderQos& qos);
// 将不兼容状态中的原生策略编号转换为稳定名称；未知值仍返回 UNKNOWN。
std::string policy_name(DDS_QosPolicyId_t policy_id);
} // namespace QosConfig
