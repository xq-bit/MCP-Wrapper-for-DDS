// IDL 模块 idl_request_handler.h/.cpp
/*
  职责：
  - 识别 PREPARE 请求；
  - 解析 IDL 长度；
  - 接收完整 IDL；
  - 将 IDL Pipeline 工作提交到异步任务队列；
  - 立即返回 accepted，并由任务接口提供最终生成结果；
  - 输出 PREPARE 日志
*/
#include "idl_request_handler.h"

#include <sstream>

#include "dds_service_registry.h"
#include "idl_pipeline_core.h"

bool IdlRequestHandler::handle_prepare(
    SOCKET client,
    const std::string& header,
    ReceiveAllCallback receive_all,
    SendLineCallback send_line,
    LogCallback logger)
{
    // 异步 PREPARE 必须携带 request_id，不再兼容旧 Topic/双长度请求格式。
    std::istringstream parser(header);
    std::string operation;
    std::size_t idl_size = 0;
    std::string request_id;
    const bool required_fields_present = static_cast<bool>(
        parser >> operation >> idl_size >> request_id);
    std::string extra;
    const bool valid_header = required_fields_present &&
        operation == "PREPARE" && !(parser >> extra);
    if (!valid_header || idl_size > IdlPipeline::MAX_IDL_SIZE)
    {
        send_line(client, "{\"ok\":false,\"stage\":\"request\",\"error\":\"invalid PREPARE request\"}");
        return false;
    }

    // 预先分配精确长度；IDL 可包含任意换行，不使用 receive_line 读取正文。
    std::string idl(idl_size, '\0');
    if (!idl.empty() && !receive_all(client, &idl[0], idl_size))
        return false;

    if (logger != NULL)
        logger("received PREPARE, idl_size=" + std::to_string(idl_size));
    if (!g_task_manager)
    {
        send_line(client, "{\"ok\":false,\"status\":\"failed\",\"error_code\":\"SERVICE_UNAVAILABLE\",\"error\":\"task manager is unavailable\"}");
        return true;
    }

    // TCP 连接只等待入队结果。zrddsgen 和 cl/link 在 worker 中执行，最终结果
    // 保存在 TaskManager，可用 get_task_status 或 wait_task 读取。
    const std::string accepted = g_task_manager->submit(
        "prepare_idl",
        request_id,
        idl,
        [idl](TaskContext& context) -> std::string
        {
            return IdlPipeline::prepare_idl(
                idl,
                [&context]() { return context.cancellation_requested(); },
                [&context](int progress) { context.report_progress(progress); });
        });
    send_line(client, accepted);
    return true;
}
