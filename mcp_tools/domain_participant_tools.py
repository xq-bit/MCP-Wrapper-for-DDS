"""DDS 域与 DomainParticipant 的 FastMCP 工具模块。

模块不导入 ``server.py``，而由组合根通过 ``register_domain_participant_tools``
注入 FastMCP 注册器和 DDSService 传输对象，从而避免循环导入及重复工具定义。
"""

from typing import Optional


DOMAIN_ID_MIN = 0
DOMAIN_ID_MAX = 232


def _error(operation: str, code: str, message: str, **details) -> dict:
    """构造稳定的 MCP 参数错误结构，便于模型与自动化测试判断失败原因。"""
    response = {
        "ok": False,
        "status": "failed",
        "operation": operation,
        "error_code": code,
        "error": message,
        "retryable": False,
    }
    if details:
        response["details"] = details
    return response


def _valid_int(value) -> bool:
    """判断真正的整数；Python 的 bool 是 int 子类，因此需要显式排除。"""
    return isinstance(value, int) and not isinstance(value, bool)


def _domain_error(operation: str, domain_id) -> Optional[dict]:
    """返回 Domain ID 参数错误；合法时返回 None。"""
    if not _valid_int(domain_id) or not DOMAIN_ID_MIN <= domain_id <= DOMAIN_ID_MAX:
        return _error(
            operation,
            "INVALID_ARGUMENT",
            "domain_id must be an integer between 0 and 232",
            field="domain_id",
            minimum=DOMAIN_ID_MIN,
            maximum=DOMAIN_ID_MAX,
        )
    return None


def _participant_error(operation: str, participant_id) -> Optional[dict]:
    """返回本地 Participant ID 参数错误；合法时返回 None。"""
    if not _valid_int(participant_id) or participant_id <= 0:
        return _error(
            operation,
            "INVALID_ARGUMENT",
            "participant_id must be a positive integer",
            field="participant_id",
            minimum=1,
        )
    return None


def register_domain_participant_tools(mcp, dds_service) -> None:
    """Register first-phase domain/participant tools on a FastMCP-compatible host."""

    @mcp.tool()
    def list_dds_domains() -> dict:
        """列出 DDS 域及每个域中的本地 DomainParticipant 数量。"""
        return dds_service.request("list_domains")

    @mcp.tool()
    def create_domain_participant(domain_id: int) -> dict:
        """使用默认 QoS 在 domain_id 指定的 DDS 域中创建 DomainParticipant。"""
        operation = "create_domain_participant"
        validation = _domain_error(operation, domain_id)
        if validation:
            return validation
        return dds_service.request("create_participant", domain_id)

    @mcp.tool()
    def list_domain_participants(domain_id: Optional[int] = None) -> dict:
        """列出本地 DomainParticipant；可用 domain_id 筛选指定 DDS 域。"""
        operation = "list_domain_participants"
        if domain_id is not None:
            validation = _domain_error(operation, domain_id)
            if validation:
                return validation
        domain_filter = -1 if domain_id is None else domain_id
        return dds_service.request("list_participants", domain_filter)

    @mcp.tool()
    def get_domain_participant(participant_id: int) -> dict:
        """查询 participant_id 指定的 DomainParticipant 的域号、状态和实体数量。"""
        operation = "get_domain_participant"
        validation = _participant_error(operation, participant_id)
        if validation:
            return validation
        return dds_service.request("get_participant", participant_id)

    @mcp.tool()
    def get_domain_participant_entities(participant_id: int) -> dict:
        """列出 participant_id 指定的 DomainParticipant 拥有的各类本地实体 ID。"""
        operation = "get_domain_participant_entities"
        validation = _participant_error(operation, participant_id)
        if validation:
            return validation
        return dds_service.request("get_participant_entities", participant_id)

    @mcp.tool()
    def list_discovered_participants(participant_id: int) -> dict:
        """以指定本地参与者为观察者，查询同域内 DDS 发现的外部参与者。

        返回只读网络标识；外部参与者不分配本地 ID，不能用本地删除工具管理。
        发现缓存最终一致，网络可达与安全配置会影响结果。
        """
        error = _participant_error("list_discovered_participants", participant_id)
        if error:
            return error
        return dds_service.request("list_discovered_participants", participant_id)

    @mcp.tool()
    def delete_domain_participant(participant_id: int) -> dict:
        """删除 participant_id 指定的 DomainParticipant；它仍有下属实体时操作失败。"""
        operation = "delete_domain_participant"
        validation = _participant_error(operation, participant_id)
        if validation:
            return validation
        return dds_service.request("delete_participant", participant_id)
