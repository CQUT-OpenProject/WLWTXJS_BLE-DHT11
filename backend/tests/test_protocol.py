import json
from pathlib import Path

from app.protocol import (
    StreamParser,
    TYPE_ACK,
    TYPE_CONTROL,
    TYPE_QUERY,
    TYPE_REPORT,
    crc16_ccitt_false,
    encode_ack,
    encode_control,
    encode_query,
    encode_report,
    evaluate_report,
    parse_hex,
    sum8,
)

VECTORS_PATH = Path(__file__).resolve().parents[2] / "docs" / "test_vectors.json"


def test_shared_vectors_match_c_spec() -> None:
    spec = json.loads(VECTORS_PATH.read_text(encoding="utf-8"))
    assert f"{crc16_ccitt_false(b'123456789'):04X}" == spec["crc16_check_123456789"]

    for vec in spec["vectors"]:
        expected = parse_hex(vec["hex"])
        t = vec["type"]
        s = vec["seq"]
        n = vec["node_id"]
        p = vec["payload"]
        if t == TYPE_REPORT:
            raw = encode_report(s, n, p["temp10"], p["humidity_pct"], p["door"], p["led"])
        elif t == TYPE_CONTROL:
            raw = encode_control(s, n, p["cmd"])
        elif t == TYPE_ACK:
            raw = encode_ack(s, n, p["cmd"], p["result"], p["led"])
        elif t == TYPE_QUERY:
            raw = encode_query(s, n)
        else:
            raise AssertionError(f"Unknown vector type {t}")
        assert raw == expected, vec["name"]

        parser = StreamParser()
        decoded, errors = parser.feed(raw)
        assert errors == []
        assert len(decoded) == 1
        assert decoded[0].decode_payload() == p


def test_crc16_catches_byte_swap_that_sum8_misses() -> None:
    spec = json.loads(VECTORS_PATH.read_text(encoding="utf-8"))
    demo = spec["byte_swap_demo"]
    valid = parse_hex(demo["valid_hex"])
    swapped = parse_hex(demo["swapped_hex"])

    assert f"{sum8(valid[2:-2]):02X}" == demo["sum8_hex"]
    assert f"{sum8(swapped[2:-2]):02X}" == demo["sum8_hex"]
    assert f"{crc16_ccitt_false(valid[2:-2]):04X}" == demo["valid_crc16_hex"]
    assert f"{crc16_ccitt_false(swapped[2:-2]):04X}" == demo["swapped_crc16_hex"]

    parser = StreamParser()
    frames, errors = parser.feed(swapped + valid)
    assert len(frames) == 1
    assert frames[0].raw == valid
    assert len(errors) == 1
    assert errors[0].reason == "bad_crc"


def test_fragmented_stream_and_embedded_sof() -> None:
    spec = json.loads(VECTORS_PATH.read_text(encoding="utf-8"))
    embedded = parse_hex(next(v["hex"] for v in spec["vectors"] if v["name"] == "embedded_sof_in_payload"))
    query = parse_hex(next(v["hex"] for v in spec["vectors"] if v["name"] == "query_status"))
    noise = b"\x00\xAA\x11\xAA\x55\x20\x02\xAA\x55\x02\x01"
    stream = noise + embedded + query

    parser = StreamParser()
    got = []
    errs = []
    for b in stream:
        f, e = parser.feed(bytes([b]))
        got.extend(f)
        errs.extend(e)

    assert len(got) == 2
    assert got[0].raw == embedded
    assert got[1].raw == query
    assert any(e.reason == "bad_len" for e in errs)
    assert any(e.reason == "bad_type" for e in errs)


def test_evaluate_report_ranges_and_sentinels() -> None:
    ok = evaluate_report({"temp10": 263, "humidity_pct": 71, "door": 1, "led": 1})
    assert ok.quality == "ok" and ok.temp_c == 26.3 and ok.door_state == "open"

    fail = evaluate_report({"temp10": 0x7FFF, "humidity_pct": 0xFF, "door": 0xFF, "led": 0})
    assert fail.quality == "sensor_fail" and fail.temp_c is None and fail.humidity_pct is None and fail.door_state == "error"

    oob = evaluate_report({"temp10": 950, "humidity_pct": 120, "door": 2, "led": 3})
    assert oob.quality == "out_of_range" and len(oob.errors) == 4
