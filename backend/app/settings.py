from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent.parent
DEFAULT_DB_PATH = ROOT_DIR / "backend" / "data" / "monitor.db"
DEFAULT_WEB_DIST = ROOT_DIR / "web" / "dist"


def uuid16_to_128(short_uuid: int) -> str:
    return f"0000{short_uuid:04x}-0000-1000-8000-00805f9b34fb"


@dataclass(frozen=True)
class Settings:
    db_path: Path = DEFAULT_DB_PATH
    web_dist: Path = DEFAULT_WEB_DIST
    service_uuid: str = uuid16_to_128(0xFFF0)
    tx_char_uuid: str = uuid16_to_128(0xFFF1)
    rx_char_uuid: str = uuid16_to_128(0xFFF2)
    device_name_prefix: str = "H3863-"
    real_node_id: int = 1
    ack_timeout_s: float = 1.0
    max_retries: int = 2
    seq_guard_s: float = 5.0
    report_interval_s: float = 3.0
    debug_mode: bool = False
    host: str = "0.0.0.0"
    port: int = 8000
