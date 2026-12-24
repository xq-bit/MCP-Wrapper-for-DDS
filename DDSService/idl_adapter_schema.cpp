// IDL Adapter 结构解析 idl_adapter_schema.cpp
/*
  职责：
  - 过滤 IDL 注释并进行词法分析；
  - 解析 ZRDDS 手册中的基础类型、enum、struct、typedef、数组和 sequence；
  - 解析 struct 继承并校验所有类型引用；
  - 拒绝 union、module、include、@shared 和 @bitwidth，防止生成语义不完整的 Adapter。
*/
#include "idl_adapter_schema.h"

#include <cerrno>
#include <cstdlib>
#include <set>

namespace IdlAdapter
{
namespace
{

struct Token
{
    // offset 指向原始（已用空格替换注释的）IDL，便于以后扩展精确报错位置。
    std::string text;
    std::size_t offset = 0;
};

std::string lower_ascii(std::string value)
{
    // IDL 关键字不区分这里的 ASCII 大小写；类型和字段标识符仍保留原样。
    for (std::size_t i = 0; i < value.size(); ++i)
        if (value[i] >= 'A' && value[i] <= 'Z') value[i] = static_cast<char>(value[i] - 'A' + 'a');
    return value;
}

bool is_identifier_start(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '_';
}

bool is_identifier_char(char ch)
{
    return is_identifier_start(ch) || (ch >= '0' && ch <= '9');
}

bool strip_comments(const std::string& input, std::string& output, std::string& error)
{
    // 用等长空白替换注释并保留换行，防止注释内容被词法器误识别为声明。
    output.clear();
    output.reserve(input.size());
    for (std::size_t i = 0; i < input.size();)
    {
        if (i + 1 < input.size() && input[i] == '/' && input[i + 1] == '/')
        {
            output += ' ';
            output += ' ';
            i += 2;
            while (i < input.size() && input[i] != '\n') { output += ' '; ++i; }
            continue;
        }
        if (i + 1 < input.size() && input[i] == '/' && input[i + 1] == '*')
        {
            output += ' ';
            output += ' ';
            i += 2;
            bool closed = false;
            while (i < input.size())
            {
                if (i + 1 < input.size() && input[i] == '*' && input[i + 1] == '/')
                {
                    output += ' ';
                    output += ' ';
                    i += 2;
                    closed = true;
                    break;
                }
                output += input[i] == '\n' ? '\n' : ' ';
                ++i;
            }
            if (!closed) { error = "IDL 块注释未结束"; return false; }
            continue;
        }
        output += input[i++];
    }
    return true;
}

bool tokenize(const std::string& text, std::vector<Token>& tokens, std::string& error)
{
    // Adapter 只需要声明语法，因此词法单元限定为标识符、整数和结构标点。
    // 浮点字面量、字符串字面量等当前未出现在所支持的 IDL 声明位置。
    tokens.clear();
    for (std::size_t i = 0; i < text.size();)
    {
        const char ch = text[i];
        if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n') { ++i; continue; }
        if (is_identifier_start(ch))
        {
            const std::size_t begin = i++;
            while (i < text.size() && is_identifier_char(text[i])) ++i;
            tokens.push_back(Token{text.substr(begin, i - begin), begin});
            continue;
        }
        if ((ch >= '0' && ch <= '9') || ((ch == '-' || ch == '+') && i + 1 < text.size() && text[i + 1] >= '0' && text[i + 1] <= '9'))
        {
            const std::size_t begin = i++;
            if (i + 1 < text.size() && text[begin] != '-' && text[begin] != '+' && text[begin] == '0' && (text[i] == 'x' || text[i] == 'X'))
            {
                ++i;
                while (i < text.size() && ((text[i] >= '0' && text[i] <= '9') || (text[i] >= 'a' && text[i] <= 'f') || (text[i] >= 'A' && text[i] <= 'F'))) ++i;
            }
            else
            {
                while (i < text.size() && text[i] >= '0' && text[i] <= '9') ++i;
            }
            tokens.push_back(Token{text.substr(begin, i - begin), begin});
            continue;
        }
        const std::string punctuation("{}[]()<>,;:=@#");
        if (punctuation.find(ch) != std::string::npos)
        {
            tokens.push_back(Token{std::string(1, ch), i++});
            continue;
        }
        error = "IDL 包含 Adapter 解析器不识别的字符";
        return false;
    }
    return true;
}

class Parser
{
public:
    Parser(const std::vector<Token>& tokens, Schema& schema, std::string& error, std::string& hint)
        : tokens_(tokens), schema_(schema), error_(error), hint_(hint) {}

    bool parse()
    {
        // 顶层按声明顺序解析；最后一个非 @Nested struct 是 DLL 的入口类型。
        while (!at_end())
        {
            if (peek("@")) { if (!skip_annotation()) return false; continue; }
            if (peek_lower("enum")) { if (!parse_enum()) return false; continue; }
            if (peek_lower("struct")) { if (!parse_struct()) return false; continue; }
            if (peek_lower("typedef")) { if (!parse_typedef()) return false; continue; }
            if (peek_lower("union")) return unsupported("union", "union 需要根据判别字段和 case 分支生成专用 JSON 映射");
            if (peek_lower("module")) return unsupported("module", "当前 Adapter 尚未生成命名空间限定的 C++ 类型名");
            if (peek("#")) return unsupported("#include", "请先将被引用的类型合并到同一份 IDL");
            return fail("无法识别的 IDL 顶层声明: " + current().text,
                        "当前 Adapter 支持 enum、typedef 和 struct 顶层声明");
        }
        if (schema_.structs.empty()) return fail("未找到 struct", "请提交至少一个 struct 数据类型");
        for (std::vector<StructSpec>::const_reverse_iterator it = schema_.structs.rbegin();
             it != schema_.structs.rend(); ++it)
        {
            if (!it->nested) { schema_.target_type = it->name; break; }
        }
        if (schema_.target_type.empty())
            return fail("IDL 中只有 @Nested struct，无法生成可注册 TypeAdapter",
                        "请提供一个未标记 @Nested 的顶层 struct 作为 DDS 数据类型");
        return validate_references();
    }

private:
    bool at_end() const { return position_ >= tokens_.size(); }
    const Token& current() const { return tokens_[position_]; }
    bool peek(const char* text) const { return !at_end() && current().text == text; }
    bool peek_lower(const char* text) const { return !at_end() && lower_ascii(current().text) == text; }
    bool consume(const char* text)
    {
        if (!peek(text)) return false;
        ++position_;
        return true;
    }
    bool consume_lower(const char* text)
    {
        if (!peek_lower(text)) return false;
        ++position_;
        return true;
    }
    bool expect(const char* text, const std::string& context)
    {
        if (consume(text)) return true;
        return fail(context + " 缺少 '" + text + "'", "请检查 IDL 语法和分号");
    }
    bool identifier(std::string& value, const std::string& context)
    {
        if (at_end() || !is_identifier_start(current().text.empty() ? '\0' : current().text[0]))
            return fail(context + " 缺少合法标识符", "名称必须以字母或下划线开头");
        value = current().text;
        ++position_;
        return true;
    }
    bool positive_size(std::size_t& value, const std::string& context)
    {
        if (at_end()) return fail(context + " 缺少大小", "bound 和数组维度必须是正整数");
        char* end = NULL;
        errno = 0;
        const unsigned long long parsed = std::strtoull(current().text.c_str(), &end, 10);
        if (errno != 0 || end == current().text.c_str() || *end != '\0' || parsed == 0)
            return fail(context + " 必须是正整数", "bound 和数组维度不能为 0");
        value = static_cast<std::size_t>(parsed);
        ++position_;
        return true;
    }
    bool fail(const std::string& error, const std::string& hint)
    {
        error_ = error;
        hint_ = hint;
        return false;
    }
    bool unsupported(const std::string& feature, const std::string& reason)
    {
        return fail("当前 Adapter 尚不支持 " + feature, reason);
    }

    bool skip_annotation()
    {
        // 除影响内存所有权的注解外，其余注解交给 zrddsgen 处理。解析器只需
        // 跳过其参数，并单独记录决定目标类型候选资格的 @Nested。
        ++position_; // @
        std::string annotation;
        if (!identifier(annotation, "IDL 注解")) return false;
        const std::string normalized = lower_ascii(annotation);
        if (normalized == "shared")
            return unsupported("@shared", "@shared 会把生成成员改为指针，需要独立的对象所有权策略");
        if (normalized == "bitwidth")
            return unsupported("@bitwidth", "@bitwidth 会改变整数的有效位宽，需要按位宽单独校验 JSON 数值范围");
        if (normalized == "nested")
            next_struct_is_nested_ = true;
        if (!consume("(")) return true;
        int depth = 1;
        while (!at_end() && depth > 0)
        {
            if (consume("(")) ++depth;
            else if (consume(")")) --depth;
            else ++position_;
        }
        return depth == 0 || fail("IDL 注解括号未结束", "请检查 @Extensibility/@ID/@Key 等注解");
    }

    bool parse_type(TypeSpec& type)
    {
        // 这里描述的是 JSON 映射所需的类型形状，原生 C++ 类型仍由 zrddsgen 生成。
        if (consume_lower("boolean")) { type.kind = TypeKind::Boolean; return true; }
        if (consume_lower("octet")) { type.kind = TypeKind::Octet; return true; }
        if (consume_lower("char")) { type.kind = TypeKind::Char; return true; }
        if (consume_lower("short")) { type.kind = TypeKind::Short; return true; }
        if (consume_lower("float")) { type.kind = TypeKind::Float; return true; }
        if (consume_lower("double")) { type.kind = TypeKind::Double; return true; }
        if (consume_lower("unsigned"))
        {
            if (consume_lower("short")) { type.kind = TypeKind::UShort; return true; }
            if (!consume_lower("long")) return fail("unsigned 后缺少 short 或 long", "使用 unsigned short、unsigned long 或 unsigned long long");
            if (consume_lower("long")) type.kind = TypeKind::ULongLong;
            else type.kind = TypeKind::ULong;
            return true;
        }
        if (consume_lower("long"))
        {
            type.kind = consume_lower("long") ? TypeKind::LongLong : TypeKind::Long;
            return true;
        }
        if (consume_lower("string"))
        {
            type.kind = TypeKind::String;
            if (consume("<"))
            {
                if (!positive_size(type.bound, "string bound") || !expect(">", "string bound")) return false;
            }
            return true;
        }
        if (consume_lower("sequence"))
        {
            type.kind = TypeKind::Sequence;
            if (!expect("<", "sequence")) return false;
            type.element.reset(new TypeSpec());
            if (!parse_type(*type.element)) return false;
            if (consume(",") && !positive_size(type.bound, "sequence bound")) return false;
            return expect(">", "sequence");
        }
        std::string name;
        if (!identifier(name, "字段类型")) return false;
        if (lower_ascii(name) == "int") return fail("ZRDDS IDL 不支持 int 类型", "请使用 short、long 或 long long");
        type.kind = TypeKind::Named;
        type.name = name;
        return true;
    }

    bool parse_dimensions(std::vector<std::size_t>& dimensions)
    {
        // 多维数组按声明从左到右保存，例如 a[2][3] 得到 {2, 3}。
        while (consume("["))
        {
            std::size_t size = 0;
            if (!positive_size(size, "数组维度") || !expect("]", "数组维度")) return false;
            dimensions.push_back(size);
        }
        return true;
    }

    bool skip_annotations()
    {
        while (peek("@")) if (!skip_annotation()) return false;
        return true;
    }

    bool parse_enum()
    {
        // 保存枚举名称和实际整数值，使 JSON 可同时接受名称并输出稳定名称。
        consume_lower("enum");
        EnumSpec definition;
        if (!identifier(definition.name, "enum") || !expect("{", "enum " + definition.name)) return false;
        long long next_value = 0;
        while (!at_end() && !peek("}"))
        {
            EnumValueSpec value;
            if (!identifier(value.name, "enum " + definition.name + " 成员")) return false;
            value.value = next_value;
            if (consume("="))
            {
                if (at_end()) return fail("enum 成员缺少整数值", "枚举显式值必须是整数");
                char* end = NULL;
                errno = 0;
                value.value = std::strtoll(current().text.c_str(), &end, 0);
                if (errno != 0 || end == current().text.c_str() || *end != '\0')
                    return fail("enum 成员值不是有效整数", "当前支持十进制或 0x 十六进制枚举值");
                ++position_;
            }
            definition.values.push_back(value);
            next_value = value.value + 1;
            if (!consume(",") && !peek("}")) return fail("enum 成员之间缺少逗号", "例如 enum State { OFF, ON };");
        }
        if (definition.values.empty()) return fail("enum 不能为空", "请至少定义一个枚举成员");
        if (!expect("}", "enum " + definition.name) || !skip_annotations() || !expect(";", "enum " + definition.name)) return false;
        schema_.enums.push_back(definition);
        return true;
    }

    bool parse_struct()
    {
        // 一个字段声明可以包含逗号分隔的多个 declarator，各自拥有数组维度。
        consume_lower("struct");
        StructSpec definition;
        definition.nested = next_struct_is_nested_;
        next_struct_is_nested_ = false;
        if (!identifier(definition.name, "struct")) return false;
        if (consume(":"))
        {
            if (!identifier(definition.base_name, "struct " + definition.name + " 基类")) return false;
        }
        if (!expect("{", "struct " + definition.name)) return false;
        while (!at_end() && !peek("}"))
        {
            if (!skip_annotations()) return false;
            if (peek("}")) break;
            TypeSpec field_type;
            if (!parse_type(field_type)) return false;
            while (true)
            {
                FieldSpec field;
                field.type = field_type;
                if (!identifier(field.name, "struct " + definition.name + " 字段") || !parse_dimensions(field.dimensions)) return false;
                definition.fields.push_back(field);
                if (!consume(",")) break;
            }
            if (!expect(";", "struct " + definition.name + " 字段") || !skip_annotations()) return false;
        }
        if (!expect("}", "struct " + definition.name) || !skip_annotations() || !expect(";", "struct " + definition.name)) return false;
        if (definition.fields.empty() && definition.base_name.empty())
            return fail("struct " + definition.name + " 没有字段", "Adapter 数据类型必须包含至少一个字段");
        schema_.structs.push_back(definition);
        return true;
    }

    bool parse_typedef()
    {
        // typedef 只保存别名关系；循环和数组别名使用位置稍后统一校验。
        consume_lower("typedef");
        AliasSpec alias;
        if (!parse_type(alias.type)) return false;
        std::string name;
        if (!identifier(name, "typedef") || !parse_dimensions(alias.dimensions) || !expect(";", "typedef " + name)) return false;
        schema_.aliases[name] = alias;
        return true;
    }

    bool validate_type(
        const TypeSpec& type,
        std::set<std::string>& aliases_in_progress,
        bool allow_array_alias = true)
    {
        // 递归解析命名类型并用 aliases_in_progress 检测 typedef 环。
        if (type.kind == TypeKind::Sequence)
            return type.element.get() != NULL && validate_type(*type.element, aliases_in_progress, false);
        if (type.kind != TypeKind::Named) return true;
        if (find_enum(schema_, type.name) != NULL || find_struct(schema_, type.name) != NULL) return true;
        std::map<std::string, AliasSpec>::const_iterator alias = schema_.aliases.find(type.name);
        if (alias == schema_.aliases.end())
            return fail("未定义的 IDL 类型: " + type.name, "请在使用前定义 enum、struct 或 typedef");
        if (!allow_array_alias && !alias->second.dimensions.empty())
            return fail("sequence 元素不能使用数组 typedef: " + type.name,
                        "ZRDDS 手册规定 sequence 支持除数组外的成员类型");
        if (!aliases_in_progress.insert(type.name).second)
            return fail("typedef 存在循环引用: " + type.name, "请移除循环 typedef");
        const bool valid = validate_type(alias->second.type, aliases_in_progress, allow_array_alias);
        aliases_in_progress.erase(type.name);
        return valid;
    }

    bool validate_references()
    {
        // 生成代码前一次性保证名称唯一、引用存在、继承无环且 JSON 字段不冲突。
        std::set<std::string> names;
        for (std::size_t i = 0; i < schema_.enums.size(); ++i)
            if (!names.insert(schema_.enums[i].name).second) return fail("重复类型名: " + schema_.enums[i].name, "IDL 类型名必须唯一");
        for (std::size_t i = 0; i < schema_.structs.size(); ++i)
            if (!names.insert(schema_.structs[i].name).second) return fail("重复类型名: " + schema_.structs[i].name, "IDL 类型名必须唯一");
        for (std::map<std::string, AliasSpec>::const_iterator it = schema_.aliases.begin(); it != schema_.aliases.end(); ++it)
            if (!names.insert(it->first).second) return fail("重复类型名: " + it->first, "IDL 类型名必须唯一");

        for (std::size_t i = 0; i < schema_.structs.size(); ++i)
        {
            const StructSpec& structure = schema_.structs[i];
            if (!structure.base_name.empty() && find_struct(schema_, structure.base_name) == NULL)
                return fail("未定义的 struct 基类: " + structure.base_name, "基类必须在同一 IDL 中定义");

            // 继承链既不能成环，也不能在派生类中重新声明同名字段，否则 JSON 键不唯一。
            std::set<std::string> inheritance_chain;
            const StructSpec* inherited = &structure;
            while (inherited != NULL)
            {
                if (!inheritance_chain.insert(inherited->name).second)
                    return fail("struct 继承存在循环: " + structure.name, "请移除循环继承关系");
                inherited = inherited->base_name.empty() ? NULL : find_struct(schema_, inherited->base_name);
            }

            std::set<std::string> field_names;
            inherited = &structure;
            while (inherited != NULL)
            {
                for (std::size_t j = 0; j < inherited->fields.size(); ++j)
                    if (!field_names.insert(inherited->fields[j].name).second)
                        return fail("struct " + structure.name + " 的继承链存在重复字段: " + inherited->fields[j].name,
                                    "派生结构不能重新声明基类已有字段");
                inherited = inherited->base_name.empty() ? NULL : find_struct(schema_, inherited->base_name);
            }
            for (std::size_t j = 0; j < structure.fields.size(); ++j)
            {
                std::set<std::string> aliases;
                if (!validate_type(structure.fields[j].type, aliases)) return false;
            }
        }
        return true;
    }

    const std::vector<Token>& tokens_;
    Schema& schema_;
    std::string& error_;
    std::string& hint_;
    std::size_t position_ = 0;
    bool next_struct_is_nested_ = false;
};

} // namespace

const EnumSpec* find_enum(const Schema& schema, const std::string& name)
{
    // 返回 Schema 内部元素地址；Schema 被修改或销毁后该指针失效。
    for (std::size_t i = 0; i < schema.enums.size(); ++i)
        if (schema.enums[i].name == name) return &schema.enums[i];
    return NULL;
}

const StructSpec* find_struct(const Schema& schema, const std::string& name)
{
    // struct 数量通常很小，线性查找比维护第二份索引更直观。
    for (std::size_t i = 0; i < schema.structs.size(); ++i)
        if (schema.structs[i].name == name) return &schema.structs[i];
    return NULL;
}

bool parse_schema(const std::string& idl, Schema& schema, std::string& error, std::string& hint)
{
    // 每次从空 Schema 开始，调用失败也不会把上一次解析结果泄漏给调用者。
    schema = Schema();
    error.clear();
    hint.clear();
    const std::string lower_idl = lower_ascii(idl);
    if (lower_idl.find("@topic") != std::string::npos)
    {
        error = "不支持 @topic 注解";
        hint = "TypeAdapter 生成阶段不处理 Topic；请通过 create_topic 单独创建 Topic";
        return false;
    }
    if (lower_idl.find("@shared") != std::string::npos)
    {
        error = "当前 Adapter 尚不支持 @shared";
        hint = "@shared 会改变生成成员的指针所有权；请先移除该标记或使用普通值成员";
        return false;
    }
    if (lower_idl.find("@bitwidth") != std::string::npos)
    {
        error = "当前 Adapter 尚不支持 @bitwidth";
        hint = "@bitwidth 会改变整数的有效位宽；请先使用对应的完整整数类型";
        return false;
    }
    std::string without_comments;
    if (!strip_comments(idl, without_comments, error)) { hint = "请检查 /* ... */ 注释"; return false; }
    std::vector<Token> tokens;
    if (!tokenize(without_comments, tokens, error)) { hint = "请检查 IDL 是否包含非法字符"; return false; }
    Parser parser(tokens, schema, error, hint);
    return parser.parse();
}

} // namespace IdlAdapter
