// DDS QoS 配置模块 qos_config.cpp
/*
  职责：
  - 实现第一期 QoS JSON 的严格解析和字段白名单；
  - 实现 ZRDDS QoS 枚举、Duration、字符串序列的双向转换；
  - 在调用 ZRDDS 前拒绝不支持或彼此矛盾的配置；
  - 统一输出实际生效的原生 QoS，避免各 Manager 重复拼接 JSON。
*/
#include "qos_config.h"

#include "service_utils.h"

#include <cerrno>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <initializer_list>
#include <limits>
#include <map>
#include <sstream>
#include <vector>

#include "OsResource.h"

namespace
{
enum class JsonKind
{
    Null,
    Boolean,
    Integer,
    String,
    Object,
    Array
};

struct JsonValue
{
    JsonKind kind = JsonKind::Null;
    bool boolean_value = false;
    long long integer_value = 0;
    std::string string_value;
    std::map<std::string, JsonValue> object_value;
    std::vector<JsonValue> array_value;
};

class JsonParser
{
public:
    explicit JsonParser(const std::string& text)
        : text_(text), position_(0) {}

    bool parse(JsonValue& value, std::string& error)
    {
        skip_space();
        if (!parse_value(value, error))
            return false;
        skip_space();
        if (position_ != text_.size())
            return fail(error, "unexpected characters after JSON value");
        return true;
    }

private:
    bool fail(std::string& error, const std::string& message) const
    {
        error = message + " at byte " + std::to_string(position_);
        return false;
    }

    void skip_space()
    {
        while (position_ < text_.size() &&
               std::isspace(static_cast<unsigned char>(text_[position_])) != 0)
            ++position_;
    }

    bool consume(char expected)
    {
        if (position_ >= text_.size() || text_[position_] != expected)
            return false;
        ++position_;
        return true;
    }

    bool parse_value(JsonValue& value, std::string& error)
    {
        skip_space();
        if (position_ >= text_.size())
            return fail(error, "unexpected end of JSON");
        const char current = text_[position_];
        if (current == '{') return parse_object(value, error);
        if (current == '[') return parse_array(value, error);
        if (current == '"')
        {
            value.kind = JsonKind::String;
            return parse_string(value.string_value, error);
        }
        if (current == '-' || (current >= '0' && current <= '9'))
            return parse_integer(value, error);
        if (text_.compare(position_, 4, "true") == 0)
        {
            position_ += 4;
            value.kind = JsonKind::Boolean;
            value.boolean_value = true;
            return true;
        }
        if (text_.compare(position_, 5, "false") == 0)
        {
            position_ += 5;
            value.kind = JsonKind::Boolean;
            value.boolean_value = false;
            return true;
        }
        if (text_.compare(position_, 4, "null") == 0)
        {
            position_ += 4;
            value.kind = JsonKind::Null;
            return true;
        }
        return fail(error, "unsupported JSON value");
    }

    bool parse_object(JsonValue& value, std::string& error)
    {
        consume('{');
        value.kind = JsonKind::Object;
        value.object_value.clear();
        skip_space();
        if (consume('}')) return true;
        while (true)
        {
            skip_space();
            std::string key;
            if (!parse_string(key, error)) return false;
            if (value.object_value.find(key) != value.object_value.end())
                return fail(error, "duplicate JSON field '" + key + "'");
            skip_space();
            if (!consume(':')) return fail(error, "expected ':' after JSON field");
            JsonValue member;
            if (!parse_value(member, error)) return false;
            value.object_value[key] = member;
            skip_space();
            if (consume('}')) return true;
            if (!consume(',')) return fail(error, "expected ',' or '}' in JSON object");
        }
    }

    bool parse_array(JsonValue& value, std::string& error)
    {
        consume('[');
        value.kind = JsonKind::Array;
        value.array_value.clear();
        skip_space();
        if (consume(']')) return true;
        while (true)
        {
            JsonValue element;
            if (!parse_value(element, error)) return false;
            value.array_value.push_back(element);
            skip_space();
            if (consume(']')) return true;
            if (!consume(',')) return fail(error, "expected ',' or ']' in JSON array");
        }
    }

    static bool hex_digit(char value, unsigned int& digit)
    {
        if (value >= '0' && value <= '9') digit = static_cast<unsigned int>(value - '0');
        else if (value >= 'a' && value <= 'f') digit = static_cast<unsigned int>(value - 'a' + 10);
        else if (value >= 'A' && value <= 'F') digit = static_cast<unsigned int>(value - 'A' + 10);
        else return false;
        return true;
    }

    bool parse_hex4(unsigned int& codepoint, std::string& error)
    {
        if (position_ + 4 > text_.size()) return fail(error, "incomplete unicode escape");
        codepoint = 0;
        for (int index = 0; index < 4; ++index)
        {
            unsigned int digit = 0;
            if (!hex_digit(text_[position_++], digit)) return fail(error, "invalid unicode escape");
            codepoint = codepoint * 16 + digit;
        }
        return true;
    }


    static void append_utf8(std::string& output, unsigned int codepoint)
    {
        if (codepoint <= 0x7f) output += static_cast<char>(codepoint);
        else if (codepoint <= 0x7ff)
        {
            output += static_cast<char>(0xc0 | (codepoint >> 6));
            output += static_cast<char>(0x80 | (codepoint & 0x3f));
        }
        else if (codepoint <= 0xffff)
        {
            output += static_cast<char>(0xe0 | (codepoint >> 12));
            output += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
            output += static_cast<char>(0x80 | (codepoint & 0x3f));
        }
        else
        {
            output += static_cast<char>(0xf0 | (codepoint >> 18));
            output += static_cast<char>(0x80 | ((codepoint >> 12) & 0x3f));
            output += static_cast<char>(0x80 | ((codepoint >> 6) & 0x3f));
            output += static_cast<char>(0x80 | (codepoint & 0x3f));
        }
    }

    bool parse_string(std::string& output, std::string& error)
    {
        if (!consume('"')) return fail(error, "expected JSON string");
        output.clear();
        while (position_ < text_.size())
        {
            const unsigned char current = static_cast<unsigned char>(text_[position_++]);
            if (current == '"') return true;
            if (current < 0x20) return fail(error, "control character in JSON string");
            if (current != '\\')
            {
                output += static_cast<char>(current);
                continue;
            }
            if (position_ >= text_.size()) return fail(error, "incomplete JSON escape");
            const char escaped = text_[position_++];
            switch (escaped)
            {
            case '"': output += '"'; break;
            case '\\': output += '\\'; break;
            case '/': output += '/'; break;
            case 'b': output += '\b'; break;
            case 'f': output += '\f'; break;
            case 'n': output += '\n'; break;
            case 'r': output += '\r'; break;
            case 't': output += '\t'; break;
            case 'u':
            {
                unsigned int codepoint = 0;
                if (!parse_hex4(codepoint, error)) return false;
                if (codepoint >= 0xd800 && codepoint <= 0xdbff)
                {
                    if (position_ + 2 > text_.size() || text_[position_] != '\\' || text_[position_ + 1] != 'u')
                        return fail(error, "missing low unicode surrogate");
                    position_ += 2;
                    unsigned int low = 0;
                    if (!parse_hex4(low, error)) return false;
                    if (low < 0xdc00 || low > 0xdfff) return fail(error, "invalid low unicode surrogate");
                    codepoint = 0x10000 + ((codepoint - 0xd800) << 10) + (low - 0xdc00);
                }
                else if (codepoint >= 0xdc00 && codepoint <= 0xdfff)
                    return fail(error, "unexpected low unicode surrogate");
                append_utf8(output, codepoint);
                break;
            }
            default: return fail(error, "invalid JSON escape");
            }
        }
        return fail(error, "unterminated JSON string");
    }

    bool parse_integer(JsonValue& value, std::string& error)
    {
        const std::size_t begin = position_;
        if (text_[position_] == '-') ++position_;
        if (position_ >= text_.size()) return fail(error, "incomplete JSON number");
        if (text_[position_] == '0')
        {
            ++position_;
            if (position_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[position_])) != 0)
                return fail(error, "leading zero in JSON number");
        }
        else
        {
            if (text_[position_] < '1' || text_[position_] > '9') return fail(error, "invalid JSON number");
            while (position_ < text_.size() && std::isdigit(static_cast<unsigned char>(text_[position_])) != 0)
                ++position_;
        }
        if (position_ < text_.size() &&
            (text_[position_] == '.' || text_[position_] == 'e' || text_[position_] == 'E'))
            return fail(error, "QoS numeric fields must be integers");
        const std::string token = text_.substr(begin, position_ - begin);
        char* end = NULL;
        errno = 0;
        const long long number = std::strtoll(token.c_str(), &end, 10);
        if (errno == ERANGE || end == NULL || *end != '\0') return fail(error, "JSON integer is out of range");
        value.kind = JsonKind::Integer;
        value.integer_value = number;
        return true;
    }

    const std::string& text_;
    std::size_t position_;
};

const JsonValue* member(const JsonValue& object, const char* name)
{
    if (object.kind != JsonKind::Object) return NULL;
    const std::map<std::string, JsonValue>::const_iterator found = object.object_value.find(name);
    return found == object.object_value.end() ? NULL : &found->second;
}

bool known_fields(
    const JsonValue& object,
    std::initializer_list<const char*> allowed,
    const std::string& path,
    std::string& error)
{
    if (object.kind != JsonKind::Object)
    {
        error = path + " must be a JSON object";
        return false;
    }
    for (std::map<std::string, JsonValue>::const_iterator field = object.object_value.begin();
         field != object.object_value.end(); ++field)
    {
        bool found = false;
        for (std::initializer_list<const char*>::const_iterator item = allowed.begin(); item != allowed.end(); ++item)
            if (field->first == *item) { found = true; break; }
        if (!found)
        {
            error = "unsupported QoS field: " + path + "." + field->first;
            return false;
        }
    }
    return true;
}

bool parse_root(const std::string& json, JsonValue& root, std::string& error)
{
    const std::string input = json.empty() ? "{}" : json;
    JsonParser parser(input);
    if (!parser.parse(root, error))
    {
        error = "invalid QoS JSON: " + error;
        return false;
    }
    if (root.kind != JsonKind::Object)
    {
        error = "qos must be a JSON object";
        return false;
    }
    return true;
}

bool policy_object(const JsonValue* value, const char* name, std::string& error)
{
    if (value == NULL) return true;
    if (value->kind != JsonKind::Object)
    {
        error = std::string("qos.") + name + " must be a JSON object";
        return false;
    }
    return true;
}

bool string_field(const JsonValue& object, const char* name, std::string& output, std::string& error)
{
    const JsonValue* value = member(object, name);
    if (value == NULL)
    {
        error = std::string("missing QoS field: ") + name;
        return false;
    }
    if (value->kind != JsonKind::String)
    {
        error = std::string("QoS field '") + name + "' must be a string";
        return false;
    }
    output = value->string_value;
    return true;
}

bool integer_field(
    const JsonValue& object, const char* name, long long& output,
    bool required, std::string& error)
{
    const JsonValue* value = member(object, name);
    if (value == NULL)
    {
        if (!required) return true;
        error = std::string("missing QoS field: ") + name;
        return false;
    }
    if (value->kind != JsonKind::Integer)
    {
        error = std::string("QoS field '") + name + "' must be an integer";
        return false;
    }
    output = value->integer_value;
    return true;
}

bool duration_value(const JsonValue& value, DDS_Duration_t& output, std::string& error)
{
    if (value.kind == JsonKind::String)
    {
        if (value.string_value != "INFINITE")
        {
            error = "Duration string must be INFINITE";
            return false;
        }
        output.sec = DDS_DURATION_INFINITE_SEC;
        output.nanosec = DDS_DURATION_INFINITE_NSEC;
        return true;
    }
    if (value.kind != JsonKind::Object)
    {
        error = "Duration must be INFINITE or a JSON object";
        return false;
    }
    if (!known_fields(value, {"milliseconds", "sec", "nanosec"}, "duration", error)) return false;
    const JsonValue* milliseconds = member(value, "milliseconds");
    const JsonValue* seconds = member(value, "sec");
    const JsonValue* nanoseconds = member(value, "nanosec");
    if (milliseconds != NULL)
    {
        if (seconds != NULL || nanoseconds != NULL || milliseconds->kind != JsonKind::Integer || milliseconds->integer_value < 0)
        {
            error = "Duration milliseconds must be one non-negative integer field";
            return false;
        }
        const unsigned long long value_ms = static_cast<unsigned long long>(milliseconds->integer_value);
        const unsigned long long seconds_value = value_ms / 1000;
        if (seconds_value > static_cast<unsigned long long>((std::numeric_limits<DDS_Long>::max)()))
        {
            error = "Duration milliseconds is out of range";
            return false;
        }
        output.sec = static_cast<DDS_Long>(seconds_value);
        output.nanosec = static_cast<DDS_ULong>((value_ms % 1000) * 1000000ULL);
        return true;
    }
    if (seconds == NULL || seconds->kind != JsonKind::Integer || seconds->integer_value < 0 ||
        seconds->integer_value > static_cast<long long>((std::numeric_limits<DDS_Long>::max)()))
    {
        error = "Duration sec must be a non-negative integer";
        return false;
    }
    long long nanos = 0;
    if (nanoseconds != NULL)
    {
        if (nanoseconds->kind != JsonKind::Integer) { error = "Duration nanosec must be an integer"; return false; }
        nanos = nanoseconds->integer_value;
    }
    if (nanos < 0 || nanos >= 1000000000LL)
    {
        error = "Duration nanosec must be between 0 and 999999999";
        return false;
    }
    output.sec = static_cast<DDS_Long>(seconds->integer_value);
    output.nanosec = static_cast<DDS_ULong>(nanos);
    return true;
}

bool is_zero(const DDS_Duration_t& value)
{
    return value.sec == DDS_DURATION_ZERO_SEC && value.nanosec == DDS_DURATION_ZERO_NSEC;
}

bool is_infinite(const DDS_Duration_t& value)
{
    return value.sec == DDS_DURATION_INFINITE_SEC && value.nanosec == DDS_DURATION_INFINITE_NSEC;
}

unsigned long long finite_nanoseconds(const DDS_Duration_t& value)
{
    return static_cast<unsigned long long>(value.sec) * 1000000000ULL + value.nanosec;
}

bool apply_reliability(const JsonValue* policy, DDS_ReliabilityQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "reliability", error) ||
        !known_fields(*policy, {"kind", "max_blocking_time"}, "qos.reliability", error)) return false;
    const JsonValue* kind_value = member(*policy, "kind");
    if (kind_value != NULL)
    {
        if (kind_value->kind != JsonKind::String) { error = "qos.reliability.kind must be a string"; return false; }
        if (kind_value->string_value == "BEST_EFFORT") qos.kind = DDS_BEST_EFFORT_RELIABILITY_QOS;
        else if (kind_value->string_value == "RELIABLE") qos.kind = DDS_RELIABLE_RELIABILITY_QOS;
        else { error = "qos.reliability.kind must be BEST_EFFORT or RELIABLE"; return false; }
    }
    const JsonValue* blocking = member(*policy, "max_blocking_time");
    return blocking == NULL || duration_value(*blocking, qos.max_blocking_time, error);
}

bool apply_durability(const JsonValue* policy, DDS_DurabilityQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "durability", error) ||
        !known_fields(*policy, {"kind"}, "qos.durability", error)) return false;
    std::string kind;
    if (!string_field(*policy, "kind", kind, error)) return false;
    if (kind == "VOLATILE") qos.kind = DDS_VOLATILE_DURABILITY_QOS;
    else if (kind == "TRANSIENT_LOCAL") qos.kind = DDS_TRANSIENT_LOCAL_DURABILITY_QOS;
    else if (kind == "TRANSIENT" || kind == "PERSISTENT")
    {
        error = "qos.durability.kind " + kind + " is not implemented by ZRDDS 2.5.0";
        return false;
    }
    else { error = "qos.durability.kind must be VOLATILE or TRANSIENT_LOCAL"; return false; }
    return true;
}

bool apply_history(const JsonValue* policy, DDS_HistoryQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "history", error) ||
        !known_fields(*policy, {"kind", "depth"}, "qos.history", error)) return false;
    const JsonValue* kind_value = member(*policy, "kind");
    if (kind_value != NULL)
    {
        if (kind_value->kind != JsonKind::String) { error = "qos.history.kind must be a string"; return false; }
        if (kind_value->string_value == "KEEP_LAST") qos.kind = DDS_KEEP_LAST_HISTORY_QOS;
        else if (kind_value->string_value == "KEEP_ALL") qos.kind = DDS_KEEP_ALL_HISTORY_QOS;
        else { error = "qos.history.kind must be KEEP_LAST or KEEP_ALL"; return false; }
    }
    long long depth = qos.depth;
    if (!integer_field(*policy, "depth", depth, false, error)) return false;
    if (member(*policy, "depth") != NULL)
    {
        if (depth <= 0 || depth > (std::numeric_limits<DDS_Long>::max)())
        {
            error = "qos.history.depth must be a positive 32-bit integer";
            return false;
        }
        qos.depth = static_cast<DDS_Long>(depth);
    }
    return true;
}

bool limit_value(const JsonValue& value, DDS_Long& output, const std::string& path, std::string& error)
{
    if (value.kind == JsonKind::String && value.string_value == "UNLIMITED")
    {
        output = LENGTH_UNLIMITED;
        return true;
    }
    if (value.kind != JsonKind::Integer || value.integer_value <= 0 ||
        value.integer_value > (std::numeric_limits<DDS_Long>::max)())
    {
        error = path + " must be UNLIMITED or a positive 32-bit integer";
        return false;
    }
    output = static_cast<DDS_Long>(value.integer_value);
    return true;
}

bool apply_resource_limits(const JsonValue* policy, DDS_ResourceLimitsQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "resource_limits", error) ||
        !known_fields(*policy, {"max_samples", "max_instances", "max_samples_per_instance", "initial_samples"},
                      "qos.resource_limits", error)) return false;
    const char* limits[] = {"max_samples", "max_instances", "max_samples_per_instance"};
    DDS_Long* targets[] = {&qos.max_samples, &qos.max_instances, &qos.max_samples_per_instance};
    for (int index = 0; index < 3; ++index)
    {
        const JsonValue* value = member(*policy, limits[index]);
        if (value != NULL && !limit_value(*value, *targets[index], std::string("qos.resource_limits.") + limits[index], error))
            return false;
    }
    const JsonValue* initial = member(*policy, "initial_samples");
    if (initial != NULL)
    {
        if (initial->kind != JsonKind::Integer || initial->integer_value < 0 ||
            initial->integer_value > (std::numeric_limits<DDS_Long>::max)())
        {
            error = "qos.resource_limits.initial_samples must be a non-negative 32-bit integer";
            return false;
        }
        qos.initial_samples = static_cast<DDS_Long>(initial->integer_value);
    }
    return true;
}

bool validate_history_resources(
    const DDS_HistoryQosPolicy& history,
    const DDS_ResourceLimitsQosPolicy& limits,
    std::string& error)
{
    if (limits.max_samples != LENGTH_UNLIMITED &&
        limits.max_samples_per_instance != LENGTH_UNLIMITED &&
        limits.max_samples < limits.max_samples_per_instance)
    {
        error = "qos.resource_limits.max_samples must be >= max_samples_per_instance";
        return false;
    }
    if (history.kind == DDS_KEEP_LAST_HISTORY_QOS &&
        limits.max_samples_per_instance != LENGTH_UNLIMITED &&
        history.depth > limits.max_samples_per_instance)
    {
        error = "qos.history.depth must be <= resource_limits.max_samples_per_instance";
        return false;
    }
    return true;
}

#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
bool apply_deadline(const JsonValue* policy, DDS_DeadlineQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "deadline", error) ||
        !known_fields(*policy, {"period"}, "qos.deadline", error)) return false;
    const JsonValue* period = member(*policy, "period");
    if (period == NULL) { error = "missing QoS field: deadline.period"; return false; }
    return duration_value(*period, qos.period, error);
}
#endif

#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
bool apply_liveliness(const JsonValue* policy, DDS_LivelinessQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "liveliness", error) ||
        !known_fields(*policy, {"kind", "lease_duration"}, "qos.liveliness", error)) return false;
    const JsonValue* kind = member(*policy, "kind");
    if (kind != NULL)
    {
        if (kind->kind != JsonKind::String) { error = "qos.liveliness.kind must be a string"; return false; }
        if (kind->string_value == "AUTOMATIC") qos.kind = DDS_AUTOMATIC_LIVELINESS_QOS;
        else if (kind->string_value == "MANUAL_BY_PARTICIPANT" ||
                 kind->string_value == "MANUAL_BY_TOPIC")
        {
            error = "manual LIVELINESS is not enabled in phase one because its assert_liveliness operation is not exposed";
            return false;
        }
        else { error = "qos.liveliness.kind must be AUTOMATIC in phase one"; return false; }
    }
    const JsonValue* lease = member(*policy, "lease_duration");
    if (lease != NULL && !duration_value(*lease, qos.lease_duration, error)) return false;
    if (!is_infinite(qos.lease_duration) && is_zero(qos.lease_duration))
    {
        error = "qos.liveliness.lease_duration must be positive or INFINITE";
        return false;
    }
    return true;
}
#endif

#ifdef _ZRDDS_INCLUDE_LIFESPAN_QOS
bool apply_lifespan(const JsonValue* policy, DDS_LifespanQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "lifespan", error) ||
        !known_fields(*policy, {"duration"}, "qos.lifespan", error)) return false;
    const JsonValue* duration = member(*policy, "duration");
    if (duration == NULL) { error = "missing QoS field: lifespan.duration"; return false; }
    if (!duration_value(*duration, qos.duration, error)) return false;
    if (!is_infinite(qos.duration) && is_zero(qos.duration))
    {
        error = "qos.lifespan.duration must be positive or INFINITE";
        return false;
    }
    return true;
}
#endif

#ifdef _ZRDDS_INCLUDE_TIME_BASED_FILTER_QOS
bool apply_time_filter(const JsonValue* policy, DDS_TimeBasedFilterQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "time_based_filter", error) ||
        !known_fields(*policy, {"minimum_separation"}, "qos.time_based_filter", error)) return false;
    const JsonValue* separation = member(*policy, "minimum_separation");
    if (separation == NULL) { error = "missing QoS field: time_based_filter.minimum_separation"; return false; }
    if (!duration_value(*separation, qos.minimum_separation, error)) return false;
    if (is_infinite(qos.minimum_separation))
    {
        error = "qos.time_based_filter.minimum_separation cannot be INFINITE";
        return false;
    }
    return true;
}
#endif

#ifdef _ZRDDS_INCLUDE_PARTITION_QOS
bool apply_partition(const JsonValue* policy, DDS_PartitionQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "partition", error) ||
        !known_fields(*policy, {"names"}, "qos.partition", error)) return false;
    const JsonValue* names = member(*policy, "names");
    if (names == NULL || names->kind != JsonKind::Array)
    {
        error = "qos.partition.names must be a string array";
        return false;
    }
    if (names->array_value.size() > 64)
    {
        error = "qos.partition.names cannot contain more than 64 entries";
        return false;
    }
    if (!qos.name.ensure_length(
            static_cast<DDS_ULong>(names->array_value.size()),
            static_cast<DDS_ULong>(names->array_value.size())))
    {
        error = "failed to allocate qos.partition.names";
        return false;
    }
    for (std::size_t index = 0; index < names->array_value.size(); ++index)
    {
        const JsonValue& value = names->array_value[index];
        if (value.kind != JsonKind::String || value.string_value.size() > 200)
        {
            error = "each qos.partition.names item must be a string no longer than 200 bytes";
            return false;
        }
        for (std::size_t offset = 0; offset < value.string_value.size(); ++offset)
            if (static_cast<unsigned char>(value.string_value[offset]) < 0x20)
            {
                error = "qos.partition.names cannot contain control characters";
                return false;
            }
        // ZRDDS StringSeq::set_at 的第二个参数是指针左值引用，不能直接传 c_str() 临时表达式。
        const DDS_Char* partition_name = value.string_value.c_str();
        if (!qos.name.set_at(static_cast<DDS_ULong>(index), partition_name))
        {
            error = "failed to copy qos.partition.names";
            return false;
        }
    }
    return true;
}
#endif

bool apply_publish_mode(const JsonValue* policy, DDS_PublishModeQosPolicy& qos, std::string& error)
{
    if (policy == NULL) return true;
    if (!policy_object(policy, "publish_mode", error) ||
        !known_fields(*policy, {"kind"}, "qos.publish_mode", error)) return false;
    std::string kind;
    if (!string_field(*policy, "kind", kind, error)) return false;
    if (kind == "SYNCHRONOUS") qos.kind = DDS_SYNCHRONOUS_PUBLISH_MODE_QOS;
    else if (kind == "ASYNCHRONOUS") qos.kind = DDS_ASYNCHRONOUS_PUBLISH_MODE_QOS;
    else { error = "qos.publish_mode.kind must be SYNCHRONOUS or ASYNCHRONOUS"; return false; }
    return true;
}

std::string duration_json(const DDS_Duration_t& value)
{
    if (is_infinite(value)) return "\"INFINITE\"";
    return "{\"sec\":" + std::to_string(value.sec) +
        ",\"nanosec\":" + std::to_string(value.nanosec) + "}";
}

std::string reliability_kind(DDS_ReliabilityQosPolicyKind kind)
{
    return kind == DDS_RELIABLE_RELIABILITY_QOS ? "RELIABLE" : "BEST_EFFORT";
}

std::string durability_kind(DDS_DurabilityQosPolicyKind kind)
{
    switch (kind)
    {
    case DDS_TRANSIENT_LOCAL_DURABILITY_QOS: return "TRANSIENT_LOCAL";
    case DDS_TRANSIENT_DURABILITY_QOS: return "TRANSIENT";
    case DDS_PERSISTENT_DURABILITY_QOS: return "PERSISTENT";
    default: return "VOLATILE";
    }
}

std::string history_kind(DDS_HistoryQosPolicyKind kind)
{
    return kind == DDS_KEEP_ALL_HISTORY_QOS ? "KEEP_ALL" : "KEEP_LAST";
}

std::string limit_json(DDS_Long value)
{
    return value == LENGTH_UNLIMITED ? "\"UNLIMITED\"" : std::to_string(value);
}

std::string reliability_json(const DDS_ReliabilityQosPolicy& qos)
{
    return "{\"kind\":\"" + reliability_kind(qos.kind) +
        "\",\"max_blocking_time\":" + duration_json(qos.max_blocking_time) + "}";
}

std::string durability_json(const DDS_DurabilityQosPolicy& qos)
{
    return "{\"kind\":\"" + durability_kind(qos.kind) + "\"}";
}

std::string history_json(const DDS_HistoryQosPolicy& qos)
{
    return "{\"kind\":\"" + history_kind(qos.kind) +
        "\",\"depth\":" + std::to_string(qos.depth) + "}";
}

std::string resource_json(const DDS_ResourceLimitsQosPolicy& qos)
{
    return "{\"max_samples\":" + limit_json(qos.max_samples) +
        ",\"max_instances\":" + limit_json(qos.max_instances) +
        ",\"max_samples_per_instance\":" + limit_json(qos.max_samples_per_instance) +
        ",\"initial_samples\":" + std::to_string(qos.initial_samples) + "}";
}

void append_policy(std::string& output, bool& first, const char* name, const std::string& value)
{
    if (!first) output += ",";
    first = false;
    output += "\"" + std::string(name) + "\":" + value;
}

#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
std::string liveliness_kind(DDS_LivelinessQosPolicyKind kind)
{
    if (kind == DDS_MANUAL_BY_PARTICIPANT_LIVELINESS_QOS) return "MANUAL_BY_PARTICIPANT";
    if (kind == DDS_MANUAL_BY_TOPIC_LIVELINESS_QOS) return "MANUAL_BY_TOPIC";
    return "AUTOMATIC";
}
#endif

#ifdef _ZRDDS_INCLUDE_PARTITION_QOS
std::string partition_json(const DDS_PartitionQosPolicy& qos)
{
    std::string output = "{\"names\":[";
    for (DDS_ULong index = 0; index < qos.name.length(); ++index)
    {
        if (index != 0) output += ",";
        const char* value = qos.name[index];
        output += "\"" + ServiceUtils::escape_json(value == NULL ? "" : value) + "\"";
    }
    return output + "]}";
}
#endif
} // namespace

namespace QosConfig
{
bool apply_topic(const std::string& json, DDS_TopicQos& qos, std::string& error)
{
    JsonValue root;
    if (!parse_root(json, root, error) ||
        !known_fields(root, {"reliability", "durability", "history", "resource_limits", "deadline", "liveliness", "lifespan"}, "qos", error)) return false;
    if (!apply_reliability(member(root, "reliability"), qos.reliability, error) ||
        !apply_durability(member(root, "durability"), qos.durability, error) ||
        !apply_history(member(root, "history"), qos.history, error) ||
        !apply_resource_limits(member(root, "resource_limits"), qos.resource_limits, error)) return false;
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    if (!apply_deadline(member(root, "deadline"), qos.deadline, error)) return false;
#else
    if (member(root, "deadline") != NULL) { error = "DEADLINE is not enabled in this ZRDDS build"; return false; }
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    if (!apply_liveliness(member(root, "liveliness"), qos.liveliness, error)) return false;
#else
    if (member(root, "liveliness") != NULL) { error = "LIVELINESS is not enabled in this ZRDDS build"; return false; }
#endif
#ifdef _ZRDDS_INCLUDE_LIFESPAN_QOS
    if (!apply_lifespan(member(root, "lifespan"), qos.lifespan, error)) return false;
#else
    if (member(root, "lifespan") != NULL) { error = "LIFESPAN is not enabled in this ZRDDS build"; return false; }
#endif
    return validate_history_resources(qos.history, qos.resource_limits, error);
}

bool apply_publisher(const std::string& json, DDS_PublisherQos& qos, std::string& error)
{
    JsonValue root;
    if (!parse_root(json, root, error) || !known_fields(root, {"partition"}, "qos", error)) return false;
#ifdef _ZRDDS_INCLUDE_PARTITION_QOS
    return apply_partition(member(root, "partition"), qos.partition, error);
#else
    if (member(root, "partition") != NULL) { error = "PARTITION is not enabled in this ZRDDS build"; return false; }
    return true;
#endif
}

bool apply_subscriber(const std::string& json, DDS_SubscriberQos& qos, std::string& error)
{
    JsonValue root;
    if (!parse_root(json, root, error) || !known_fields(root, {"partition"}, "qos", error)) return false;
#ifdef _ZRDDS_INCLUDE_PARTITION_QOS
    return apply_partition(member(root, "partition"), qos.partition, error);
#else
    if (member(root, "partition") != NULL) { error = "PARTITION is not enabled in this ZRDDS build"; return false; }
    return true;
#endif
}

bool apply_writer(const std::string& json, DDS_DataWriterQos& qos, std::string& error)
{
    JsonValue root;
    if (!parse_root(json, root, error) ||
        !known_fields(root, {"reliability", "durability", "history", "resource_limits", "deadline", "liveliness", "lifespan", "publish_mode"}, "qos", error)) return false;
    if (!apply_reliability(member(root, "reliability"), qos.reliability, error) ||
        !apply_durability(member(root, "durability"), qos.durability, error) ||
        !apply_history(member(root, "history"), qos.history, error) ||
        !apply_resource_limits(member(root, "resource_limits"), qos.resource_limits, error) ||
        !apply_publish_mode(member(root, "publish_mode"), qos.publish_mode, error)) return false;
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    if (!apply_deadline(member(root, "deadline"), qos.deadline, error)) return false;
#else
    if (member(root, "deadline") != NULL) { error = "DEADLINE is not enabled in this ZRDDS build"; return false; }
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    if (!apply_liveliness(member(root, "liveliness"), qos.liveliness, error)) return false;
#else
    if (member(root, "liveliness") != NULL) { error = "LIVELINESS is not enabled in this ZRDDS build"; return false; }
#endif
#ifdef _ZRDDS_INCLUDE_LIFESPAN_QOS
    if (!apply_lifespan(member(root, "lifespan"), qos.lifespan, error)) return false;
#else
    if (member(root, "lifespan") != NULL) { error = "LIFESPAN is not enabled in this ZRDDS build"; return false; }
#endif
    return validate_history_resources(qos.history, qos.resource_limits, error);
}

bool apply_reader(const std::string& json, DDS_DataReaderQos& qos, std::string& error)
{
    JsonValue root;
    if (!parse_root(json, root, error) ||
        !known_fields(root, {"reliability", "durability", "history", "resource_limits", "deadline", "liveliness", "time_based_filter"}, "qos", error)) return false;
    if (!apply_reliability(member(root, "reliability"), qos.reliability, error) ||
        !apply_durability(member(root, "durability"), qos.durability, error) ||
        !apply_history(member(root, "history"), qos.history, error) ||
        !apply_resource_limits(member(root, "resource_limits"), qos.resource_limits, error)) return false;
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    if (!apply_deadline(member(root, "deadline"), qos.deadline, error)) return false;
#else
    if (member(root, "deadline") != NULL) { error = "DEADLINE is not enabled in this ZRDDS build"; return false; }
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    if (!apply_liveliness(member(root, "liveliness"), qos.liveliness, error)) return false;
#else
    if (member(root, "liveliness") != NULL) { error = "LIVELINESS is not enabled in this ZRDDS build"; return false; }
#endif
#ifdef _ZRDDS_INCLUDE_TIME_BASED_FILTER_QOS
    if (!apply_time_filter(member(root, "time_based_filter"), qos.time_based_filter, error)) return false;
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    if (!is_infinite(qos.deadline.period) &&
        finite_nanoseconds(qos.time_based_filter.minimum_separation) > finite_nanoseconds(qos.deadline.period))
    {
        error = "qos.time_based_filter.minimum_separation must be <= deadline.period";
        return false;
    }
#endif
#else
    if (member(root, "time_based_filter") != NULL) { error = "TIME_BASED_FILTER is not enabled in this ZRDDS build"; return false; }
#endif
    return validate_history_resources(qos.history, qos.resource_limits, error);
}

std::string topic_to_json(const DDS_TopicQos& qos)
{
    std::string output = "{";
    bool first = true;
    append_policy(output, first, "reliability", reliability_json(qos.reliability));
    append_policy(output, first, "durability", durability_json(qos.durability));
    append_policy(output, first, "history", history_json(qos.history));
    append_policy(output, first, "resource_limits", resource_json(qos.resource_limits));
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    append_policy(output, first, "deadline", "{\"period\":" + duration_json(qos.deadline.period) + "}");
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    append_policy(output, first, "liveliness", "{\"kind\":\"" + liveliness_kind(qos.liveliness.kind) + "\",\"lease_duration\":" + duration_json(qos.liveliness.lease_duration) + "}");
#endif
#ifdef _ZRDDS_INCLUDE_LIFESPAN_QOS
    append_policy(output, first, "lifespan", "{\"duration\":" + duration_json(qos.lifespan.duration) + "}");
#endif
    return output + "}";
}

std::string publisher_to_json(const DDS_PublisherQos& qos)
{
#ifdef _ZRDDS_INCLUDE_PARTITION_QOS
    return "{\"partition\":" + partition_json(qos.partition) + "}";
#else
    (void)qos;
    return "{}";
#endif
}

std::string subscriber_to_json(const DDS_SubscriberQos& qos)
{
#ifdef _ZRDDS_INCLUDE_PARTITION_QOS
    return "{\"partition\":" + partition_json(qos.partition) + "}";
#else
    (void)qos;
    return "{}";
#endif
}

std::string writer_to_json(const DDS_DataWriterQos& qos)
{
    std::string output = "{";
    bool first = true;
    append_policy(output, first, "reliability", reliability_json(qos.reliability));
    append_policy(output, first, "durability", durability_json(qos.durability));
    append_policy(output, first, "history", history_json(qos.history));
    append_policy(output, first, "resource_limits", resource_json(qos.resource_limits));
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    append_policy(output, first, "deadline", "{\"period\":" + duration_json(qos.deadline.period) + "}");
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    append_policy(output, first, "liveliness", "{\"kind\":\"" + liveliness_kind(qos.liveliness.kind) + "\",\"lease_duration\":" + duration_json(qos.liveliness.lease_duration) + "}");
#endif
#ifdef _ZRDDS_INCLUDE_LIFESPAN_QOS
    append_policy(output, first, "lifespan", "{\"duration\":" + duration_json(qos.lifespan.duration) + "}");
#endif
    append_policy(output, first, "publish_mode", "{\"kind\":\"" +
        std::string(qos.publish_mode.kind == DDS_ASYNCHRONOUS_PUBLISH_MODE_QOS ? "ASYNCHRONOUS" : "SYNCHRONOUS") + "\"}");
    return output + "}";
}

std::string reader_to_json(const DDS_DataReaderQos& qos)
{
    std::string output = "{";
    bool first = true;
    append_policy(output, first, "reliability", reliability_json(qos.reliability));
    append_policy(output, first, "durability", durability_json(qos.durability));
    append_policy(output, first, "history", history_json(qos.history));
    append_policy(output, first, "resource_limits", resource_json(qos.resource_limits));
#ifdef _ZRDDS_INCLUDE_DEADLINE_QOS
    append_policy(output, first, "deadline", "{\"period\":" + duration_json(qos.deadline.period) + "}");
#endif
#ifdef _ZRDDS_INCLUDE_LIVELINESS_QOS
    append_policy(output, first, "liveliness", "{\"kind\":\"" + liveliness_kind(qos.liveliness.kind) + "\",\"lease_duration\":" + duration_json(qos.liveliness.lease_duration) + "}");
#endif
#ifdef _ZRDDS_INCLUDE_TIME_BASED_FILTER_QOS
    append_policy(output, first, "time_based_filter", "{\"minimum_separation\":" + duration_json(qos.time_based_filter.minimum_separation) + "}");
#endif
    return output + "}";
}

std::string policy_name(DDS_QosPolicyId_t policy_id)
{
    switch (policy_id)
    {
    case DDS_DURABILITY_QOS_POLICY_ID: return "DURABILITY";
    case DDS_DEADLINE_QOS_POLICY_ID: return "DEADLINE";
    case DDS_LIVELINESS_QOS_POLICY_ID: return "LIVELINESS";
    case DDS_TIMEBASEDFILTER_QOS_POLICY_ID: return "TIME_BASED_FILTER";
    case DDS_PARTITION_QOS_POLICY_ID: return "PARTITION";
    case DDS_RELIABILITY_QOS_POLICY_ID: return "RELIABILITY";
    case DDS_HISTORY_QOS_POLICY_ID: return "HISTORY";
    case DDS_RESOURCELIMITS_QOS_POLICY_ID: return "RESOURCE_LIMITS";
    case DDS_LIFESPAN_QOS_POLICY_ID: return "LIFESPAN";
    case DDS_INVALID_QOS_POLICY_ID: return "NONE";
    default: return "UNKNOWN";
    }
}
} // namespace QosConfig
