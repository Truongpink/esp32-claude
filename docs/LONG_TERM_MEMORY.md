# ChatAI TPIOS — Long-term Memory

## Flash layout

The current source partition table already reserves the selected memory region:

| Partition | Offset | Size |
|---|---:|---:|
| OTA 0 | `0x20000` | 3.5 MiB |
| OTA 1 | `0x3A0000` | 3.5 MiB |
| Long-term memory | `0x720000` | 896 KiB |
| Assets | `0x800000` | 8 MiB |

The `memory` partition label is mounted by LittleFS. Its existing data subtype is retained; the LittleFS component selects the partition by label and accepts a data partition independently of the subtype. This avoids an unnecessary partition-table rewrite.

## Storage behavior

- LittleFS component: `joltwallet/littlefs==1.23.4`.
- Mount point: `/memory`; data file: `/memory/records.json`.
- The store supports curated `fact`, `preference`, and `summary` records with a unique key.
- Limits: 64 records, 64 KiB serialized document, 64-byte key and 768-byte value.
- Writes use a temporary file followed by rename so an interrupted update leaves the previous committed file available.
- No audio or unbounded conversation transcripts are stored.
- No timestamp is required, so the store does not depend on the device clock.

## Data-preservation rules

The mount configuration always sets `format_if_mount_failed=false`.

If mounting fails, firmware reads the entire 896 KiB partition:
- If every byte is erased (`0xFF`), it performs the one-time initial format and retries the mount.
- If any data exists, it refuses to format, erase, or overwrite the partition and leaves memory unavailable for that boot.
- If the partition is absent or has different geometry, it remains disabled.

OTA writes only the inactive application partition; this memory partition is outside both OTA slots. No OTA handler or Web Admin code is changed by this feature.

## API

`LongTermMemory::Initialize()` is called during board initialization. The public C++ API provides:

- `Upsert({key, kind, value})`
- `ReadAll(records)`
- `Remove(key)`
- `GetStats(total_bytes, used_bytes)`
- `IsReady()`

Callers should save only durable facts, user preferences, and compact summaries. The API is a persistence layer; automatic fact extraction and injecting stored records into the XiaoZhi/Gemini conversation prompt are not implemented in this change because the current XiaoZhi conversation path is server-side and has no local memory-extraction callback.

## Device migration check

The partition CSV is compiled into the firmware build, but the existing release workflow publishes an application-only OTA BIN. An application-only OTA update does not rewrite the physical partition table. After the user installs a firmware build, check the device status:

- Expected OTA slot capacity with the new table: 3,670,016 bytes.
- Historical old-table value: 4,128,768 bytes.

If the device still reports the old capacity, the physical partition table has not been migrated; do not expect the `memory` partition to be available until the approved partition table is installed through the appropriate recovery/USB procedure. Do not erase the full flash to perform this migration.
