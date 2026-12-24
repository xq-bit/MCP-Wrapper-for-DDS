"""保留给 MCP/模型 API 链路冒烟测试的少量非 DDS 演示工具。"""


def register_utility_tools(mcp) -> None:
    """注册不访问 DDSService 的最小工具，用于单独验证 MCP/模型 API 链路。"""
    @mcp.tool()
    def get_sensor_status(sensor_id: int) -> dict:
        """从固定演示数据中查询传感器；该工具不代表真实 DDS 数据。"""
        sensors = {
            1: {"id": 1, "value": 23.5, "name": "sensor-001", "state": "online"},
            2: {"id": 2, "value": 28.1, "name": "sensor-002", "state": "online"},
        }
        return sensors.get(
            sensor_id,
            {"id": sensor_id, "value": None, "name": None, "state": "unknown"},
        )

    @mcp.tool()
    def add_numbers(a: float, b: float) -> float:
        """返回两个数的和，用于验证最小工具调用链路。"""
        return a + b
