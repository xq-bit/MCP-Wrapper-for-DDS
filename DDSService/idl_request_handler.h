// IDL 模块接口 idl_request_handler.h
/*
  职责：
  - 定义 PREPARE 请求的网络回调；
  - 为协议层提供定长数据接收和响应发送抽象。
*/
// IDL 模块 idl_request_handler.h/.cpp
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>

#include <cstddef>
#include <string>

class IdlRequestHandler
{
public:
    // 通过函数指针复用协议层的 socket I/O，并让 Pipeline 本身不依赖监听循环。
    typedef bool (*ReceiveAllCallback)(SOCKET client, char* buffer, std::size_t size);
    typedef bool (*SendLineCallback)(SOCKET client, const std::string& text);
    typedef void (*LogCallback)(const std::string& message);

    // header 格式为 ``PREPARE <UTF-8字节数> <request_id>``，不包含 Topic。
    // 返回 true 表示请求已完整接收并发送响应；false 表示协议或连接失败。
    static bool handle_prepare(
        SOCKET client,
        const std::string& header,
        ReceiveAllCallback receive_all,
        SendLineCallback send_line,
        LogCallback logger);
};
