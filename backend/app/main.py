from __future__ import annotations

import argparse
import asyncio
from contextlib import asynccontextmanager
import logging
from pathlib import Path
from typing import Any

from fastapi import FastAPI, HTTPException, Query, WebSocket, WebSocketDisconnect
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse
from fastapi.staticfiles import StaticFiles
from pydantic import BaseModel, Field
import uvicorn

from .ble_gateway import BleGateway
from .controller import DeviceBusyError, DeviceOfflineError, MonitorEngine
from .db import Database
from .protocol import DOOR_OPEN, encode_report, parse_hex
from .settings import Settings

logger = logging.getLogger("wlwtxjs")


class ControlRequest(BaseModel):
    cmd: int = Field(..., ge=0, le=255)


class DebugInjectRequest(BaseModel):
    node_id: int = Field(1, ge=1, le=254)
    kind: str = Field(..., pattern="^(garbage_then_valid|embedded_sof|byte_swap_crc|drop_next_acks|raw_hex)$")
    raw_hex: str | None = None
    count: int = Field(1, ge=1, le=5)


def create_app(settings: Settings) -> FastAPI:
    db = Database(settings.db_path)
    engine = MonitorEngine(
        db=db,
        ack_timeout_s=settings.ack_timeout_s,
        max_retries=settings.max_retries,
        seq_guard_s=settings.seq_guard_s,
    )
    ble_gateway = BleGateway(settings, engine)

    @asynccontextmanager
    async def lifespan(_app: FastAPI):
        task = asyncio.create_task(ble_gateway.run())
        try:
            yield
        finally:
            ble_gateway.stop()
            task.cancel()
            await asyncio.gather(task, return_exceptions=True)
            db.close()

    app = FastAPI(title="WLWTXJS BLE-DHT11 API", lifespan=lifespan)
    app.add_middleware(
        CORSMiddleware,
        allow_origins=["*"],
        allow_credentials=False,
        allow_methods=["*"],
        allow_headers=["*"],
    )
    app.state.settings = settings
    app.state.db = db
    app.state.engine = engine

    @app.get("/api/meta")
    def get_meta() -> dict[str, Any]:
        return {
            "debug_mode": settings.debug_mode,
            "service_uuid": settings.service_uuid,
            "tx_char_uuid": settings.tx_char_uuid,
            "rx_char_uuid": settings.rx_char_uuid,
            "db_file": str(settings.db_path),
            "ack_timeout_s": settings.ack_timeout_s,
            "max_retries": settings.max_retries,
            "seq_guard_s": settings.seq_guard_s,
        }

    @app.get("/api/devices")
    def list_devices() -> dict[str, Any]:
        return {"items": db.list_devices()}

    @app.get("/api/readings")
    def get_readings(
        node_id: int = Query(1, ge=1, le=254),
        minutes: int = Query(10, ge=1, le=1440),
        limit: int = Query(50, ge=1, le=500),
    ) -> dict[str, Any]:
        return db.get_readings_summary(node_id=node_id, minutes=minutes, limit=limit)

    @app.get("/api/controls")
    def list_controls(
        node_id: int | None = Query(None, ge=1, le=254),
        limit: int = Query(30, ge=1, le=200),
    ) -> dict[str, Any]:
        return {"items": db.list_controls(node_id=node_id, limit=limit)}

    @app.post("/api/devices/{node_id}/control")
    async def send_control(node_id: int, req: ControlRequest) -> dict[str, Any]:
        try:
            return await engine.send_control(node_id=node_id, cmd=req.cmd)
        except DeviceOfflineError as exc:
            raise HTTPException(status_code=503, detail=str(exc)) from exc
        except DeviceBusyError as exc:
            raise HTTPException(status_code=409, detail=str(exc)) from exc

    @app.post("/api/devices/{node_id}/query")
    async def query_device(node_id: int) -> dict[str, Any]:
        try:
            return await engine.send_query(node_id=node_id)
        except DeviceOfflineError as exc:
            raise HTTPException(status_code=503, detail=str(exc)) from exc
        except DeviceBusyError as exc:
            raise HTTPException(status_code=409, detail=str(exc)) from exc

    @app.get("/api/frames")
    def list_frames(limit: int = Query(100, ge=1, le=200)) -> dict[str, Any]:
        return {"items": engine.list_frames(limit=limit)}

    @app.get("/api/errors")
    def list_errors(limit: int = Query(50, ge=1, le=200)) -> dict[str, Any]:
        return db.list_errors(limit=limit)

    @app.post("/api/debug/inject")
    async def debug_inject(req: DebugInjectRequest) -> dict[str, Any]:
        if not settings.debug_mode:
            raise HTTPException(status_code=403, detail="未开启 --debug 调试模式")
        node_id = req.node_id
        if req.kind == "drop_next_acks":
            engine.drop_next_acks[node_id] = req.count
            return {"ok": True, "kind": req.kind, "node_id": node_id, "count": req.count}
        if req.kind == "garbage_then_valid":
            valid = encode_report(0x55, node_id, 256, 62, DOOR_OPEN, 1)
            payload = b"\x13\xAA\x00\xFF" + valid
            return {"ok": True, "kind": req.kind, **(await engine.inject_raw_bytes(node_id, payload))}
        if req.kind == "embedded_sof":
            valid = encode_report(0xAA, node_id, 0x00AA, 0x55, DOOR_OPEN, 0)
            return {"ok": True, "kind": req.kind, **(await engine.inject_raw_bytes(node_id, valid))}
        if req.kind == "byte_swap_crc":
            valid = bytearray(encode_report(0x05, node_id, 263, 71, DOOR_OPEN, 1))
            valid[7], valid[8] = valid[8], valid[7]
            return {"ok": True, "kind": req.kind, **(await engine.inject_raw_bytes(node_id, bytes(valid)))}
        if not req.raw_hex:
            raise HTTPException(status_code=400, detail="raw_hex 不能为空")
        try:
            raw = parse_hex(req.raw_hex)
        except ValueError as exc:
            raise HTTPException(status_code=400, detail=f"十六进制格式错误: {exc}") from exc
        return {"ok": True, "kind": req.kind, **(await engine.inject_raw_bytes(node_id, raw))}

    @app.websocket("/ws")
    async def websocket_endpoint(ws: WebSocket) -> None:
        await ws.accept()

        async def push(message: dict[str, Any]) -> None:
            await ws.send_json(message)

        engine.add_listener(push)
        try:
            await ws.send_json({"event": "ready", "data": {"devices": db.list_devices()}})
            while True:
                await ws.receive_text()
        except WebSocketDisconnect:
            pass
        finally:
            engine.remove_listener(push)

    web_dist = settings.web_dist
    if web_dist.is_dir():
        assets_dir = web_dist / "assets"
        if assets_dir.is_dir():
            app.mount("/assets", StaticFiles(directory=assets_dir), name="assets")

        @app.get("/{full_path:path}")
        def serve_spa(full_path: str):
            target = (web_dist / full_path).resolve()
            if full_path and target.is_file() and str(target).startswith(str(web_dist.resolve())):
                return FileResponse(target)
            return FileResponse(web_dist / "index.html")

    return app


def main() -> None:
    parser = argparse.ArgumentParser(description="WLWTXJS BLE-DHT11 local gateway & API server")
    parser.add_argument("--debug", action="store_true", help="Enable protocol fault-injection endpoints")
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8000)
    parser.add_argument("--db", type=Path, help="Override the default live or debug SQLite database")
    args = parser.parse_args()

    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
    settings = Settings(
        db_path=args.db or (Settings.db_path.with_name("debug.db") if args.debug else Settings.db_path),
        debug_mode=args.debug,
        host=args.host,
        port=args.port,
    )
    uvicorn.run(create_app(settings), host=settings.host, port=settings.port, log_level="info")


if __name__ == "__main__":
    main()
