#!/usr/bin/env python3
"""Verify the ChatAI TPIOS packed MultiNet6 Assets image before release."""
import json
import struct
import sys
from pathlib import Path

MAX_SIZE = 4 * 1024 * 1024
REQUIRED_PHRASES = {"hi lily", "hey lily", "hello lily", "lily"}


def fail(message: str) -> None:
    raise SystemExit(f"Assets verification failed: {message}")


def main() -> None:
    if len(sys.argv) != 2:
        fail("usage: verify_assets_image.py <generated_assets.bin>")
    path = Path(sys.argv[1])
    data = path.read_bytes()
    if not 12 <= len(data) <= MAX_SIZE:
        fail(f"image size {len(data)} is outside the 12-byte..4-MiB slot")
    file_count, expected_checksum, payload_size = struct.unpack_from("<III", data, 0)
    if file_count == 0 or file_count > 256:
        fail(f"invalid asset file count: {file_count}")
    if 12 + payload_size != len(data):
        fail(f"header payload size {payload_size} does not match file size {len(data)}")
    if (sum(data[12:]) & 0xFFFF) != (expected_checksum & 0xFFFF):
        fail("packed payload checksum mismatch")

    table_size = file_count * 44
    if table_size > payload_size:
        fail("asset table exceeds payload")
    files = {}
    for index in range(file_count):
        entry_offset = 12 + index * 44
        entry = data[entry_offset:entry_offset + 44]
        name = entry[:32].split(b"\0", 1)[0].decode("utf-8", errors="strict")
        size, relative_offset, _width, _height = struct.unpack_from("<IIHH", entry, 32)
        if relative_offset + 2 + size > payload_size - table_size:
            fail(f"asset {name!r} points outside payload")
        start = 12 + table_size + relative_offset
        if data[start:start + 2] != b"ZZ":
            fail(f"asset {name!r} has invalid ZZ magic")
        if name in files:
            fail(f"duplicate asset name: {name}")
        files[name] = data[start + 2:start + 2 + size]

    if "index.json" not in files:
        fail("index.json missing")
    try:
        index = json.loads(files["index.json"].decode("utf-8"))
    except (UnicodeDecodeError, json.JSONDecodeError) as exc:
        fail(f"index.json is invalid: {exc}")

    model_file = index.get("srmodels")
    if not isinstance(model_file, str) or model_file not in files:
        fail("index.json does not reference an included srmodels binary")
    multinet = index.get("multinet_model")
    if not isinstance(multinet, dict) or multinet.get("language") != "en":
        fail("English MultiNet configuration missing")
    commands = multinet.get("commands")
    actual_phrases = {
        item.get("command")
        for item in commands or []
        if isinstance(item, dict) and item.get("action") == "wake"
    }
    missing = REQUIRED_PHRASES - actual_phrases
    if missing:
        fail("missing wake phrases: " + ", ".join(sorted(missing)))

    model_data = files[model_file]
    if len(model_data) < 40:
        fail("srmodels binary is too small to contain a model table")
    model_count = struct.unpack_from("<I", model_data, 0)[0]
    if not 1 <= model_count <= 32:
        fail(f"invalid ESP-SR model count: {model_count}")
    cursor = 4
    model_names = []
    for _ in range(model_count):
        if cursor + 36 > len(model_data):
            fail("truncated ESP-SR model metadata")
        model_name = model_data[cursor:cursor + 32].split(b"\0", 1)[0].decode("ascii", errors="strict")
        cursor += 32
        file_num = struct.unpack_from("<I", model_data, cursor)[0]
        cursor += 4
        if not 1 <= file_num <= 128 or cursor + file_num * 40 > len(model_data):
            fail(f"invalid file table for ESP-SR model {model_name!r}")
        model_names.append(model_name)
        cursor += file_num * 40
    if "mn6_en" not in model_names:
        fail("ESP-SR model table does not contain mn6_en")

    print(f"Assets verification PASS: {len(data)} bytes; {file_count} assets; models={','.join(model_names)}; phrases={','.join(sorted(REQUIRED_PHRASES))}")


if __name__ == "__main__":
    main()
