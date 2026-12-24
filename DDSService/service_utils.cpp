// DDSService 通用工具模块 service_utils.cpp
/*
  职责：
  - 实现与业务状态无关的字符串转义、编码转换和名称校验；
  - 为 Participant、Topic、TypeAdapter 和 IDL Pipeline 提供统一行为；
  - 消除各模块自行复制工具函数造成的规则差异。
*/
#include "service_utils.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace ServiceUtils
{
std::string escape_json(const std::string& value)
{
    std::string result;
    for (unsigned char ch : value)
    {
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
            if (ch >= 0x20)
                result += static_cast<char>(ch);
            break;
        }
    }
    return result;
}

std::wstring utf8_to_wide(const std::string& value)
{
    if (value.empty())
        return std::wstring();

    const int size = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()), NULL, 0);
    if (size <= 0)
        return std::wstring();

    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            &result[0], size) != size)
        return std::wstring();
    return result;
}

std::string wide_to_utf8(const std::wstring& value)
{
    if (value.empty())
        return std::string();

    const int size = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), NULL, 0, NULL, NULL);
    if (size <= 0)
        return std::string();

    std::string result(static_cast<std::size_t>(size), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, 0, value.data(), static_cast<int>(value.size()),
            &result[0], size, NULL, NULL) != size)
        return std::string();
    return result;
}

bool valid_topic_name(const std::string& name)
{
    if (name.empty() || name.size() > 200)
        return false;

    for (unsigned char ch : name)
    {
        if (!((ch >= 'A' && ch <= 'Z') ||
              (ch >= 'a' && ch <= 'z') ||
              (ch >= '0' && ch <= '9') ||
              ch == '_' || ch == '-' || ch == '.' || ch == ':'))
            return false;
    }
    return true;
}

bool valid_type_name(const std::string& name)
{
    if (name.empty() || name.size() > 200)
        return false;

    std::size_t position = 0;
    while (position < name.size())
    {
        // 每一段的首字符必须是字母或下划线。
        const unsigned char first = static_cast<unsigned char>(name[position]);
        if (!((first >= 'A' && first <= 'Z') ||
              (first >= 'a' && first <= 'z') || first == '_'))
            return false;
        ++position;

        // 后续字符可以额外包含数字。
        while (position < name.size())
        {
            const unsigned char ch = static_cast<unsigned char>(name[position]);
            if (!((ch >= 'A' && ch <= 'Z') ||
                  (ch >= 'a' && ch <= 'z') ||
                  (ch >= '0' && ch <= '9') || ch == '_'))
                break;
            ++position;
        }

        if (position == name.size())
            return true;
        if (position + 1 >= name.size() ||
            name[position] != ':' || name[position + 1] != ':')
            return false;
        position += 2;
    }
    return false;
}
} // namespace ServiceUtils
