// 发现接口辅助：把原生 DDS 标识转换成可传输的十六进制字符串。
// 标识用于展示和区分同名实体，不是本地实体 ID，也不推导 IP 地址或机器归属。
#pragma once
#include "InstanceHandle_t.h"
#include <string>

namespace DiscoveryUtils
{
inline std::string handle_text(const DDS_InstanceHandle_t& handle)
{
    if (!handle.valid) return "";
    static const char digits[] = "0123456789abcdef";
    std::string text;
    for (unsigned char byte : handle.value)
    {
        text += digits[byte >> 4];
        text += digits[byte & 15];
    }
    return text;
}
}
