"""常驻 DDSService 对应的统一 FastMCP 入口。

各项能力实现在 ``mcp_tools`` 模块中。本文件只创建 FastMCP 应用、配置到
DDSService 的传输地址并组合各模块，不包含任何具体 DDS 工具实现。
"""

from __future__ import annotations

import os
from config_loader import load_dotenv

load_dotenv()
from pathlib import Path

from mcp.server.fastmcp import FastMCP

from mcp_tools.adapter_tools import register_adapter_tools
from mcp_tools.domain_participant_tools import register_domain_participant_tools
from mcp_tools.idl_tools import register_idl_tools
from mcp_tools.monitoring_tools import register_monitoring_tools
from mcp_tools.publication_tools import register_publication_tools
from mcp_tools.service_client import DdsServiceClient
from mcp_tools.subscription_tools import register_subscription_tools
from mcp_tools.task_tools import register_task_tools
from mcp_tools.topic_tools import register_topic_tools
from mcp_tools.utility_tools import register_utility_tools


# FastMCP 负责从函数签名生成 JSON Schema、执行参数绑定以及 stdio JSON-RPC。
# 各模块通过 register_*_tools 向同一个实例注册，避免重复定义同名 MCP 工具。
mcp = FastMCP("dds-demo-tools")
DDS_SERVICE_HOST = os.getenv("DDS_SERVICE_HOST", "127.0.0.1")
DDS_SERVICE_PORT = int(os.getenv("DDS_SERVICE_PORT", "45890"))
UPLOAD_ROOT = (Path(__file__).resolve().parent / "uploads").resolve()

# 所有工具共享同一份连接配置；DdsServiceClient 每次请求建立短 TCP 连接，
# 但被访问的 C++ DDSService 及其中的 DDS 实体在整个测试期间持续存在。
dds_service = DdsServiceClient(DDS_SERVICE_HOST, DDS_SERVICE_PORT)

# server.py 是唯一组合根：所有模块只在这里注册一次，防止出现同名 MCP 工具。
register_domain_participant_tools(mcp, dds_service)
register_topic_tools(mcp, dds_service)
# 类型注册是 Topic 创建时的内部步骤，不作为用户可见 MCP 工具暴露。
register_adapter_tools(mcp, dds_service)
register_idl_tools(mcp, dds_service, UPLOAD_ROOT)
register_publication_tools(mcp, dds_service)
register_subscription_tools(mcp, dds_service)
register_task_tools(mcp, dds_service)
register_monitoring_tools(mcp, dds_service)
register_utility_tools(mcp)


if __name__ == "__main__":
    # 默认使用 stdio transport，与 client.py 的 StdioServerParameters 对应。
    mcp.run()
