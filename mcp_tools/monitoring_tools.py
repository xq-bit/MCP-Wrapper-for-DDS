"""DDSService 资源监控 FastMCP 工具。"""

from __future__ import annotations


def register_monitoring_tools(mcp, dds_service) -> None:
    """注册统一资源监控查询工具。"""

    @mcp.tool()
    def get_resource_metrics() -> dict:
        """查询 DDSService 的进程占用、DDS 实体、任务队列、事件缓存和操作统计。"""
        return dds_service.request("get_resource_metrics")
