"""Web 工作空间的本机模型配置；密钥不会进入 API 响应或 Git。

Windows 使用当前用户的 DPAPI 保护密钥，其他系统仅允许沿用环境变量密钥。
配置以原子替换写入；每次模型请求读取不可变快照，不影响正在执行的请求。
"""

from __future__ import annotations

import base64
import ctypes
import json
import os
import threading
from pathlib import Path
from urllib.parse import urlsplit
from uuid import uuid4

from model_api_client import model_settings


def _protect(data: bytes, *, decrypt: bool = False) -> bytes:
    if os.name != "nt":
        raise ValueError("当前系统不支持本机密钥加密，请通过 SILICONFLOW_API_KEY 配置密钥")
    from ctypes import wintypes

    class Blob(ctypes.Structure):
        _fields_ = [("size", wintypes.DWORD), ("data", ctypes.POINTER(ctypes.c_byte))]

    crypt = ctypes.WinDLL("crypt32", use_last_error=True)
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    function = crypt.CryptUnprotectData if decrypt else crypt.CryptProtectData
    function.argtypes = [ctypes.POINTER(Blob), ctypes.c_void_p, ctypes.POINTER(Blob),
                         ctypes.c_void_p, ctypes.c_void_p, wintypes.DWORD, ctypes.POINTER(Blob)]
    function.restype = wintypes.BOOL
    kernel.LocalFree.argtypes = [ctypes.c_void_p]
    kernel.LocalFree.restype = ctypes.c_void_p
    buffer = ctypes.create_string_buffer(data)
    source = Blob(len(data), ctypes.cast(buffer, ctypes.POINTER(ctypes.c_byte)))
    target = Blob()
    # CRYPTPROTECT_UI_FORBIDDEN, without CRYPTPROTECT_LOCAL_MACHINE: current user only.
    if not function(ctypes.byref(source), None, None, None, None, 1, ctypes.byref(target)):
        raise ValueError("本机密钥加解密失败，请用当前 Windows 用户重新填写 API Key")
    try:
        return ctypes.string_at(target.data, target.size)
    finally:
        kernel.LocalFree(target.data)


def _text(payload: dict, field: str, maximum: int) -> str:
    value = payload.get(field)
    if not isinstance(value, str) or not value.strip() or len(value) > maximum:
        raise ValueError(f"{field} 不能为空，且不能超过 {maximum} 个字符")
    value = value.strip()
    if any(ord(char) < 32 or ord(char) == 127 for char in value):
        raise ValueError(f"{field} 不能包含换行或控制字符")
    return value


def _base_url(payload: dict) -> str:
    value = _text(payload, "base_url", 2048).rstrip("/")
    try:
        parsed = urlsplit(value)
        port = parsed.port
        if (parsed.scheme not in {"http", "https"} or not parsed.hostname
                or parsed.username is not None or parsed.password is not None
                or parsed.query or parsed.fragment or any(char.isspace() for char in value)):
            raise ValueError()
    except ValueError:
        raise ValueError("Base URL 必须是有效的 HTTP(S) 地址，不能包含账号、查询参数或片段") from None
    if parsed.path.rstrip("/").endswith("/chat/completions"):
        raise ValueError("请填写 API 根地址（例如 /v1），不要包含 /chat/completions")
    return value


class WebModelSettings:
    def __init__(self, path: Path) -> None:
        self.path = path
        self._lock = threading.RLock()
        self._defaults = model_settings()
        self._current = self._defaults
        self._saved = False
        self._key_source = "environment" if self._defaults[0] else "none"
        self._encrypted_key = None
        self._load_error = ""
        if path.exists():
            try:
                data = json.loads(path.read_text(encoding="utf-8"))
                base = _base_url(data)
                model = _text(data, "model", 200)
                encrypted = data.get("api_key_encrypted")
                key = (_protect(base64.b64decode(encrypted, validate=True), decrypt=True).decode("utf-8")
                       if encrypted else self._defaults[0])
                self._current = (key, base, model, self._defaults[3])
                self._key_source = "local" if encrypted else self._key_source
                self._encrypted_key = encrypted
                self._saved = True
            except (OSError, ValueError, TypeError, AttributeError):
                # The service remains usable so the user can repair/reset a moved or damaged file.
                self._load_error = "本机模型配置无法读取，已使用环境配置；请重新保存或恢复环境配置"

    def current(self) -> tuple[str, str, str, float]:
        with self._lock:
            return self._current

    def public(self) -> dict:
        with self._lock:
            key, base, model, _ = self._current
            return {"ok": True, "base_url": base, "model": model,
                    "api_key_configured": bool(key), "api_key_source": self._key_source,
                    "source": "local" if self._saved else "environment",
                    "error": self._load_error or None}

    def save(self, payload: dict) -> dict:
        base = _base_url(payload)
        model = _text(payload, "model", 200)
        raw_key = payload.get("api_key", "")
        if not isinstance(raw_key, str):
            raise ValueError("API Key 必须是字符串")
        new_key = _text({"api_key": raw_key}, "api_key", 4096) if raw_key.strip() else ""
        with self._lock:
            key, previous_base, _, timeout = self._current
            if base != previous_base and key and not new_key:
                raise ValueError("更换服务地址时，请重新填写对应的 API Key")
            if new_key:
                key = new_key
            if not key:
                raise ValueError("请填写 API Key")
            encrypted = (base64.b64encode(_protect(key.encode("utf-8"))).decode("ascii")
                         if new_key else self._encrypted_key)
            data = {"version": 1, "base_url": base, "model": model}
            if encrypted:
                data["api_key_encrypted"] = encrypted
            self.path.parent.mkdir(parents=True, exist_ok=True)
            temporary = self.path.with_name(f".{self.path.name}.{uuid4().hex}.tmp")
            try:
                with temporary.open("x", encoding="utf-8") as file:
                    json.dump(data, file, ensure_ascii=False, indent=2)
                os.replace(temporary, self.path)
            except OSError:
                raise ValueError("无法保存本机模型配置，请检查配置目录的写入权限") from None
            finally:
                temporary.unlink(missing_ok=True)
            self._current = (key, base, model, timeout)
            self._encrypted_key = encrypted
            self._saved = True
            self._key_source = "local" if encrypted else "environment"
            self._load_error = ""
            return self.public()

    def reset(self) -> dict:
        with self._lock:
            try:
                self.path.unlink(missing_ok=True)
            except OSError:
                raise ValueError("无法移除本机配置，请检查目录的写入权限") from None
            self._current = self._defaults
            self._saved = False
            self._encrypted_key = None
            self._key_source = "environment" if self._defaults[0] else "none"
            self._load_error = ""
            return self.public()
