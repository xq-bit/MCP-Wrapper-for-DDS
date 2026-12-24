"""数据类型接入与 TypeAdapter 生命周期的 FastMCP 工具模块。

本模块只完成类型名称校验、工作目录定位和 TCP 命令转发；DLL ABI 校验、类型注册
以及 Topic 引用检查都由常驻 DDSService 负责。Participant 注册由 create_topic 自动完成。
"""

from pathlib import Path
import re


TYPE_NAME_PATTERN = re.compile(r"^[A-Za-z_][A-Za-z0-9_]{0,199}$")
PROJECT_ROOT = Path(__file__).resolve().parent.parent


def register_adapter_tools(mcp, dds_service) -> None:
    """注册数据类型接入、查询和卸载工具。

    Python 层只校验参数形状；DLL ABI、类型重复以及 Topic 引用等权威校验均由
    DDSService 的 TypeAdapterManager 完成，Topic 创建时由后端自动注册类型。
    """
    @mcp.tool()
    def load_type_adapter(type_name: str) -> dict:
        """按数据类型名称接入 work/<类型名> 下生成的 DLL。"""
        if not isinstance(type_name, str) or not TYPE_NAME_PATTERN.fullmatch(type_name.strip()):
            raise ValueError("type_name 必须是合法的 IDL 类型名称")
        type_name = type_name.strip()
        dll_path = PROJECT_ROOT / "work" / type_name / f"ZrddsTypeAdapter_{type_name}.dll"
        if not dll_path.is_file():
            raise ValueError(f"工作目录中未找到类型 {type_name} 对应的 TypeAdapter DLL")
        return dds_service.request("load_adapter", str(dll_path))

    @mcp.tool()
    def get_type_adapter_status() -> dict:
        """查询 DDSService 当前加载的 TypeAdapter。"""
        return dds_service.request("adapter_status")

    @mcp.tool()
    def get_type_adapter_schema(type_name: str = "") -> dict:
        """查询 TypeAdapter 的字段结构，用于生成与类型匹配的 JSON 样本。"""
        if not isinstance(type_name, str) or any(ch.isspace() for ch in type_name):
            raise ValueError("type_name 必须是空字符串或非空单行标识")
        return dds_service.request("adapter_schema", type_name.strip())

    @mcp.tool()
    def unload_type_adapter(type_name: str) -> dict:
        """卸载 type_name 指定的 TypeAdapter；仍被 Topic 引用时操作失败。"""
        if not isinstance(type_name, str) or not type_name.strip():
            raise ValueError("type_name 必须是非空字符串")
        return dds_service.request("unload_adapter", type_name)
