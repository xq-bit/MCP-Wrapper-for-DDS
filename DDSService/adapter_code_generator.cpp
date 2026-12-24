// TypeAdapter 代码生成 adapter_code_generator.cpp
/*
  职责：
  - 输出 Adapter DLL 的通用 JSON DOM/解析器；
  - 按 IDL 类型生成标量、枚举、嵌套结构、数组和 sequence 转换语句；
  - 生成 register/unregister/publish/take 稳定 C ABI 实现。
*/
#include "adapter_code_generator.h"

#include <iomanip>
#include <set>
#include <sstream>

namespace IdlAdapter
{
namespace
{

const std::size_t DEFAULT_BOUND = 255;

struct ResolvedField
{
    // typedef 可能同时引入基础类型和数组维度，生成字段代码前将两者展开到一起。
    TypeSpec type;
    std::vector<std::size_t> dimensions;
};

ResolvedField resolve_field(const Schema& schema, const FieldSpec& field)
{
    // 展开数组 typedef，但保留最终命名的 enum/struct，便于调用对应转换函数。
    ResolvedField result;
    result.type = field.type;
    result.dimensions = field.dimensions;
    std::set<std::string> visited;
    while (result.type.kind == TypeKind::Named)
    {
        std::map<std::string, AliasSpec>::const_iterator alias = schema.aliases.find(result.type.name);
        if (alias == schema.aliases.end() || !visited.insert(result.type.name).second) break;
        result.dimensions.insert(result.dimensions.end(), alias->second.dimensions.begin(), alias->second.dimensions.end());
        result.type = alias->second.type;
    }
    return result;
}

TypeSpec resolve_type(const Schema& schema, TypeSpec type)
{
    // 只展开不带数组维度的 typedef；sequence 元素也按相同规则递归处理。
    std::set<std::string> visited;
    while (type.kind == TypeKind::Named)
    {
        std::map<std::string, AliasSpec>::const_iterator alias = schema.aliases.find(type.name);
        if (alias == schema.aliases.end() || !alias->second.dimensions.empty() || !visited.insert(type.name).second) break;
        type = alias->second.type;
    }
    if (type.kind == TypeKind::Sequence && type.element.get() != NULL)
        type.element.reset(new TypeSpec(resolve_type(schema, *type.element)));
    return type;
}

std::string safe_name(const std::string& value)
{
    // IDL 标识符已由 Parser 校验，可直接组成生成函数名。
    return value;
}

std::string indent(int level)
{
    // 所有生成片段使用四空格缩进，保证 adapter_entry.cpp 可直接阅读和调试。
    return std::string(static_cast<std::size_t>(level) * 4, ' ');
}

void emit_read_value(
    std::ostringstream& out,
    const Schema& schema,
    const TypeSpec& original_type,
    const std::vector<std::size_t>& dimensions,
    std::size_t dimension_index,
    const std::string& target,
    const std::string& json_value,
    const std::string& field_path,
    int level,
    int& unique_id);

void emit_write_value(
    std::ostringstream& out,
    const Schema& schema,
    const TypeSpec& original_type,
    const std::vector<std::size_t>& dimensions,
    std::size_t dimension_index,
    const std::string& source,
    const std::string& output,
    int level,
    int& unique_id);

void emit_scalar_read(
    std::ostringstream& out,
    const Schema& schema,
    const TypeSpec& original_type,
    const std::string& target,
    const std::string& json_value,
    const std::string& field_path,
    int level,
    int& unique_id)
{
    // 为一个非数组值生成“JSON -> zrddsgen C++ 成员”的严格校验代码。
    // 数值范围由生成文件中的 json_signed/json_unsigned 模板在运行时检查。
    const TypeSpec type = resolve_type(schema, original_type);
    const std::string pad = indent(level);
    const std::string failure = " { g_adapter_error = \"missing or invalid field: " + field_path + "\"; return false; }\n";
    switch (type.kind)
    {
    case TypeKind::Boolean:
        out << pad << "if (!json_boolean(" << json_value << ", " << target << "))" << failure;
        break;
    case TypeKind::Octet:
    case TypeKind::UShort:
    case TypeKind::ULong:
    case TypeKind::ULongLong:
        out << pad << "if (!json_unsigned(" << json_value << ", " << target << "))" << failure;
        break;
    case TypeKind::Char:
        out << pad << "if (!json_char(" << json_value << ", " << target << "))" << failure;
        break;
    case TypeKind::Short:
    case TypeKind::Long:
    case TypeKind::LongLong:
        out << pad << "if (!json_signed(" << json_value << ", " << target << "))" << failure;
        break;
    case TypeKind::Float:
    case TypeKind::Double:
        out << pad << "if (!json_floating(" << json_value << ", " << target << "))" << failure;
        break;
    case TypeKind::String:
    {
        const std::size_t bound = type.bound == 0 ? DEFAULT_BOUND : type.bound;
        out << pad << "if (!json_string_copy(" << json_value << ", " << target << ", " << bound << "))" << failure;
        break;
    }
    case TypeKind::Named:
        if (find_enum(schema, type.name) != NULL)
            out << pad << "if (!" << safe_name(type.name) << "FromJson(" << json_value << ", " << target << "))" << failure;
        else
            out << pad << "if (!" << safe_name(type.name) << "FromJson(" << json_value << ", &(" << target << ")))" << failure;
        break;
    case TypeKind::Sequence:
    {
        const int id = unique_id++;
        const std::size_t bound = type.bound == 0 ? DEFAULT_BOUND : type.bound;
        const std::string index = "seq_i" + std::to_string(id);
        out << pad << "if (" << json_value << ".kind != JsonValue::Array || " << json_value << ".array_value.size() > " << bound
            << ") { g_adapter_error = \"invalid or oversized sequence: " << field_path << "\"; return false; }\n";
        out << pad << "if (!" << target << ".ensure_length(static_cast<DDS_ULong>(" << json_value
            << ".array_value.size()), static_cast<DDS_ULong>(" << json_value
            << ".array_value.size()))) { g_adapter_error = \"sequence allocation failed: " << field_path << "\"; return false; }\n";
        out << pad << "for (std::size_t " << index << " = 0; " << index << " < " << json_value << ".array_value.size(); ++" << index << ")\n";
        out << pad << "{\n";
        TypeSpec element = type.element.get() == NULL ? TypeSpec() : *type.element;
        element = resolve_type(schema, element);
        const std::string element_value = json_value + ".array_value[" + index + "]";
        if (element.kind == TypeKind::String)
        {
            const int text_id = unique_id++;
            const std::size_t string_bound = element.bound == 0 ? DEFAULT_BOUND : element.bound;
            const std::string text = "seq_text" + std::to_string(text_id);
            out << indent(level + 1) << "std::string " << text << ";\n";
            out << indent(level + 1) << "if (!json_string(" << element_value << ", " << text << ") || " << text << ".size() > "
                << string_bound << ") { g_adapter_error = \"invalid sequence string: " << field_path << "\"; return false; }\n";
            out << indent(level + 1) << "const DDS_Char* seq_string = " << text << ".c_str();\n";
            out << indent(level + 1) << "if (!" << target << ".set_at(static_cast<DDS_ULong>(" << index
                << "), seq_string)) { g_adapter_error = \"sequence string assignment failed: " << field_path << "\"; return false; }\n";
        }
        else
        {
            emit_read_value(out, schema, element, std::vector<std::size_t>(), 0,
                            target + "[static_cast<DDS_ULong>(" + index + ")]", element_value,
                            field_path + "[]", level + 1, unique_id);
        }
        out << pad << "}\n";
        break;
    }
    }
}

void emit_read_value(
    std::ostringstream& out,
    const Schema& schema,
    const TypeSpec& type,
    const std::vector<std::size_t>& dimensions,
    std::size_t dimension_index,
    const std::string& target,
    const std::string& json_value,
    const std::string& field_path,
    int level,
    int& unique_id)
{
    // 数组通过递归逐维校验长度；到达最后一维后再生成标量或 sequence 代码。
    if (dimension_index >= dimensions.size())
    {
        emit_scalar_read(out, schema, type, target, json_value, field_path, level, unique_id);
        return;
    }
    const int id = unique_id++;
    const std::string index = "arr_i" + std::to_string(id);
    const std::string pad = indent(level);
    out << pad << "if (" << json_value << ".kind != JsonValue::Array || " << json_value
        << ".array_value.size() != " << dimensions[dimension_index]
        << ") { g_adapter_error = \"invalid array dimensions: " << field_path << "\"; return false; }\n";
    out << pad << "for (std::size_t " << index << " = 0; " << index << " < " << dimensions[dimension_index]
        << "; ++" << index << ")\n";
    out << pad << "{\n";
    emit_read_value(out, schema, type, dimensions, dimension_index + 1,
                    target + "[" + index + "]", json_value + ".array_value[" + index + "]",
                    field_path + "[]", level + 1, unique_id);
    out << pad << "}\n";
}

void emit_scalar_write(
    std::ostringstream& out,
    const Schema& schema,
    const TypeSpec& original_type,
    const std::string& source,
    const std::string& output,
    int level,
    int& unique_id)
{
    // 生成“zrddsgen C++ 成员 -> JSON”代码，所有字符串统一经过 JSON 转义。
    (void)unique_id;
    const TypeSpec type = resolve_type(schema, original_type);
    const std::string pad = indent(level);
    switch (type.kind)
    {
    case TypeKind::Boolean:
        out << pad << output << " += (" << source << " ? \"true\" : \"false\");\n";
        break;
    case TypeKind::Char:
        out << pad << "append_json_string(" << output << ", std::string(1, static_cast<char>(" << source << ")));\n";
        break;
    case TypeKind::Octet:
    case TypeKind::UShort:
    case TypeKind::ULong:
    case TypeKind::ULongLong:
        out << pad << output << " += std::to_string(static_cast<unsigned long long>(" << source << "));\n";
        break;
    case TypeKind::Short:
    case TypeKind::Long:
    case TypeKind::LongLong:
        out << pad << output << " += std::to_string(static_cast<long long>(" << source << "));\n";
        break;
    case TypeKind::Float:
    case TypeKind::Double:
        out << pad << "append_json_floating(" << output << ", " << source << ");\n";
        break;
    case TypeKind::String:
        out << pad << "append_json_string(" << output << ", " << source << " == NULL ? std::string() : std::string(" << source << "));\n";
        break;
    case TypeKind::Named:
        if (find_enum(schema, type.name) != NULL)
            out << pad << safe_name(type.name) << "ToJson(" << source << ", " << output << ");\n";
        else
            out << pad << safe_name(type.name) << "ToJson(" << source << ", " << output << ");\n";
        break;
    case TypeKind::Sequence:
    {
        const int id = unique_id++;
        const std::string index = "seq_i" + std::to_string(id);
        out << pad << output << " += \"[\";\n";
        out << pad << "for (DDS_ULong " << index << " = 0; " << index << " < " << source << ".length(); ++" << index << ")\n";
        out << pad << "{\n";
        out << indent(level + 1) << "if (" << index << " != 0) " << output << " += \",\";\n";
        TypeSpec element = type.element.get() == NULL ? TypeSpec() : *type.element;
        emit_write_value(out, schema, element, std::vector<std::size_t>(), 0,
                         source + "[" + index + "]", output, level + 1, unique_id);
        out << pad << "}\n";
        out << pad << output << " += \"]\";\n";
        break;
    }
    }
}

void emit_write_value(
    std::ostringstream& out,
    const Schema& schema,
    const TypeSpec& type,
    const std::vector<std::size_t>& dimensions,
    std::size_t dimension_index,
    const std::string& source,
    const std::string& output,
    int level,
    int& unique_id)
{
    // 与 emit_read_value 对称，递归展开固定数组并保持 IDL 声明的维度顺序。
    if (dimension_index >= dimensions.size())
    {
        emit_scalar_write(out, schema, type, source, output, level, unique_id);
        return;
    }
    const int id = unique_id++;
    const std::string index = "arr_i" + std::to_string(id);
    const std::string pad = indent(level);
    out << pad << output << " += \"[\";\n";
    out << pad << "for (std::size_t " << index << " = 0; " << index << " < " << dimensions[dimension_index]
        << "; ++" << index << ")\n";
    out << pad << "{\n";
    out << indent(level + 1) << "if (" << index << " != 0) " << output << " += \",\";\n";
    emit_write_value(out, schema, type, dimensions, dimension_index + 1,
                     source + "[" + index + "]", output, level + 1, unique_id);
    out << pad << "}\n";
    out << pad << output << " += \"]\";\n";
}

std::vector<FieldSpec> fields_with_bases(const Schema& schema, const StructSpec& structure)
{
    std::vector<FieldSpec> result;
    std::set<std::string> visited;
    const StructSpec* current = &structure;
    std::vector<const StructSpec*> chain;
    while (current != NULL && visited.insert(current->name).second)
    {
        chain.push_back(current);
        current = current->base_name.empty() ? NULL : find_struct(schema, current->base_name);
    }
    for (std::vector<const StructSpec*>::reverse_iterator it = chain.rbegin(); it != chain.rend(); ++it)
        result.insert(result.end(), (*it)->fields.begin(), (*it)->fields.end());
    return result;
}

std::string schema_json_quote(const std::string& value)
{
    std::ostringstream out;
    out << '"';
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        switch (ch)
        {
        case '"': out << "\\\""; break;
        case '\\': out << "\\\\"; break;
        case '\b': out << "\\b"; break;
        case '\f': out << "\\f"; break;
        case '\n': out << "\\n"; break;
        case '\r': out << "\\r"; break;
        case '\t': out << "\\t"; break;
        default:
            if (ch < 0x20) out << "\\u00" << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(ch) << std::dec;
            else out << static_cast<char>(ch);
            break;
        }
    }
    out << '"';
    return out.str();
}

const char* schema_kind_name(TypeKind kind)
{
    switch (kind)
    {
    case TypeKind::Boolean: return "boolean";
    case TypeKind::Octet: return "octet";
    case TypeKind::Char: return "char";
    case TypeKind::Short: return "short";
    case TypeKind::UShort: return "unsigned short";
    case TypeKind::Long: return "long";
    case TypeKind::ULong: return "unsigned long";
    case TypeKind::LongLong: return "long long";
    case TypeKind::ULongLong: return "unsigned long long";
    case TypeKind::Float: return "float";
    case TypeKind::Double: return "double";
    case TypeKind::String: return "string";
    case TypeKind::Sequence: return "sequence";
    case TypeKind::Named: return "named";
    }
    return "unknown";
}

std::string schema_field_json(const Schema& schema, const FieldSpec& field);

std::string schema_type_json(const Schema& schema, const TypeSpec& original)
{
    const TypeSpec type = resolve_type(schema, original);
    std::ostringstream out;
    out << "{\"kind\":" << schema_json_quote(schema_kind_name(type.kind));
    if (!type.name.empty()) out << ",\"type\":" << schema_json_quote(type.name);
    else out << ",\"type\":" << schema_json_quote(schema_kind_name(type.kind));
    if (type.kind == TypeKind::String && type.bound != 0)
        out << ",\"bound\":" << type.bound;
    if (type.kind == TypeKind::Sequence)
    {
        if (type.bound != 0) out << ",\"bound\":" << type.bound;
        if (type.element.get() != NULL) out << ",\"element\":" << schema_type_json(schema, *type.element);
    }
    if (type.kind == TypeKind::Named)
    {
        const EnumSpec* enumeration = find_enum(schema, type.name);
        if (enumeration != NULL)
        {
            out << ",\"kind\":\"enum\",\"values\":[";
            for (std::size_t i = 0; i < enumeration->values.size(); ++i)
            {
                if (i != 0) out << ',';
                out << schema_json_quote(enumeration->values[i].name);
            }
            out << ']';
        }
        else
        {
            const StructSpec* structure = find_struct(schema, type.name);
            if (structure != NULL)
            {
                out << ",\"kind\":\"struct\",\"fields\":[";
                const std::vector<FieldSpec> fields = fields_with_bases(schema, *structure);
                for (std::size_t i = 0; i < fields.size(); ++i)
                {
                    if (i != 0) out << ',';
                    out << schema_field_json(schema, fields[i]);
                }
                out << ']';
            }
        }
    }
    out << '}';
    return out.str();
}

std::string schema_field_json(const Schema& schema, const FieldSpec& field)
{
    const ResolvedField resolved = resolve_field(schema, field);
    std::ostringstream out;
    out << "{\"name\":" << schema_json_quote(field.name);
    if (resolved.dimensions.empty())
        out << ",\"schema\":" << schema_type_json(schema, resolved.type);
    else
    {
        out << ",\"schema\":{\"kind\":\"array\",\"type\":\"array\",\"dimensions\":[";
        for (std::size_t i = 0; i < resolved.dimensions.size(); ++i)
        {
            if (i != 0) out << ',';
            out << resolved.dimensions[i];
        }
        out << "],\"element\":" << schema_type_json(schema, resolved.type) << '}';
    }
    out << '}';
    return out.str();
}

const char* json_runtime_source()
{
    // 这段原始字符串会原样写入每个 adapter_entry.cpp。它是无第三方依赖的
    // 最小 JSON DOM/解析器，只服务于已生成的强类型字段转换函数。
    return R"ADAPTER(
struct JsonValue
{
    enum Kind { Null, Boolean, Number, String, Array, Object } kind = Null;
    bool boolean_value = false;
    std::string text_value;
    std::vector<JsonValue> array_value;
    std::map<std::string, JsonValue> object_value;
};

class JsonParser
{
public:
    explicit JsonParser(const char* text) : begin_(text), current_(text), error_(NULL) {}

    bool parse(JsonValue& value)
    {
        if (begin_ == NULL) { error_ = "JSON is null"; return false; }
        skip_space();
        if (!parse_value(value)) return false;
        skip_space();
        if (*current_ != '\0') { error_ = "unexpected trailing JSON content"; return false; }
        return true;
    }

    const char* error() const { return error_ == NULL ? "invalid JSON" : error_; }

private:
    void skip_space()
    {
        while (*current_ == ' ' || *current_ == '\t' || *current_ == '\r' || *current_ == '\n') ++current_;
    }

    bool parse_value(JsonValue& value)
    {
        skip_space();
        if (*current_ == '{') return parse_object(value);
        if (*current_ == '[') return parse_array(value);
        if (*current_ == '"') { value.kind = JsonValue::String; return parse_string(value.text_value); }
        if (match("true")) { value.kind = JsonValue::Boolean; value.boolean_value = true; return true; }
        if (match("false")) { value.kind = JsonValue::Boolean; value.boolean_value = false; return true; }
        if (match("null")) { value.kind = JsonValue::Null; return true; }
        return parse_number(value);
    }

    bool parse_object(JsonValue& value)
    {
        value.kind = JsonValue::Object;
        ++current_;
        skip_space();
        if (*current_ == '}') { ++current_; return true; }
        while (true)
        {
            std::string key;
            if (*current_ != '"' || !parse_string(key)) { error_ = "object key must be a string"; return false; }
            skip_space();
            if (*current_++ != ':') { error_ = "missing ':' after object key"; return false; }
            JsonValue member;
            if (!parse_value(member)) return false;
            if (!value.object_value.insert(std::make_pair(key, member)).second) { error_ = "duplicate object key"; return false; }
            skip_space();
            if (*current_ == '}') { ++current_; return true; }
            if (*current_++ != ',') { error_ = "missing ',' in object"; return false; }
            skip_space();
        }
    }

    bool parse_array(JsonValue& value)
    {
        value.kind = JsonValue::Array;
        ++current_;
        skip_space();
        if (*current_ == ']') { ++current_; return true; }
        while (true)
        {
            JsonValue element;
            if (!parse_value(element)) return false;
            value.array_value.push_back(element);
            skip_space();
            if (*current_ == ']') { ++current_; return true; }
            if (*current_++ != ',') { error_ = "missing ',' in array"; return false; }
            skip_space();
        }
    }

    static int hex_value(char ch)
    {
        if (ch >= '0' && ch <= '9') return ch - '0';
        if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
        return -1;
    }

    bool parse_hex4(unsigned int& value)
    {
        value = 0;
        for (int i = 0; i < 4; ++i)
        {
            if (*current_ == '\0') { error_ = "incomplete Unicode escape"; return false; }
            const int digit = hex_value(*current_++);
            if (digit < 0) { error_ = "invalid Unicode escape"; return false; }
            value = (value << 4) | static_cast<unsigned int>(digit);
        }
        return true;
    }

    static void append_utf8(std::string& result, unsigned int code_point)
    {
        if (code_point <= 0x7f)
            result += static_cast<char>(code_point);
        else if (code_point <= 0x7ff)
        {
            result += static_cast<char>(0xc0 | (code_point >> 6));
            result += static_cast<char>(0x80 | (code_point & 0x3f));
        }
        else if (code_point <= 0xffff)
        {
            result += static_cast<char>(0xe0 | (code_point >> 12));
            result += static_cast<char>(0x80 | ((code_point >> 6) & 0x3f));
            result += static_cast<char>(0x80 | (code_point & 0x3f));
        }
        else
        {
            result += static_cast<char>(0xf0 | (code_point >> 18));
            result += static_cast<char>(0x80 | ((code_point >> 12) & 0x3f));
            result += static_cast<char>(0x80 | ((code_point >> 6) & 0x3f));
            result += static_cast<char>(0x80 | (code_point & 0x3f));
        }
    }

    bool parse_string(std::string& result)
    {
        if (*current_++ != '"') return false;
        result.clear();
        while (*current_ != '\0')
        {
            const unsigned char ch = static_cast<unsigned char>(*current_++);
            if (ch == '"') return true;
            if (ch < 0x20) { error_ = "unescaped control character in string"; return false; }
            if (ch != '\\') { result += static_cast<char>(ch); continue; }
            const char escaped = *current_++;
            switch (escaped)
            {
            case '"': result += '"'; break;
            case '\\': result += '\\'; break;
            case '/': result += '/'; break;
            case 'b': result += '\b'; break;
            case 'f': result += '\f'; break;
            case 'n': result += '\n'; break;
            case 'r': result += '\r'; break;
            case 't': result += '\t'; break;
            case 'u':
            {
                unsigned int code_point = 0;
                if (!parse_hex4(code_point)) return false;
                if (code_point >= 0xd800 && code_point <= 0xdbff)
                {
                    if (current_[0] != '\\' || current_[1] != 'u')
                    {
                        error_ = "missing low Unicode surrogate";
                        return false;
                    }
                    current_ += 2;
                    unsigned int low = 0;
                    if (!parse_hex4(low)) return false;
                    if (low < 0xdc00 || low > 0xdfff)
                    {
                        error_ = "invalid low Unicode surrogate";
                        return false;
                    }
                    code_point = 0x10000 + ((code_point - 0xd800) << 10) + (low - 0xdc00);
                }
                else if (code_point >= 0xdc00 && code_point <= 0xdfff)
                {
                    error_ = "unexpected low Unicode surrogate";
                    return false;
                }
                append_utf8(result, code_point);
                break;
            }
            default: error_ = "unsupported JSON string escape"; return false;
            }
        }
        error_ = "unterminated JSON string";
        return false;
    }

    bool parse_number(JsonValue& value)
    {
        const char* start = current_;
        if (*current_ == '-') ++current_;
        if (*current_ == '0') ++current_;
        else
        {
            if (*current_ < '1' || *current_ > '9') { error_ = "invalid JSON value"; return false; }
            while (*current_ >= '0' && *current_ <= '9') ++current_;
        }
        if (*current_ == '.')
        {
            ++current_;
            if (*current_ < '0' || *current_ > '9') { error_ = "invalid number fraction"; return false; }
            while (*current_ >= '0' && *current_ <= '9') ++current_;
        }
        if (*current_ == 'e' || *current_ == 'E')
        {
            ++current_;
            if (*current_ == '+' || *current_ == '-') ++current_;
            if (*current_ < '0' || *current_ > '9') { error_ = "invalid number exponent"; return false; }
            while (*current_ >= '0' && *current_ <= '9') ++current_;
        }
        value.kind = JsonValue::Number;
        value.text_value.assign(start, current_ - start);
        return true;
    }

    bool match(const char* word)
    {
        const std::size_t length = std::strlen(word);
        if (std::strncmp(current_, word, length) != 0) return false;
        current_ += length;
        return true;
    }

    const char* begin_;
    const char* current_;
    const char* error_;
};

static const JsonValue* json_member(const JsonValue& object, const char* name)
{
    if (object.kind != JsonValue::Object) return NULL;
    const std::map<std::string, JsonValue>::const_iterator it = object.object_value.find(name);
    return it == object.object_value.end() ? NULL : &it->second;
}

template <typename T>
static bool json_signed(const JsonValue& value, T& result)
{
    if (value.kind != JsonValue::Number || value.text_value.find_first_of(".eE") != std::string::npos) return false;
    char* end = NULL;
    errno = 0;
    const long long parsed = std::strtoll(value.text_value.c_str(), &end, 10);
    if (errno != 0 || end == value.text_value.c_str() || *end != '\0' ||
        parsed < static_cast<long long>((std::numeric_limits<T>::min)()) ||
        parsed > static_cast<long long>((std::numeric_limits<T>::max)())) return false;
    result = static_cast<T>(parsed);
    return true;
}

template <typename T>
static bool json_unsigned(const JsonValue& value, T& result)
{
    if (value.kind != JsonValue::Number || value.text_value.empty() || value.text_value[0] == '-' ||
        value.text_value.find_first_of(".eE") != std::string::npos) return false;
    char* end = NULL;
    errno = 0;
    const unsigned long long parsed = std::strtoull(value.text_value.c_str(), &end, 10);
    if (errno != 0 || end == value.text_value.c_str() || *end != '\0' ||
        parsed > static_cast<unsigned long long>((std::numeric_limits<T>::max)())) return false;
    result = static_cast<T>(parsed);
    return true;
}

template <typename T>
static bool json_floating(const JsonValue& value, T& result)
{
    if (value.kind != JsonValue::Number) return false;
    char* end = NULL;
    errno = 0;
    const long double parsed = std::strtold(value.text_value.c_str(), &end);
    if (errno != 0 || end == value.text_value.c_str() || *end != '\0' || !std::isfinite(parsed) ||
        parsed < -(std::numeric_limits<T>::max)() || parsed > (std::numeric_limits<T>::max)()) return false;
    result = static_cast<T>(parsed);
    return true;
}

static bool json_boolean(const JsonValue& value, DDS_Boolean& result)
{
    if (value.kind != JsonValue::Boolean) return false;
    result = value.boolean_value;
    return true;
}

static bool json_char(const JsonValue& value, DDS_Char& result)
{
    if (value.kind != JsonValue::String || value.text_value.size() != 1) return false;
    result = value.text_value[0];
    return true;
}

static bool json_string(const JsonValue& value, std::string& result)
{
    if (value.kind != JsonValue::String || value.text_value.find('\0') != std::string::npos) return false;
    result = value.text_value;
    return true;
}

static bool json_string_copy(const JsonValue& value, char* target, std::size_t bound)
{
    if (target == NULL || value.kind != JsonValue::String || value.text_value.size() > bound ||
        value.text_value.find('\0') != std::string::npos) return false;
    std::memcpy(target, value.text_value.c_str(), value.text_value.size() + 1);
    return true;
}

static std::string json_escape(const std::string& value)
{
    static const char* hex = "0123456789abcdef";
    std::string result;
    for (std::size_t i = 0; i < value.size(); ++i)
    {
        const unsigned char ch = static_cast<unsigned char>(value[i]);
        switch (ch)
        {
        case '\\': result += "\\\\"; break;
        case '"': result += "\\\""; break;
        case '\b': result += "\\b"; break;
        case '\f': result += "\\f"; break;
        case '\n': result += "\\n"; break;
        case '\r': result += "\\r"; break;
        case '\t': result += "\\t"; break;
        default:
            if (ch < 0x20)
            {
                result += "\\u00";
                result += hex[(ch >> 4) & 0x0f];
                result += hex[ch & 0x0f];
            }
            else result += static_cast<char>(ch);
            break;
        }
    }
    return result;
}

static void append_json_string(std::string& output, const std::string& value)
{
    output += "\"";
    output += json_escape(value);
    output += "\"";
}

template <typename T>
static void append_json_floating(std::string& output, T value)
{
    std::ostringstream stream;
    stream << std::setprecision(std::numeric_limits<T>::max_digits10) << value;
    output += stream.str();
}

static void append_json_key(std::string& output, bool& first, const char* key)
{
    if (!first) output += ",";
    first = false;
    append_json_string(output, key);
    output += ":";
}

static int copy_json(char* output, std::size_t capacity, const std::string& value)
{
    if (output == NULL || capacity == 0 || value.size() + 1 > capacity)
    {
        g_adapter_error = "output buffer is too small";
        return DDS_RETCODE_OUT_OF_RESOURCES;
    }
    std::memcpy(output, value.c_str(), value.size() + 1);
    return DDS_RETCODE_OK;
}

)ADAPTER";
}

} // namespace

std::string generate_adapter_header()
{
    // DDSService 与具体 Adapter 之间唯一稳定的编译期契约是这组 C ABI。
    return R"(#pragma once
#include <stddef.h>
#define ZRDDSTYPEADAPTER_API __declspec(dllexport)
extern "C" {
ZRDDSTYPEADAPTER_API const char* zrdds_adapter_type_name();
ZRDDSTYPEADAPTER_API int zrdds_adapter_register_type(void*, const char*);
ZRDDSTYPEADAPTER_API int zrdds_adapter_unregister_type(void*, const char*);
ZRDDSTYPEADAPTER_API int zrdds_adapter_publish_json(void*, const char*);
ZRDDSTYPEADAPTER_API int zrdds_adapter_take_json(void*, char*, size_t);
ZRDDSTYPEADAPTER_API const char* zrdds_adapter_schema();
ZRDDSTYPEADAPTER_API const char* zrdds_adapter_last_error();
}
)";
}

std::string generate_adapter_schema_json(const Schema& schema)
{
    const StructSpec* target = find_struct(schema, schema.target_type);
    if (target == NULL) return "{\"version\":1,\"type_name\":\"\",\"fields\":[]}";
    std::ostringstream out;
    out << "{\"version\":1,\"type_name\":" << schema_json_quote(schema.target_type) << ",\"fields\":[";
    const std::vector<FieldSpec> fields = fields_with_bases(schema, *target);
    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        if (i != 0) out << ',';
        out << schema_field_json(schema, fields[i]);
    }
    out << "]}";
    return out.str();
}

std::string generate_adapter_source(const Schema& schema)
{
    // 生成文件引用 zrddsgen 的类型头文件，并把通用 JSON runtime、逐类型转换
    // 函数和 C ABI 导出按固定顺序拼接成一个独立翻译单元。
    const std::string& type_name = schema.target_type;
    std::ostringstream source;
    source << R"(#include "DomainParticipant.h"
#include "DataReader.h"
#include "DataWriter.h"
#include ")" << type_name << R"(DataReader.h"
#include ")" << type_name << R"(DataWriter.h"
#include ")" << type_name << R"(TypeSupport.h"
#include "adapter_api.h"
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace DDS;
static std::string g_adapter_error;
)";
    source << json_runtime_source();

    // 先声明所有结构转换函数，允许嵌套类型相互引用或在定义顺序之前使用。
    for (std::size_t i = 0; i < schema.structs.size(); ++i)
    {
        source << "static bool " << safe_name(schema.structs[i].name)
               << "FromJson(const JsonValue& value, " << schema.structs[i].name << "* sample);\n";
        source << "static void " << safe_name(schema.structs[i].name)
               << "ToJson(const " << schema.structs[i].name << "& sample, std::string& output);\n";
    }
    source << "\n";

    // 枚举在 JSON 中优先使用名称；输入也允许精确的底层整数值。
    for (std::size_t i = 0; i < schema.enums.size(); ++i)
    {
        const EnumSpec& enumeration = schema.enums[i];
        source << "static bool " << safe_name(enumeration.name) << "FromJson(const JsonValue& value, "
               << enumeration.name << "& result)\n{\n";
        source << "    if (value.kind == JsonValue::String)\n    {\n";
        for (std::size_t j = 0; j < enumeration.values.size(); ++j)
            source << "        if (value.text_value == \"" << enumeration.values[j].name << "\") { result = "
                   << enumeration.values[j].name << "; return true; }\n";
        source << "        return false;\n    }\n";
        source << "    DDS_Long numeric = 0;\n    if (!json_signed(value, numeric)) return false;\n";
        for (std::size_t j = 0; j < enumeration.values.size(); ++j)
            source << "    if (numeric == " << enumeration.values[j].value << ") { result = "
                   << enumeration.values[j].name << "; return true; }\n";
        source << "    return false;\n}\n";
        source << "static void " << safe_name(enumeration.name) << "ToJson(" << enumeration.name
               << " value, std::string& output)\n{\n    switch (value)\n    {\n";
        for (std::size_t j = 0; j < enumeration.values.size(); ++j)
            source << "    case " << enumeration.values[j].name << ": append_json_string(output, \""
                   << enumeration.values[j].name << "\"); return;\n";
        source << "    default: output += std::to_string(static_cast<long long>(value)); return;\n    }\n}\n\n";
    }

    // 为每个 struct 生成 JSON 对象和强类型成员之间的双向转换。
    for (std::size_t i = 0; i < schema.structs.size(); ++i)
    {
        const StructSpec& structure = schema.structs[i];
        const std::vector<FieldSpec> fields = fields_with_bases(schema, structure);
        source << "static bool " << safe_name(structure.name) << "FromJson(const JsonValue& value, "
               << structure.name << "* sample)\n{\n";
        source << "    if (sample == NULL || value.kind != JsonValue::Object) return false;\n";
        source << "    if (value.object_value.size() != " << fields.size()
               << ") { g_adapter_error = \"object contains missing or unexpected fields: "
               << structure.name << "\"; return false; }\n";
        int unique_id = 0;
        for (std::size_t j = 0; j < fields.size(); ++j)
        {
            const FieldSpec& field = fields[j];
            const ResolvedField resolved = resolve_field(schema, field);
            const std::string member = "member_" + std::to_string(j);
            const std::string member_value = "(*" + member + ")";
            source << "    const JsonValue* " << member << " = json_member(value, \"" << field.name << "\");\n";
            source << "    if (" << member << " == NULL) { g_adapter_error = \"missing field: " << field.name << "\"; return false; }\n";
            emit_read_value(source, schema, resolved.type, resolved.dimensions, 0,
                            "sample->" + field.name, member_value, field.name, 1, unique_id);
        }
        source << "    return true;\n}\n\n";

        source << "static void " << safe_name(structure.name) << "ToJson(const " << structure.name
               << "& sample, std::string& output)\n{\n";
        source << "    output += \"{\";\n    bool first = true;\n";
        unique_id = 0;
        for (std::size_t j = 0; j < fields.size(); ++j)
        {
            const FieldSpec& field = fields[j];
            const ResolvedField resolved = resolve_field(schema, field);
            source << "    append_json_key(output, first, \"" << field.name << "\");\n";
            emit_write_value(source, schema, resolved.type, resolved.dimensions, 0,
                             "sample." + field.name, "output", 1, unique_id);
        }
        source << "    output += \"}\";\n}\n\n";
    }

    source << "static bool " << type_name << "FromJsonText(const char* json, " << type_name << "* sample)\n{\n"
           << "    JsonValue root;\n    JsonParser parser(json);\n"
           << "    if (!parser.parse(root)) { g_adapter_error = parser.error(); return false; }\n"
           << "    return " << type_name << "FromJson(root, sample);\n}\n\n";
    source << "static int " << type_name << "ToJsonText(const " << type_name
           << "* sample, char* output, std::size_t capacity)\n{\n"
           << "    if (sample == NULL) { g_adapter_error = \"sample is null\"; return DDS_RETCODE_BAD_PARAMETER; }\n"
           << "    std::string json_result;\n    " << type_name << "ToJson(*sample, json_result);\n"
           << "    return copy_json(output, capacity, json_result);\n}\n\n";

    const std::string schema_json = generate_adapter_schema_json(schema);
    source << "static const char* g_adapter_schema = R\"ADAPTER_SCHEMA(" << schema_json
           << ")ADAPTER_SCHEMA\";\n\n";
    source << R"(extern "C" {
ZRDDSTYPEADAPTER_API const char* zrdds_adapter_type_name() { return ")" << type_name << R"("; }
ZRDDSTYPEADAPTER_API int zrdds_adapter_register_type(void* participant_handle, const char* registered_name)
{
    g_adapter_error.clear();
    DomainParticipant* participant = static_cast<DomainParticipant*>(participant_handle);
    if (participant == NULL) { g_adapter_error = "participant handle is null"; return DDS_RETCODE_BAD_PARAMETER; }
    return )" << type_name << R"(TypeSupport::get_instance()->register_type(participant, registered_name);
}
ZRDDSTYPEADAPTER_API int zrdds_adapter_unregister_type(void* participant_handle, const char* registered_name)
{
    g_adapter_error.clear();
    DomainParticipant* participant = static_cast<DomainParticipant*>(participant_handle);
    if (participant == NULL) { g_adapter_error = "participant handle is null"; return DDS_RETCODE_BAD_PARAMETER; }
    return )" << type_name << R"(TypeSupport::get_instance()->unregister_type(participant, registered_name);
}
ZRDDSTYPEADAPTER_API int zrdds_adapter_publish_json(void* writer_handle, const char* json)
{
    g_adapter_error.clear();
    DataWriter* raw_writer = static_cast<DataWriter*>(writer_handle);
    )" << type_name << R"(DataWriter* writer = dynamic_cast<)" << type_name << R"(DataWriter*>(raw_writer);
    if (writer == NULL || json == NULL) { g_adapter_error = "writer handle or JSON is invalid"; return DDS_RETCODE_BAD_PARAMETER; }
    )" << type_name << R"( sample;
    if (!)" << type_name << R"(Initialize(&sample)) { g_adapter_error = "sample initialization failed"; return DDS_RETCODE_ERROR; }
    if (!)" << type_name << R"(FromJsonText(json, &sample)) { )" << type_name << R"(Finalize(&sample); return DDS_RETCODE_BAD_PARAMETER; }
    InstanceHandle_t handle = writer->register_instance(sample);
    if (!handle.valid) { )" << type_name << R"(Finalize(&sample); g_adapter_error = "register_instance failed"; return DDS_RETCODE_ERROR; }
    const ReturnCode_t result = writer->write(sample, handle);
    )" << type_name << R"(Finalize(&sample);
    return result;
}
ZRDDSTYPEADAPTER_API int zrdds_adapter_take_json(void* reader_handle, char* output, size_t capacity)
{
    g_adapter_error.clear();
    DataReader* raw_reader = static_cast<DataReader*>(reader_handle);
    )" << type_name << R"(DataReader* reader = dynamic_cast<)" << type_name << R"(DataReader*>(raw_reader);
    if (reader == NULL) { g_adapter_error = "DataReader type does not match adapter"; return DDS_RETCODE_BAD_PARAMETER; }
    )" << type_name << R"( sample;
    if (!)" << type_name << R"(Initialize(&sample)) { g_adapter_error = "sample initialization failed"; return DDS_RETCODE_ERROR; }
    SampleInfo info;
    const ReturnCode_t result = reader->take_next_sample(sample, info);
    if (result != DDS_RETCODE_OK) { )" << type_name << R"(Finalize(&sample); if (result == DDS_RETCODE_NO_DATA) g_adapter_error = "no data available"; return result; }
    if (!info.valid_data) { )" << type_name << R"(Finalize(&sample); g_adapter_error = "received sample has no valid data"; return DDS_RETCODE_NO_DATA; }
    const int json_code = )" << type_name << R"(ToJsonText(&sample, output, capacity);
    )" << type_name << R"(Finalize(&sample);
    return json_code;
}
ZRDDSTYPEADAPTER_API const char* zrdds_adapter_schema() { return g_adapter_schema; }
ZRDDSTYPEADAPTER_API const char* zrdds_adapter_last_error() { return g_adapter_error.c_str(); }
}
)";
    return source.str();
}

} // namespace IdlAdapter
