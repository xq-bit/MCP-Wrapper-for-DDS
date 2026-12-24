// IDL Adapter 结构模型 idl_adapter_schema.h
/*
  职责：
  - 将 ZRDDS IDL 文本解析为 Adapter 生成器使用的结构化模型；
  - 描述标量、string、sequence、数组、enum、struct 和 typedef；
  - 选择 IDL 中最后一个未标记 @Nested 的 struct 作为本次 TypeAdapter 的顶层类型；
  - 对当前 Adapter 无法安全映射的 IDL 语义返回明确错误。
*/
#pragma once

#include <cstddef>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace IdlAdapter
{

enum class TypeKind
{
    Boolean,
    Octet,
    Char,
    Short,
    UShort,
    Long,
    ULong,
    LongLong,
    ULongLong,
    Float,
    Double,
    String,
    Named,
    Sequence
};

struct TypeSpec
{
    TypeKind kind = TypeKind::Long;
    // Named 保存 enum/struct/typedef 名称；其他类型为空。
    std::string name;
    // string/sequence 上界。0 表示 IDL 未显式声明，使用 zrddsgen 默认值 255。
    std::size_t bound = 0;
    std::shared_ptr<TypeSpec> element;
};

struct FieldSpec
{
    TypeSpec type;
    std::string name;
    // 按 IDL 书写顺序保存多维数组的每一维。空表示非数组。
    std::vector<std::size_t> dimensions;
};

struct EnumValueSpec
{
    std::string name;
    long long value = 0;
};

struct EnumSpec
{
    std::string name;
    std::vector<EnumValueSpec> values;
};

struct StructSpec
{
    std::string name;
    std::string base_name;
    std::vector<FieldSpec> fields;
    // @Nested 类型只有嵌套表示，不生成可独立注册的 TypeSupport。
    bool nested = false;
};

struct AliasSpec
{
    TypeSpec type;
    std::vector<std::size_t> dimensions;
};

struct Schema
{
    std::string target_type;
    std::vector<EnumSpec> enums;
    std::vector<StructSpec> structs;
    std::map<std::string, AliasSpec> aliases;
};

// 解析 IDL 并填充 Schema；失败时写入可直接返回 MCP 的 error/hint。
bool parse_schema(
    const std::string& idl,
    Schema& schema,
    std::string& error,
    std::string& hint);

// 按名称查找枚举定义；找不到时返回 NULL。
const EnumSpec* find_enum(const Schema& schema, const std::string& name);
// 按名称查找结构体定义；找不到时返回 NULL。
const StructSpec* find_struct(const Schema& schema, const std::string& name);

} // namespace IdlAdapter
