// TypeAdapter 模块 type_adapter_manager.h/.cpp
/*
  职责：
  - 加载 DLL；
  - 校验 DLL 路径；
  - 调用 LoadLibraryW；
  - 查找 DLL 导出函数；
  - 检查固定 ABI 导出；
  - 获取类型名称；
  - 防止重复加载同类型 Adapter；
  - 注册类型到 Participant；
  - 卸载 Adapter；
  - 查询 Adapter 状态；
  - 调用 publish_json；
  - 调用 take_json；
  - 记录 Adapter 已注册的 Participant
*/
#include "type_adapter_manager.h"

#include <cwchar>
#include <vector>

#include "DomainParticipant.h"
#include "domain_participant_manager.h"
#include "idl_pipeline_core.h"
#include "service_utils.h"

using namespace DDS;

namespace
{
// 本文件的辅助函数放在匿名命名空间，避免形成对外可链接符号。
bool resolve_path(const std::string& input, std::wstring& full_path, std::string& error)
{
    // 先规范化为绝对路径，再做目录边界和扩展名检查。
    // 只允许 work 下由本项目构建的 DLL，避免模型加载任意系统库。
    const std::wstring input_wide = ServiceUtils::utf8_to_wide(input);
    if (input_wide.empty()) { error = "dll_path must be valid UTF-8"; return false; }
    const DWORD size = GetFullPathNameW(input_wide.c_str(), 0, NULL, NULL);
    if (size == 0) { error = "GetFullPathNameW failed"; return false; }
    std::vector<wchar_t> buffer(static_cast<std::size_t>(size));
    const DWORD length = GetFullPathNameW(input_wide.c_str(), size, buffer.data(), NULL);
    if (length == 0 || length >= size) { error = "GetFullPathNameW failed"; return false; }
    full_path.assign(buffer.data(), length);
    const std::string work_root = IdlPipeline::service_root() + "\\work";
    std::wstring root = ServiceUtils::utf8_to_wide(work_root);
    if (root.empty()) { error = "project work directory is unavailable"; return false; }
    if (root.back() != L'\\') root.push_back(L'\\');
    if (full_path.size() <= root.size() || _wcsnicmp(full_path.c_str(), root.c_str(), root.size()) != 0)
    { error = "dll_path must be inside project work directory: " + work_root; return false; }
    if (full_path.size() < 4 || _wcsicmp(full_path.c_str() + full_path.size() - 4, L".dll") != 0)
    { error = "dll_path must reference a .dll file"; return false; }
    const DWORD attributes = GetFileAttributesW(full_path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
    { error = "DLL file does not exist"; return false; }
    return true;
}

template <typename FunctionType>
bool resolve_export(HMODULE module, const char* name, FunctionType& function, std::string& error)
{
    // 模板保留每个导出函数的准确指针类型，集中处理缺少导出的错误。
    function = reinterpret_cast<FunctionType>(GetProcAddress(module, name));
    if (function == NULL) { error = std::string("missing DLL export: ") + name; return false; }
    return true;
}
}

TypeAdapterManager::TypeAdapterManager(
    LogCallback logger, DomainParticipantManager& participants)
    : logger_(logger), participants_(participants) {}

LoadedAdapter* TypeAdapterManager::find(const std::string& type_name)
{
    // 返回 Map 内对象地址；卸载该类型后此指针失效。
    std::map<std::string, LoadedAdapter>::iterator it = adapters_.find(type_name);
    return it == adapters_.end() ? NULL : &it->second;
}

const LoadedAdapter* TypeAdapterManager::find(const std::string& type_name) const
{
    std::map<std::string, LoadedAdapter>::const_iterator it = adapters_.find(type_name);
    return it == adapters_.end() ? NULL : &it->second;
}

bool TypeAdapterManager::empty() const { return adapters_.empty(); }
// 返回当前已经加载到进程中的 TypeAdapter DLL 数量。
std::size_t TypeAdapterManager::size() const { return adapters_.size(); }
// 汇总所有类型与 Participant 之间已经建立的注册关系数量。
std::size_t TypeAdapterManager::registration_count() const
{
    std::size_t count = 0;
    for (const auto& item : adapters_)
        count += item.second.registered_participants.size();
    return count;
}

std::string TypeAdapterManager::first_type_name() const
{
    return adapters_.empty() ? std::string() : adapters_.begin()->first;
}

const char* TypeAdapterManager::dds_type_name(const std::string& type_name) const
{
    // 当前生成器让 DLL 的 type_name 同时作为 DDS register/create_topic 类型名。
    const LoadedAdapter* adapter = find(type_name);
    return adapter == NULL || adapter->api.type_name == NULL ? NULL : adapter->api.type_name();
}

bool TypeAdapterManager::is_registered(const std::string& type_name, int participant_id) const
{
    const LoadedAdapter* adapter = find(type_name);
    return adapter != NULL && adapter->registered_participants.count(participant_id) != 0;
}

std::vector<std::string> TypeAdapterManager::registered_types(int participant_id) const
{
    // 注册关系保存在 Adapter 一侧，仅表示 register_type 已成功执行。
    std::vector<std::string> result;
    for (std::map<std::string, LoadedAdapter>::const_iterator it = adapters_.begin(); it != adapters_.end(); ++it)
        if (it->second.registered_participants.count(participant_id) != 0)
            result.push_back(it->first);
    return result;
}

std::string TypeAdapterManager::load(const std::string& dll_path)
{
    // DLL 只在此处建立 ABI 函数表；后续发布/接收通过 type_name 查表，
    // Manager 不需要知道生成结构体的 C++ 类型，也不复制 DLL 内部对象。
    // 1. 路径校验在 LoadLibrary 前完成，失败不会改变 adapters_。
    std::wstring full_path;
    std::string error;
    if (!resolve_path(dll_path, full_path, error))
        return "{\"ok\":false,\"error\":\"" + ServiceUtils::escape_json(error) + "\"}";
    // 2. 加载模块会执行 Windows DLL 初始化；后续任一校验失败都立即 FreeLibrary。
    HMODULE module = LoadLibraryW(full_path.c_str());
    if (module == NULL)
        return "{\"ok\":false,\"error\":\"LoadLibraryW failed\",\"win32_error\":" +
               std::to_string(GetLastError()) + "}";
    // 3. 解析固定 ABI。缺少任意必需函数都视为不可用 Adapter。
    AdapterApi api;
    const bool valid =
        resolve_export(module, "zrdds_adapter_type_name", api.type_name, error) &&
        resolve_export(module, "zrdds_adapter_register_type", api.register_type, error) &&
        resolve_export(module, "zrdds_adapter_unregister_type", api.unregister_type, error) &&
        resolve_export(module, "zrdds_adapter_publish_json", api.publish_json, error) &&
        resolve_export(module, "zrdds_adapter_take_json", api.take_json, error) &&
        resolve_export(module, "zrdds_adapter_last_error", api.last_error, error);
    if (!valid) { FreeLibrary(module); return "{\"ok\":false,\"error\":\"" + ServiceUtils::escape_json(error) + "\"}"; }
    // schema 是当前 Adapter ABI 的必需导出，用于生成 JSON 样本和前端字段模板。
    api.schema = reinterpret_cast<AdapterTextFn>(GetProcAddress(module, "zrdds_adapter_schema"));
    if (api.schema == NULL)
    {
        FreeLibrary(module);
        return "{\"ok\":false,\"error\":\"adapter is missing required schema export\"}";
    }
    // 4. 类型名是 Adapter 与 Topic、Writer、Reader 建立关联的唯一元数据。
    if (api.type_name() == NULL || *api.type_name() == '\0')
    { FreeLibrary(module); return "{\"ok\":false,\"error\":\"invalid adapter type name\"}"; }
    const std::string type_name = api.type_name();
    if (find(type_name) != NULL)
    { FreeLibrary(module); return "{\"ok\":false,\"error\":\"an adapter for this type is already loaded\"}"; }
    // 5. 所有检查通过后才登记模块句柄，之后由 unload 负责释放。
    LoadedAdapter adapter;
    adapter.module = module;
    adapter.api = api;
    adapter.path = full_path;
    adapter.type_name = type_name;
    adapters_[type_name] = adapter;
    log("adapter loaded, type=" + type_name);
    return "{\"ok\":true,\"operation\":\"load_adapter\",\"type_name\":\"" +
           ServiceUtils::escape_json(type_name) + "\",\"dll_path\":\"" + ServiceUtils::escape_json(ServiceUtils::wide_to_utf8(full_path)) + "\"}";
}

std::string TypeAdapterManager::status() const
{
    // 状态只报告本进程已加载的 Adapter，不扫描 work 目录中的未加载 DLL。
    std::string result = "{\"ok\":true,\"operation\":\"adapter_status\",\"loaded\":" +
        std::string(adapters_.empty() ? "false" : "true") + ",\"adapters\":[";
    bool first = true;
    for (std::map<std::string, LoadedAdapter>::const_iterator it = adapters_.begin(); it != adapters_.end(); ++it)
    {
        if (!first) result += ",";
        first = false;
        result += "{\"type_name\":\"" + ServiceUtils::escape_json(it->second.type_name) +
            "\",\"dll_path\":\"" + ServiceUtils::escape_json(ServiceUtils::wide_to_utf8(it->second.path)) +
            "\",\"registered_participant_count\":" +
            std::to_string(it->second.registered_participants.size());
        const char* metadata = it->second.api.schema();
        if (metadata != NULL && *metadata != '\0') result += ",\"schema\":" + std::string(metadata);
        result += "}";
    }
    return result + "]}";
}

std::string TypeAdapterManager::schema(const std::string& requested_type) const
{
    std::string type_name = requested_type;
    if (type_name.empty() && adapters_.size() == 1) type_name = first_type_name();
    if (type_name.empty())
        return "{\"ok\":false,\"operation\":\"adapter_schema\",\"error\":\"type_name is required when multiple adapters are loaded\"}";
    const LoadedAdapter* adapter = find(type_name);
    if (adapter == NULL)
        return "{\"ok\":false,\"operation\":\"adapter_schema\",\"error\":\"adapter is not loaded\"}";
    const char* metadata = adapter->api.schema();
    if (metadata == NULL || *metadata == '\0')
        return "{\"ok\":false,\"operation\":\"adapter_schema\",\"type_name\":\"" +
            ServiceUtils::escape_json(type_name) + "\",\"error\":\"adapter schema is empty\"}";
    return "{\"ok\":true,\"operation\":\"adapter_schema\",\"schema\":" + std::string(metadata) + "}";
}

std::string TypeAdapterManager::adapter_error(
    const LoadedAdapter& adapter, const std::string& operation, int code) const
{
    // DLL 用整数返回码表示失败，并通过线程内 last_error 提供类型转换细节。
    std::string result = "{\"ok\":false,\"operation\":\"" + operation +
        "\",\"return_code\":" + std::to_string(code);
    if (adapter.api.last_error != NULL)
    {
        const char* detail = adapter.api.last_error();
        if (detail != NULL && *detail != '\0') result += ",\"detail\":\"" + ServiceUtils::escape_json(detail) + "\"";
    }
    return result + "}";
}

std::string TypeAdapterManager::register_type(
    const std::string& type_name, int participant_id, DomainParticipant* participant)
{
    // 重复注册同一 type/participant 被视为幂等成功，不重复调用 ZRDDS TypeSupport。
    LoadedAdapter* adapter = find(type_name);
    if (adapter == NULL) return "{\"ok\":false,\"error\":\"adapter is not loaded\"}";
    if (participant == NULL) return "{\"ok\":false,\"error\":\"participant not found\"}";
    if (is_registered(type_name, participant_id))
        return "{\"ok\":true,\"operation\":\"register_type\",\"type_name\":\"" +
            ServiceUtils::escape_json(type_name) + "\",\"participant_id\":" + std::to_string(participant_id) + "}";
    // registered_name=NULL 表示使用生成 TypeSupport 自身的标准类型名。
    const int code = adapter->api.register_type(participant, NULL);
    if (code != 0) return adapter_error(*adapter, "register_type", code);
    adapter->registered_participants.insert(participant_id);
    log("registered type=" + type_name + ", participant=" + std::to_string(participant_id));
    return "{\"ok\":true,\"operation\":\"register_type\",\"type_name\":\"" +
        ServiceUtils::escape_json(type_name) + "\",\"participant_id\":" + std::to_string(participant_id) + "}";
}

int TypeAdapterManager::unregister_types(
    int participant_id, DomainParticipant* participant, std::string& failed_type)
{
    // Participant 删除前遍历所有 Adapter；只处理记录中与它有关的类型。
    for (std::map<std::string, LoadedAdapter>::iterator it = adapters_.begin(); it != adapters_.end(); ++it)
    {
        if (it->second.registered_participants.count(participant_id) == 0) continue;
        const int code = it->second.api.unregister_type(participant, NULL);
        if (code != 0) { failed_type = it->first; return code; }
        it->second.registered_participants.erase(participant_id);
    }
    return 0;
}

std::string TypeAdapterManager::unload(
    const std::string& requested_type, const std::set<std::string>& active_topic_types)
{
    // 只有一个 Adapter 时允许省略 type_name；多个时必须明确指定，避免误卸载。
    if (adapters_.empty()) return "{\"ok\":false,\"error\":\"no adapter is loaded\"}";
    std::string type_name = requested_type;
    if (type_name.empty() && adapters_.size() == 1) type_name = first_type_name();
    LoadedAdapter* adapter = find(type_name);
    if (adapter == NULL) return "{\"ok\":false,\"error\":\"adapter type is not loaded\"}";
    // Topic -> Writer/Reader 都可能继续调用 DLL，故有 Topic 引用时绝不能 FreeLibrary。
    if (active_topic_types.count(type_name) != 0)
        return "{\"ok\":false,\"error\":\"adapter is still used by a Topic\",\"hint\":\"delete endpoints and topic first\"}";
    // 没有 Topic 后，仍需从存活 Participant 注销类型，再释放 DLL 代码和静态数据。
    // 每注销成功一个 Participant 就立即删除对应记录。这样即使后续注销失败，
    // Manager 中留下的状态仍与 DDS 一致，调用者重试时不会重复注销成功项。
    std::set<int>::iterator participant_it = adapter->registered_participants.begin();
    while (participant_it != adapter->registered_participants.end())
    {
        const int participant_id = *participant_it;
        const ParticipantRecord* record = participants_.find(participant_id);
        DomainParticipant* participant = record == NULL ? NULL : record->participant;
        if (participant != NULL)
        {
            const int code = adapter->api.unregister_type(participant, NULL);
            if (code != 0) return adapter_error(*adapter, "unregister_type", code);
        }
        participant_it = adapter->registered_participants.erase(participant_it);
    }
    if (adapter->module != NULL && !FreeLibrary(adapter->module))
        return "{\"ok\":false,\"error\":\"FreeLibrary failed\",\"win32_error\":" +
               std::to_string(GetLastError()) + "}";
    adapters_.erase(type_name);
    log("adapter unloaded, type=" + type_name);
    return "{\"ok\":true,\"operation\":\"unload_adapter\",\"type_name\":\"" +
           ServiceUtils::escape_json(type_name) + "\"}";
}

int TypeAdapterManager::publish_json(
    const std::string& type_name, void* writer, const std::string& json, std::string& error_response)
{
    // writer 是 PublicationManager 保存的原生 DataWriter*，DLL 将其窄化为生成类型 Writer。
    LoadedAdapter* adapter = find(type_name);
    if (adapter == NULL) { error_response = "{\"ok\":false,\"error\":\"writer adapter is not loaded\"}"; return -1; }
    const int code = adapter->api.publish_json(writer, json.c_str());
    if (code != 0) error_response = adapter_error(*adapter, "publish_json", code);
    return code;
}

int TypeAdapterManager::take_json(
    const std::string& type_name, void* reader, char* buffer, std::size_t buffer_size,
    std::string& error_response)
{
    // reader 是原生 DataReader*；buffer 由 SubscriptionManager 分配并在返回期间保持有效。
    LoadedAdapter* adapter = find(type_name);
    if (adapter == NULL) { error_response = "{\"ok\":false,\"error\":\"reader adapter is not loaded\"}"; return -1; }
    const int code = adapter->api.take_json(reader, buffer, buffer_size);
    if (code != 0) error_response = adapter_error(*adapter, "take_json", code);
    return code;
}

void TypeAdapterManager::log(const std::string& message) const
{
    if (logger_ != NULL) logger_(message);
}
