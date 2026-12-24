// TypeAdapter 代码生成接口 adapter_code_generator.h
/*
  职责：
  - 根据已校验的 IDL Schema 生成固定 TypeAdapter C ABI 头文件；
  - 生成独立 adapter_entry.cpp；
  - 生成 JSON 语法解析、类型范围校验和强类型样本转换；
  - 不修改 zrddsgen 产物。
*/
#pragma once

#include <string>

#include "idl_adapter_schema.h"

namespace IdlAdapter
{

std::string generate_adapter_header();
std::string generate_adapter_source(const Schema& schema);
// 生成供 DDSService 查询的字段元数据 JSON。该 JSON 只用于界面模板和校验，
// 不参与 DDS 序列化；真正的序列化代码仍由下方生成的强类型 C++ 完成。
std::string generate_adapter_schema_json(const Schema& schema);

} // namespace IdlAdapter
