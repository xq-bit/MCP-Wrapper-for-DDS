// TypeAdapter 模块接口 type_adapter_manager.h
/*
  职责：
  - 定义 TypeAdapter DLL 的 C ABI 函数指针；
  - 保存 DLL 句柄、类型名称和注册关系；
  - 声明加载、卸载、注册和状态查询接口；
  - 声明 JSON 发布、接收的适配器转发接口。
*/
// TypeAdapter 模块 type_adapter_manager.h/.cpp
#pragma once

#include <cstddef>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <windows.h>

namespace DDS
{
class DomainParticipant;
}

class DomainParticipantManager;

// 每个生成的 TypeAdapter DLL 都必须导出下面这组稳定的 C ABI。
// DDSService 只依赖函数签名，不需要在编译期知道具体 IDL 结构体类型。
typedef const char* (*AdapterTextFn)();
typedef int (*AdapterRegisterTypeFn)(void*, const char*);
typedef int (*AdapterUnregisterTypeFn)(void*, const char*);
typedef int (*AdapterPublishJsonFn)(void*, const char*);
typedef int (*AdapterTakeJsonFn)(void*, char*, std::size_t);
typedef const char* (*AdapterLastErrorFn)();

struct AdapterApi
{
    // 每个字段对应一个 GetProcAddress 结果；所有入口均为当前固定 ABI 的必需函数。
    AdapterTextFn type_name = NULL;
    AdapterRegisterTypeFn register_type = NULL;
    AdapterUnregisterTypeFn unregister_type = NULL;
    AdapterPublishJsonFn publish_json = NULL;
    AdapterTakeJsonFn take_json = NULL;
    // Adapter 返回字段元数据 JSON，供样本模板、校验和界面展示使用。
    AdapterTextFn schema = NULL;
    AdapterLastErrorFn last_error = NULL;
};

struct LoadedAdapter
{
    // LoadLibrary 返回的模块句柄，由 TypeAdapterManager::unload 释放。
    HMODULE module = NULL;
    AdapterApi api;
    std::wstring path;
    std::string type_name;
    // 已执行 register_type 的本地 Participant ID；卸载前必须为空。
    std::set<int> registered_participants;
};

class TypeAdapterManager
{
public:
    // 日志由主程序注入；ParticipantManager 引用只用于卸载前注销类型。
    typedef void (*LogCallback)(const std::string& message);

    TypeAdapterManager(LogCallback logger, DomainParticipantManager& participants);

    // type_name 是 IDL 中 struct 的名称，也是 adapters_ 的唯一键。
    // 按类型名查找适配器；返回指针不转移 DLL 所有权。
    LoadedAdapter* find(const std::string& type_name);
    // const 查找版本，仅用于只读查询。
    const LoadedAdapter* find(const std::string& type_name) const;
    // 判断当前是否没有加载适配器。
    bool empty() const;
    // 返回已加载类型数量和全部 Participant 注册关系数量。
    std::size_t size() const;
    std::size_t registration_count() const;
    // 返回一个已加载类型名；没有适配器时返回空字符串。
    std::string first_type_name() const;
    // 返回生成 TypeSupport 在 DDS 中登记的原生类型名；返回指针由 DLL 管理。
    // 获取 DLL 提供的原生 DDS 类型名；返回指针由 DLL 管理，不得释放。
    const char* dds_type_name(const std::string& type_name) const;
    // 判断类型是否已注册到指定本地 Participant。
    bool is_registered(const std::string& type_name, int participant_id) const;
    // 获取 Participant 已注册类型的快照。
    std::vector<std::string> registered_types(int participant_id) const;

    // 加载 DLL、解析固定 ABI 和类型名，然后纳入本地注册表。
    std::string load(const std::string& dll_path);
    // 列出所有已加载 Adapter 及其 Participant 注册数量。
    // 返回所有适配器的状态、注册数量和可用元数据。
    std::string status() const;
    // 查询一个 Adapter 的字段元数据；省略类型名时仅允许当前只有一个 Adapter。
    std::string schema(const std::string& requested_type) const;
    // 调用 DLL register_type，并记录 type_name 与 participant_id 的注册关系。
    // 调用 DLL 注册函数，并记录本地 Participant 与类型的关联。
    std::string register_type(
        const std::string& type_name,
        int participant_id,
        DDS::DomainParticipant* participant);
    // Participant 删除前批量注销其全部 Adapter 类型；0 表示全部成功。
    // 注销 Participant 上的全部适配器类型；返回首个失败的类型名。
    int unregister_types(
        int participant_id,
        DDS::DomainParticipant* participant,
        std::string& failed_type);
    // 仍被 Participant 注册或被 Topic 引用时拒绝 FreeLibrary。
    // 校验依赖后注销并释放 DLL；仍被 Topic 使用时拒绝操作。
    std::string unload(
        const std::string& requested_type,
        const std::set<std::string>& active_topic_types);
    // 以下两项只做查找、错误包装与 ABI 转发；实际样本转换发生在 DLL 内。
    // 调用 DLL 将 JSON 转成强类型样本并写入 DataWriter。
    int publish_json(
        const std::string& type_name,
        void* writer,
        const std::string& json,
        std::string& error_response);
    // 调用 DLL 从 DataReader 取样并将结果写入调用方缓冲区。
    int take_json(
        const std::string& type_name,
        void* reader,
        char* buffer,
        std::size_t buffer_size,
        std::string& error_response);

private:
    std::string adapter_error(
        const LoadedAdapter& adapter,
        const std::string& operation,
        int code) const;
    void log(const std::string& message) const;

    LogCallback logger_;
    DomainParticipantManager& participants_;
    // Adapter 生命周期的唯一状态表，以 IDL struct 类型名为键。
    std::map<std::string, LoadedAdapter> adapters_;
};
