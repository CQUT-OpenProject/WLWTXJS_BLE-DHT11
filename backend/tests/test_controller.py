import asyncio
from pathlib import Path

import pytest

from app.controller import DeviceBusyError, MonitorEngine
from app.db import Database
from app.protocol import CMD_LED_ON, RES_OK, StreamParser, TYPE_CONTROL, encode_ack


def attach_loopback(engine: MonitorEngine, node_id: int, ack_delay_s: float = 0.0) -> dict[str, int]:
    """Minimal protocol loopback for exercising MonitorEngine's retry and SEQ logic."""
    parser = StreamParser()
    seen: dict[tuple[int, int], int] = {}
    stats = {"executions": 0}

    async def send(target: int, data: bytes) -> bool:
        if target != node_id:
            return False
        frames, _ = parser.feed(data)
        for frame in frames:
            if frame.msg_type == TYPE_CONTROL:
                cmd = frame.payload[0]
                key = (frame.seq, cmd)
                if key not in seen:
                    stats["executions"] += 1
                    seen[key] = 1
                ack = encode_ack(frame.seq, node_id, cmd, RES_OK, seen[key])

                async def deliver(payload: bytes = ack) -> None:
                    if ack_delay_s > 0:
                        await asyncio.sleep(ack_delay_s)
                    await engine.inject_raw_bytes(node_id, payload)

                asyncio.get_running_loop().create_task(deliver())
        return True

    engine.register_transport(node_id, f"H3863-{node_id:02d}", "ble", send)
    engine.set_online(node_id, True, peer_id="test-peer")
    return stats


@pytest.mark.asyncio
async def test_retry_reuses_seq_without_double_execution(tmp_path: Path) -> None:
    db = Database(tmp_path / "test.db")
    engine = MonitorEngine(db, ack_timeout_s=0.12, max_retries=2, seq_guard_s=5.0)
    stats = attach_loopback(engine, 1, ack_delay_s=0.05)
    engine.drop_next_acks[1] = 2

    row = await engine.send_control(1, CMD_LED_ON)
    assert row["status"] == "success"
    assert row["attempts"] == 3
    assert row["led_after"] == 1
    assert stats["executions"] == 1
    db.close()


@pytest.mark.asyncio
async def test_control_timeout_after_all_retries(tmp_path: Path) -> None:
    db = Database(tmp_path / "test.db")
    engine = MonitorEngine(db, ack_timeout_s=0.06, max_retries=2, seq_guard_s=5.0)

    async def drop_all(_node_id: int, _data: bytes) -> bool:
        return True

    engine.register_transport(1, "H3863-01", "ble", drop_all)
    engine.set_online(1, True)

    row = await engine.send_control(1, CMD_LED_ON)
    assert row["status"] == "timeout"
    assert row["attempts"] == 3
    assert row["result_code"] is None
    db.close()


@pytest.mark.asyncio
async def test_disconnect_finishes_control_and_releases_pending_slot(tmp_path: Path) -> None:
    db = Database(tmp_path / "test.db")
    engine = MonitorEngine(db)
    sent = asyncio.Event()

    async def send_without_ack(_node_id: int, _data: bytes) -> bool:
        sent.set()
        return True

    engine.register_transport(1, "H3863-01", "ble", send_without_ack)
    engine.set_online(1, True)
    control = asyncio.create_task(engine.send_control(1, CMD_LED_ON))
    await asyncio.wait_for(sent.wait(), timeout=1)
    engine.set_online(1, False)

    row = await asyncio.wait_for(asyncio.shield(control), timeout=1)
    assert row["status"] == "timeout"
    assert row["attempts"] == 1

    stats = attach_loopback(engine, 1)
    row = await engine.send_control(1, CMD_LED_ON)
    assert row["status"] == "success"
    assert stats["executions"] == 1
    db.close()


@pytest.mark.asyncio
async def test_ignores_mismatched_ack_and_avoids_recent_seq_reuse(tmp_path: Path) -> None:
    fake_now = [100.0]
    db = Database(tmp_path / "test.db")
    engine = MonitorEngine(db, ack_timeout_s=0.15, max_retries=1, seq_guard_s=5.0, clock=lambda: fake_now[0])
    stats = attach_loopback(engine, 1, ack_delay_s=0.05)

    stale = encode_ack(99, 1, CMD_LED_ON, RES_OK, 1)
    await engine.inject_raw_bytes(1, stale)
    assert db.list_errors()["counts"].get("unexpected_ack") == 1

    seq1 = engine._allocate_seq(1)
    assert seq1 == 0
    engine._next_seq[1] = 0
    assert engine._allocate_seq(1) == 1

    fake_now[0] += 5.1
    engine._next_seq[1] = 0
    assert engine._allocate_seq(1) == 0

    task = asyncio.create_task(engine.send_control(1, CMD_LED_ON))
    await asyncio.sleep(0.01)
    with pytest.raises(DeviceBusyError):
        await engine.send_control(1, CMD_LED_ON)
    res = await task
    assert res["status"] == "success"
    assert stats["executions"] == 1
    db.close()
