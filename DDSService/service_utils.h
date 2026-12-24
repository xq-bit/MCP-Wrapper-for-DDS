// DDSService 通用工具模块 service_utils.h
/*
  职责：
  - 提供 JSON 字符串转义；
  - 提供 UTF-8 与 Windows UTF-16 字符串转换；
  - 提供 Topic 名称和 IDL 类型名称的统一格式校验。

  本模块只包含无状态、无 DDS 实体依赖的通用函数，不保存任何资源，也不负责
  构造业务响应。某个 Manager 专用的序列化或生命周期逻辑应继续留在该 Manager。
*/
#pragma once

#include <string>

namespace ServiceUtils
{
// 将普通 UTF-8 文本转换为可安全放入 JSON 字符串字面量的内容。
// 返回值不包含外围双引号；低于 0x20 且没有标准转义形式的控制字符会被忽略。
std::string escape_json(const std::string& value);

// 把 UTF-8 字符串转换为 Windows API 使用的 UTF-16。
// 输入不是合法 UTF-8 时返回空字符串；合法的空输入同样返回空字符串。
std::wstring utf8_to_wide(const std::string& value);

// 把 Windows UTF-16 字符串转换回 UTF-8；转换失败时返回空字符串。
std::string wide_to_utf8(const std::wstring& value);

// 校验当前单行 TCP 协议支持的 Topic 名称：长度 1..200，允许字母、数字、
// 下划线、连字符、点和冒号，不允许空格与控制字符。
bool valid_topic_name(const std::string& name);

// 校验 IDL 类型名，支持 Identifier 和 Module::Identifier 形式。
bool valid_type_name(const std::string& name);
} // namespace ServiceUtils
