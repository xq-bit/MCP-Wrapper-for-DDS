"""IDL 提交与 TypeAdapter 产物生成的 FastMCP 工具模块。

Python 层限制文本大小和上传目录；类型解析、zrddsgen 与 DLL 编译全部由常驻
DDSService 的异步 IDL Pipeline 完成。生成阶段与 Topic 完全解耦。
"""

from __future__ import annotations

from pathlib import Path

from .task_tools import normalize_request_id

MAX_IDL_SIZE = 128 * 1024


def _prepare_idl_request(dds_service, idl_text: str, request_id: str = "") -> dict:
    """执行 MCP 层校验并把 IDL 异步提交给 DDSService。"""
    idl = idl_text.encode("utf-8")
    if len(idl) > MAX_IDL_SIZE:
        return {"ok": False, "stage": "validate", "error": "IDL 超过大小限制", "hint": "最大允许 128 KB"}
    return dds_service.prepare_idl(idl_text, normalize_request_id(request_id))


def register_idl_tools(mcp, dds_service, upload_root: Path) -> None:
    """注册“直接输入 IDL”和“读取上传文件”两种生成入口。"""
    @mcp.tool()
    def prepare_idl_for_dll(idl_text: str, request_id: str = "") -> dict:
        """根据 IDL 中的 struct 类型名生成并编译 TypeAdapter DLL。

        支持所有 ZRDDS 标量、string、enum、嵌套/继承 struct、数组、sequence、
        typedef 和 @Nested。目标类型是最后一个未标记 @Nested 的 struct。
        当前不支持 union、module、#include、@shared 和 @bitwidth。
        Topic 不属于 TypeAdapter 生成阶段，之后通过 create_topic 单独指定。
        """
        if not isinstance(idl_text, str):
            raise ValueError("idl_text 必须是字符串")
        return _prepare_idl_request(dds_service, idl_text, request_id)

    @mcp.tool()
    def prepare_uploaded_idl(path: str, request_id: str = "") -> dict:
        """根据上传 IDL 中的 struct 类型名生成并编译 TypeAdapter DLL。

        支持范围与 prepare_idl_for_dll 相同；目标类型是最后一个未标记
        @Nested 的 struct。
        上传文件名和 Topic 名称都不覆盖 IDL 内部的类型名；Topic 之后单独创建。
        """
        if not isinstance(path, str):
            raise ValueError("path 必须是字符串")
        # resolve 后检查父目录，防止使用 ``..`` 绕出允许的 uploads 目录。
        candidate = Path(path).resolve()
        if upload_root not in candidate.parents or candidate.suffix.lower() != ".idl":
            raise ValueError(f"只允许读取 uploads 目录内的 .idl 文件：{upload_root}")
        if not candidate.is_file():
            raise ValueError("IDL 文件不存在")
        return _prepare_idl_request(
            dds_service, candidate.read_text(encoding="utf-8"), request_id
        )
