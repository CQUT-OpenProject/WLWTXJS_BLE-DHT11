from __future__ import annotations

import asyncio
from collections import deque
from dataclasses import dataclass, field
import time
from typing import Any, Awaitable, Callable

from .db import Database, now_ms
from .protocol import (
    DecodedFrame,
    RES_FAILED,
    RES_OK,
    RES_UNSUPPORTED,
    StreamParser,
    TYPE_ACK,
    TYPE_CONTROL,
    TYPE_QUERY,
    TYPE_REPORT,
    encode_control,
    encode_query,
    evaluate_report,
    format_hex,
)

SendFn = Callable[[int, bytes], Awaitable[bool]]
EventListener = Callable[[dict[str, Any]], Awaitable[None]]


@dataclass
class PendingCommand:
    node_id: int
    seq: int
    cmd: int
    log_id: int
    future: asyncio.Future[DecodedFrame] = field(default_factory=asyncio.Future)


class DeviceBusyError(RuntimeError):
    pass


class DeviceOfflineError(RuntimeError):
    pass


class MonitorEngine:
    """Protocol parser, per-node control retry state machine, and SQLite persistence hub."""

    def __init__(
        self,
        db: Database,
        *,
        ack_timeout_s: float = 1.0,
        max_retries: int = 2,
        seq_guard_s: float = 5.0,
        clock: Callable[[], float] = time.monotonic,
    ) -> None:
        self.db = db
        self.ack_timeout_s = ack_timeout_s
        self.max_retries = max_retries
        self.seq_guard_s = seq_guard_s
        self._clock = clock

        self._senders: dict[int, SendFn] = {}
        self._parsers: dict[int, StreamParser] = {}
        self._pending: dict[int, PendingCommand] = {}
        self._next_seq: dict[int, int] = {}
        self._recent_seqs: dict[int, dict[int, float]] = {}
        self._frames: deque[dict[str, Any]] = deque(maxlen=150)
        self._listeners: set[EventListener] = set()
        self.drop_next_acks: dict[int, int] = {}

    def register_transport(self, node_id: int, name: str, transport: str, sender: SendFn) -> None:
        self._senders[node_id] = sender
        self._parsers.setdefault(node_id, StreamParser())
        self.db.upsert_device(node_id=node_id, name=name, transport=transport, online=False)

    def set_online(self, node_id: int, online: bool, peer_id: str | None = None) -> None:
        self.db.set_device_online(node_id, online, peer_id=peer_id)
        if not online and node_id in self._pending:
            pending = self._pending[node_id]
            if not pending.future.done():
                pending.future.cancel()
        self._schedule_emit(
            {
                "event": "device_status",
                "data": {"node_id": node_id, "online": online, "peer_id": peer_id, "at_ms": now_ms()},
            }
        )

    def add_listener(self, listener: EventListener) -> None:
        self._listeners.add(listener)

    def remove_listener(self, listener: EventListener) -> None:
        self._listeners.discard(listener)

    def list_frames(self, limit: int = 100) -> list[dict[str, Any]]:
        items = list(self._frames)
        return items[-limit:][::-1]

    def _schedule_emit(self, message: dict[str, Any]) -> None:
        if not self._listeners:
            return
        try:
            loop = asyncio.get_running_loop()
        except RuntimeError:
            return
        loop.create_task(self.emit(message))

    async def emit(self, message: dict[str, Any]) -> None:
        dead: list[EventListener] = []
        for listener in list(self._listeners):
            try:
                await listener(message)
            except Exception:
                dead.append(listener)
        for listener in dead:
            self._listeners.discard(listener)

    def _record_frame(self, frame: DecodedFrame, direction: str, ts_ms: int) -> dict[str, Any]:
        item = frame.to_inspector_dict(direction=direction, received_at=ts_ms)
        self._frames.append(item)
        return item

    def _allocate_seq(self, node_id: int) -> int:
        now = self._clock()
        history = self._recent_seqs.setdefault(node_id, {})
        expired = [s for s, exp in history.items() if now >= exp]
        for s in expired:
            del history[s]
        candidate = self._next_seq.get(node_id, 0)
        for _ in range(256):
            if candidate not in history:
                history[candidate] = now + self.seq_guard_s
                self._next_seq[node_id] = (candidate + 1) & 0xFF
                return candidate
            candidate = (candidate + 1) & 0xFF
        raise DeviceBusyError("序号窗口已耗尽，请稍后重试")

    async def inject_raw_bytes(self, source_node_id: int, data: bytes) -> dict[str, Any]:
        """Feed raw bytes (from BLE or debug injection) through the stream parser."""
        parser = self._parsers.setdefault(source_node_id, StreamParser())
        frames, errors = parser.feed(data)
        ts = now_ms()
        for err in errors:
            err_id = self.db.insert_frame_error(source_node_id, ts, err.reason, err.raw_hex)
            await self.emit(
                {
                    "event": "error",
                    "data": {
                        "id": err_id,
                        "node_id": source_node_id,
                        "received_at": ts,
                        "reason": err.reason,
                        "raw_hex": err.raw_hex,
                    },
                }
            )
        for frame in frames:
            await self._handle_rx_frame(frame, ts)
        return {
            "decoded": len(frames),
            "errors": [{"reason": e.reason, "raw_hex": e.raw_hex} for e in errors],
            "parser_stats": {
                "err_len": parser.err_len,
                "err_type": parser.err_type,
                "err_crc": parser.err_crc,
            },
        }

    async def _handle_rx_frame(self, frame: DecodedFrame, ts: int) -> None:
        if not any(d["node_id"] == frame.node_id for d in self.db.list_devices()):
            err_id = self.db.insert_frame_error(frame.node_id, ts, "unknown_node", frame.raw_hex)
            await self.emit(
                {
                    "event": "error",
                    "data": {
                        "id": err_id,
                        "node_id": frame.node_id,
                        "received_at": ts,
                        "reason": "unknown_node",
                        "raw_hex": frame.raw_hex,
                    },
                }
            )
            return

        inspected = self._record_frame(frame, "rx", ts)
        await self.emit({"event": "frame", "data": inspected})

        if frame.msg_type == TYPE_REPORT:
            payload = frame.decode_payload()
            evaluated = evaluate_report(payload)
            if evaluated.quality == "out_of_range":
                err_id = self.db.insert_frame_error(frame.node_id, ts, "out_of_range", frame.raw_hex)
                await self.emit(
                    {
                        "event": "error",
                        "data": {
                            "id": err_id,
                            "node_id": frame.node_id,
                            "received_at": ts,
                            "reason": "out_of_range",
                            "raw_hex": frame.raw_hex,
                        },
                    }
                )
            reading_id = self.db.insert_reading(
                node_id=frame.node_id,
                received_at=ts,
                seq=frame.seq,
                temp_c=evaluated.temp_c,
                humidity_pct=evaluated.humidity_pct,
                door_state=evaluated.door_state,
                led_state=evaluated.led_state,
                quality=evaluated.quality,
                raw_hex=frame.raw_hex,
            )
            await self.emit(
                {
                    "event": "reading",
                    "data": {
                        "id": reading_id,
                        "node_id": frame.node_id,
                        "received_at": ts,
                        "seq": frame.seq,
                        "temp_c": evaluated.temp_c,
                        "humidity_pct": evaluated.humidity_pct,
                        "door_state": evaluated.door_state,
                        "led_state": evaluated.led_state,
                        "quality": evaluated.quality,
                        "raw_hex": frame.raw_hex,
                    },
                }
            )
            return

        if frame.msg_type == TYPE_ACK:
            remaining_drops = self.drop_next_acks.get(frame.node_id, 0)
            if remaining_drops > 0:
                self.drop_next_acks[frame.node_id] = remaining_drops - 1
                err_id = self.db.insert_frame_error(frame.node_id, ts, "simulated_ack_drop", frame.raw_hex)
                await self.emit(
                    {
                        "event": "error",
                        "data": {
                            "id": err_id,
                            "node_id": frame.node_id,
                            "received_at": ts,
                            "reason": "simulated_ack_drop",
                            "raw_hex": frame.raw_hex,
                        },
                    }
                )
                return

            payload = frame.decode_payload()
            pending = self._pending.get(frame.node_id)
            if (
                pending is not None
                and not pending.future.done()
                and frame.seq == pending.seq
                and payload["cmd"] == pending.cmd
            ):
                pending.future.set_result(frame)
            else:
                err_id = self.db.insert_frame_error(frame.node_id, ts, "unexpected_ack", frame.raw_hex)
                await self.emit(
                    {
                        "event": "error",
                        "data": {
                            "id": err_id,
                            "node_id": frame.node_id,
                            "received_at": ts,
                            "reason": "unexpected_ack",
                            "raw_hex": frame.raw_hex,
                        },
                    }
                )

    async def send_control(self, node_id: int, cmd: int) -> dict[str, Any]:
        sender = self._senders.get(node_id)
        if sender is None:
            raise DeviceOfflineError(f"节点 #{node_id} 未注册或离线")
        if node_id in self._pending:
            raise DeviceBusyError(f"节点 #{node_id} 已有待确认命令，请稍候")

        seq = self._allocate_seq(node_id)
        raw = encode_control(seq, node_id, cmd)
        tx_hex = format_hex(raw)
        created_at = now_ms()
        log_id = self.db.create_control_log(node_id, seq, cmd, created_at, tx_hex)

        loop = asyncio.get_running_loop()
        pending = PendingCommand(node_id=node_id, seq=seq, cmd=cmd, log_id=log_id, future=loop.create_future())
        self._pending[node_id] = pending
        decoded_tx = DecodedFrame(TYPE_CONTROL, seq, node_id, raw[6:-2], raw, int.from_bytes(raw[-2:], "big"))

        attempts = 0
        try:
            for attempt in range(1, self.max_retries + 2):
                attempts = attempt
                self.db.update_control_attempt(log_id, attempts)
                inspected = self._record_frame(decoded_tx, "tx", now_ms())
                await self.emit({"event": "frame", "data": inspected})
                await self.emit(
                    {
                        "event": "control_state",
                        "data": {
                            "id": log_id,
                            "node_id": node_id,
                            "seq": seq,
                            "cmd": cmd,
                            "attempt": attempts,
                            "max_attempts": self.max_retries + 1,
                            "status": "pending" if attempts == 1 else f"retry_{attempts - 1}",
                            "tx_hex": tx_hex,
                        },
                    }
                )
                sent = await sender(node_id, raw)
                if not sent:
                    raise DeviceOfflineError(f"节点 #{node_id} 蓝牙链路已断开")
                try:
                    ack = await asyncio.wait_for(asyncio.shield(pending.future), timeout=self.ack_timeout_s)
                    payload = ack.decode_payload()
                    status = {
                        RES_OK: "success",
                        RES_UNSUPPORTED: "unsupported",
                        RES_FAILED: "failed",
                    }.get(payload["result"], "failed")
                    row = self.db.finish_control_log(
                        log_id=log_id,
                        status=status,
                        attempts=attempts,
                        finished_at=now_ms(),
                        result_code=payload["result"],
                        led_after=payload["led"],
                        rx_hex=ack.raw_hex,
                        node_id=node_id,
                    )
                    await self.emit({"event": "control_state", "data": row})
                    return row
                except asyncio.TimeoutError:
                    continue
                except asyncio.CancelledError:
                    row = self.db.finish_control_log(
                        log_id=log_id,
                        status="timeout",
                        attempts=attempts,
                        finished_at=now_ms(),
                    )
                    await self.emit({"event": "control_state", "data": row})
                    return row

            row = self.db.finish_control_log(
                log_id=log_id,
                status="timeout",
                attempts=attempts,
                finished_at=now_ms(),
            )
            await self.emit({"event": "control_state", "data": row})
            return row
        except DeviceOfflineError:
            row = self.db.finish_control_log(
                log_id=log_id,
                status="timeout",
                attempts=max(attempts, 1),
                finished_at=now_ms(),
            )
            await self.emit({"event": "control_state", "data": row})
            raise
        finally:
            self._pending.pop(node_id, None)

    async def send_query(self, node_id: int) -> dict[str, Any]:
        sender = self._senders.get(node_id)
        if sender is None:
            raise DeviceOfflineError(f"节点 #{node_id} 未注册或离线")
        seq = self._allocate_seq(node_id)
        raw = encode_query(seq, node_id)
        decoded_tx = DecodedFrame(TYPE_QUERY, seq, node_id, b"", raw, int.from_bytes(raw[-2:], "big"))
        inspected = self._record_frame(decoded_tx, "tx", now_ms())
        await self.emit({"event": "frame", "data": inspected})
        ok = await sender(node_id, raw)
        if not ok:
            raise DeviceOfflineError(f"节点 #{node_id} 蓝牙链路已断开")
        return {"node_id": node_id, "seq": seq, "tx_hex": format_hex(raw)}
