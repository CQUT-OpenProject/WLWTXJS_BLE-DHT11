from __future__ import annotations

from pathlib import Path
import sqlite3
import threading
import time
from typing import Any

SCHEMA = """
CREATE TABLE IF NOT EXISTS devices (
  node_id      INTEGER PRIMARY KEY CHECK(node_id BETWEEN 1 AND 254),
  name         TEXT NOT NULL,
  transport    TEXT NOT NULL CHECK(transport = 'ble'),
  peer_id      TEXT,
  online       INTEGER NOT NULL DEFAULT 0 CHECK(online IN (0, 1)),
  last_led     INTEGER CHECK(last_led IN (0, 1)),
  last_seen_at INTEGER,
  updated_at   INTEGER NOT NULL
);

CREATE TABLE IF NOT EXISTS sensor_readings (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  node_id      INTEGER NOT NULL REFERENCES devices(node_id),
  received_at  INTEGER NOT NULL,
  seq          INTEGER NOT NULL CHECK(seq BETWEEN 0 AND 255),
  temp_c       REAL,
  humidity_pct INTEGER,
  door_state   TEXT CHECK(door_state IN ('closed', 'open', 'error')),
  led_state    INTEGER CHECK(led_state IN (0, 1)),
  quality      TEXT NOT NULL CHECK(quality IN ('ok', 'sensor_fail', 'out_of_range')),
  raw_hex      TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_readings_node_time
  ON sensor_readings(node_id, received_at DESC);

CREATE TABLE IF NOT EXISTS control_logs (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  node_id      INTEGER NOT NULL REFERENCES devices(node_id),
  seq          INTEGER NOT NULL CHECK(seq BETWEEN 0 AND 255),
  cmd          INTEGER NOT NULL,
  attempts     INTEGER NOT NULL DEFAULT 1,
  result_code  INTEGER,
  led_after    INTEGER CHECK(led_after IN (0, 1)),
  status       TEXT NOT NULL CHECK(status IN ('pending', 'success', 'unsupported', 'failed', 'timeout')),
  created_at   INTEGER NOT NULL,
  finished_at  INTEGER,
  tx_hex       TEXT NOT NULL,
  rx_hex       TEXT
);
CREATE INDEX IF NOT EXISTS idx_controls_node_time
  ON control_logs(node_id, created_at DESC);

CREATE TABLE IF NOT EXISTS frame_errors (
  id           INTEGER PRIMARY KEY AUTOINCREMENT,
  node_id      INTEGER,
  received_at  INTEGER NOT NULL,
  reason       TEXT NOT NULL,
  raw_hex      TEXT NOT NULL
);
CREATE INDEX IF NOT EXISTS idx_errors_time ON frame_errors(received_at DESC);
"""


def now_ms() -> int:
    return int(time.time() * 1000)


class Database:
    """Thread-safe local SQLite store (WAL + foreign keys). Zero cloud dependencies."""

    def __init__(self, path: Path) -> None:
        self.path = path
        self.path.parent.mkdir(parents=True, exist_ok=True)
        self._lock = threading.Lock()
        self._conn = sqlite3.connect(str(self.path), check_same_thread=False)
        self._conn.row_factory = sqlite3.Row
        with self._lock:
            self._conn.execute("PRAGMA journal_mode=WAL;")
            self._conn.execute("PRAGMA foreign_keys=ON;")
            self._conn.execute("PRAGMA synchronous=NORMAL;")
            self._conn.executescript(SCHEMA)
            # Clear stale online flags on process restart.
            self._conn.execute("UPDATE devices SET online = 0, updated_at = ?", (now_ms(),))
            self._conn.commit()

    def close(self) -> None:
        with self._lock:
            self._conn.close()

    def upsert_device(
        self,
        node_id: int,
        name: str,
        transport: str,
        online: bool,
        peer_id: str | None = None,
        last_seen_at: int | None = None,
        last_led: int | None = None,
    ) -> None:
        ts = now_ms()
        with self._lock:
            self._conn.execute(
                """
                INSERT INTO devices(node_id, name, transport, peer_id, online, last_led, last_seen_at, updated_at)
                VALUES (?, ?, ?, ?, ?, ?, ?, ?)
                ON CONFLICT(node_id) DO UPDATE SET
                  name = excluded.name,
                  transport = excluded.transport,
                  peer_id = COALESCE(excluded.peer_id, devices.peer_id),
                  online = excluded.online,
                  last_led = COALESCE(excluded.last_led, devices.last_led),
                  last_seen_at = COALESCE(excluded.last_seen_at, devices.last_seen_at),
                  updated_at = excluded.updated_at
                """,
                (node_id, name, transport, peer_id, int(online), last_led, last_seen_at, ts),
            )
            self._conn.commit()

    def set_device_online(self, node_id: int, online: bool, peer_id: str | None = None) -> None:
        ts = now_ms()
        with self._lock:
            self._conn.execute(
                """
                UPDATE devices
                SET online = ?, peer_id = COALESCE(?, peer_id), updated_at = ?
                WHERE node_id = ?
                """,
                (int(online), peer_id, ts, node_id),
            )
            self._conn.commit()

    def insert_reading(
        self,
        node_id: int,
        received_at: int,
        seq: int,
        temp_c: float | None,
        humidity_pct: int | None,
        door_state: str | None,
        led_state: int | None,
        quality: str,
        raw_hex: str,
    ) -> int:
        with self._lock:
            # 同一次提交保存历史采样并更新设备摘要，避免只写入其中一张表。
            cur = self._conn.execute(
                """
                INSERT INTO sensor_readings(
                  node_id, received_at, seq, temp_c, humidity_pct,
                  door_state, led_state, quality, raw_hex
                ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
                """,
                (node_id, received_at, seq, temp_c, humidity_pct, door_state, led_state, quality, raw_hex),
            )
            self._conn.execute(
                """
                UPDATE devices
                SET last_seen_at = ?, last_led = COALESCE(?, last_led), updated_at = ?
                WHERE node_id = ?
                """,
                (received_at, led_state, received_at, node_id),
            )
            self._conn.commit()
            return int(cur.lastrowid)

    def create_control_log(
        self, node_id: int, seq: int, cmd: int, created_at: int, tx_hex: str
    ) -> int:
        with self._lock:
            cur = self._conn.execute(
                """
                INSERT INTO control_logs(node_id, seq, cmd, attempts, status, created_at, tx_hex)
                VALUES (?, ?, ?, 1, 'pending', ?, ?)
                """,
                (node_id, seq, cmd, created_at, tx_hex),
            )
            self._conn.commit()
            return int(cur.lastrowid)

    def update_control_attempt(self, log_id: int, attempts: int) -> None:
        with self._lock:
            self._conn.execute(
                "UPDATE control_logs SET attempts = ? WHERE id = ?",
                (attempts, log_id),
            )
            self._conn.commit()

    def finish_control_log(
        self,
        log_id: int,
        status: str,
        attempts: int,
        finished_at: int,
        result_code: int | None = None,
        led_after: int | None = None,
        rx_hex: str | None = None,
        node_id: int | None = None,
    ) -> dict[str, Any]:
        with self._lock:
            self._conn.execute(
                """
                UPDATE control_logs
                SET status = ?, attempts = ?, result_code = ?, led_after = ?,
                    finished_at = ?, rx_hex = ?
                WHERE id = ?
                """,
                (status, attempts, result_code, led_after, finished_at, rx_hex, log_id),
            )
            # 收到 ACK 后可立即更新灯态，无需等下一轮周期上报。
            if node_id is not None and led_after is not None:
                self._conn.execute(
                    "UPDATE devices SET last_led = ?, last_seen_at = ?, updated_at = ? WHERE node_id = ?",
                    (led_after, finished_at, finished_at, node_id),
                )
            self._conn.commit()
            row = self._conn.execute("SELECT * FROM control_logs WHERE id = ?", (log_id,)).fetchone()
            return dict(row) if row else {}

    def insert_frame_error(self, node_id: int | None, received_at: int, reason: str, raw_hex: str) -> int:
        with self._lock:
            cur = self._conn.execute(
                "INSERT INTO frame_errors(node_id, received_at, reason, raw_hex) VALUES (?, ?, ?, ?)",
                (node_id, received_at, reason, raw_hex),
            )
            self._conn.commit()
            return int(cur.lastrowid)

    def list_devices(self) -> list[dict[str, Any]]:
        with self._lock:
            rows = self._conn.execute("SELECT * FROM devices ORDER BY node_id ASC").fetchall()
            return [{**dict(r), "online": bool(r["online"])} for r in rows]

    def get_readings_summary(self, node_id: int, minutes: int, limit: int = 200) -> dict[str, Any]:
        end_ms = now_ms()
        start_ms = end_ms - minutes * 60_000
        with self._lock:
            latest_row = self._conn.execute(
                "SELECT * FROM sensor_readings WHERE node_id = ? ORDER BY received_at DESC, id DESC LIMIT 1",
                (node_id,),
            ).fetchone()
            last_valid_temp = self._conn.execute(
                """
                SELECT received_at, temp_c, seq FROM sensor_readings
                WHERE node_id = ? AND temp_c IS NOT NULL
                ORDER BY received_at DESC, id DESC LIMIT 1
                """,
                (node_id,),
            ).fetchone()
            last_valid_hum = self._conn.execute(
                """
                SELECT received_at, humidity_pct, seq FROM sensor_readings
                WHERE node_id = ? AND humidity_pct IS NOT NULL
                ORDER BY received_at DESC, id DESC LIMIT 1
                """,
                (node_id,),
            ).fetchone()
            stats_row = self._conn.execute(
                """
                SELECT
                  COUNT(*) AS total,
                  SUM(CASE WHEN quality = 'sensor_fail' THEN 1 ELSE 0 END) AS failed,
                  SUM(CASE WHEN quality = 'out_of_range' THEN 1 ELSE 0 END) AS out_of_range,
                  COUNT(temp_c) AS temp_count,
                  MIN(temp_c) AS temp_min,
                  AVG(temp_c) AS temp_mean,
                  MAX(temp_c) AS temp_max,
                  COUNT(humidity_pct) AS hum_count,
                  MIN(humidity_pct) AS hum_min,
                  AVG(humidity_pct) AS hum_mean,
                  MAX(humidity_pct) AS hum_max
                FROM sensor_readings
                WHERE node_id = ? AND received_at >= ?
                """,
                (node_id, start_ms),
            ).fetchone()
            series_rows = self._conn.execute(
                """
                SELECT received_at, seq, temp_c, humidity_pct, door_state, led_state, quality, raw_hex
                FROM sensor_readings
                WHERE node_id = ? AND received_at >= ?
                ORDER BY received_at ASC, id ASC
                """,
                (node_id, start_ms),
            ).fetchall()
            recent_rows = self._conn.execute(
                """
                SELECT * FROM sensor_readings
                WHERE node_id = ?
                ORDER BY received_at DESC, id DESC
                LIMIT ?
                """,
                (node_id, limit),
            ).fetchall()

        return {
            "node_id": node_id,
            "start_ms": start_ms,
            "end_ms": end_ms,
            "latest": dict(latest_row) if latest_row else None,
            "last_valid_temp": dict(last_valid_temp) if last_valid_temp else None,
            "last_valid_hum": dict(last_valid_hum) if last_valid_hum else None,
            "stats": {
                "total": stats_row["total"] or 0,
                "failed": stats_row["failed"] or 0,
                "out_of_range": stats_row["out_of_range"] or 0,
                "temp_count": stats_row["temp_count"] or 0,
                "temp_min": stats_row["temp_min"],
                "temp_mean": round(stats_row["temp_mean"], 1) if stats_row["temp_mean"] is not None else None,
                "temp_max": stats_row["temp_max"],
                "hum_count": stats_row["hum_count"] or 0,
                "hum_min": stats_row["hum_min"],
                "hum_mean": round(stats_row["hum_mean"], 1) if stats_row["hum_mean"] is not None else None,
                "hum_max": stats_row["hum_max"],
            },
            "series": [dict(r) for r in series_rows],
            "recent": [dict(r) for r in recent_rows],
        }

    def list_controls(self, node_id: int | None = None, limit: int = 30) -> list[dict[str, Any]]:
        with self._lock:
            if node_id is None:
                rows = self._conn.execute(
                    "SELECT * FROM control_logs ORDER BY created_at DESC, id DESC LIMIT ?",
                    (limit,),
                ).fetchall()
            else:
                rows = self._conn.execute(
                    "SELECT * FROM control_logs WHERE node_id = ? ORDER BY created_at DESC, id DESC LIMIT ?",
                    (node_id, limit),
                ).fetchall()
            return [dict(r) for r in rows]

    def list_errors(self, limit: int = 50) -> dict[str, Any]:
        with self._lock:
            rows = self._conn.execute(
                "SELECT * FROM frame_errors ORDER BY received_at DESC, id DESC LIMIT ?",
                (limit,),
            ).fetchall()
            counts = self._conn.execute(
                "SELECT reason, COUNT(*) AS cnt FROM frame_errors GROUP BY reason"
            ).fetchall()
            return {
                "counts": {r["reason"]: r["cnt"] for r in counts},
                "items": [dict(r) for r in rows],
            }
