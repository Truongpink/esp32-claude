#!/usr/bin/env python3
"""Validate and export ESP-IDF's merged 16 MB image as one USB-flashable BIN."""
import argparse
import hashlib
import json
import shutil
from pathlib import Path

FLASH_BYTES = 0x1000000
NVS_START, NVS_END = 0x9000, 0xD000
REQUIRED_OFFSETS = {0x0000, 0x8000, 0xD000, 0x20000, 0x800000}


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--build-dir", required=True, type=Path)
    parser.add_argument("--version", required=True)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()

    build = args.build_dir.resolve()
    manifest_path = build / "flasher_args.json"
    merged_path = build / "merged-binary.bin"
    if not manifest_path.is_file() or not merged_path.is_file():
        raise SystemExit("Missing ESP-IDF flasher_args.json or merged-binary.bin; run idf.py merge-bin first.")

    flasher = json.loads(manifest_path.read_text(encoding="utf-8"))
    settings = flasher.get("flash_settings") or {}
    flash_size = str(settings.get("flash_size", "")).upper()
    if not flash_size:
        write_args = flasher.get("write_flash_args") or []
        for index, item in enumerate(write_args):
            item = str(item).replace("_", "-")
            if item == "--flash-size" and index + 1 < len(write_args):
                flash_size = str(write_args[index + 1]).upper()
                break
            if item.startswith("--flash-size="):
                flash_size = item.split("=", 1)[1].upper()
                break
    if flash_size not in {"16MB", "16M"}:
        raise SystemExit(f"Expected 16 MB flash build, got {flash_size!r}")

    flash_files = flasher.get("flash_files")
    if not isinstance(flash_files, dict) or not flash_files:
        raise SystemExit("ESP-IDF flasher manifest has no flash_files.")

    image = merged_path.read_bytes()
    if len(image) <= 0x800000 or len(image) > FLASH_BYTES:
        raise SystemExit(f"Merged image size is outside expected 16 MB layout: {len(image)} bytes")

    found = set()
    for offset_text, source_text in flash_files.items():
        offset = int(str(offset_text), 0)
        source = Path(str(source_text))
        source = source if source.is_absolute() else build / source
        source = source.resolve()
        if not source.is_file() or source.stat().st_size == 0:
            raise SystemExit(f"Missing/empty ESP-IDF flash segment at {offset:#x}: {source}")
        segment = source.read_bytes()
        end = offset + len(segment)
        if offset < NVS_END and end > NVS_START:
            raise SystemExit(f"Generated segment overlaps NVS: {source.name} at {offset:#x}")
        if end > len(image):
            raise SystemExit(f"Merged BIN ends before segment {source.name} at {offset:#x}")
        if image[offset:end] != segment:
            raise SystemExit(f"Merged BIN content mismatch for {source.name} at {offset:#x}")
        found.add(offset)

    missing = REQUIRED_OFFSETS - found
    if missing:
        raise SystemExit("Missing required flash segments: " + ", ".join(hex(x) for x in sorted(missing)))

    # The single raw BIN is intentionally a fresh-install image. Its 0xFF-filled
    # gap covers NVS, so existing Wi-Fi/API settings will be erased on USB flash.
    if image[NVS_START:NVS_END] != b"\xff" * (NVS_END - NVS_START):
        raise SystemExit("Expected erased 0xFF gap in NVS range; refusing unexpected merged image.")

    output = args.output.resolve()
    output.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(merged_path, output)
    print(f"USB BIN: {output.name}")
    print(f"Flash address: 0x00000000")
    print(f"Size: {output.stat().st_size} bytes")
    print(f"SHA-256: {sha256(output)}")
    print("Verified: ESP-IDF segments match merged BIN; NVS gap is 0xFF.")
    print("WARNING: USB flashing this single BIN at 0x0 erases NVS configuration.")


if __name__ == "__main__":
    main()
