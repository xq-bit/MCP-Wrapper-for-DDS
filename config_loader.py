"""项目运行配置加载器。

从 MCPDemo/.env 读取配置；已经存在的系统环境变量优先，便于临时覆盖。
不依赖 python-dotenv，避免部署时增加额外依赖。
"""

from pathlib import Path
import os


def load_dotenv() -> None:
    """加载项目根目录的 .env（仅填充未设置的环境变量）。"""
    env_path = Path(__file__).resolve().parent / ".env"
    if not env_path.is_file():
        return
    for raw_line in env_path.read_text(encoding="utf-8-sig").splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#") or "=" not in line:
            continue
        key, value = line.split("=", 1)
        key = key.strip()
        value = value.strip()
        if value and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        if key and key not in os.environ:
            os.environ[key] = value
