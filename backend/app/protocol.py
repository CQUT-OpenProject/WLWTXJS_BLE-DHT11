from __future__ import annotations

from dataclasses import dataclass, field
import struct
from typing import Any

SOF = b"\xaa\x55"

TYPE_CONTROL = 0x01
TYPE_REPORT = 0x02
TYPE_ACK = 0x03
TYPE_QUERY = 0x04

EXPECTED_LEN: dict[int, int] = {
    TYPE_CONTROL: 1,
    TYPE_REPORT: 5,
    TYPE_ACK: 3,
    TYPE_QUERY: 0,
}

MAX_PAYLOAD = 12
HEADER_SIZE = 6  # SOF(2) + LEN(1) + TYPE(1) + SEQ(1) + ID(1)
CRC_SIZE = 2

CMD_LED_ON = 0x01
CMD_LED_OFF = 0x02

RES_OK = 0x00
RES_UNSUPPORTED = 0x01
RES_FAILED = 0x02

TEMP_INVALID = 0x7FFF
HUM_INVALID = 0xFF
DOOR_CLOSED = 0x00
DOOR_OPEN = 0x01
DOOR_ERROR = 0xFF
LED_OFF = 0x00
LED_ON = 0x01

TYPE_NAMES: dict[int, str] = {
    TYPE_CONTROL: "控制下发",
    TYPE_REPORT: "数据上报",
    TYPE_ACK: "执行应答",
    TYPE_QUERY: "状态查询",
}

CMD_NAMES: dict[int, str] = {
    CMD_LED_ON: "开灯",
    CMD_LED_OFF: "关灯",
}

RESULT_NAMES: dict[int, str] = {
    RES_OK: "执行成功",
    RES_UNSUPPORTED: "不支持命令",
    RES_FAILED: "执行失败",
}


def crc16_ccitt_false(data: bytes) -> int:
    """CRC-16/CCITT-FALSE: poly=0x1021, init=0xFFFF, no reflection, xorout=0x0000."""
    crc = 0xFFFF
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            if crc & 0x8000:
                crc = ((crc << 1) ^ 0x1021) & 0xFFFF
            else:
                crc = (crc << 1) & 0xFFFF
    return crc


def sum8(data: bytes) -> int:
    """理论课旧方案的加和校验，保留用于测试和演示对照。"""
    return sum(data) & 0xFF


def format_hex(data: bytes) -> str:
    return " ".join(f"{b:02X}" for b in data)


def parse_hex(text: str) -> bytes:
    cleaned = text.replace("0x", "").replace("0X", "").replace(",", " ").replace("-", " ")
    return bytes.fromhex(cleaned)


def encode_frame(msg_type: int, seq: int, node_id: int, payload: bytes = b"") -> bytes:
    if msg_type not in EXPECTED_LEN or len(payload) != EXPECTED_LEN[msg_type]:
        raise ValueError(f"Invalid type/len pair: type=0x{msg_type:02X}, len={len(payload)}")
    if not (0 <= seq <= 0xFF) or not (0 <= node_id <= 0xFF):
        raise ValueError("seq and node_id must be uint8")
    # CRC 覆盖 LEN 到载荷末尾，同步头和 CRC 自身在覆盖范围外。
    body = bytes((len(payload), msg_type, seq, node_id)) + payload
    crc = crc16_ccitt_false(body)
    return SOF + body + crc.to_bytes(2, "big")


def encode_control(seq: int, node_id: int, cmd: int) -> bytes:
    return encode_frame(TYPE_CONTROL, seq, node_id, bytes((cmd & 0xFF,)))


def encode_query(seq: int, node_id: int) -> bytes:
    return encode_frame(TYPE_QUERY, seq, node_id, b"")


def encode_report(
    seq: int,
    node_id: int,
    temp10: int,
    humidity_pct: int,
    door: int,
    led: int,
) -> bytes:
    payload = struct.pack(">hBBB", temp10, humidity_pct & 0xFF, door & 0xFF, led & 0xFF)
    return encode_frame(TYPE_REPORT, seq, node_id, payload)


def encode_ack(seq: int, node_id: int, cmd: int, result: int, led: int) -> bytes:
    return encode_frame(TYPE_ACK, seq, node_id, bytes((cmd & 0xFF, result & 0xFF, led & 0xFF)))


@dataclass(frozen=True)
class DecodedFrame:
    msg_type: int
    seq: int
    node_id: int
    payload: bytes
    raw: bytes
    crc16: int

    @property
    def raw_hex(self) -> str:
        return format_hex(self.raw)

    def decode_payload(self) -> dict[str, Any]:
        if self.msg_type == TYPE_REPORT:
            temp10, humidity, door, led = struct.unpack(">hBBB", self.payload)
            return {
                "temp10": temp10,
                "humidity_pct": humidity,
                "door": door,
                "led": led,
            }
        if self.msg_type == TYPE_CONTROL:
            return {"cmd": self.payload[0]}
        if self.msg_type == TYPE_ACK:
            return {
                "cmd": self.payload[0],
                "result": self.payload[1],
                "led": self.payload[2],
            }
        return {}

    def to_inspector_dict(self, direction: str, received_at: int) -> dict[str, Any]:
        p = self.decode_payload()
        fields: list[dict[str, str]] = [
            {"name": "SOF", "hex": "AA 55", "desc": "帧同步头"},
            {"name": "LEN", "hex": f"{len(self.payload):02X}", "desc": f"载荷 {len(self.payload)} 字节"},
            {
                "name": "TYPE",
                "hex": f"{self.msg_type:02X}",
                "desc": TYPE_NAMES.get(self.msg_type, "未知类型"),
            },
            {"name": "SEQ", "hex": f"{self.seq:02X}", "desc": f"序号 {self.seq}"},
            {"name": "ID", "hex": f"{self.node_id:02X}", "desc": f"节点 #{self.node_id}"},
        ]
        if self.msg_type == TYPE_REPORT:
            t_desc = "读取失败 (0x7FFF)" if p["temp10"] == TEMP_INVALID else f"{p['temp10'] / 10:.1f} ℃"
            h_desc = "读取失败 (0xFF)" if p["humidity_pct"] == HUM_INVALID else f"{p['humidity_pct']}%"
            d_desc = {DOOR_CLOSED: "关门", DOOR_OPEN: "开门", DOOR_ERROR: "传感器异常"}.get(
                p["door"], f"非法({p['door']})"
            )
            l_desc = {LED_OFF: "灭", LED_ON: "亮"}.get(p["led"], f"非法({p['led']})")
            fields.extend(
                [
                    {"name": "TEMP", "hex": format_hex(self.payload[0:2]), "desc": t_desc},
                    {"name": "HUM", "hex": f"{self.payload[2]:02X}", "desc": h_desc},
                    {"name": "DOOR", "hex": f"{self.payload[3]:02X}", "desc": d_desc},
                    {"name": "LED", "hex": f"{self.payload[4]:02X}", "desc": l_desc},
                ]
            )
        elif self.msg_type == TYPE_CONTROL:
            cmd = p["cmd"]
            fields.append(
                {"name": "CMD", "hex": f"{cmd:02X}", "desc": CMD_NAMES.get(cmd, f"未知命令 0x{cmd:02X}")}
            )
        elif self.msg_type == TYPE_ACK:
            fields.extend(
                [
                    {"name": "CMD", "hex": f"{p['cmd']:02X}", "desc": CMD_NAMES.get(p["cmd"], "未知命令")},
                    {"name": "RES", "hex": f"{p['result']:02X}", "desc": RESULT_NAMES.get(p["result"], "未知")},
                    {"name": "LED", "hex": f"{p['led']:02X}", "desc": "亮" if p["led"] == 1 else "灭"},
                ]
            )
        fields.append(
            {
                "name": "CRC16",
                "hex": f"{self.crc16:04X}",
                "desc": f"CRC-16 通过（对照旧 sum8={sum8(self.raw[2:-2]):02X}）",
            }
        )
        return {
            "direction": direction,
            "received_at": received_at,
            "node_id": self.node_id,
            "type": self.msg_type,
            "type_name": TYPE_NAMES.get(self.msg_type, "未知"),
            "seq": self.seq,
            "len": len(self.payload),
            "raw_hex": self.raw_hex,
            "crc16_hex": f"{self.crc16:04X}",
            "fields": fields,
        }


@dataclass(frozen=True)
class ParseError:
    reason: str
    raw_hex: str


@dataclass(frozen=True)
class EvaluatedReport:
    temp_c: float | None
    humidity_pct: int | None
    door_state: str | None
    led_state: int | None
    quality: str  # ok | sensor_fail | out_of_range
    errors: tuple[str, ...] = ()


def evaluate_report(payload: dict[str, Any]) -> EvaluatedReport:
    """在帧校验通过后，区分传感器失败标记与超出正常范围的数据。"""
    temp10 = payload["temp10"]
    humidity = payload["humidity_pct"]
    door = payload["door"]
    led = payload["led"]
    errors: list[str] = []
    sensor_fail = False

    if temp10 == TEMP_INVALID:
        temp_c: float | None = None
        sensor_fail = True
    elif -400 <= temp10 <= 850:
        temp_c = round(temp10 / 10.0, 1)
    else:
        temp_c = None
        errors.append(f"temp10={temp10}")

    if humidity == HUM_INVALID:
        hum_val: int | None = None
        sensor_fail = True
    elif 0 <= humidity <= 100:
        hum_val = humidity
    else:
        hum_val = None
        errors.append(f"humidity={humidity}")

    if door == DOOR_CLOSED:
        door_state: str | None = "closed"
    elif door == DOOR_OPEN:
        door_state = "open"
    elif door == DOOR_ERROR:
        door_state = "error"
        sensor_fail = True
    else:
        door_state = None
        errors.append(f"door={door}")

    if led in (LED_OFF, LED_ON):
        led_state: int | None = led
    else:
        led_state = None
        errors.append(f"led={led}")

    if errors:
        quality = "out_of_range"
    elif sensor_fail:
        quality = "sensor_fail"
    else:
        quality = "ok"
    return EvaluatedReport(
        temp_c=temp_c,
        humidity_pct=hum_val,
        door_state=door_state,
        led_state=led_state,
        quality=quality,
        errors=tuple(errors),
    )


@dataclass
class StreamParser:
    """与固件采用相同的帧格式，保留跨次接收的未完整数据。"""

    _buf: bytearray = field(default_factory=bytearray)
    err_len: int = 0
    err_type: int = 0
    err_crc: int = 0

    def feed(self, data: bytes) -> tuple[list[DecodedFrame], list[ParseError]]:
        self._buf.extend(data)
        frames: list[DecodedFrame] = []
        errors: list[ParseError] = []

        # 同步头可能跨包，剩下单个字节时等待后续字节。
        while len(self._buf) >= 2:
            if self._buf[0] != SOF[0]:
                del self._buf[0]
                continue
            if self._buf[1] != SOF[1]:
                del self._buf[0]
                continue
            if len(self._buf) < 4:
                break

            # 先确认类型与长度是否合法，再等待完整帧。
            payload_len = self._buf[2]
            msg_type = self._buf[3]
            if payload_len > MAX_PAYLOAD:
                self.err_len += 1
                errors.append(ParseError("bad_len", format_hex(bytes(self._buf[:4]))))
                del self._buf[0]
                continue
            if EXPECTED_LEN.get(msg_type) != payload_len:
                self.err_type += 1
                errors.append(ParseError("bad_type", format_hex(bytes(self._buf[:4]))))
                del self._buf[0]
                continue

            total = HEADER_SIZE + payload_len + CRC_SIZE
            if len(self._buf) < total:
                break

            raw = bytes(self._buf[:total])
            expected = crc16_ccitt_false(raw[2 : HEADER_SIZE + payload_len])
            actual = int.from_bytes(raw[-2:], "big")
            if expected != actual:
                self.err_crc += 1
                errors.append(ParseError("bad_crc", format_hex(raw)))
                # 与长度或类型非法时一样，仅移走当前起始字节，避免吞掉后续帧。
                del self._buf[0]
                continue

            frames.append(
                DecodedFrame(
                    msg_type=msg_type,
                    seq=raw[4],
                    node_id=raw[5],
                    payload=raw[HEADER_SIZE : HEADER_SIZE + payload_len],
                    raw=raw,
                    crc16=actual,
                )
            )
            del self._buf[:total]

        return frames, errors
