from __future__ import annotations

import asyncio
import logging

from bleak import BleakClient, BleakScanner
from bleak.backends.device import BLEDevice
from bleak.backends.scanner import AdvertisementData

from .controller import MonitorEngine
from .settings import Settings

logger = logging.getLogger(__name__)


class BleGateway:
    """通过 BLE GATT 连接 H3863，在网关和开发板之间转发应用层帧。"""

    def __init__(self, settings: Settings, engine: MonitorEngine) -> None:
        self.settings = settings
        self.engine = engine
        self._client: BleakClient | None = None
        self._stop = asyncio.Event()
        self._disconnected = asyncio.Event()
        self._write_lock = asyncio.Lock()

        self.engine.register_transport(
            node_id=settings.real_node_id,
            name=f"{settings.device_name_prefix}{settings.real_node_id:02d}",
            transport="ble",
            sender=self.send_bytes,
        )

    def _matches(self, device: BLEDevice, adv: AdvertisementData) -> bool:
        target_uuid = self.settings.service_uuid.lower()
        uuids = [u.lower() for u in (adv.service_uuids or ())]
        if target_uuid in uuids:
            return True
        name = (adv.local_name or device.name or "").strip()
        return name.startswith(self.settings.device_name_prefix)

    async def send_bytes(self, node_id: int, data: bytes) -> bool:
        if node_id != self.settings.real_node_id:
            return False
        client = self._client
        if client is None or not client.is_connected:
            return False
        async with self._write_lock:
            try:
                # 写响应表示 GATT 写入完成，GPIO 执行结果由控制器等待应用层 ACK。
                await client.write_gatt_char(self.settings.rx_char_uuid, data, response=True)
                return True
            except Exception as exc:
                logger.warning("BLE write failed: %s", exc)
                return False

    async def run(self) -> None:
        loop = asyncio.get_running_loop()

        def handle_notify(_sender: object, payload: bytearray) -> None:
            # 回调交出字节副本，协议解析、入库和推送都在控制器处理。
            loop.create_task(self.engine.inject_raw_bytes(self.settings.real_node_id, bytes(payload)))

        def handle_disconnect(_client: BleakClient) -> None:
            logger.info("BLE device disconnected")
            self.engine.set_online(self.settings.real_node_id, False)
            self._disconnected.set()

        while not self._stop.is_set():
            try:
                device = await BleakScanner.find_device_by_filter(self._matches, timeout=8.0)
                if device is None:
                    await asyncio.sleep(2.0)
                    continue
                logger.info("Found BLE peripheral: %s (%s)", device.name, device.address)
                self._disconnected.clear()
                async with BleakClient(device, disconnected_callback=handle_disconnect, timeout=15.0) as client:
                    self._client = client
                    # 先订阅上报与应答，再把设备标为在线。每次重连都重新订阅。
                    await client.start_notify(self.settings.tx_char_uuid, handle_notify)
                    self.engine.set_online(self.settings.real_node_id, True, peer_id=device.address)
                    logger.info("Subscribed to BLE TX notifications on %s", device.address)
                    stop_task = asyncio.create_task(self._stop.wait())
                    disc_task = asyncio.create_task(self._disconnected.wait())
                    try:
                        await asyncio.wait({stop_task, disc_task}, return_when=asyncio.FIRST_COMPLETED)
                    finally:
                        stop_task.cancel()
                        disc_task.cancel()
                        self._client = None
                        self.engine.set_online(self.settings.real_node_id, False, peer_id=device.address)
            except asyncio.CancelledError:
                break
            except Exception as exc:
                logger.warning("BLE gateway error (retrying in 3s): %s", exc)
                self._client = None
                self.engine.set_online(self.settings.real_node_id, False)
                await asyncio.sleep(3.0)

    def stop(self) -> None:
        self._stop.set()
        self._disconnected.set()
